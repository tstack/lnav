/**
 * Copyright (c) 2026, Timothy Stack
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * * Redistributions of source code must retain the above copyright notice, this
 * list of conditions and the following disclaimer.
 * * Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 * * Neither the name of Timothy Stack nor the names of its contributors
 * may be used to endorse or promote products derived from this software
 * without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS ''AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR ANY
 * DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 * ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "log_stmt_stats.hh"

#include "all_logs_vtab.hh"
#include "ArenaAlloc/arenaalloc.h"
#include "base/auto_mem.hh"
#include "base/error_type.hh"
#include "base/guard_util.hh"
#include "base/injector.bind.hh"
#include "base/line_range.hh"
#include "base/lnav_log.hh"
#include "base/math_util.hh"
#include "base/parallel_for.hh"
#include "base/progress.hh"
#include "base/string_attr_type.hh"
#include "base/time_util.hh"
#include "base/typed_vector.hh"
#include "base/widening_histogram.hh"
#include "config.h"
#include "data_parser.hh"
#include "file_collection.hh"
#include "fmt/format.h"
#include "hasher.hh"
#include "lnav.hh"
#include "log_data_table.hh"
#include "log_format.hh"
#include "log_format_ext.hh"
#include "logfile.hh"
#include "logfile_sub_source.hh"
#include "robin_hood/robin_hood.h"
#include "sql_help.hh"
#include "stack_trace.hh"
#include "vtab_module.hh"
#include "vtab_module_json.hh"
#include "yajlpp/json_schema_builder.hh"
#include "yajlpp/yajlpp.hh"

#ifdef HAVE_RUST_DEPS
#    include "lnav_rs_ext.cxx.hh"
#endif

using namespace std::chrono_literals;

namespace lnav::stmt_stats {

enum class fingerprint_group {
    opid,
    thread,
    thread_opid,
    all
};

/**
 * One generation of the statement map.  The three indexes are filled on
 * demand, sharing the ID dictionaries and the distinct statement sets.
 * Once an index is built it doesn't change.  A log_stmt_fingerprints
 * cursor requests all three, so its entire catalog is fixed as well.
 */
struct fingerprints {
    using id_map = robin_hood::
        unordered_map<string_key, uint32_t, frag_hasher, frag_equal>;

    // Number the IDs across files, reserving zero for SQL NULL.  A pair
    // fits in 64 bits, even when one or both of its IDs are missing.
    id_map f_opids;
    id_map f_threads;
    robin_hood::unordered_map<uint64_t, uint32_t> f_pairs;

    // Group number -> index in f_hashes.  An empty vector means the
    // grouping hasn't been requested yet.  Entry zero is unused.
    std::vector<uint32_t> f_by_opid;
    std::vector<uint32_t> f_by_thread;
    std::vector<uint32_t> f_by_pair;

    struct hash_bits_hasher {
        size_t operator()(const std::pair<uint64_t, uint64_t>& bits) const
        {
            return bits.first ^ (bits.second * 0x9e3779b97f4a7c15ULL);
        }
    };
    robin_hood::
        unordered_map<std::pair<uint64_t, uint64_t>, uint32_t, hash_bits_hasher>
            f_hash_nums;
    std::vector<string_fragment> f_hashes;
    std::vector<std::vector<uint32_t>> f_stmts;
    ArenaAlloc::Alloc<char> f_allocator{64 * 1024};

    uint32_t intern(id_map& ids, const string_key& key)
    {
        if (!key.is_valid()) {
            return 0;
        }
        auto iter = ids.find(key);
        if (iter != ids.end()) {
            return iter->second;
        }
        auto num = static_cast<uint32_t>(ids.size() + 1);
        ids.emplace(key.to_owned(this->f_allocator), num);
        return num;
    }

    static uint64_t pair_key(uint32_t thread, uint32_t opid)
    {
        return (uint64_t{thread} << 32) | opid;
    }

    // An ID absent from the map has no statements.  It must not match
    // the NULL group when looking up a thread/operation pair.
    static uint32_t number(const id_map& ids, const string_key& key)
    {
        if (!key.is_valid()) {
            return 0;
        }
        auto iter = ids.find(key);
        return iter == ids.end() ? UINT32_MAX : iter->second;
    }

    string_fragment lookup(const std::vector<uint32_t>& index,
                           uint32_t num) const
    {
        if (num == 0 || num >= index.size()) {
            return string_fragment::invalid();
        }
        return this->f_hashes[index[num]];
    }
};

static std::shared_ptr<const fingerprints> get_fingerprints(
    fingerprint_group group);

}  // namespace lnav::stmt_stats

static std::optional<lnav::console::user_message> statements_busy(
    bool whole_map);

/**
 * For the start of a scan of a table that needs every message mapped: fails
 * it when they aren't and the request would rather not wait or get a part of
 * the rows (see lnav::fail_when_busy()).
 */
static int
fail_if_busy(sqlite3_vtab* vt)
{
    if (!lnav::fail_when_busy()) {
        return SQLITE_OK;
    }
    const auto busy_um = statements_busy(true);
    if (!busy_um) {
        return SQLITE_OK;
    }
    set_vtable_errmsg(vt, busy_um.value());
    return SQLITE_ERROR;
}

namespace {

#ifdef HAVE_RUST_DEPS
/**
 * What the map asks log2src for: matching a line only needs the statement's
 * schema and level, and sampling needs its variables, never its pattern.
 */
constexpr lnav_rs_ext::FindLogOptions MATCH_PARTS{};
constexpr lnav_rs_ext::FindLogOptions SAMPLE_PARTS{
    .extract_variables = true,
};
#endif

/** The lnav_rs_ext::StatementChange bits. */
constexpr uint8_t STMT_REMOVED = 0x01;
constexpr uint8_t STMT_MOVED = 0x02;
#ifdef HAVE_RUST_DEPS
static_assert(STMT_REMOVED
              == static_cast<uint8_t>(lnav_rs_ext::StatementChange::removed));
static_assert(STMT_MOVED
              == static_cast<uint8_t>(lnav_rs_ext::StatementChange::moved));
#endif

/**
 * Whether the messages of [lf] can have a source file, which log2src is given
 * with a line number (see lnav_rs_ext::find_log_statement_json()), so where
 * the statements are in their files matters to matching them.
 */
bool
has_src_location(const logfile* lf)
{
    const auto* format = lf->get_format_ptr();
    if (format == nullptr) {
        return false;
    }
    if (format->lf_has_src_location) {
        return true;
    }
    const auto* elf = dynamic_cast<const external_log_format*>(format);
    return elf != nullptr && !elf->elf_src_file_field.empty();
}

/** At most this many time buckets per statement in the summary. */
constexpr int64_t MAX_BUCKETS = 32;

/** Bucket keys are log_time_usecs shifted right by this, about 4 seconds. */
constexpr int BASE_SHIFT = 22;

/** How many of a statement's messages var_schema is derived from. */
constexpr uint32_t VAR_SAMPLES = 32;

/**
 * How many lines a worker maps between looks at the clock in a slice (see
 * step()): a line can take a millisecond, and the slice is 20ms.
 */
constexpr size_t STEP_CLOCK_LINES = 16;

using steady_ns = std::chrono::nanoseconds;

using lnav::ns_since;
using lnav::scoped_ns;

using map_counters = logfile::stmt_ids::counters;

/**
 * The step() loop's view of the initial pass, kept on the main thread: from
 * the first slice with work to the one that finishes it.
 */
struct pass_counters {
    std::optional<std::chrono::steady_clock::time_point> pc_start;
    uint64_t pc_slices{0};
    /** Time in step()'s parallel_for_each(), the main loop being held. */
    steady_ns pc_slice_ns{0};
    steady_ns pc_max_slice_ns{0};
    /** How far past their deadline the slices ran, at most and in all. */
    steady_ns pc_max_overrun_ns{0};
    steady_ns pc_overrun_ns{0};
    /** Slices that ran out of time with files left. */
    uint64_t pc_short_slices{0};
    /** Files given to the workers, and the ones left for a later slice. */
    uint64_t pc_files{0};
    uint64_t pc_files_deferred{0};
    uint64_t pc_max_width{0};
};

double
to_ms(steady_ns ns)
{
    return static_cast<double>(ns.count()) / 1e6;
}

double
pct(uint64_t part, uint64_t total)
{
    return total == 0 ? 0.0 : static_cast<double>(part) * 100.0 / total;
}

double
pct(steady_ns part, steady_ns total)
{
    return total == steady_ns::zero()
        ? 0.0
        : static_cast<double>(part.count()) * 100.0 / total.count();
}

/**
 * A schema that messages were mapped to: a log statement log2src found or a
 * format's source location, which are all_logs' log_stmt_schema, or, for
 * messages with neither, the text's, which is its log_msg_schema.  Only the
 * statements are reported in log_stmt_stats.
 */
struct statement {
    all_logs_vtab::schema_kind s_kind{all_logs_vtab::schema_kind::statement};
    /**
     * log2src's source details, as JSON, like all_logs.log_stmt_src; empty
     * when the schema isn't a statement's.
     */
    string_fragment s_src;
    /**
     * The statement's file and first line, from the same details as s_src,
     * so they needn't be parsed out of it; empty and 0 along with it.
     */
    string_fragment s_file;
    size_t s_begin_line{0};
    /**
     * Like all_logs.log_stmt_schema: log2src's ID for a statement, or a
     * source location's; for s_kind message, like log_msg_schema.
     */
    string_fragment s_schema;
    /**
     * For a message-kind schema, the data_parser schema of its pairs alone
     * (dp_pairs_schema_id), as a logline table has it; else empty.
     */
    string_fragment s_pairs_schema;
    /**
     * The argument values of sampled messages, from log2src's variables:
     * [{"expr": ..., "value": ...}, ...].  The values are always text.
     */
    json_schema_builder s_vars{{true, true}};

    /**
     * A JSON Schema (2020-12) for the statement's argument values, as a tuple
     * in call order, derived from the sampled messages; or nullopt before any
     * were sampled.  Each item's title is the source expression and its type
     * the narrowest that covers the samples.
     */
    std::optional<json_string> var_schema() const
    {
        auto samples = this->s_vars.sample_count();
        if (samples == 0) {
            return std::nullopt;
        }

        yajlpp_gen gen;
        yajl_gen_config(gen, yajl_gen_beautify, false);
        {
            yajlpp_map root(gen);
            root.gen("$schema");
            root.gen(json_schema_builder::SCHEMA_URI);
            root.gen("description");
            root.gen(fmt::format(FMT_STRING("Derived from {} sampled {}"),
                                 samples,
                                 samples == 1 ? "message" : "messages"));
            root.gen("type");
            root.gen("array");
            root.gen("prefixItems");
            {
                yajlpp_array items(gen);
                for (const auto& var : this->s_vars.root().n_prefix_items) {
                    const auto* expr = var.property("expr"_frag);
                    const auto* value = var.property("value"_frag);

                    yajlpp_map item(gen);
                    if (expr != nullptr && expr->n_example) {
                        item.gen("title");
                        item.gen(expr->n_example.value());
                    }
                    if (value != nullptr) {
                        this->s_vars.gen_keywords(gen, *value);
                    }
                }
            }
            root.gen("items");
            root.gen(false);
        }
        return json_string(gen);
    }
};

/**
 * The per-line values in a file's map: not looked at yet, no statement (also
 * used for continuation lines, which never start a message), or a statement.
 */
using stmt_index = logfile::stmt_ids::stmt_index;
using stmt_line = logfile::stmt_ids::stmt_line;
using schema_ids
    = std::unordered_map<string_key, stmt_index, frag_hasher, frag_equal>;

using statement_vector = lnav::typed_vector<statement, stmt_index>;

constexpr auto RESERVED_STMT_INDEXES = statement_vector::reserve<3>();

const auto [UNMAPPED, NO_STATEMENT, FIRST_STATEMENT] = RESERVED_STMT_INDEXES;

/**
 * A location in a stack trace: a path as the trace has it and a line, and the
 * function the trace says it's in, if the pattern captures one (invalid when
 * not).  In sm_frames, the path and function are in stmt_map's
 * sm_frame_arena.
 */
struct stack_frame {
    string_key f_path;
    int64_t f_line{0};
    string_key f_func;

    bool operator==(const stack_frame& rhs) const
    {
        if (this->f_line != rhs.f_line || this->f_path != rhs.f_path
            || this->f_func.is_valid() != rhs.f_func.is_valid())
        {
            return false;
        }
        return !this->f_func.is_valid() || this->f_func == rhs.f_func;
    }
};

struct stack_frame_hasher {
    size_t operator()(const stack_frame& sf) const
    {
        size_t h1 = sf.f_path.hash();
        auto h2 = std::hash<int64_t>{}(sf.f_line);
        if (sf.f_func.is_valid()) {
            h2 ^= sf.f_func.hash() * 0x9e3779b97f4a7c15ULL;
        }
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

using frame_id = logfile::stmt_ids::frame_id;

/** Frame ids by frame. */
using stack_frame_ids
    = std::unordered_map<stack_frame, frame_id, stack_frame_hasher>;

/**
 * A source location's id, its log_stack_frames rowid.  Locations are only
 * ever appended, so an id stays valid while lnav runs.
 */
struct location_id
    : type_safe::strong_typedef<location_id, uint32_t>
    , type_safe::strong_typedef_op::equality_comparison<location_id>
    , type_safe::strong_typedef_op::relational_comparison<location_id> {
    using strong_typedef::strong_typedef;
};

struct function_name_id
    : type_safe::strong_typedef<function_name_id, uint32_t>
    , type_safe::strong_typedef_op::equality_comparison<function_name_id>
    , type_safe::strong_typedef_op::relational_comparison<function_name_id> {
    using strong_typedef::strong_typedef;
};

constexpr function_name_id NO_FUNCTION_NAME{0};

using location_function_key = std::pair<location_id, function_name_id>;

struct location_function_hasher {
    size_t operator()(const location_function_key& key) const
    {
        const auto h1 = type_safe::hashable<location_id>{}(key.first);
        const auto h2 = type_safe::hashable<function_name_id>{}(key.second);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

/**
 * Where frames are in the source: a line of a file under the source roots,
 * which frames with different paths in their traces can be at, or, for a
 * frame whose path isn't a file there, the path as the trace has it.
 */
struct frame_location {
    /** The file under the source roots, or nullopt for a frame's own. */
    std::optional<std::string> loc_src_path;
    /**
     * The path in the trace of the first frame found at the location.  In
     * sm_frame_arena, like the frames' paths.
     */
    string_key loc_path;
    int64_t loc_line{0};
};

/** What frame_location ids are keyed by: its file under the roots, or not. */
struct location_key {
    bool lk_in_src{false};
    std::string lk_path;
    int64_t lk_line{0};

    bool operator==(const location_key& rhs) const
    {
        return this->lk_in_src == rhs.lk_in_src && this->lk_line == rhs.lk_line
            && this->lk_path == rhs.lk_path;
    }
};

struct location_key_hasher {
    size_t operator()(const location_key& lk) const
    {
        size_t h1 = std::hash<std::string>{}(lk.lk_path);
        auto h2 = std::hash<int64_t>{}(lk.lk_line * 2 + lk.lk_in_src);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

/**
 * The frames a log_stack_frame_rows() call asks for: the ones in a file.  A
 * whole file, never a line of it: each new query walks every row, and the
 * file's rows say which of its lines each message has.
 */
struct frame_query {
    /** The file under the source roots that the frame's path is. */
    std::string fq_src_path;

    bool operator==(const frame_query& rhs) const
    {
        return this->fq_src_path == rhs.fq_src_path;
    }

    bool operator!=(const frame_query& rhs) const { return !(*this == rhs); }
};

/**
 * A log_stack_frame_rows() row: a message's LOG view row and the line of a
 * frame in its trace that matched the query.  A message is listed once for
 * each line that matched, so a query for a whole file says which of its
 * lines each message has.
 */
struct frame_row {
    vis_line_t fr_row;
    int64_t fr_line;

    bool operator<(const frame_row& rhs) const
    {
        return this->fr_row < rhs.fr_row
            || (this->fr_row == rhs.fr_row && this->fr_line < rhs.fr_line);
    }

    bool operator==(const frame_row& rhs) const
    {
        return this->fr_row == rhs.fr_row && this->fr_line == rhs.fr_line;
    }
};

struct stmt_map {
    /**
     * Set by the first query of the summary table, or by step() once there's
     * a file with messages without levels, see wants_levels().
     */
    bool sm_active{false};
    /**
     * Set while the map was only started by step(), for the levels: then
     * only the files with messages without levels are mapped, see
     * in_scope().
     * Cleared by start_map(), once something asks for the statements.
     */
    bool sm_levels_only{false};
    /**
     * The log2src scan that wants_levels() last asked about, and whether it
     * found any statements, so the matcher is only asked again after the
     * source changes.  Only used by step(), on the main thread.
     */
    std::optional<size_t> sm_levels_checked_version;
    bool sm_levels_have_statements{false};
    // Statement text and schema keys share this arena for the life of the map.
    // SQLite can borrow the bytes even when the statement vector grows.
    ArenaAlloc::Alloc<char> sm_statement_arena{16 * 1024};
    statement_vector sm_statements = statement_vector(2);
    /**
     * What changed in the statements since a statements_version(), for
     * checking the lines that were mapped with it again after a source
     * re-scan: only the ones whose statement might be different now are
     * matched again.
     */
    struct recheck_info {
        bool ri_nothing_added{false};
        bool ri_nothing_removed{false};
        /** See lnav_rs_ext::StatementChanges::nothing_moved(). */
        bool ri_nothing_moved{false};

        /**
         * What changed in each statement since then, as the
         * lnav_rs_ext::StatementChange bits, by statement index; 0 for the
         * schemas that aren't log2src statements.
         */
        lnav::typed_vector<uint8_t, stmt_index> ri_rematch;
#ifdef HAVE_RUST_DEPS
        rust::Box<lnav_rs_ext::StatementChanges> ri_changes;

        explicit recheck_info(rust::Box<lnav_rs_ext::StatementChanges> changes)
            : ri_changes(std::move(changes))
        {
        }
#endif

        enum class verdict {
            /** The line's mapping is still what matching it would give. */
            keep,
            /** The line has to be matched again. */
            rematch,
            /** Only reading the message can tell, see read_says_keep(). */
            read,
        };

        /**
         * Whether none of a file's lines have to be looked at again, so it
         * can keep its mappings as they are.  With [lineno], its messages
         * can have a source location.
         */
        bool nothing_to_recheck(bool lineno) const
        {
            return this->ri_nothing_added && this->ri_nothing_removed
                && (!lineno || this->ri_nothing_moved);
        }

        /**
         * What to do with a line that was mapped to [prev], in a file whose
         * messages can have a source location with [lineno].
         */
        verdict without_reading(stmt_line prev, bool lineno) const
        {
            // A continuation line, or a message without a format or a body,
            // isn't matched at all.
            if (prev.index() == NO_STATEMENT) {
                return verdict::keep;
            }
            const auto index = prev.index();
            if (!this->ri_rematch.contains(index)) {
                return verdict::rematch;
            }
            const auto changed = this->ri_rematch[index];
            if ((changed & STMT_REMOVED) != 0
                || (lineno && (changed & STMT_MOVED) != 0))
            {
                return verdict::rematch;
            }
            // A match found by reading the message in pieces depends on the
            // other statements too.
            if (prev.from_reading()
                && (!this->ri_nothing_removed
                    || (lineno && !this->ri_nothing_moved)))
            {
                return verdict::rematch;
            }
            if (this->ri_nothing_added && (!lineno || this->ri_nothing_moved)) {
                return verdict::keep;
            }
            return verdict::read;
        }
    };

    /**
     * The recheck_info for each file's si_recheck_since, made on the main
     * thread when the statements change, so the workers only read it.  A
     * version whose changes log2src doesn't know has none, and its files'
     * lines are all matched again.
     */
    std::map<uint64_t, std::shared_ptr<const recheck_info>> sm_rechecks;

    const recheck_info* recheck_for(const logfile::stmt_ids& si) const
    {
        if (si.si_recheck_since == 0) {
            return nullptr;
        }
        auto iter = this->sm_rechecks.find(si.si_recheck_since);
        return iter == this->sm_rechecks.end() ? nullptr : iter->second.get();
    }

#ifdef HAVE_RUST_DEPS
    /** The lnav_rs_ext::statements_version() the statements are from. */
    std::optional<size_t> sm_scan_version;

    /**
     * Gets the changes since each file's si_recheck_since from log2src,
     * which has the statements of the new version, and moves the lines of
     * the statements it renamed to them, see apply_renames().
     */
    void update_rechecks(logfile_sub_source& lss)
    {
        std::set<uint64_t> versions;
        for (const auto& ld : lss) {
            const auto* lf = ld->get_file_ptr();
            if (lf != nullptr && lf->get_stmt_ids().si_recheck_since != 0) {
                versions.insert(lf->get_stmt_ids().si_recheck_since);
            }
        }

        this->sm_rechecks.clear();
        std::vector<std::pair<uint64_t, std::shared_ptr<recheck_info>>> known;
        for (const auto since : versions) {
            // Without an entry, the version's lines are all matched again.
            try {
                auto changes = lnav_rs_ext::statement_changes_since(since);
                if (!changes->known()) {
                    log_info(
                        "the statements changed too much since %llu, "
                        "matching their messages again",
                        (unsigned long long) since);
                    continue;
                }
                auto ri = std::make_shared<recheck_info>(std::move(changes));
                ri->ri_nothing_added = ri->ri_changes->nothing_added();
                ri->ri_nothing_removed = ri->ri_changes->nothing_removed();
                ri->ri_nothing_moved = ri->ri_changes->nothing_moved();
                known.emplace_back(since, std::move(ri));
            } catch (const rust::Error& e) {
                log_error("cannot get the statement changes since %llu: %s",
                          (unsigned long long) since,
                          e.what());
            }
        }
        if (known.empty()) {
            return;
        }

        // The oldest changes have the renames of the later ones too.
        const auto mapped_count = this->sm_statements.size();
        const auto renamed_to
            = this->apply_renames(*known.front().second->ri_changes, lss);

        // The schemas of the mapped statements, for asking about all of
        // them at once.
        std::vector<rust::Str> schemas;
        std::vector<stmt_index> schema_indexes;
        const auto begin = this->sm_statements.cbegin();
        const auto mapped_end = begin + mapped_count;
        for (auto iter = this->sm_statements.cbegin_at(FIRST_STATEMENT);
             iter != mapped_end;
             ++iter)
        {
            const auto& st = *iter;
            if (st.s_kind != all_logs_vtab::schema_kind::statement) {
                continue;
            }
            schemas.emplace_back(st.s_schema.data(), st.s_schema.length());
            schema_indexes.emplace_back(iter.index());
        }

        for (auto& [since, ri] : known) {
            ri->ri_rematch.resize(this->sm_statements.size(), 0);
            size_t removed = 0;
            size_t moved = 0;
            if (!ri->ri_nothing_removed || !ri->ri_nothing_moved) {
                try {
                    const auto changed = ri->ri_changes->statement_changes(
                        rust::Slice<const rust::Str>(schemas.data(),
                                                     schemas.size()));
                    for (size_t lpc = 0; lpc < schema_indexes.size(); lpc++) {
                        const auto index = schema_indexes[lpc];
                        const auto bits = changed[lpc];
                        if ((bits & STMT_REMOVED) != 0) {
                            removed += 1;
                        } else if ((bits & STMT_MOVED) != 0) {
                            moved += 1;
                        }
                        ri->ri_rematch[index] = bits;
                        // The lines are the renamed statement's now.
                        if (renamed_to.contains(index)) {
                            ri->ri_rematch[renamed_to[index]] |= bits;
                        }
                    }
                } catch (const rust::Error& e) {
                    log_error(
                        "cannot check the statement changes since %llu: %s",
                        (unsigned long long) since,
                        e.what());
                    continue;
                }
            }
            log_info(
                "statements changed since %llu: %s added, %zu of the %zu "
                "mapped ones removed, %zu moved",
                (unsigned long long) since,
                ri->ri_nothing_added ? "none" : "some",
                removed,
                mapped_count - type_safe::get(FIRST_STATEMENT),
                moved);
            this->sm_rechecks.emplace(since, std::move(ri));
        }
    }

    /**
     * Moves the lines of the statements that log2src renamed in [changes]
     * (see lnav_rs_ext::StatementChanges::renamed()) to the statements'
     * schemas now, which is what matching them would give.  A statement's
     * strings never change (see sm_statements), so a renamed one is interned
     * again, with its source details now, and gets the sampled values.
     * Returns the index each statement's lines are mapped to now, by the
     * index they were mapped to, or nothing when none were renamed.
     */
    lnav::typed_vector<stmt_index, stmt_index> apply_renames(
        const lnav_rs_ext::StatementChanges& changes, logfile_sub_source& lss)
    {
        lnav::typed_vector<stmt_index, stmt_index> renamed_to;
        ArenaAlloc::Alloc<char> arena{4 * 1024};
        const auto count = this->sm_statements.size();
        const auto end = stmt_index(static_cast<uint32_t>(count));
        size_t renamed = 0;
        for (auto iter = this->sm_statements.begin_at(FIRST_STATEMENT);
             iter.index() < end;
             ++iter)
        {
            if (iter->s_kind != all_logs_vtab::schema_kind::statement) {
                continue;
            }
            const auto& old_schema = iter->s_schema;
            const auto schema = std::string(changes.renamed(
                rust::Str(old_schema.data(), old_schema.length())));
            if (schema.empty()) {
                continue;
            }

            const auto index = iter.index();
            const auto schema_sf = string_fragment::from(schema);
            src_details details;
            auto src = all_logs_vtab::statement_src(schema_sf, arena);
            if (src.found) {
                details = {src.json, src.file, src.begin_line};
            }
            stmt_index id;
            {
                std::lock_guard<std::mutex> lg(this->sm_intern_mutex);
                const auto interned
                    = this->intern(all_logs_vtab::schema_kind::statement,
                                   details,
                                   string_key::from(schema_sf),
                                   ""_frag);
                id = interned.second;
            }
            // intern() can append and invalidate the iterator.
            iter = this->sm_statements.begin_at(index);
            auto& renamed_st = this->sm_statements[id];
            if (renamed_st.s_vars.sample_count() == 0) {
                renamed_st.s_vars = std::move(iter->s_vars);
            }
            if (renamed_to.empty()) {
                renamed_to.reserve(count);
                for (auto from = UNMAPPED; from < end; ++from) {
                    renamed_to.push_back(from);
                }
            }
            renamed_to[index] = id;
            renamed += 1;
            arena.reset();
        }
        if (renamed == 0) {
            return renamed_to;
        }

        size_t lines = 0;
        for (const auto& ld : lss) {
            auto* lf = ld->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            for (auto& sl : lf->get_stmt_ids().si_ids) {
                const auto from = sl.index();
                if (renamed_to.contains(from) && renamed_to[from] != from) {
                    sl = stmt_line(renamed_to[from], sl.from_reading());
                    lines += 1;
                }
            }
        }
        log_info("%zu statements were renamed, %zu lines moved to them",
                 renamed,
                 lines);
        this->sm_changes += 1;
        this->sm_remaps += 1;
        return renamed_to;
    }
#endif

    // Read by the progress reporter on the external-access threads.
    std::atomic<bool> sm_working{false};
    std::atomic<std::chrono::steady_clock::time_point> sm_status_change_time;
    std::atomic<size_t> sm_version{0};
    std::atomic<size_t> sm_completed{0};
    std::atomic<size_t> sm_total{0};

    /** Bumped when the mapping changes, so a cached summary is redone. */
    size_t sm_changes{0};
    /**
     * Bumped when a mapped line gets a different statement (after a source
     * re-scan), unlike lines mapped for the first time.
     */
    size_t sm_remaps{0};
    /** How many slices step() has run, to rotate which file goes first. */
    size_t sm_slices{0};
    /**
     * Set when caching the compressed files before a slice was interrupted,
     * so the next slices map them without caching them first.  Cleared by
     * start_map().  Only used by step(), on the main thread.
     */
    bool sm_caching_interrupted{false};

    /** The workers' counters for the initial pass, see map_counters. */
    std::mutex sm_counters_mutex;
    map_counters sm_counters;
    /** Only used by step(), on the main thread. */
    pass_counters sm_pass;
    /**
     * Set once the initial pass's stats are logged.  Later passes, for
     * appended lines or after a re-scan, aren't logged.
     */
    bool sm_pass_logged{false};

    /**
     * Set when lines got the level of their statement (see
     * logfile::apply_stmt_level()), but the log view hasn't been told yet.
     * Its index has a copy of each message's level, for the error and
     * warning marks, and the minimum level filter has to be run again (see
     * logfile_sub_source::set_levels_changed()).  That goes over the whole
     * index, so it's done at most once every LEVEL_REBUILD_INTERVAL while the
     * pass goes on, and once at the end.  Only used by step(), on the main
     * thread.
     */
    bool sm_levels_pending{false};
    /** Counts the times the log view was told, for map_levels_headless(). */
    size_t sm_level_updates{0};
    std::chrono::steady_clock::time_point sm_last_level_rebuild;
    static constexpr auto LEVEL_REBUILD_INTERVAL = 2s;

    /**
     * The stack frames found in multi-line messages, by id.  Like the
     * statements, they are only ever appended, so an id stays valid while
     * the files' frame ids are thrown away and found again.
     */
    lnav::typed_vector<stack_frame, frame_id> sm_frames;
    /** The ids of sm_frames, keyed by copies of them. */
    stack_frame_ids sm_frame_ids;
    /**
     * Holds frame paths and function names.  Never reset: frames are only
     * appended, and SQLite borrows their paths without a copy.
     */
    ArenaAlloc::Alloc<char> sm_frame_arena{16 * 1024};
    /**
     * Bumped when any file's frames change or more of its lines have been
     * looked at for frames, which changes log_stack_frames.mapped.
     */
    size_t sm_frame_changes{0};
    /** Bumped when every file's frames are found again. */
    size_t sm_frame_resets{0};

    /**
     * The LOG view rows, ascending, of the messages with a frame in a
     * log_stack_frame_rows() query's file, each with the lines that
     * matched; kept like sm_rows while the map stays the same.  Rows before
     * fr_row_count are in it; the scan stops at the first row whose file's
     * frames haven't been found yet, and picks up there on the next call.
     */
    struct frame_rows {
        frame_query fr_query;
        /**
         * Whether each of sm_frames matches fr_query, by id.  Frames found
         * since are checked on the next call; the rows already read can't
         * have them, since a row's frames are found before it's read.
         */
        lnav::typed_vector<bool, frame_id> fr_frames;
        /**
         * Shared with the cursors reading it, so they needn't copy it: a
         * list a cursor still holds is copied before it's changed.
         */
        std::shared_ptr<std::vector<frame_row>> fr_rows{
            std::make_shared<std::vector<frame_row>>()};

        /** fr_rows, to change: copied first if a cursor holds it. */
        std::vector<frame_row>& rows_to_change()
        {
            if (this->fr_rows.use_count() > 1) {
                this->fr_rows
                    = std::make_shared<std::vector<frame_row>>(*this->fr_rows);
            }
            return *this->fr_rows;
        }
        bool fr_valid{false};
        uint64_t fr_index_change_seq{0};
        uint32_t fr_index_generation{0};
        size_t fr_resets{0};
        /** The sm_frame_locations_generation fr_frames was checked with. */
        size_t fr_locations_generation{0};
        size_t fr_row_count{0};
    };
    /**
     * The most recent log_stack_frame_rows() queries' rows, the latest
     * first.  Each new query walks every row (~1.4s on a 37M-row log), so
     * callers that ask about a few files in turn shouldn't make each other
     * start over.  A query is for a whole file, with the matched line in each
     * row, so it's one walk for all of the file's lines.
     */
    std::vector<frame_rows> sm_frame_rows;
    static constexpr size_t FRAME_ROWS_KEPT = 16;
    /** Trace formats for the languages log2src found in the source tree. */
    lnav::stack_trace::format_set sm_frame_formats;
    /**
     * The file under the source roots that each frame path is, for
     * log_stack_frames.src_path, empty when there's none.  Looked up once per
     * path, since log2src walks the source tree for each, and again after a
     * source scan, which can add or remove files.  The files' paths are in
     * sm_frame_src_arena.
     */
    std::unordered_map<string_key, string_fragment, frag_hasher, frag_equal>
        sm_frame_src;
    /** Holds sm_frame_src's paths; reset when it's cleared. */
    ArenaAlloc::Alloc<char> sm_frame_src_arena{4 * 1024};
    std::optional<size_t> sm_frame_src_version;
    /**
     * Changes when sm_frame_src is cleared, so log_stack_frames knows its
     * rows' src_paths are out of date.
     */
    size_t sm_frame_src_generation{0};

    /**
     * The frames' source locations, by location id.  Only ever appended: a
     * location keeps its id while lnav runs, even once no frame is at it.
     */
    lnav::typed_vector<frame_location, location_id> sm_locations;
    /** The ids of sm_locations. */
    std::unordered_map<location_key, location_id, location_key_hasher>
        sm_location_ids;
    /** Each of sm_frames' location, by frame id. */
    lnav::typed_vector<location_id, frame_id> sm_frame_locations;
    /** The sm_frame_src_generation that sm_frame_locations is from. */
    size_t sm_frame_locations_src_generation{0};
    /**
     * Set when a frame's file couldn't be looked up during a source scan, so
     * it's at its own location for now and they're all found again next time.
     */
    bool sm_frame_locations_pending{false};
    /**
     * Bumped when frames already in sm_frame_locations may have moved to
     * another location, unlike frames found since getting theirs.
     */
    size_t sm_frame_locations_generation{0};

    /**
     * The function names in the frames, for log_stack_frames.functions.
     * Slot zero is reserved for frames without a name. The frame arena holds
     * the names.
     */
    lnav::typed_vector<string_key, function_name_id> sm_func_names{
        string_key::invalid()};
    std::unordered_map<string_key, function_name_id, frag_hasher, frag_equal>
        sm_func_ids;
    /** Each of sm_frames' function name id, by frame id. */
    lnav::typed_vector<function_name_id, frame_id> sm_frame_funcs;

    /** Gives the frames found since their function name ids. */
    void sync_frame_funcs()
    {
        for (auto offset = this->sm_frame_funcs.size();
             offset < this->sm_frames.size();
             offset++)
        {
            const auto id = frame_id(static_cast<uint32_t>(offset));
            const auto& func = this->sm_frames[id].f_func;
            if (!func.is_valid() || func.to_frag().empty()) {
                this->sm_frame_funcs.push_back(NO_FUNCTION_NAME);
                continue;
            }
            auto iter = this->sm_func_ids.find(func);
            if (iter == this->sm_func_ids.end()) {
                const auto func_id
                    = this->sm_func_names.emplace_back(func).first;
                iter = this->sm_func_ids.emplace(func, func_id).first;
            }
            this->sm_frame_funcs.push_back(iter->second);
        }
    }

    /** The location of frame [id], added to sm_locations if it's new. */
    location_id locate_frame(frame_id id, bool& pending)
    {
        const auto& frame = this->sm_frames[id];
        auto src = this->frame_src(frame.f_path, pending);
        location_key key;
        if (src) {
            key.lk_in_src = true;
            key.lk_path = src->to_string();
        } else {
            key.lk_path = frame.f_path.to_frag().to_string();
        }
        key.lk_line = frame.f_line;

        auto iter = this->sm_location_ids.find(key);
        if (iter != this->sm_location_ids.end()) {
            return iter->second;
        }
        const auto inserted = this->sm_locations.emplace_back(frame_location{
            src ? std::make_optional(src->to_string()) : std::nullopt,
            frame.f_path,
            frame.f_line,
        });
        this->sm_location_ids.emplace(std::move(key), inserted.first);
        return inserted.first;
    }

    /**
     * Brings sm_frame_locations up to date: the frames found since get
     * theirs, and all of them do again after a source scan, which can change
     * the files under the roots, or when some were left pending.
     */
    void sync_frame_locations()
    {
        this->sync_frame_src();
        if (this->sm_frame_locations_src_generation
                != this->sm_frame_src_generation
            || this->sm_frame_locations_pending)
        {
            this->sm_frame_locations.clear();
            this->sm_frame_locations_src_generation
                = this->sm_frame_src_generation;
            this->sm_frame_locations_generation += 1;
        }
        auto pending = false;
        for (auto offset = this->sm_frame_locations.size();
             offset < this->sm_frames.size();
             offset++)
        {
            const auto id = frame_id(static_cast<uint32_t>(offset));
            this->sm_frame_locations.push_back(this->locate_frame(id, pending));
        }
        this->sm_frame_locations_pending = pending;
    }

    /**
     * Forgets the frames' files under the source roots after a source scan
     * finishes, since it may have added or removed files.
     */
    void sync_frame_src()
    {
#ifdef HAVE_RUST_DEPS
        auto ext = lnav_rs_ext::get_status();
        if (ext.status != lnav_rs_ext::Status::working
            && this->sm_frame_src_version != lnav_rs_ext::statements_version())
        {
            this->sm_frame_src.clear();
            this->sm_frame_src_arena.reset();
            this->sm_frame_src_version = lnav_rs_ext::statements_version();
            this->sm_frame_src_generation += 1;
        }
#endif
    }

    /**
     * [path]'s file under the source roots, or nullopt when there's none.
     * Without an answer cached, the lookup doesn't wait while a source scan
     * holds the tree's lock; [pending] is set instead.
     */
    std::optional<string_fragment> frame_src(const string_key& path,
                                             bool& pending)
    {
#ifdef HAVE_RUST_DEPS
        auto iter = this->sm_frame_src.find(path);
        if (iter == this->sm_frame_src.end()) {
            // Not cached while a scan holds log2src's source tree: the file
            // may be found once it's done.
            auto path_sf = path.to_frag();
            auto busy = false;
            auto found = lnav_rs_ext::try_find_src_file_frag(
                lnav_rs_ext::to_rust_str(path_sf),
                this->sm_frame_src_arena,
                busy);
            if (busy) {
                pending = true;
                return std::nullopt;
            }
            iter = this->sm_frame_src.emplace(path, found).first;
        }
        if (iter->second.empty()) {
            return std::nullopt;
        }
        return iter->second;
#else
        return std::nullopt;
#endif
    }

    /**
     * Statement ids by schema.  The schema covers the pattern as well
     * as the source details, so a statement whose message changes in a source
     * re-scan gets a new id.
     */
    schema_ids sm_schema_ids;

    /**
     * Each statement's LOG view rows, ascending, for all_logs' schema
     * constraints.  Kept up to date like the column indexes in
     * log_vtab_impl.cc: rows from the first changed one on are read again.
     */
    struct statement_rows {
        using row_list = std::vector<vis_line_t>;

        // A cursor can hold the current list while the map updates.  Copy
        // only the lists that an update changes while a cursor holds them.
        lnav::typed_vector<std::shared_ptr<row_list>, stmt_index> sr_rows;
        bool sr_valid{false};
        uint64_t sr_index_change_seq{0};
        uint32_t sr_index_generation{0};
        size_t sr_remaps{0};
        size_t sr_row_count{0};
    } sm_rows;

    /**
     * Guards sm_statements and sm_schema_ids while files are mapped in
     * parallel.
     */
    std::mutex sm_intern_mutex;

    /**
     * The schema's id, from the worker's own [cache] when it has seen the
     * schema before, else from the shared table.  The [pairs_schema] is only
     * used the first time, when a statement's source details are looked up,
     * since matching doesn't give them.
     */
    stmt_index intern_cached(schema_ids& cache,
                             ArenaAlloc::Alloc<char>& src_arena,
                             all_logs_vtab::schema_kind kind,
                             const string_fragment& schema,
                             const string_fragment& pairs_schema,
                             uint64_t* shared_count = nullptr)
    {
        const auto schema_key = string_key::from(schema);
        auto iter = cache.find(schema_key);
        if (iter != cache.end()) {
            return iter->second;
        }

        if (shared_count != nullptr) {
            *shared_count += 1;
        }
        src_details details;
#ifdef HAVE_RUST_DEPS
        // Looked up the first time this worker sees the statement, outside
        // the lock.
        if (kind == all_logs_vtab::schema_kind::statement) {
            src_arena.reset();
            auto src = all_logs_vtab::statement_src(schema, src_arena);
            if (src.found) {
                details = {src.json, src.file, src.begin_line};
            } else {
                log_debug("no source details for statement %.*s",
                          schema.length(),
                          schema.data());
            }
        }
#endif
        std::pair<string_key, stmt_index> interned;
        {
            std::lock_guard<std::mutex> lg(this->sm_intern_mutex);
            interned = this->intern(kind, details, schema_key, pairs_schema);
        }
        cache.emplace(interned);
        return interned.second;
    }

    /**
     * The id of [frame], whose path may be in a scratch buffer: from the
     * worker's own [cache] when it has seen the frame before, else from the
     * shared table.  The cache's keys are copies of the shared frames, so
     * their paths are in sm_frame_arena too.
     */
    frame_id intern_frame_cached(stack_frame_ids& cache,
                                 const stack_frame& frame)
    {
        auto iter = cache.find(frame);
        if (iter != cache.end()) {
            return iter->second;
        }

        frame_id id;
        stack_frame owned;
        {
            std::lock_guard<std::mutex> lg(this->sm_intern_mutex);
            auto shared_iter = this->sm_frame_ids.find(frame);
            if (shared_iter != this->sm_frame_ids.end()) {
                id = shared_iter->second;
                owned = shared_iter->first;
            } else {
                owned = stack_frame{
                    frame.f_path.to_owned(this->sm_frame_arena),
                    frame.f_line,
                    frame.f_func.to_owned(this->sm_frame_arena),
                };
                id = this->sm_frames.emplace_back(owned).first;
                this->sm_frame_ids.emplace(owned, id);
            }
        }
        cache.emplace(owned, id);
        return id;
    }

    /** A statement's source details, as interned; empty for other schemas. */
    struct src_details {
        string_fragment sd_json;
        string_fragment sd_file;
        size_t sd_begin_line{0};
    };

    /** Returns the shared arena key and ID. Callers hold sm_intern_mutex. */
    std::pair<string_key, stmt_index> intern(
        all_logs_vtab::schema_kind kind,
        const src_details& src,
        const string_key& schema_key,
        const string_fragment& pairs_schema)
    {
        auto iter = this->sm_schema_ids.find(schema_key);
        if (iter != this->sm_schema_ids.end()) {
            return *iter;
        }

        const auto stored_schema
            = schema_key.to_owned(this->sm_statement_arena);
        const auto stored_src = src.sd_json.to_owned(this->sm_statement_arena);
        const auto stored_file = src.sd_file.to_owned(this->sm_statement_arena);
        const auto stored_pairs
            = pairs_schema.to_owned(this->sm_statement_arena);
        auto [id, st] = this->sm_statements.emplace_back();
        st.s_kind = kind;
        st.s_src = stored_src;
        st.s_file = stored_file;
        st.s_begin_line = src.sd_begin_line;
        st.s_schema = stored_schema.to_frag();
        st.s_pairs_schema = stored_pairs;
        this->sm_schema_ids.emplace(stored_schema, id);
        return {stored_schema, id};
    }

    /**
     * Sizes each open file's statement ids to the file.  The file clears them
     * when it throws its index away, and they go with it when it's closed.
     */
    static void sync_files(logfile_sub_source& lss)
    {
        for (const auto& ld : lss) {
            auto* lf = ld->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }

            auto& si = lf->get_stmt_ids();
            if (si.si_ids.size() > lf->size()) {
                si.truncate(lf->size());
            }
            si.si_ids.resize(lf->size(), stmt_line(UNMAPPED));
        }
    }

    /** True if a file has lines that haven't been matched yet. */
    static bool is_behind(logfile_sub_source& lss)
    {
        for (const auto& ld : lss) {
            const auto* lf = ld->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            const auto& si = lf->get_stmt_ids();
            if (si.si_ids.size() != lf->size() || si.si_verified < lf->size()
                || si.si_frames_verified < lf->size())
            {
                return true;
            }
        }
        return false;
    }

    /** A worker's buffers for match_line(), reused from line to line. */
    struct match_scratch {
        schema_ids ms_cache;
        /** Temporary source details for a schema being interned. */
        ArenaAlloc::Alloc<char> ms_src_arena{4 * 1024};
        /**
         * Holds what find_statement() found for the message being matched,
         * reset for each one.
         */
        ArenaAlloc::Alloc<char> ms_find_arena{4 * 1024};
        /** The message, as all_logs gets it. */
        shared_buffer_ref ms_line;
        string_attrs_t ms_sa;
        /** What annotate() gave, on a copy of ms_line. */
        logline_value_vector ms_values;
        /** Statements this worker has seen with all of their samples. */
        std::unordered_set<stmt_index, type_safe::hashable<stmt_index>>
            ms_sampled;
        /** Frame ids, like ms_cache. */
        stack_frame_ids ms_frame_cache;
        /** The path of the frame being looked up. */
        std::string ms_frame_path;
        /** The frames found in the current message. */
        std::vector<frame_id> ms_frames;
        /**
         * The level of the statement match_line() found, for a message
         * without a level of its own, or LEVEL_UNKNOWN.
         */
        log_level_t ms_level{LEVEL_UNKNOWN};
        /**
         * Whether match_line() kept the line's mapping after checking it
         * against the changes to the statements, so the line, and its
         * level, are left as they are.
         */
        bool ms_kept{false};
        /**
         * Whether the file's messages can have a source location, see
         * has_src_location(), for checking its lines against the changes to
         * the statements.
         */
        bool ms_src_location{false};
        map_counters ms_counters;
    };

    /**
     * Puts the ids of the stack frames in the message read into [ms] in
     * ms.ms_frames, each once, if it's a multi-line message.  A JSON
     * message's frames are in its values (a trace in one string, with
     * newlines), which are only text once decoded; other messages are scanned
     * as read.
     */
    void find_frames(logfile* lf,
                     logfile::iterator ll,
                     const log_format* format,
                     match_scratch& ms)
    {
        auto next = std::next(ll);
        if (next == lf->end() || !next->is_continued()) {
            return;
        }

        auto on_frame
            = [this, &ms](const lnav::stack_trace::frame_view& frame) {
                  int64_t line = 0;
                  auto [ptr, ec] = std::from_chars(
                      frame.fv_line.begin(), frame.fv_line.end(), line);
                  if (ec != std::errc{} || ptr != frame.fv_line.end()) {
                      return;
                  }
                  auto& path = ms.ms_frame_path;
                  path.clear();
                  frame.append_path(path);
                  ms.ms_frames.emplace_back(this->intern_frame_cached(
                      ms.ms_frame_cache,
                      stack_frame{
                          string_key::from(string_fragment::from_str(path)),
                          line,
                          frame.fv_function
                              ? string_key::from(frame.fv_function.value())
                              : string_key::invalid(),
                      }));
              };

        if (format->lf_file_type == log_format::file_type_t::JSON) {
            for (const auto& lv : ms.ms_values.lvv_values) {
                if (lv.lv_meta.lvm_kind == value_kind_t::VALUE_TEXT) {
                    lnav::stack_trace::for_each_frame(
                        this->sm_frame_formats,
                        lv.text_value_fragment(),
                        on_frame);
                }
            }
        } else {
            lnav::stack_trace::for_each_frame(
                this->sm_frame_formats,
                ms.ms_line.to_string_fragment(),
                on_frame);
        }

        std::sort(ms.ms_frames.begin(), ms.ms_frames.end());
        ms.ms_frames.erase(
            std::unique(ms.ms_frames.begin(), ms.ms_frames.end()),
            ms.ms_frames.end());
    }

#ifdef HAVE_RUST_DEPS
    /**
     * Folds the message's variables into its statement's samples, until it has
     * VAR_SAMPLES of them.  The variables are extracted with the schema of
     * the statement the message just matched, which is log2src's ID for it,
     * not by matching the message again, but that still costs a pattern match
     * or more, so it's only done for those few messages per statement.  When
     * log2src can't find the statement's text in the message from the ID
     * alone, the message is matched again.
     */
    void sample_vars(stmt_index id,
                     const string_fragment& schema,
                     const shared_buffer_ref& sbr,
                     const string_attrs_t& sa,
                     const logline_value_vector& values,
                     log_level_t level,
                     match_scratch& ms)
    {
        if (id < FIRST_STATEMENT || ms.ms_sampled.count(id) > 0) {
            return;
        }
        scoped_ns timer(ms.ms_counters.mc_sample_ns);
        {
            std::lock_guard<std::mutex> lg(this->sm_intern_mutex);
            const auto& st = this->sm_statements[id];
            if (st.s_kind != all_logs_vtab::schema_kind::statement
                || st.s_vars.sample_count() >= VAR_SAMPLES)
            {
                ms.ms_sampled.insert(id);
                return;
            }
        }

        ms.ms_counters.mc_samples += 1;
        auto res = all_logs_vtab::find_statement_by_schema(
            schema, sbr, sa, SAMPLE_PARTS, ms.ms_find_arena);
        if (!res) {
            ms.ms_counters.mc_sample_rematches += 1;
            res = all_logs_vtab::find_statement(
                sbr, sa, values, level, SAMPLE_PARTS, ms.ms_find_arena);
        }
        if (!res) {
            return;
        }

        std::lock_guard<std::mutex> lg(this->sm_intern_mutex);
        auto& st = this->sm_statements[id];
        if (st.s_vars.sample_count() < VAR_SAMPLES) {
            // A sample that is not valid JSON is just not counted.
            (void) st.s_vars.add_sample(res->variables);
        }
        if (st.s_vars.sample_count() >= VAR_SAMPLES) {
            ms.ms_sampled.insert(id);
        }
    }
#endif

    /**
     * The schema of the message starting at line_number of lf: its
     * statement, or else what all_logs falls back to, its source location
     * or its text.  With [want_frames], the message's stack frames go in
     * ms.ms_frames; without [want_stmt], only those are looked for.  With
     * [rc], a line that was mapped before is only matched again if its
     * statement might be different now; otherwise ms.ms_kept is set and its
     * mapping returned.
     */
    stmt_line match_line(logfile* lf,
                         size_t line_number,
                         match_scratch& ms,
                         bool want_stmt,
                         bool want_frames,
                         const recheck_info* rc = nullptr)
    {
        using kind = all_logs_vtab::schema_kind;
        using verdict = recheck_info::verdict;

        auto& mc = ms.ms_counters;
        auto check = verdict::rematch;
        stmt_line prev;
        if (want_stmt && rc != nullptr) {
            prev
                = lf->get_stmt_ids().si_ids[logfile::to_file_line(line_number)];
            if (prev.index() != UNMAPPED) {
                mc.mc_rechecked += 1;
                check = rc->without_reading(prev, ms.ms_src_location);
            }
        }
        if (check == verdict::keep) {
            mc.mc_kept_unread += 1;
            if (want_frames) {
                this->match_line(lf, line_number, ms, false, true);
            }
            ms.ms_kept = true;
            return prev;
        }

        mc.mc_lines += 1;
        ms.ms_kept = false;
        ms.ms_frames.clear();
        // Nothing found for the last message is used past its match_line().
        ms.ms_find_arena.reset();
        ms.ms_level = LEVEL_UNKNOWN;
        auto ll = lf->begin() + line_number;
        if (ll->is_continued()) {
            mc.mc_continued += 1;
            return stmt_line(NO_STATEMENT);
        }

        if (!ll->is_valid_utf()) {
            mc.mc_invalid_utf += 1;
        }

        auto* format = lf->get_format_ptr();
        if (format == nullptr) {
            mc.mc_no_format += 1;
            return stmt_line(NO_STATEMENT);
        }

        if (!want_stmt) {
            mc.mc_frames_only += 1;
            auto next = std::next(ll);
            if (next == lf->end() || !next->is_continued()) {
                return stmt_line(NO_STATEMENT);
            }
        }

        auto& values = ms.ms_values;
        auto& sa = ms.ms_sa;
        auto& sbr = ms.ms_line;
        values.clear();
        sa.clear();
        {
            scoped_ns timer(mc.mc_read_ns);
            lf->read_full_message(
                ll, sbr, logfile::read_message_options::erasing_ansi());
        }
        mc.mc_read_bytes += sbr.length();
        mc.mc_max_message_bytes
            = std::max<uint64_t>(mc.mc_max_message_bytes, sbr.length());

        // As in all_logs::extract(): annotate() can swap in the format's own
        // copy of the message (a JSON message's rendering), but the attrs
        // are for the message as read, so that's what is matched and parsed.
        values.lvv_sbr = sbr.clone();
        // Only a JSON message's frames need its values; a text message's
        // are found in the message as read.
        if (want_stmt || format->lf_file_type == log_format::file_type_t::JSON)
        {
            scoped_ns timer(mc.mc_annotate_ns);
            format->annotate(lf, line_number, sa, values);
        }

        if (want_frames) {
            scoped_ns timer(mc.mc_frames_ns);
            this->find_frames(lf, ll, format, ms);
        }
        if (!want_stmt) {
            return stmt_line(NO_STATEMENT);
        }
        // A message without a body, like a line from a pattern without one,
        // is all fields, so there's nothing to match.
        const auto body = all_logs_vtab::schema_body(sbr, sa);
        if (body.empty()) {
            mc.mc_no_body += 1;
            return stmt_line(NO_STATEMENT);
        }

#ifdef HAVE_RUST_DEPS
        // The same hint all_logs gives, so they find the same statement.
        const auto msg_level = all_logs_vtab::level_hint(*lf, ll);
        if (check == verdict::read) {
            bool added;
            {
                scoped_ns timer(mc.mc_recheck_ns);
                added = all_logs_vtab::added_statements_match(
                    *rc->ri_changes, sbr, sa, values, msg_level, MATCH_PARTS);
            }
            if (!added) {
                mc.mc_kept_read += 1;
                ms.ms_kept = true;
                return prev;
            }
        }
        const auto find_start = std::chrono::steady_clock::now();
        auto find_res = all_logs_vtab::find_statement(
            sbr, sa, values, msg_level, MATCH_PARTS, ms.ms_find_arena);
        const auto find_ns = ns_since(find_start);
        mc.mc_find_calls += 1;
        mc.mc_find_ns += find_ns;
        mc.mc_max_find_ns = std::max(mc.mc_max_find_ns, find_ns);
        if (find_res) {
            mc.mc_statements += 1;
            if (!lf->msg_has_level(line_number)
                && find_res->level != lnav_rs_ext::StmtLevel::unknown)
            {
                ms.ms_level = all_logs_vtab::from_stmt_level(find_res->level);
                mc.mc_stmt_levels += 1;
            }
            stmt_index id;
            {
                scoped_ns timer(mc.mc_intern_ns);
                id = this->intern_cached(ms.ms_cache,
                                         ms.ms_src_arena,
                                         kind::statement,
                                         find_res->schema,
                                         ""_frag,
                                         &mc.mc_shared_interns);
            }
            this->sample_vars(
                id, find_res->schema, sbr, sa, values, msg_level, ms);
            return stmt_line(id, find_res->from_reading);
        }
#endif

        auto loc_schema = all_logs_vtab::src_location_schema(format, values);
        if (loc_schema) {
            mc.mc_src_locations += 1;
            return stmt_line(
                this->intern_cached(ms.ms_cache,
                                    ms.ms_src_arena,
                                    kind::src_location,
                                    string_fragment::from(*loc_schema),
                                    ""_frag,
                                    &mc.mc_shared_interns));
        }

        // Parsed as all_logs does for its log_msg_schema, with the message
        // format.
        mc.mc_messages += 1;
        scoped_ns parse_timer(mc.mc_parse_ns);
        data_scanner ds(body);
        data_parser dp(&ds);
        std::string msg_format;
        dp.dp_msg_format = &msg_format;
        dp.parse();
        auto msg_schema = dp.dp_schema_id.to_string();
        auto pairs_schema = dp.dp_pairs_schema_id.to_string();
        return stmt_line(
            this->intern_cached(ms.ms_cache,
                                ms.ms_src_arena,
                                kind::message,
                                string_fragment::from(msg_schema),
                                string_fragment::from(pairs_schema),
                                &mc.mc_shared_interns));
    }

    /** Logs where the initial pass spent its time. */
    void log_pass_stats(logfile_sub_source& lss)
    {
        map_counters mc;
        {
            std::lock_guard<std::mutex> lg(this->sm_counters_mutex);
            mc = std::exchange(this->sm_counters, map_counters{});
        }
        auto pc = std::exchange(this->sm_pass, pass_counters{});
        const auto wall_ns = pc.pc_start ? ns_since(*pc.pc_start)
                                         : steady_ns::zero();
        const auto in_lines = mc.mc_worker_ns;
        const auto matched_lines
            = mc.mc_lines - mc.mc_continued - mc.mc_no_format;

        log_info(
            "stmt map pass: %.1fms wall, %llu slices holding the main loop "
            "%.1fms (%.1f%%, max %.1fms), %.1fms in workers (%.1fx parallel, "
            "max width %llu)",
            to_ms(wall_ns),
            (unsigned long long) pc.pc_slices,
            to_ms(pc.pc_slice_ns),
            pct(pc.pc_slice_ns, wall_ns),
            to_ms(pc.pc_max_slice_ns),
            to_ms(mc.mc_worker_ns),
            pc.pc_slice_ns == steady_ns::zero()
                ? 0.0
                : static_cast<double>(mc.mc_worker_ns.count())
                    / pc.pc_slice_ns.count(),
            (unsigned long long) pc.pc_max_width);
        log_info(
            "stmt map pass:   arena bytes used: statements %zu, "
            "frames %zu, frame sources %zu",
            this->sm_statement_arena.getNumBytesAllocated(),
            this->sm_frame_arena.getNumBytesAllocated(),
            this->sm_frame_src_arena.getNumBytesAllocated());
        log_info(
            "stmt map pass:   slices: %llu ran out of time, overran deadline "
            "by %.1fms in all (max %.1fms); %llu file runs, %llu deferred",
            (unsigned long long) pc.pc_short_slices,
            to_ms(pc.pc_overrun_ns),
            to_ms(pc.pc_max_overrun_ns),
            (unsigned long long) pc.pc_files,
            (unsigned long long) pc.pc_files_deferred);
        log_info(
            "stmt map pass:   lines: %llu looked at, %llu continued, %llu "
            "invalid UTF, %llu "
            "without a format, %llu for frames only, %llu without a body",
            (unsigned long long) mc.mc_lines,
            (unsigned long long) mc.mc_continued,
            (unsigned long long) mc.mc_invalid_utf,
            (unsigned long long) mc.mc_no_format,
            (unsigned long long) mc.mc_frames_only,
            (unsigned long long) mc.mc_no_body);
        log_info(
            "stmt map pass:   mapped to: %llu statements (%llu with a level "
            "for a format without one), %llu source locations, %llu message "
            "formats",
            (unsigned long long) mc.mc_statements,
            (unsigned long long) mc.mc_stmt_levels,
            (unsigned long long) mc.mc_src_locations,
            (unsigned long long) mc.mc_messages);
        log_info(
            "stmt map pass:   read %.1fms (%.1f%%) for %.1fMB (avg %.0fB, max "
            "%lluB), annotate %.1fms (%.1f%%), frames %.1fms (%.1f%%)",
            to_ms(mc.mc_read_ns),
            pct(mc.mc_read_ns, in_lines),
            static_cast<double>(mc.mc_read_bytes) / (1024.0 * 1024.0),
            matched_lines == 0 ? 0.0
                               : static_cast<double>(mc.mc_read_bytes)
                    / static_cast<double>(matched_lines),
            (unsigned long long) mc.mc_max_message_bytes,
            to_ms(mc.mc_annotate_ns),
            pct(mc.mc_annotate_ns, in_lines),
            to_ms(mc.mc_frames_ns),
            pct(mc.mc_frames_ns, in_lines));
        log_info(
            "stmt map pass:   log2src %llu calls %.1fms (%.1f%%, avg %.1fus, "
            "max %.1fms), intern %.1fms (%.1f%%, %llu shared), samples %llu "
            "%.1fms (%.1f%%, %llu matched again), message formats %.1fms "
            "(%.1f%%)",
            (unsigned long long) mc.mc_find_calls,
            to_ms(mc.mc_find_ns),
            pct(mc.mc_find_ns, in_lines),
            mc.mc_find_calls == 0 ? 0.0
                                  : static_cast<double>(mc.mc_find_ns.count())
                    / 1e3 / mc.mc_find_calls,
            to_ms(mc.mc_max_find_ns),
            to_ms(mc.mc_intern_ns),
            pct(mc.mc_intern_ns, in_lines),
            (unsigned long long) mc.mc_shared_interns,
            (unsigned long long) mc.mc_samples,
            to_ms(mc.mc_sample_ns),
            pct(mc.mc_sample_ns, in_lines),
            (unsigned long long) mc.mc_sample_rematches,
            to_ms(mc.mc_parse_ns),
            pct(mc.mc_parse_ns, in_lines));
        if (mc.mc_rechecked > 0) {
            const auto kept = mc.mc_kept_unread + mc.mc_kept_read;
            log_info(
                "  rechecked %llu mapped lines after a source re-scan: kept "
                "%llu without reading them and %llu after a look "
                "(%.1fms in log2src), matched %llu again",
                (unsigned long long) mc.mc_rechecked,
                (unsigned long long) mc.mc_kept_unread,
                (unsigned long long) mc.mc_kept_read,
                to_ms(mc.mc_recheck_ns),
                (unsigned long long) (mc.mc_rechecked - kept));
        }

        // The slowest files first, since that's what's being looked for.
        // The files closed during the pass took their counts with them.
        std::vector<std::pair<const logfile*, map_counters>> files;
        for (const auto& ld : lss) {
            auto* lf = ld->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            auto fc = std::exchange(lf->get_stmt_ids().si_counters, {});
            if (fc.mc_lines > 0) {
                files.emplace_back(lf, fc);
            }
        }
        std::sort(
            files.begin(), files.end(), [](const auto& lhs, const auto& rhs) {
                return lhs.second.mc_worker_ns > rhs.second.mc_worker_ns;
            });
        for (const auto& [lf, fc] : files) {
            // The messages there was something to match: the ones without
            // a body or a format never get a statement.
            const auto with_body
                = fc.mc_statements + fc.mc_src_locations + fc.mc_messages;
            const auto without_stmt = fc.mc_src_locations + fc.mc_messages;
            log_info(
                "stmt map file: %.1fms (%.1f%% of workers), log2src %.1fms "
                "(avg %.1fus); %llu lines, %.1fMB; %llu messages with a body, "
                "%llu without a statement (%.1f%%: %llu source locations, "
                "%llu message formats), %llu without a body; %s",
                to_ms(fc.mc_worker_ns),
                pct(fc.mc_worker_ns, mc.mc_worker_ns),
                to_ms(fc.mc_find_ns),
                fc.mc_find_calls == 0
                    ? 0.0
                    : static_cast<double>(fc.mc_find_ns.count()) / 1e3
                        / fc.mc_find_calls,
                (unsigned long long) fc.mc_lines,
                static_cast<double>(fc.mc_read_bytes) / (1024.0 * 1024.0),
                (unsigned long long) with_body,
                (unsigned long long) without_stmt,
                pct(without_stmt, with_body),
                (unsigned long long) fc.mc_src_locations,
                (unsigned long long) fc.mc_messages,
                (unsigned long long) fc.mc_no_body,
                lf->get_filename().c_str());
        }
    }
};

stmt_map&
get_map()
{
    static stmt_map retval;

    return retval;
}

/**
 * Starts mapping the messages, for whatever asks first: a query of
 * log_stmt_stats or a logline table.
 */
void
start_map()
{
    auto& sm = get_map();
    if (!sm.sm_active || sm.sm_levels_only) {
        sm.sm_active = true;
        sm.sm_levels_only = false;
        // The other files are mapped now too, so there's another pass.
        sm.sm_pass_logged = false;
        log_info("starting the statement map");
    }
    sm.sm_caching_interrupted = false;
}

lnav::task_progress
stmt_map_progress()
{
    const auto& sm = get_map();

    return lnav::task_progress{
        "log-stmt-map",
        sm.sm_working ? lnav::progress_status_t::working
                      : lnav::progress_status_t::idle,
        sm.sm_status_change_time.load(),
        sm.sm_version,
        sm.sm_working ? "Mapping log messages to statements and stack frames"
                      : "",
        sm.sm_completed,
        sm.sm_total,
        {},
        lnav::task_origin_t::incidental,
    };
}

/**
 * [from], or the start of the message whose row it is, when it continues one
 * that started before it: rows appended to a message that started before them
 * (a trace still being written) change that whole message, whose statement and
 * frames are matched again, but lnav reports the change only from the first
 * new row.  [row_count] is the view's rows now.
 */
static vis_line_t
message_start_row(logfile_sub_source& lss,
                  vis_line_t from,
                  vis_line_t row_count)
{
    while (from > 0_vl && from < row_count) {
        uint64_t line_number;
        auto ld_iter = lss.find_data(lss.at(from), line_number);
        const auto* lf = (*ld_iter)->get_file_ptr();
        if (lf == nullptr || !(lf->begin() + line_number)->is_continued()) {
            break;
        }
        --from;
    }
    return from;
}

/**
 * The LOG view's last rows, which log_stmt_stats and log_stack_frames count
 * again on every walk (see walk_checkpoint), since a partial rebuild (lines
 * from a file whose times are behind the others', or that only have seconds)
 * rewrites some rows at the end.  Counting this many again costs well under a
 * millisecond.
 */
constexpr auto WALK_TAIL_ROWS = vis_line_t(64 * 1024);

/**
 * Where a summary's walk over the LOG view's rows can start next time.  The
 * summary keeps the totals of the rows before wc_row; the walk counts the rest
 * again, onto a copy of them.  A walk after lines were appended then goes over
 * the last rows instead of the whole view, which took 407ms for 97M rows.
 *
 * wc_row is a message's first row, before the last WALK_TAIL_ROWS rows and
 * before the first message that wasn't mapped yet, so the rows before it
 * don't change until the index does there.
 */
struct walk_checkpoint {
    bool wc_valid{false};
    uint64_t wc_index_change_seq{0};
    uint32_t wc_index_generation{0};
    /**
     * The summary's own counters of changes that make it count everything
     * again (lines mapped to another statement, frames looked for again),
     * as they were.
     */
    std::pair<size_t, size_t> wc_resets{0, 0};
    /** The first row the kept totals don't count. */
    vis_line_t wc_row{0};

    /**
     * The row to start counting at: wc_row, when the rows before it are the
     * same messages as at the last walk, mapped the same, else 0, which
     * means the kept totals have to be thrown away.  The index's change log
     * says which rows changed, as it does for the column indexes (see
     * sync_column_index()), even across a partial rebuild, which bumps the
     * generation.
     */
    vis_line_t resume_row(logfile_sub_source& lss,
                          std::pair<size_t, size_t> resets) const
    {
        if (!this->wc_valid || this->wc_row == 0_vl
            || this->wc_resets != resets)
        {
            return 0_vl;
        }
        std::optional<vis_line_t> from;
        if (this->wc_index_change_seq != lss.lss_index_change_seq) {
            const auto& changes = lss.lss_index_changes;
            if (changes.empty()
                || changes.front().ic_seq > this->wc_index_change_seq + 1)
            {
                log_debug("walk checkpoint: the change log doesn't go back to "
                          "seq %llu",
                          (unsigned long long) this->wc_index_change_seq);
                return 0_vl;
            }
            for (const auto& ic : changes) {
                if (ic.ic_seq > this->wc_index_change_seq) {
                    from = std::min(from.value_or(ic.ic_from_row),
                                    ic.ic_from_row);
                }
            }
        } else if (this->wc_index_generation != lss.lss_index_generation) {
            // A generation change is always recorded, but don't trust that.
            return 0_vl;
        }

        const auto row_count = vis_line_t(lss.text_line_count());
        auto changed = std::min(from.value_or(row_count), row_count);
        if (changed >= this->wc_row) {
            // Rows appended to the message before wc_row change it too.
            changed = message_start_row(lss, changed, row_count);
        }
        if (changed < this->wc_row) {
            log_debug("walk checkpoint: row %d changed, before row %d",
                      (int) changed,
                      (int) this->wc_row);
            return 0_vl;
        }
        return this->wc_row;
    }

    void save(const logfile_sub_source& lss,
              std::pair<size_t, size_t> resets,
              vis_line_t row)
    {
        this->wc_valid = true;
        this->wc_index_change_seq = lss.lss_index_change_seq;
        this->wc_index_generation = lss.lss_index_generation;
        this->wc_resets = resets;
        this->wc_row = row;
    }
};

/**
 * One statement's totals over the LOG view, with its message times counted in
 * MAX_BUCKETS buckets whose width grows with the times' span, as the IntelliJ
 * plugin's Histogram does, so the output doesn't grow with the span.
 */
struct stmt_totals {
    int64_t st_hits{0};
    time_range st_time_range = time_range::invalid();
    lnav::widening_histogram<MAX_BUCKETS> st_buckets;
    /** The format of the messages counted, while there's only one. */
    intern_string_t st_format;
    /** Whether the messages counted are in more than one format. */
    bool st_mixed_formats{false};

    /**
     * Counts a message logged at [t] (log_time_usecs) in [format], which
     * log_stack_frames, having no format column, leaves out.
     */
    void add(std::chrono::microseconds t, intern_string_t format = {})
    {
        this->st_time_range.extend_to(t);
        if (this->st_hits == 0) {
            this->st_format = format;
        } else if (format != this->st_format) {
            this->st_mixed_formats = true;
        }
        this->st_hits += 1;
        this->st_buckets.add(t.count() >> BASE_SHIFT);
    }

    /**
     * The non-empty buckets as the buckets column has them, and their width
     * as a power of two, the bucket_shift column.  The JSON is appended to
     * buf, and the returned byte range locates the JSON within it.
     */
    std::pair<line_range, int> buckets(auto_buffer& buf) const
    {
        const auto mark = buf.mark();

        buf.push_back('[');
        this->st_buckets.for_each([&buf, &mark](int64_t key, uint32_t count) {
            if (mark.size() > 1) {
                buf.push_back(',');
            }
            fmt::format_to(
                std::back_inserter(buf), FMT_STRING("[{},{}]"), key, count);
        });
        buf.push_back(']');
        return {mark.to_line_range(), this->st_buckets.shift()};
    }

    /** The bytes buckets() appends. */
    size_t buckets_json_size() const
    {
        // Each pair is "[key,count]" and a ',', so one ',' too many, which
        // the ']' at the end takes the place of, and then the '[' at the
        // start.  A statement with hits has at least one pair.
        size_t retval = 1;
        this->st_buckets.for_each([&retval](int64_t key, uint32_t count) {
            retval += 4 + count_digits(key) + count_digits(count);
        });
        return retval;
    }
};

struct log_stmt_stats_vtab : public tvt_iterator_cursor<log_stmt_stats_vtab> {
    struct row {
        stmt_index r_id;
        int64_t r_hits;
        time_range r_time_range;
        line_range r_buckets;
        int r_bucket_shift;
        /** Empty when the messages are in more than one format. */
        intern_string_t r_format;
    };

    using iterator = std::vector<row>::iterator;

    struct cursor : tvt_iterator_cursor<log_stmt_stats_vtab>::cursor {
        using base_cursor = tvt_iterator_cursor<log_stmt_stats_vtab>::cursor;

        explicit cursor(sqlite3_vtab* vt) : base_cursor(vt) {}

        int reset()
        {
            const auto rc = fail_if_busy(this->base.pVtab);
            if (rc != SQLITE_OK) {
                return rc;
            }
            return base_cursor::reset();
        }
    };

    static constexpr const char* NAME = "log_stmt_stats";
    static constexpr const char* CREATE_STMT = R"(
-- The log statements found by log2src (see :add-source-path) with the number
-- of messages each one produced in the LOG view, after filters.  Querying this
-- table starts a background task that maps every message to its statement;
-- until it finishes, the counts cover only the messages mapped so far.
-- Tags: source
CREATE TABLE lnav_db.log_stmt_stats (
    src TEXT,            -- The statement's source details, like log_stmt_src.
    schema TEXT,         -- The statement's log_stmt_schema in all_logs.
    hits INTEGER,        -- The number of messages from the statement.
    first_time INTEGER,  -- The log_time_usecs of its first message.
    last_time INTEGER,   -- The log_time_usecs of its last message.
    buckets TEXT,        -- A JSON array of [key, count] for its message times,
                         -- where key is log_time_usecs >> 22, merged so there
                         -- are at most 32 buckets.
    bucket_shift INTEGER,-- How far the keys were merged: each bucket covers
                         -- 4194304 << bucket_shift microseconds.
    var_schema TEXT,     -- A JSON Schema for the statement's argument values
                         -- (log_stmt_values), a tuple in call order, derived
                         -- from up to 32 sampled messages: each item's title
                         -- is the source expression and its type the
                         -- narrowest that covers the samples.
    format TEXT,         -- The log format of the statement's messages, whose
                         -- table has its statement columns too (log_stmt_src,
                         -- log_stmt_values, ...); NULL when they are in more
                         -- than one format.
    mapped INTEGER HIDDEN, -- The messages in the LOG view mapped so far.
    total INTEGER HIDDEN,  -- The messages in the LOG view.
    src_path TEXT HIDDEN   -- The statement's file under the source roots (see
                           -- :add-source-path), as src has it and as
                           -- log_stack_frames' src_path is, to select the
                           -- statements of some files without reading src.
);
)";

    auto_buffer lss_buckets = auto_buffer::alloc(0);
    std::vector<row> lss_rows;
    int64_t lss_mapped{0};
    int64_t lss_total{0};
    std::optional<std::tuple<uint64_t, uint32_t, size_t, size_t>> lss_rows_key;
    /**
     * The totals of the rows before lss_checkpoint's row, and their mapped
     * and total messages, for the next walk to start from.
     */
    lnav::typed_vector<stmt_totals, stmt_index> lss_kept;
    int64_t lss_kept_mapped{0};
    int64_t lss_kept_total{0};
    walk_checkpoint lss_checkpoint;

    iterator begin()
    {
        this->refresh();
        return this->lss_rows.begin();
    }

    iterator end() { return this->lss_rows.end(); }

    void refresh()
    {
        auto& sm = get_map();
        auto& lss = lnav_data.ld_log_source;

        if (lnav::fail_when_busy() && statements_busy(true)) {
            // Opening a cursor asks for the rows too, but can't fail, so
            // don't wait here; the cursor's reset() fails.
            return;
        }
        log_debug("BEGIN: refreshing log_stmt_stats");
        start_map();
        if (lnav_data.ld_flags.is_set<lnav_flags::headless>()) {
            // There's no main loop to map in slices, so map everything now.
            // step() doesn't map while log2src is scanning the source, so
            // wait for the scan, which is requested work, to finish first.
            lnav::progress_tracker::instance().wait_for_completion(
                &lnav_data.ld_status_refresher);
            lnav::stmt_stats::step(
                std::chrono::steady_clock::time_point::max());
        } else {
            sm.sync_files(lss);
        }

        if (lss.is_rebuild_forced() || !lss.is_merge_complete()) {
            // The files have lines the index doesn't yet: keep the rows
            // from before and count again once the merge is done.
            log_debug("log_stmt_stats: index merge pending, not refreshing");
            this->lss_rows_key = std::nullopt;
            return;
        }

        // The cursor asks for the rows when it's opened and again when it's
        // reset, so only redo them when something changed.
        auto key = std::make_tuple(lss.lss_index_change_seq,
                                   lss.lss_index_generation,
                                   sm.sm_changes,
                                   lss.text_line_count());
        if (this->lss_rows_key == key) {
            return;
        }
        this->lss_rows_key = key;

        // A message mapped to another statement after a source re-scan may be
        // in the kept totals.
        const auto resets = std::make_pair(sm.sm_remaps, size_t{0});
        const auto row_count = vis_line_t(lss.text_line_count());
        const auto start = this->lss_checkpoint.resume_row(lss, resets);
        if (start == 0_vl) {
            this->lss_kept.clear();
            this->lss_kept_mapped = 0;
            this->lss_kept_total = 0;
        }
        this->lss_kept.resize(sm.sm_statements.size());

        // The kept totals take the rows up to the last WALK_TAIL_ROWS or the
        // first message not mapped yet; from there, this walk's copy of them.
        const auto keep_end
            = row_count > WALK_TAIL_ROWS ? row_count - WALK_TAIL_ROWS : 0_vl;
        std::optional<lnav::typed_vector<stmt_totals, stmt_index>> tail;
        auto* totals = &this->lss_kept;
        auto* mapped = &this->lss_kept_mapped;
        auto* total = &this->lss_kept_total;
        int64_t tail_mapped = 0;
        int64_t tail_total = 0;
        auto checkpoint = row_count;
        for (auto vl = start; vl < row_count; ++vl) {
            uint64_t line_number;
            auto ld_iter = lss.find_data(lss.at(vl), line_number);
            auto* lf = (*ld_iter)->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            auto ll = lf->begin() + line_number;
            if (ll->is_continued()) {
                ++ll;
                while (ll != lf->end() && ll->is_continued()) {
                    ++ll;
                    ++vl;
                }
                continue;
            }

            const auto& ids = lf->get_stmt_ids().si_ids;
            const auto id = line_number < ids.size()
                ? ids[logfile::to_file_line(line_number)].index()
                : UNMAPPED;
            if (!tail && (vl >= keep_end || id == UNMAPPED)) {
                checkpoint = vl;
                tail = this->lss_kept;
                tail_mapped = this->lss_kept_mapped;
                tail_total = this->lss_kept_total;
                totals = &tail.value();
                mapped = &tail_mapped;
                total = &tail_total;
            }
            *total += 1;
            if (id == UNMAPPED) {
                continue;
            }
            *mapped += 1;
            if (id < FIRST_STATEMENT
                || sm.sm_statements[id].s_kind
                    != all_logs_vtab::schema_kind::statement)
            {
                continue;
            }

            (*totals)[id].add(ll->get_time<std::chrono::microseconds>(),
                              lf->get_format_name());
        }
        this->lss_checkpoint.save(lss, resets, checkpoint);

        log_debug(
            "refreshing log_stmt_stats: %zu locations, counted rows %d-%d, "
            "kept to row %d",
            totals->size(),
            (int) start,
            (int) row_count,
            (int) checkpoint);
        const auto& counted = *totals;

        this->lss_rows.clear();
        this->lss_buckets.clear();
        size_t buckets_size = 0;
        const auto end = stmt_index(static_cast<uint32_t>(counted.size()));
        for (auto id = FIRST_STATEMENT; id < end; ++id) {
            if (counted[id].st_hits > 0) {
                buckets_size += counted[id].buckets_json_size();
            }
        }
        this->lss_buckets.expand_to(buckets_size);
        this->lss_mapped = *mapped;
        this->lss_total = *total;
        for (auto id = FIRST_STATEMENT; id < end; ++id) {
            const auto& st = counted[id];
            if (st.st_hits == 0) {
                continue;
            }

            auto [buckets, shift] = st.buckets(this->lss_buckets);
            this->lss_rows.emplace_back(row{
                id,
                st.st_hits,
                st.st_time_range,
                buckets,
                shift,
                st.st_mixed_formats ? intern_string_t{} : st.st_format,
            });
        }
        if (this->lss_buckets.size() != buckets_size) {
            log_warning(
                "stmt map: buckets JSON is %zu bytes, %zu were computed",
                this->lss_buckets.size(),
                buckets_size);
        }
        log_debug("END: refreshing log_stmt_stats");
    }

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        const auto& r = *vc.iter;
        const auto& stmt = get_map().sm_statements[r.r_id];

        switch (col) {
            // A statement's strings are never freed or changed (see
            // sm_statements), so SQLite can take them without a copy.
            case 0:
                sqlite3_result_text(
                    ctx, stmt.s_src.data(), stmt.s_src.length(), SQLITE_STATIC);
                sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                break;
            case 1:
                sqlite3_result_text(ctx,
                                    stmt.s_schema.data(),
                                    stmt.s_schema.length(),
                                    SQLITE_STATIC);
                break;
            case 2:
                to_sqlite(ctx, r.r_hits);
                break;
            case 3:
                to_sqlite(ctx, r.r_time_range.tr_begin.count());
                break;
            case 4:
                to_sqlite(ctx, r.r_time_range.tr_end.count());
                break;
            case 5: {
                const auto buckets_sf
                    = to_string_fragment(this->lss_buckets, r.r_buckets);
                to_sqlite(ctx, buckets_sf);
                sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                break;
            }
            case 6:
                to_sqlite(ctx, (int64_t) r.r_bucket_shift);
                break;
            case 7: {
                to_sqlite(ctx, stmt.var_schema());
                break;
            }
            case 8:
                if (r.r_format.empty()) {
                    sqlite3_result_null(ctx);
                } else {
                    sqlite3_result_text(ctx,
                                        r.r_format.get(),
                                        r.r_format.size(),
                                        SQLITE_STATIC);
                }
                break;
            case 9:
                to_sqlite(ctx, this->lss_mapped);
                break;
            case 10:
                to_sqlite(ctx, this->lss_total);
                break;
            case 11:
                if (stmt.s_file.empty()) {
                    sqlite3_result_null(ctx);
                } else {
                    sqlite3_result_text(ctx,
                                        stmt.s_file.data(),
                                        stmt.s_file.length(),
                                        SQLITE_STATIC);
                }
                break;
        }

        return SQLITE_OK;
    }
};

struct log_stack_frames_vtab
    : public tvt_iterator_cursor<log_stack_frames_vtab> {
    struct row {
        int64_t r_hits;
        time_range r_time_range;
        line_range r_buckets;
        int r_bucket_shift;
        /** The functions column's JSON, or nullopt without any names. */
        std::optional<std::string> r_functions;
    };

    /** By location id, which is the rowid. */
    using iterator = std::map<location_id, row>::iterator;

    struct cursor : tvt_iterator_cursor<log_stack_frames_vtab>::cursor {
        using base_cursor = tvt_iterator_cursor<log_stack_frames_vtab>::cursor;

        explicit cursor(sqlite3_vtab* vt) : base_cursor(vt) {}

        int reset()
        {
            const auto rc = fail_if_busy(this->base.pVtab);
            if (rc != SQLITE_OK) {
                return rc;
            }
            return base_cursor::reset();
        }
    };

    static constexpr const char* NAME = "log_stack_frames";
    static constexpr const char* CREATE_STMT = R"(
-- The locations in the stack traces of multi-line messages in the LOG view,
-- after filters, with the number of messages that have each one.  Frames
-- that resolve to the same source file and line count as one location.
-- When log2src finds log statements under the source paths (see
-- :add-source-path), only traces for those languages are counted.  Querying this
-- table starts the background task that log_stmt_stats does; until it
-- finishes, the counts cover only the messages looked at so far.
-- Tags: source
CREATE TABLE lnav_db.log_stack_frames (
    path TEXT,           -- The file as the trace has it, with a Java frame's
                         -- package as directories; for a location in
                         -- src_path, as the first frame found there has it.
    line INTEGER,        -- The line number.
    src_path TEXT,       -- The file under the source roots (see
                         -- :add-source-path) that the path is, or NULL.
    hits INTEGER,        -- The number of messages with a frame at the
                         -- location, each counted once however often.
    first_time INTEGER,  -- The log_time_usecs of its first message.
    last_time INTEGER,   -- The log_time_usecs of its last message.
    buckets TEXT,        -- A JSON array of [key, count] for its message times,
                         -- where key is log_time_usecs >> 22, merged so there
                         -- are at most 32 buckets.
    bucket_shift INTEGER,-- How far the keys were merged: each bucket covers
                         -- 4194304 << bucket_shift microseconds.
    functions TEXT,      -- A JSON array of [name, count] for the functions the
                         -- traces say the location is in (a pattern's 'func'
                         -- capture), most messages first, or NULL when none
                         -- are named.  Traces from builds where the line was
                         -- in another function name more than one.
    mapped INTEGER HIDDEN, -- The messages in the LOG view looked at so far.
    total INTEGER HIDDEN   -- The messages in the LOG view.
);
)";

    auto_buffer lsf_buckets = auto_buffer::alloc(0);
    std::map<location_id, row> lsf_rows;
    int64_t lsf_mapped{0};
    int64_t lsf_total{0};
    std::optional<std::tuple<uint64_t, uint32_t, size_t, size_t, size_t>>
        lsf_rows_key;

    /** What a walk counts: each location's totals and its function names'. */
    struct frame_counts {
        lnav::typed_vector<stmt_totals, location_id> fc_totals;
        /** The messages with a (location, function name id) pair. */
        std::unordered_map<location_function_key,
                           int64_t,
                           location_function_hasher>
            fc_func_hits;
        int64_t fc_mapped{0};
        int64_t fc_total{0};
    };

    /** The counts of the rows before lsf_checkpoint's row. */
    frame_counts lsf_kept;
    walk_checkpoint lsf_checkpoint;

    iterator begin()
    {
        this->refresh();
        return this->lsf_rows.begin();
    }

    iterator end() { return this->lsf_rows.end(); }

    /**
     * The location's id: stable while lnav runs, since locations are never
     * removed or renumbered.  A source scan can move a frame to another
     * location, though.
     */
    sqlite3_int64 get_rowid(iterator iter)
    {
        return type_safe::get(iter->first);
    }

    void refresh()
    {
        auto& sm = get_map();
        auto& lss = lnav_data.ld_log_source;

        if (lnav::fail_when_busy() && statements_busy(true)) {
            // Opening a cursor asks for the rows too, but can't fail, so
            // don't wait here; the cursor's reset() fails.
            return;
        }
        log_debug("refreshing log_stack_frames");
        start_map();
        if (lnav_data.ld_flags.is_set<lnav_flags::headless>()) {
            // As in log_stmt_stats: no main loop to map in slices.
            lnav::progress_tracker::instance().wait_for_completion(
                &lnav_data.ld_status_refresher);
            lnav::stmt_stats::step(
                std::chrono::steady_clock::time_point::max());
        } else {
            sm.sync_files(lss);
        }

        log_debug("refreshing log_stack_frames: %zu locations, %zu functions",
                  sm.sm_frame_locations.size(),
                  sm.sm_func_ids.size());
        sm.sync_frame_locations();

        if (lss.is_rebuild_forced() || !lss.is_merge_complete()) {
            // As in log_stmt_stats: the files have lines the index doesn't
            // yet, so keep the rows from before.
            log_debug("log_stack_frames: index merge pending, not refreshing");
            this->lsf_rows_key = std::nullopt;
            return;
        }

        auto key = std::make_tuple(lss.lss_index_change_seq,
                                   lss.lss_index_generation,
                                   sm.sm_frame_changes,
                                   lss.text_line_count(),
                                   sm.sm_frame_locations_generation);
        if (this->lsf_rows_key == key) {
            return;
        }
        this->lsf_rows_key = key;

        log_debug("refreshing log_stack_frames: syncing frame functions");
        sm.sync_frame_funcs();

        // Frames looked for again (the trace formats changed) or frames moved
        // to other locations (a source scan) may be in the kept counts.
        const auto resets = std::make_pair(sm.sm_frame_resets,
                                           sm.sm_frame_locations_generation);
        const auto row_count = vis_line_t(lss.text_line_count());
        const auto start = this->lsf_checkpoint.resume_row(lss, resets);
        if (start == 0_vl) {
            this->lsf_kept = {};
        }
        this->lsf_kept.fc_totals.resize(sm.sm_locations.size());

        // As in log_stmt_stats: the kept counts take the rows up to the last
        // WALK_TAIL_ROWS or the first message whose frames weren't looked for
        // yet; from there, this walk's copy of them.
        const auto keep_end
            = row_count > WALK_TAIL_ROWS ? row_count - WALK_TAIL_ROWS : 0_vl;
        std::optional<frame_counts> tail;
        auto* walk_counts = &this->lsf_kept;
        auto checkpoint = row_count;
        std::vector<location_id> locs;
        // A message's (location, function name id) pairs.
        std::vector<location_function_key> loc_funcs;
        for (auto vl = start; vl < row_count; ++vl) {
            uint64_t line_number;
            auto ld_iter = lss.find_data(lss.at(vl), line_number);
            auto* lf = (*ld_iter)->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            auto ll = lf->begin() + line_number;
            if (ll->is_continued()) {
                ++ll;
                while (ll != lf->end() && ll->is_continued()) {
                    ++ll;
                    ++vl;
                }
                continue;
            }

            const auto& si = lf->get_stmt_ids();
            const auto looked_at = line_number < si.si_frames_verified;
            if (!tail && (vl >= keep_end || !looked_at)) {
                checkpoint = vl;
                tail = this->lsf_kept;
                walk_counts = &tail.value();
            }
            walk_counts->fc_total += 1;
            if (!looked_at) {
                continue;
            }
            walk_counts->fc_mapped += 1;
            auto [lo, hi] = si.frames_of(logfile::to_file_line(line_number));
            if (lo == hi) {
                continue;
            }
            // Two of a message's frames can be at the same location, but it's
            // counted once there.
            locs.clear();
            loc_funcs.clear();
            const auto end = si.si_frame_ids.cbegin_at(hi);
            for (auto iter = si.si_frame_ids.cbegin_at(lo); iter != end; ++iter)
            {
                auto fid = *iter;
                auto loc = sm.sm_frame_locations[fid];
                locs.push_back(loc);
                auto func = sm.sm_frame_funcs[fid];
                if (func != NO_FUNCTION_NAME) {
                    loc_funcs.emplace_back(loc, func);
                }
            }
            std::sort(locs.begin(), locs.end());
            locs.erase(std::unique(locs.begin(), locs.end()), locs.end());
            auto t = ll->get_time<std::chrono::microseconds>();
            for (auto loc : locs) {
                walk_counts->fc_totals[loc].add(t);
            }
            std::sort(loc_funcs.begin(), loc_funcs.end());
            loc_funcs.erase(std::unique(loc_funcs.begin(), loc_funcs.end()),
                            loc_funcs.end());
            for (const auto& key : loc_funcs) {
                walk_counts->fc_func_hits[key] += 1;
            }
        }
        this->lsf_checkpoint.save(lss, resets, checkpoint);
        log_debug(
            "refreshing log_stack_frames: counted rows %d-%d, kept to row %d",
            (int) start,
            (int) row_count,
            (int) checkpoint);
        const auto& totals = walk_counts->fc_totals;
        const auto& func_hits = walk_counts->fc_func_hits;

        // Each location's function names and counts.
        std::unordered_map<location_id,
                           std::vector<std::pair<function_name_id, int64_t>>,
                           type_safe::hashable<location_id>>
            loc_func_counts;
        for (const auto& [key, n] : func_hits) {
            const auto& [loc, func] = key;
            loc_func_counts[loc].emplace_back(func, n);
        }

        this->lsf_rows.clear();
        this->lsf_buckets.clear();
        size_t buckets_size = 0;
        for (const auto& st : totals) {
            if (st.st_hits > 0) {
                buckets_size += st.buckets_json_size();
            }
        }
        this->lsf_buckets.expand_to(buckets_size);
        this->lsf_mapped = walk_counts->fc_mapped;
        this->lsf_total = walk_counts->fc_total;
        log_debug("refreshing log_stack_frames: %zu locations", totals.size());
        for (auto iter = totals.begin(), end = totals.end(); iter != end;
             ++iter)
        {
            auto& st = *iter;
            if (st.st_hits == 0) {
                continue;
            }

            const auto loc_id = iter.index();
            std::optional<std::string> functions;
            auto lfc_iter = loc_func_counts.find(loc_id);
            if (lfc_iter != loc_func_counts.end()) {
                auto& counts = lfc_iter->second;
                // Most messages first, then by name, so the order is stable.
                std::sort(counts.begin(),
                          counts.end(),
                          [&sm](const auto& lhs, const auto& rhs) {
                              if (lhs.second != rhs.second) {
                                  return lhs.second > rhs.second;
                              }
                              return sm.sm_func_names[lhs.first]
                                  < sm.sm_func_names[rhs.first];
                          });
                yajlpp_gen gen;
                yajl_gen_config(gen, yajl_gen_beautify, false);
                {
                    yajlpp_array arr(gen);
                    for (const auto& [func, n] : counts) {
                        yajlpp_array pair(gen);
                        pair.gen(sm.sm_func_names[func].to_frag());
                        pair.gen(n);
                    }
                }
                functions = gen.to_string_fragment().to_string();
            }

            auto [buckets, shift] = st.buckets(this->lsf_buckets);
            this->lsf_rows.emplace(loc_id,
                                   row{
                                       st.st_hits,
                                       st.st_time_range,
                                       buckets,
                                       shift,
                                       std::move(functions),
                                   });
        }
        if (this->lsf_buckets.size() != buckets_size) {
            log_warning(
                "stmt map: buckets JSON is %zu bytes, %zu were computed",
                this->lsf_buckets.size(),
                buckets_size);
        }
        if (sm.sm_frame_locations_pending) {
            // Some paths couldn't be looked up during a source scan: do them
            // the next time.
            this->lsf_rows_key = std::nullopt;
        }
        log_debug("refreshing log_stack_frames: %zu rows",
                  this->lsf_rows.size());
    }

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        const auto& [id, r] = *vc.iter;
        const auto& loc = get_map().sm_locations[id];

        switch (col) {
            // A frame's path lives in sm_frame_arena, so
            // SQLite can take it without a copy.
            case 0:
                sqlite3_result_text(ctx,
                                    loc.loc_path.to_frag().data(),
                                    loc.loc_path.to_frag().length(),
                                    SQLITE_STATIC);
                break;
            case 1:
                to_sqlite(ctx, loc.loc_line);
                break;
            case 2:
                if (loc.loc_src_path) {
                    to_sqlite(ctx, loc.loc_src_path.value());
                } else {
                    sqlite3_result_null(ctx);
                }
                break;
            case 3:
                to_sqlite(ctx, r.r_hits);
                break;
            case 4:
                to_sqlite(ctx, r.r_time_range.tr_begin.count());
                break;
            case 5:
                to_sqlite(ctx, r.r_time_range.tr_end.count());
                break;
            case 6: {
                const auto buckets_sf
                    = to_string_fragment(this->lsf_buckets, r.r_buckets);
                to_sqlite(ctx, buckets_sf);
                sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                break;
            }
            case 7:
                to_sqlite(ctx, (int64_t) r.r_bucket_shift);
                break;
            case 8:
                if (r.r_functions) {
                    to_sqlite(ctx, r.r_functions.value());
                    sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                } else {
                    sqlite3_result_null(ctx);
                }
                break;
            case 9:
                to_sqlite(ctx, this->lsf_mapped);
                break;
            case 10:
                to_sqlite(ctx, this->lsf_total);
                break;
        }

        return SQLITE_OK;
    }
};

struct log_stmt_fingerprints_vtab {
    static constexpr const char* NAME = "log_stmt_fingerprints";
    static constexpr const char* CREATE_STMT = R"(
-- The statements behind stmt_fingerprint in all_opids, all_thread_ids,
-- and all_thread_opids.  Each fingerprint and statement appears once,
-- even if several groups logged that same set of statements.  Only the
-- messages mapped so far count, and lnav's filters don't apply.  Querying
-- this table starts the background task that log_stmt_stats does.
-- Tags: source
CREATE TABLE lnav_db.log_stmt_fingerprints (
    fingerprint TEXT,  -- The hash of a distinct set of statements.
    schema TEXT        -- The log_stmt_schema of one of their statements.
);
)";

    struct cursor {
        sqlite3_vtab_cursor base;
        // Another cursor can advance the map.  Keep this snapshot across
        // rewinds and walk its nonempty statement lists directly.
        std::shared_ptr<const lnav::stmt_stats::fingerprints> c_fps;
        size_t c_fingerprint{0};
        size_t c_stmt{0};
        sqlite3_int64 c_rowid{0};

        explicit cursor(sqlite3_vtab* vt) : base({vt}) {}

        int reset()
        {
            if (!this->c_fps) {
                // Not in the constructor, which can't fail.
                const auto rc = fail_if_busy(this->base.pVtab);
                if (rc != SQLITE_OK) {
                    return rc;
                }
                this->c_fps = lnav::stmt_stats::get_fingerprints(
                    lnav::stmt_stats::fingerprint_group::all);
            }
            this->c_fingerprint = this->c_stmt = 0;
            this->c_rowid = 0;
            return SQLITE_OK;
        }

        int next()
        {
            this->c_rowid += 1;
            this->c_stmt += 1;
            const auto& stmts = this->c_fps->f_stmts[this->c_fingerprint];
            if (this->c_stmt == stmts.size()) {
                this->c_fingerprint += 1;
                this->c_stmt = 0;
            }
            return SQLITE_OK;
        }

        int eof() const
        {
            return this->c_fingerprint == this->c_fps->f_stmts.size();
        }

        int get_rowid(sqlite3_int64& rowid_out) const
        {
            rowid_out = this->c_rowid;
            return SQLITE_OK;
        }
    };

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        switch (col) {
            case 0:
                to_sqlite(ctx, vc.c_fps->f_hashes[vc.c_fingerprint]);
                break;
            case 1: {
                // The map's strings are never freed or changed.
                const auto id = vc.c_fps->f_stmts[vc.c_fingerprint][vc.c_stmt];
                const auto& schema
                    = get_map().sm_statements[stmt_index(id)].s_schema;
                to_sqlite(ctx, permanent_fragment{schema});
                break;
            }
        }

        return SQLITE_OK;
    }
};

auto log_stmt_stats_binder
    = injector::bind_multiple<vtab_module_base>()
          .add<vtab_module<tvt_no_update<log_stmt_stats_vtab>>>()
          .add<vtab_module<tvt_no_update<log_stack_frames_vtab>>>()
          .add<vtab_module<tvt_no_update<log_stmt_fingerprints_vtab>>>();

}  // namespace

DIST_SLICE(prog_reps)
lnav::progress_reporter_t LOG_STMT_MAP_PROG_REP = stmt_map_progress;

/**
 * Where a list of LOG view rows, read up to [row_count] as of the index's
 * [seq] and [generation], has to be cut so the rows from there on are read
 * again: 0 when it isn't [valid] or the view was rebuilt, else the first row
 * the index changes since touched, or nullopt when it's current.
 */
static std::optional<vis_line_t>
rows_changed_from(logfile_sub_source& lss,
                  bool valid,
                  uint64_t seq,
                  uint32_t generation,
                  vis_line_t row_count)
{
    std::optional<vis_line_t> retval;
    if (!valid || generation != lss.lss_index_generation) {
        retval = 0_vl;
    } else if (seq != lss.lss_index_change_seq) {
        const auto& changes = lss.lss_index_changes;
        if (changes.empty() || changes.front().ic_seq > seq + 1) {
            retval = 0_vl;
        } else {
            for (const auto& ic : changes) {
                if (ic.ic_seq > seq) {
                    retval = std::min(retval.value_or(ic.ic_from_row),
                                      ic.ic_from_row);
                }
            }
        }
    }
    const auto now_rows = vis_line_t(lss.text_line_count());
    if (now_rows < row_count) {
        retval = std::min(retval.value_or(now_rows), now_rows);
    }
    return retval;
}

/**
 * Maps the messages that came in since the last slice, if there are any.
 *
 * @return False if the map doesn't have every message: not started, only the
 *   files without levels mapped, statements being found, or behind the logs.
 */
static bool
catch_up_map(logfile_sub_source& lss)
{
    auto& sm = get_map();
    // While only the files without levels are mapped, the rest would all
    // look like they have no statement.
    if (!sm.sm_active || sm.sm_levels_only) {
        return false;
    }

    // This is called for every xFilter, so only step when there is something
    // to catch up on, like lines that came in since the last slice.
#ifdef HAVE_RUST_DEPS
    auto ext = lnav_rs_ext::get_status();
    if (ext.status == lnav_rs_ext::Status::working) {
        return false;
    }
    const auto statements_changed
        = sm.sm_scan_version != lnav_rs_ext::statements_version();
#else
    const auto statements_changed = false;
#endif
    if (statements_changed || stmt_map::is_behind(lss)) {
        lnav::stmt_stats::step(std::chrono::steady_clock::now()
                               + std::chrono::milliseconds(100));
        if (stmt_map::is_behind(lss)) {
            log_debug("the statement map is behind");
            return false;
        }
    }
    return true;
}

/**
 * The error when the messages' statements can't be read without waiting, for
 * a request that would rather fail (see lnav::fail_when_busy()): log2src is
 * scanning the source, whose lock each message's lookup would wait for; or,
 * with [whole_map], some messages aren't mapped yet, so finding a statement's
 * would check every one, and a fingerprint would leave some out.  Needing the
 * whole map starts it, or asking again would never help.
 */
static std::optional<lnav::console::user_message>
statements_busy(bool whole_map)
{
#ifdef HAVE_RUST_DEPS
    if (lnav_rs_ext::get_status().status == lnav_rs_ext::Status::working) {
        return lnav::console::user_message::error("lnav is busy")
            .with_reason(
                "the source is being scanned (:add-source-path); the "
                "messages' log statements are available once that's done")
            .with_error_type(lnav::ERR_BUSY);
    }
#endif
    if (!whole_map) {
        return std::nullopt;
    }
    start_map();
    if (lnav_data.ld_flags.is_set<lnav_flags::headless>()) {
        // No main loop to map in slices, so asking again wouldn't help.
        lnav::stmt_stats::step(std::chrono::steady_clock::time_point::max());
    }
    if (!catch_up_map(lnav_data.ld_log_source)) {
        return lnav::console::user_message::error("lnav is busy")
            .with_reason("the messages are still being mapped to log statements")
            .with_error_type(lnav::ERR_BUSY);
    }
    return std::nullopt;
}

/**
 * Brings the map's rows of each statement (sm_rows) up to the LOG view's
 * rows, for schema_lines() and log_stmt_schema_rows().
 *
 * @return False if the map can't say which rows a statement's messages are
 *   on; see catch_up_map().
 */
static bool
catch_up_schema_rows(logfile_sub_source& lss)
{
    if (!catch_up_map(lss)) {
        return false;
    }

    auto& sm = get_map();
    auto& sr = sm.sm_rows;
    const auto row_count = lss.text_line_count();
    const auto read_rows = vis_line_t(sr.sr_row_count);
    auto trim_from
        = rows_changed_from(lss,
                            sr.sr_valid && sr.sr_remaps == sm.sm_remaps,
                            sr.sr_index_change_seq,
                            sr.sr_index_generation,
                            read_rows);
    {
        auto from = message_start_row(
            lss,
            std::min(trim_from.value_or(read_rows), read_rows),
            vis_line_t(row_count));
        if (from < read_rows) {
            trim_from = from;
        }
    }
    if (trim_from) {
        const auto end = trim_from.value();
        for (auto& rows : sr.sr_rows) {
            if (!rows || rows->empty() || rows->back() < end) {
                continue;
            }
            const auto keep = std::lower_bound(rows->begin(), rows->end(), end);
            if (rows.use_count() == 1) {
                rows->erase(keep, rows->end());
            } else {
                rows = std::make_shared<stmt_map::statement_rows::row_list>(
                    rows->begin(), keep);
            }
        }
        sr.sr_row_count
            = std::min(sr.sr_row_count, static_cast<size_t>(trim_from.value()));
    }
    sr.sr_rows.resize(sm.sm_statements.size());

    for (auto vl = sr.sr_row_count; vl < row_count; vl++) {
        uint64_t line_number;
        auto ld_iter = lss.find_data(lss.at(vis_line_t(vl)), line_number);
        const auto* lf = (*ld_iter)->get_file_ptr();
        if (lf == nullptr) {
            continue;
        }
        const auto& ids = lf->get_stmt_ids().si_ids;
        if (line_number >= ids.size()) {
            continue;
        }
        const auto id = ids[logfile::to_file_line(line_number)].index();
        if (id < FIRST_STATEMENT) {
            continue;
        }
        auto& rows = sr.sr_rows[id];
        if (!rows) {
            rows = std::make_shared<stmt_map::statement_rows::row_list>();
        } else if (rows.use_count() > 1) {
            rows = std::make_shared<stmt_map::statement_rows::row_list>(*rows);
        }
        rows->push_back(vis_line_t(vl));
    }
    sr.sr_valid = true;
    sr.sr_row_count = row_count;
    sr.sr_index_change_seq = lss.lss_index_change_seq;
    sr.sr_index_generation = lss.lss_index_generation;
    sr.sr_remaps = sm.sm_remaps;

    return true;
}

/**
 * The LOG view rows of the messages with the schemas, for all_logs'
 * log_stmt_schema constraints.  A schema the map can't say for goes to
 * unknown_out: all of them when the map hasn't been started or is behind,
 * otherwise the ones no message was mapped to.  The text's schemas the map
 * keeps for messages without a statement aren't log_stmt_schemas, so they
 * have no rows.
 */
static void
schema_lines(const std::vector<std::string>& schemas,
             logfile_sub_source& lss,
             std::vector<vis_line_t>& lines_out,
             std::vector<std::string>& unknown_out)
{
    if (!catch_up_schema_rows(lss)) {
        unknown_out.insert(unknown_out.end(), schemas.begin(), schemas.end());
        return;
    }

    const auto& sm = get_map();
    const auto& sr = sm.sm_rows;
    for (const auto& schema : schemas) {
        auto id_iter = sm.sm_schema_ids.find(
            string_key::from(string_fragment::from(schema)));
        if (id_iter == sm.sm_schema_ids.end()) {
            unknown_out.emplace_back(schema);
            continue;
        }
        if (sm.sm_statements[id_iter->second].s_kind
            == all_logs_vtab::schema_kind::message)
        {
            continue;
        }
        const auto& rows = sr.sr_rows[id_iter->second];
        if (rows) {
            lines_out.insert(lines_out.end(), rows->begin(), rows->end());
        }
    }
}

/** Whether frame [id]'s location matches [q]. */
static bool
frame_matches(const stmt_map& sm, const frame_query& q, frame_id id)
{
    const auto& loc = sm.sm_locations[sm.sm_frame_locations[id]];
    return loc.loc_src_path && loc.loc_src_path.value() == q.fq_src_path;
}

/**
 * The LOG view rows, ascending, of the messages whose stack traces have a
 * frame in [q]'s file, once for each line that matched, for
 * log_stack_frame_rows().  Until the map is done, only the messages looked
 * at so far.  The list doesn't change while the caller holds it.
 */
static std::shared_ptr<const std::vector<frame_row>>
frame_rows(logfile_sub_source& lss, const frame_query& q)
{
    auto& sm = get_map();

    start_map();
    if (lnav_data.ld_flags.is_set<lnav_flags::headless>()) {
        // As in log_stack_frames: no main loop to map in slices.
        lnav::progress_tracker::instance().wait_for_completion(
            &lnav_data.ld_status_refresher);
        lnav::stmt_stats::step(std::chrono::steady_clock::time_point::max());
    } else if (stmt_map::is_behind(lss)) {
        lnav::stmt_stats::step(std::chrono::steady_clock::now()
                               + std::chrono::milliseconds(100));
    }
    sm.sync_frame_locations();

    auto& cache = sm.sm_frame_rows;
    auto hit = std::find_if(cache.begin(), cache.end(), [&q](const auto& fr) {
        return fr.fr_query == q;
    });
    if (hit == cache.end()) {
        if (cache.size() >= stmt_map::FRAME_ROWS_KEPT) {
            cache.pop_back();
        }
        cache.emplace(cache.begin());
        log_debug("log_stack_frame_rows: new query, %zu kept", cache.size());
    } else if (hit != cache.begin()) {
        std::rotate(cache.begin(), hit, hit + 1);
    }
    auto& fr = cache.front();
    if (fr.fr_query != q || fr.fr_resets != sm.sm_frame_resets
        || fr.fr_locations_generation != sm.sm_frame_locations_generation)
    {
        fr.fr_valid = false;
    }
    if (!fr.fr_valid) {
        fr.fr_query = q;
        fr.fr_frames.clear();
        fr.rows_to_change().clear();
        fr.fr_row_count = 0;
    }

    for (auto offset = fr.fr_frames.size(); offset < sm.sm_frames.size();
         offset++)
    {
        const auto id = frame_id(static_cast<uint32_t>(offset));
        fr.fr_frames.push_back(frame_matches(sm, q, id));
    }

    const auto row_count = lss.text_line_count();
    const auto read_rows = vis_line_t(fr.fr_row_count);
    auto trim_from = rows_changed_from(lss,
                                       fr.fr_valid,
                                       fr.fr_index_change_seq,
                                       fr.fr_index_generation,
                                       read_rows);
    {
        auto from = message_start_row(
            lss,
            std::min(trim_from.value_or(read_rows), read_rows),
            vis_line_t(row_count));
        if (from < read_rows) {
            trim_from = from;
        }
    }
    if (trim_from) {
        auto& rows = fr.rows_to_change();
        rows.erase(std::lower_bound(rows.begin(),
                                    rows.end(),
                                    frame_row{
                                        trim_from.value(),
                                        std::numeric_limits<int64_t>::min(),
                                    }),
                   rows.end());
        fr.fr_row_count
            = std::min(fr.fr_row_count, static_cast<size_t>(trim_from.value()));
    }

    auto vl = fr.fr_row_count;
    // Only copied (when a cursor holds it) if there are rows to read.
    auto* rows = vl < row_count ? &fr.rows_to_change() : nullptr;
    for (; vl < row_count; vl++) {
        uint64_t line_number;
        auto ld_iter = lss.find_data(lss.at(vis_line_t(vl)), line_number);
        const auto* lf = (*ld_iter)->get_file_ptr();
        if (lf == nullptr) {
            continue;
        }
        const auto& si = lf->get_stmt_ids();
        if (line_number >= si.si_frames_verified) {
            break;
        }
        auto [lo, hi] = si.frames_of(logfile::to_file_line(line_number));
        const auto end = si.si_frame_ids.cbegin_at(hi);
        const auto row_start = rows->size();
        for (auto iter = si.si_frame_ids.cbegin_at(lo); iter != end; ++iter) {
            if (!fr.fr_frames[*iter]) {
                continue;
            }
            const auto& loc = sm.sm_locations[sm.sm_frame_locations[*iter]];
            rows->emplace_back(frame_row{vis_line_t(vl), loc.loc_line});
        }
        // A trace can have a line more than once (recursion, or two paths
        // for the file): each line once, in order.
        if (rows->size() - row_start > 1) {
            auto first = rows->begin() + row_start;
            std::sort(first, rows->end());
            rows->erase(std::unique(first, rows->end()), rows->end());
        }
    }
    // With a file that couldn't be looked up, the frames' locations are found
    // again next time, which starts this over.
    fr.fr_valid = true;
    fr.fr_row_count = vl;
    fr.fr_index_change_seq = lss.lss_index_change_seq;
    fr.fr_index_generation = lss.lss_index_generation;
    fr.fr_resets = sm.sm_frame_resets;
    fr.fr_locations_generation = sm.sm_frame_locations_generation;

    return fr.fr_rows;
}

enum class frame_rows_col : int {
    log_line,
    line,
    log_time_usecs,
    log_thread_id,
    log_opid,
    src_path,
};

/**
 * The log_stack_frame_rows() table-valued function: the LOG view rows of the
 * messages with a stack frame in a file in their trace, each with the line
 * that matched, for finding them in all_logs with
 * `log_line IN (SELECT log_line FROM log_stack_frame_rows(?) WHERE line = ?)`.
 * It takes only the file: every query for the file reads the one list of its
 * rows, so the queries for its lines are all one walk of the log.
 *
 * The message's time, thread id and opid are as all_logs has them, from the
 * line's index entry and the ids the scan recorded for it, so a query can
 * pick a thread's or an operation's messages without all_logs.  A line whose
 * ids weren't recorded is one no format matched, which has neither, so those
 * are NULL without reading the message: only external formats have thread
 * ids and they always record them, and the built-in ones record their opids.
 *
 * Like log_stmt_schema_rows(), bounds on log_line are found by a search in the
 * rows, which come in log_line order either way, and `line =`,
 * `log_thread_id =` and `log_opid =` are checked here, so the rows SQLite
 * sees are the query's: a thread's last messages before a row, with
 * ORDER BY log_line DESC LIMIT n, are read from that row back until there are
 * n of them.
 */
struct log_stack_frame_rows {
    static constexpr const char* NAME = "log_stack_frame_rows";
    static constexpr const char* CREATE_STMT = R"(
-- The log_stack_frame_rows() table-valued function lists the LOG view rows of
-- the messages with a stack frame in a file in their trace.
-- Tags: source
CREATE TABLE lnav_db.log_stack_frame_rows (
    log_line INTEGER,       -- The row of a message with a frame in the file in its stack trace.
    line INTEGER,           -- The frame's line (a message is listed once for each of the file's lines in its trace).
    log_time_usecs INTEGER, -- The message's time, as all_logs.log_time_usecs has it.
    log_thread_id TEXT,     -- The message's thread ID, as all_logs.log_thread_id has it.
    log_opid TEXT,          -- The message's operation ID, as all_logs.log_opid has it.
    src_path TEXT HIDDEN    -- The file under the source paths, as log_stack_frames.src_path has it.
);
)";

    /** idxNum bits. */
    static constexpr int HAS_SRC_PATH = 1;
    static constexpr int DESCENDING = 2;

    struct cursor {
        sqlite3_vtab_cursor base;
        std::shared_ptr<const std::vector<frame_row>> c_rows;
        /** The allowed range of positions in c_rows, [c_first, c_end). */
        int64_t c_first{0};
        int64_t c_end{0};
        /** The current position, going down from c_end when descending. */
        int64_t c_pos{0};
        bool c_descending{false};
        frame_query c_query;
        /** The checks done here: `line =`, `log_thread_id =`, `log_opid =`. */
        std::optional<int64_t> c_line;
        std::optional<std::string> c_thread_id;
        std::optional<std::string> c_opid;
        /** The position whose file and line were found, for its columns. */
        int64_t c_located_pos{-1};
        logfile* c_file{nullptr};
        uint64_t c_file_line{0};

        explicit cursor(sqlite3_vtab* vt) : base({vt}) {}

        /** Finds the current row's file and line; false without a file. */
        bool locate()
        {
            if (this->c_located_pos != this->c_pos) {
                auto& lss = lnav_data.ld_log_source;
                auto ld_iter
                    = lss.find_data(lss.at((*this->c_rows)[this->c_pos].fr_row),
                                    this->c_file_line);
                this->c_file = (*ld_iter)->get_file_ptr();
                this->c_located_pos = this->c_pos;
            }
            return this->c_file != nullptr;
        }

        /** The current row's thread id, NULL when it has none. */
        const string_key* thread_id()
        {
            if (!this->locate()) {
                return nullptr;
            }
            const auto* key
                = this->c_file->get_line_ids().li_tids.get(this->c_file_line);
            return key != nullptr && key->is_valid() ? key : nullptr;
        }

        /**
         * The current row's opid, NULL when it has none: a user's (bookmark
         * metadata) when there is one, as in all_logs.
         */
        std::optional<string_fragment> opid()
        {
            if (!this->locate()) {
                return std::nullopt;
            }
            if (this->c_file->may_have_user_opids()) {
                const auto& bm = this->c_file->get_bookmark_metadata();
                auto bm_iter = bm.find(this->c_file_line);
                if (bm_iter != bm.end() && !bm_iter->second.bm_opid.empty()) {
                    return string_fragment::from_str(bm_iter->second.bm_opid);
                }
            }
            const auto* key
                = this->c_file->get_line_ids().li_opids.get(this->c_file_line);
            if (key == nullptr || !key->is_valid()) {
                return std::nullopt;
            }
            return key->to_frag();
        }

        /** Whether the current row passes the checks done here. */
        bool matches()
        {
            const auto& fr = (*this->c_rows)[this->c_pos];
            if (this->c_line && fr.fr_line != this->c_line.value()) {
                return false;
            }
            if (this->c_thread_id) {
                const auto* tid = this->thread_id();
                if (tid == nullptr
                    || tid->to_frag() != this->c_thread_id.value())
                {
                    return false;
                }
            }
            if (this->c_opid) {
                auto opid = this->opid();
                if (!opid || opid.value() != this->c_opid.value()) {
                    return false;
                }
            }
            return true;
        }

        /** Moves past the rows from the current one on that don't pass. */
        void skip_unmatched()
        {
            while (!this->eof() && !this->matches()) {
                this->step();
            }
        }

        void step() { this->c_pos += this->c_descending ? -1 : 1; }

        int next()
        {
            this->step();
            this->skip_unmatched();
            return SQLITE_OK;
        }

        int filter(int idxNum,
                   const char* idxStr,
                   int argc,
                   sqlite3_value** argv)
        {
            this->c_rows.reset();
            this->c_first = 0;
            this->c_end = 0;
            this->c_pos = 0;
            this->c_descending = (idxNum & DESCENDING) != 0;
            this->c_query = frame_query{};
            this->c_line = std::nullopt;
            this->c_thread_id = std::nullopt;
            this->c_opid = std::nullopt;
            this->c_located_pos = -1;
            this->c_file = nullptr;

            // Without a file, it would be every message with a trace, which
            // isn't what this is for.
            if (!(idxNum & HAS_SRC_PATH) || argc < 1) {
                return SQLITE_OK;
            }
            switch (sqlite3_value_type(argv[0])) {
                case SQLITE_NULL:
                    return SQLITE_OK;
                case SQLITE_TEXT:
                    this->c_query.fq_src_path
                        = (const char*) sqlite3_value_text(argv[0]);
                    break;
                default:
                    this->base.pVtab->zErrMsg
                        = sqlite3_mprintf("%s: expecting a source path", NAME);
                    return SQLITE_ERROR;
            }

            const auto rc = fail_if_busy(this->base.pVtab);
            if (rc != SQLITE_OK) {
                return rc;
            }

            auto snapshot = frame_rows(lnav_data.ld_log_source, this->c_query);
            const auto& rows = *snapshot;

            // The allowed positions, [lo, hi), narrowed by each bound on
            // log_line.  A row is compared as a 64-bit number: a bound past
            // the last row would wrap around as a vis_line_t.  SQLite also
            // checks each row against the original constraint.
            const auto row_count = static_cast<int64_t>(rows.size());
            int64_t lo = 0;
            int64_t hi = row_count;
            const auto first_at_or_after = [&rows](int64_t line) {
                return (int64_t) (std::partition_point(
                                      rows.begin(),
                                      rows.end(),
                                      [line](const frame_row& fr) {
                                          return (int64_t) fr.fr_row < line;
                                      })
                                  - rows.begin());
            };
            const auto first_after = [&rows](int64_t line) {
                return (int64_t) (std::partition_point(
                                      rows.begin(),
                                      rows.end(),
                                      [line](const frame_row& fr) {
                                          return (int64_t) fr.fr_row <= line;
                                      })
                                  - rows.begin());
            };
            const auto* spec = idxStr != nullptr ? idxStr : "";
            for (int argi = 1; spec[0] != '\0' && spec[1] != '\0';
                 spec += 2, argi++)
            {
                if (argi >= argc) {
                    break;
                }
                auto* val = argv[argi];
                if (sqlite3_value_type(val) == SQLITE_NULL) {
                    // Nothing compares equal to, or is ordered with, NULL.
                    return SQLITE_OK;
                }
                if (spec[0] == 't' || spec[0] == 'o') {
                    const auto* text = (const char*) sqlite3_value_text(val);
                    std::string value = text != nullptr ? text : "";
                    if (spec[0] == 't') {
                        this->c_thread_id = std::move(value);
                    } else {
                        this->c_opid = std::move(value);
                    }
                    continue;
                }
                const auto type = sqlite3_value_numeric_type(val);
                if (type != SQLITE_INTEGER && type != SQLITE_FLOAT) {
                    continue;
                }
                int64_t floor_v;
                int64_t ceil_v;
                if (type == SQLITE_INTEGER) {
                    floor_v = ceil_v = sqlite3_value_int64(val);
                } else {
                    const auto d = sqlite3_value_double(val);
                    // INT64_MAX rounds to 2^63 as a double.  Clamp before
                    // casting, including for infinite bounds.
                    if (d >= 0x1p63) {
                        floor_v = ceil_v = std::numeric_limits<int64_t>::max();
                    } else if (d <= -0x1p63) {
                        floor_v = ceil_v = std::numeric_limits<int64_t>::min();
                    } else {
                        floor_v = static_cast<int64_t>(std::floor(d));
                        ceil_v = static_cast<int64_t>(std::ceil(d));
                    }
                }
                if (spec[0] == 'n') {
                    if (floor_v != ceil_v) {
                        // No frame is at a fractional line.
                        return SQLITE_OK;
                    }
                    this->c_line = floor_v;
                    continue;
                }
                switch (spec[1]) {
                    case '=':
                        lo = std::max(lo, first_at_or_after(ceil_v));
                        hi = std::min(hi, first_after(floor_v));
                        break;
                    case '>':
                        lo = std::max(lo, first_after(floor_v));
                        break;
                    case 'g':
                        lo = std::max(lo, first_at_or_after(ceil_v));
                        break;
                    case '<':
                        hi = std::min(hi, first_at_or_after(ceil_v));
                        break;
                    case 'l':
                        hi = std::min(hi, first_after(floor_v));
                        break;
                    default:
                        break;
                }
            }
            if (lo >= hi) {
                return SQLITE_OK;
            }
            this->c_first = lo;
            this->c_end = hi;
            this->c_pos = this->c_descending ? hi - 1 : lo;
            this->c_rows = std::move(snapshot);
            this->skip_unmatched();
            return SQLITE_OK;
        }

        int eof() const
        {
            return this->c_rows == nullptr || this->c_pos < this->c_first
                || this->c_pos >= this->c_end;
        }

        int get_rowid(sqlite3_int64& rowid_out)
        {
            rowid_out = (sqlite3_int64) this->c_pos;
            return SQLITE_OK;
        }
    };

    /** A thread id or opid as all_logs gives it: NULL when there's none. */
    static void id_result(sqlite3_context* ctx,
                          std::optional<string_fragment> sf)
    {
        if (!sf) {
            sqlite3_result_null(ctx);
            return;
        }
        // An empty fragment may have no data, which SQLite would take for
        // NULL.
        sqlite3_result_text(
            ctx, sf->empty() ? "" : sf->data(), sf->length(), SQLITE_TRANSIENT);
    }

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        const auto& fr = (*vc.c_rows)[vc.c_pos];
        switch (frame_rows_col(col)) {
            case frame_rows_col::log_line:
                to_sqlite(ctx, (int64_t) fr.fr_row);
                break;
            case frame_rows_col::line:
                to_sqlite(ctx, fr.fr_line);
                break;
            case frame_rows_col::log_time_usecs:
                if (!vc.locate()) {
                    sqlite3_result_null(ctx);
                    break;
                }
                sqlite3_result_int64(ctx,
                                     vc.c_file->begin()[vc.c_file_line]
                                         .get_time<std::chrono::microseconds>()
                                         .count());
                break;
            case frame_rows_col::log_thread_id: {
                const auto* tid = vc.thread_id();
                id_result(ctx,
                          tid != nullptr ? std::make_optional(tid->to_frag())
                                         : std::nullopt);
                break;
            }
            case frame_rows_col::log_opid:
                id_result(ctx, vc.opid());
                break;
            case frame_rows_col::src_path:
                to_sqlite(ctx, vc.c_query.fq_src_path);
                break;
        }
        return SQLITE_OK;
    }

    int best_index(sqlite3_vtab* tab, sqlite3_index_info* p_info)
    {
        int path_cons = -1;
        for (int lpc = 0; lpc < p_info->nConstraint; lpc++) {
            const auto& cons = p_info->aConstraint[lpc];
            if (cons.iColumn != (int) frame_rows_col::src_path
                || cons.op != SQLITE_INDEX_CONSTRAINT_EQ)
            {
                continue;
            }
            if (!cons.usable) {
                // A file from another table (in a join) isn't known in this
                // plan; without it, the query would be another one, so make
                // SQLite pick a plan that has it.
                return SQLITE_CONSTRAINT;
            }
            path_cons = lpc;
            break;
        }
        if (path_cons == -1) {
            p_info->idxNum = 0;
            p_info->estimatedCost = 2147483647;
            p_info->estimatedRows = 2147483647;
            return SQLITE_OK;
        }

        int idx_num = HAS_SRC_PATH;
        int argv_index = 0;
        // The rows are exactly the file's, so SQLite needn't check.
        p_info->aConstraintUsage[path_cons].argvIndex = ++argv_index;
        p_info->aConstraintUsage[path_cons].omit = 1;

        // The other constraints done here, two characters each in idxStr:
        // which column ('r' log_line, 'n' line, 't' log_thread_id, 'o'
        // log_opid) and the comparison ('=', '>' greater, 'g' at least, '<'
        // less, 'l' at most; only '=' for the last three).
        std::string spec;
        auto narrowed = false;
        for (int lpc = 0; lpc < p_info->nConstraint; lpc++) {
            const auto& cons = p_info->aConstraint[lpc];
            if (!cons.usable) {
                continue;
            }
            char column;
            switch (frame_rows_col(cons.iColumn)) {
                case frame_rows_col::log_line:
                    column = 'r';
                    break;
                case frame_rows_col::line:
                    column = 'n';
                    break;
                case frame_rows_col::log_thread_id:
                    column = 't';
                    break;
                case frame_rows_col::log_opid:
                    column = 'o';
                    break;
                default:
                    continue;
            }
            char op;
            switch (cons.op) {
                case SQLITE_INDEX_CONSTRAINT_EQ:
                    op = '=';
                    break;
                case SQLITE_INDEX_CONSTRAINT_GT:
                    op = '>';
                    break;
                case SQLITE_INDEX_CONSTRAINT_GE:
                    op = 'g';
                    break;
                case SQLITE_INDEX_CONSTRAINT_LT:
                    op = '<';
                    break;
                case SQLITE_INDEX_CONSTRAINT_LE:
                    op = 'l';
                    break;
                default:
                    continue;
            }
            if (column != 'r' && op != '=') {
                continue;
            }
            // An IN list is left to SQLite: asked a value at a time, the rows
            // would come once per value, out of order.
            if (op == '=' && sqlite3_vtab_in(p_info, lpc, -1)) {
                continue;
            }
            spec.push_back(column);
            spec.push_back(op);
            // SQLite still checks each row: the checks here are a superset
            // (a bound with a fraction, a thread id given as a number).
            p_info->aConstraintUsage[lpc].argvIndex = ++argv_index;
            p_info->aConstraintUsage[lpc].omit = 0;
            narrowed = true;
        }
        if (!spec.empty()) {
            p_info->idxStr = sqlite3_mprintf("%s", spec.c_str());
            p_info->needToFreeIdxStr = 1;
        }

        // The rows come in order of log_line and then line, either way.
        if (p_info->nOrderBy > 0
            && p_info->aOrderBy[0].iColumn == (int) frame_rows_col::log_line)
        {
            auto consumed = true;
            const auto desc = p_info->aOrderBy[0].desc;
            for (int lpc = 0; lpc < p_info->nOrderBy; lpc++) {
                const auto& ob = p_info->aOrderBy[lpc];
                if ((ob.iColumn != (int) frame_rows_col::log_line
                     && ob.iColumn != (int) frame_rows_col::line)
                    || ob.desc != desc)
                {
                    consumed = false;
                    break;
                }
            }
            if (consumed) {
                p_info->orderByConsumed = 1;
                if (desc) {
                    idx_num |= DESCENDING;
                }
            }
        }
        p_info->idxNum = idx_num;
        p_info->estimatedCost = narrowed ? 1.0 : 10.0;
        p_info->estimatedRows = narrowed ? 25 : 100;
        return SQLITE_OK;
    }
};

enum class schema_rows_col : int {
    log_line,
    msg_index,
    schema,
};

/**
 * The log_stmt_schema_rows() table-valued function: the LOG view rows of the
 * messages mapped to a log statement, in order and numbered, from the map's
 * rows of each statement (the ones all_logs uses for log_stmt_schema = ?).
 * Constraints on log_line and msg_index are found by a search in those rows,
 * so a page of a statement's messages, or where a row falls among them, is
 * found without stepping through the rest.
 */
struct log_stmt_schema_rows {
    static constexpr const char* NAME = "log_stmt_schema_rows";
    static constexpr const char* CREATE_STMT = R"(
-- The log_stmt_schema_rows() table-valued function lists the LOG view rows of
-- the messages mapped to a log statement, numbered.
-- Tags: source
CREATE TABLE lnav_db.log_stmt_schema_rows (
    log_line INTEGER,   -- The row of one of the statement's messages.
    msg_index INTEGER,  -- Its position among the statement's messages, from 0.
    schema TEXT HIDDEN  -- The statement's schema, as log_stmt_schema has it.
);
)";

    /** idxNum bits. */
    static constexpr int HAS_SCHEMA = 1;
    static constexpr int DESCENDING = 2;

    struct cursor {
        sqlite3_vtab_cursor base;
        std::shared_ptr<const stmt_map::statement_rows::row_list> c_rows;
        /** The allowed range of message indices in c_rows. */
        size_t c_first{0};
        size_t c_end{0};
        size_t c_index{0};
        bool c_descending{false};
        std::string c_schema;

        explicit cursor(sqlite3_vtab* vt) : base({vt}) {}

        int next()
        {
            this->c_index += 1;
            return SQLITE_OK;
        }

        /** Where the cursor is in c_rows, going either way. */
        size_t position() const
        {
            return this->c_descending ? this->c_end - 1 - this->c_index
                                      : this->c_first + this->c_index;
        }

        int filter(int idxNum,
                   const char* idxStr,
                   int argc,
                   sqlite3_value** argv)
        {
            this->c_rows.reset();
            this->c_first = 0;
            this->c_end = 0;
            this->c_index = 0;
            this->c_descending = (idxNum & DESCENDING) != 0;
            this->c_schema.clear();

            if (!(idxNum & HAS_SCHEMA) || argc < 1) {
                return SQLITE_OK;
            }
            const auto* schema = (const char*) sqlite3_value_text(argv[0]);
            if (schema == nullptr) {
                return SQLITE_OK;
            }
            this->c_schema = schema;

            auto& lss = lnav_data.ld_log_source;
            start_map();
            if (lnav_data.ld_flags.is_set<lnav_flags::headless>()) {
                // As in log_stack_frame_rows(): no main loop to map in
                // slices.
                lnav::progress_tracker::instance().wait_for_completion(
                    &lnav_data.ld_status_refresher);
                lnav::stmt_stats::step(
                    std::chrono::steady_clock::time_point::max());
            }
            // A part of a statement's rows would number them wrongly, so
            // say so instead, as all_logs scans for them then.
            if (!catch_up_schema_rows(lss)) {
                set_vtable_errmsg(
                    this->base.pVtab,
                    lnav::console::user_message::error("lnav is busy")
                        .with_reason("the messages are still being mapped to "
                                     "log statements")
                        .with_help("find them in all_logs with "
                                   "log_stmt_schema until that's done")
                        .with_error_type(lnav::ERR_BUSY));
                return SQLITE_ERROR;
            }

            const auto& sm = get_map();
            auto id_iter = sm.sm_schema_ids.find(
                string_key::from(string_fragment::from(this->c_schema)));
            // A text's schema, kept for messages without a statement, isn't
            // a log_stmt_schema.
            if (id_iter == sm.sm_schema_ids.end()
                || sm.sm_statements[id_iter->second].s_kind
                    == all_logs_vtab::schema_kind::message)
            {
                return SQLITE_OK;
            }
            const auto& snapshot = sm.sm_rows.sr_rows[id_iter->second];
            if (!snapshot || snapshot->empty()) {
                return SQLITE_OK;
            }
            const auto& rows = *snapshot;

            // The allowed positions, [lo, hi), narrowed by each constraint.
            // A row is compared as a 64-bit number: a bound past the last row
            // would wrap around as a vis_line_t.  SQLite also checks each
            // row against the original constraint.
            const auto row_count = static_cast<int64_t>(rows.size());
            int64_t lo = 0;
            int64_t hi = row_count;
            const auto first_at_or_after = [&rows](int64_t line) {
                return (
                    int64_t) (std::lower_bound(rows.begin(),
                                               rows.end(),
                                               line,
                                               [](vis_line_t row, int64_t l) {
                                                   return (int64_t) row < l;
                                               })
                              - rows.begin());
            };
            const auto first_after = [&rows](int64_t line) {
                return (
                    int64_t) (std::upper_bound(rows.begin(),
                                               rows.end(),
                                               line,
                                               [](int64_t l, vis_line_t row) {
                                                   return l < (int64_t) row;
                                               })
                              - rows.begin());
            };
            const auto* spec = idxStr != nullptr ? idxStr : "";
            for (int argi = 1; spec[0] != '\0' && spec[1] != '\0';
                 spec += 2, argi++)
            {
                if (argi >= argc) {
                    break;
                }
                auto* val = argv[argi];
                const auto type = sqlite3_value_numeric_type(val);
                if (type == SQLITE_NULL) {
                    return SQLITE_OK;
                }
                if (type != SQLITE_INTEGER && type != SQLITE_FLOAT) {
                    continue;
                }
                int64_t floor_v;
                int64_t ceil_v;
                if (type == SQLITE_INTEGER) {
                    floor_v = ceil_v = sqlite3_value_int64(val);
                } else {
                    const auto d = sqlite3_value_double(val);
                    // INT64_MAX rounds to 2^63 as a double.  Clamp before
                    // casting, including for infinite bounds.
                    if (d >= 0x1p63) {
                        floor_v = ceil_v = std::numeric_limits<int64_t>::max();
                    } else if (d <= -0x1p63) {
                        floor_v = ceil_v = std::numeric_limits<int64_t>::min();
                    } else {
                        floor_v = static_cast<int64_t>(std::floor(d));
                        ceil_v = static_cast<int64_t>(std::ceil(d));
                    }
                }
                const auto is_line = spec[0] == 'l';
                const auto at_or_after = [&](int64_t v) {
                    return is_line ? first_at_or_after(v)
                                   : std::clamp(v, int64_t{0}, row_count);
                };
                const auto after = [&](int64_t v) {
                    return is_line
                        ? first_after(v)
                        : std::clamp(v, int64_t{-1}, row_count - 1) + 1;
                };
                switch (spec[1]) {
                    case '=':
                        lo = std::max(lo, at_or_after(ceil_v));
                        hi = std::min(hi, after(floor_v));
                        break;
                    case '>':
                        lo = std::max(lo, after(floor_v));
                        break;
                    case 'g':
                        lo = std::max(lo, at_or_after(ceil_v));
                        break;
                    case '<':
                        hi = std::min(hi, at_or_after(ceil_v));
                        break;
                    case 'l':
                        hi = std::min(hi, after(floor_v));
                        break;
                    default:
                        break;
                }
            }
            if (lo >= hi) {
                return SQLITE_OK;
            }
            this->c_first = lo;
            this->c_end = hi;
            this->c_rows = snapshot;
            return SQLITE_OK;
        }

        int eof() const { return this->c_index >= this->c_end - this->c_first; }

        int get_rowid(sqlite3_int64& rowid_out)
        {
            // Unlike msg_index, log_line is unique across schemas.
            rowid_out
                = static_cast<sqlite3_int64>((*this->c_rows)[this->position()]);
            return SQLITE_OK;
        }
    };

    int get_column(const cursor& vc, sqlite3_context* ctx, int col)
    {
        const auto pos = vc.position();
        switch (schema_rows_col(col)) {
            case schema_rows_col::log_line:
                to_sqlite(ctx, (int64_t) (*vc.c_rows)[pos]);
                break;
            case schema_rows_col::msg_index:
                to_sqlite(ctx, (int64_t) pos);
                break;
            case schema_rows_col::schema:
                to_sqlite(ctx, vc.c_schema);
                break;
        }
        return SQLITE_OK;
    }

    int best_index(sqlite3_vtab* tab, sqlite3_index_info* p_info)
    {
        int schema_cons = -1;
        for (int lpc = 0; lpc < p_info->nConstraint; lpc++) {
            const auto& cons = p_info->aConstraint[lpc];
            if (cons.iColumn != (int) schema_rows_col::schema
                || cons.op != SQLITE_INDEX_CONSTRAINT_EQ)
            {
                continue;
            }
            if (!cons.usable) {
                // A schema from another table in a join: a plan that has it.
                return SQLITE_CONSTRAINT;
            }
            schema_cons = lpc;
            break;
        }
        if (schema_cons == -1) {
            p_info->idxNum = 0;
            p_info->estimatedCost = 2147483647;
            p_info->estimatedRows = 2147483647;
            return SQLITE_OK;
        }

        int idx_num = HAS_SCHEMA;
        int argv_index = 0;
        p_info->aConstraintUsage[schema_cons].argvIndex = ++argv_index;
        p_info->aConstraintUsage[schema_cons].omit = 1;

        // The bounds on the rows and their numbers, two characters each in
        // idxStr: which column ('l' log_line, 'i' msg_index) and the
        // comparison ('=', '>' greater, 'g' at least, '<' less, 'l' at most).
        std::string spec;
        auto bounded = false;
        for (int lpc = 0; lpc < p_info->nConstraint; lpc++) {
            const auto& cons = p_info->aConstraint[lpc];
            if (!cons.usable) {
                continue;
            }
            char column;
            if (cons.iColumn == (int) schema_rows_col::log_line) {
                column = 'l';
            } else if (cons.iColumn == (int) schema_rows_col::msg_index) {
                column = 'i';
            } else {
                continue;
            }
            char op;
            switch (cons.op) {
                case SQLITE_INDEX_CONSTRAINT_EQ:
                    op = '=';
                    break;
                case SQLITE_INDEX_CONSTRAINT_GT:
                    op = '>';
                    break;
                case SQLITE_INDEX_CONSTRAINT_GE:
                    op = 'g';
                    break;
                case SQLITE_INDEX_CONSTRAINT_LT:
                    op = '<';
                    break;
                case SQLITE_INDEX_CONSTRAINT_LE:
                    op = 'l';
                    break;
                default:
                    continue;
            }
            spec.push_back(column);
            spec.push_back(op);
            // SQLite still checks each row: the bounds are a superset.
            p_info->aConstraintUsage[lpc].argvIndex = ++argv_index;
            p_info->aConstraintUsage[lpc].omit = 0;
            bounded = true;
        }
        if (!spec.empty()) {
            p_info->idxStr = sqlite3_mprintf("%s", spec.c_str());
            p_info->needToFreeIdxStr = 1;
        }

        // The rows come in order of both columns, either way.
        if (p_info->nOrderBy > 0) {
            auto consumed = true;
            const auto desc = p_info->aOrderBy[0].desc;
            for (int lpc = 0; lpc < p_info->nOrderBy; lpc++) {
                const auto& ob = p_info->aOrderBy[lpc];
                if ((ob.iColumn != (int) schema_rows_col::log_line
                     && ob.iColumn != (int) schema_rows_col::msg_index)
                    || ob.desc != desc)
                {
                    consumed = false;
                    break;
                }
            }
            if (consumed) {
                p_info->orderByConsumed = 1;
                if (desc) {
                    idx_num |= DESCENDING;
                }
            }
        }
        p_info->idxNum = idx_num;
        p_info->estimatedCost = bounded ? 1.0 : 1000.0;
        p_info->estimatedRows = bounded ? 25 : 1000;
        return SQLITE_OK;
    }
};

/**
 * Whether the mapped statements are the current ones: no source scan running
 * or finished since the lines were last checked.  Checked once per all_logs
 * scan (check_statements(), as the scan starts), not per row, since this is
 * asked for every row: a scan that starts while a query runs is noticed by
 * the next query.
 */
static bool s_statements_current = false;

static void
check_statements()
{
#ifdef HAVE_RUST_DEPS
    auto& sm = get_map();
    auto ext = lnav_rs_ext::get_status();
    s_statements_current = ext.status != lnav_rs_ext::Status::working
        && sm.sm_scan_version == lnav_rs_ext::statements_version();
#else
    s_statements_current = true;
#endif
}

static bool
statements_current()
{
    return s_statements_current;
}

/** What the statement map knows about the message at a line. */
static all_logs_vtab::line_stmt
line_stmt(const logfile* lf, uint64_t line_number)
{
    const auto& sm = get_map();
    const auto& si = lf->get_stmt_ids();
    if (!sm.sm_active || line_number >= si.si_verified || !statements_current())
    {
        return all_logs_vtab::line_stmt_unmapped{};
    }

    const auto id = si.si_ids[logfile::to_file_line(line_number)].index();
    if (id == UNMAPPED) {
        return all_logs_vtab::line_stmt_unmapped{};
    }
    if (id < FIRST_STATEMENT) {
        return all_logs_vtab::line_stmt_unmatched{};
    }

    const auto& st = sm.sm_statements[id];
    const auto has_src = st.s_kind == all_logs_vtab::schema_kind::statement
        && !st.s_src.empty();
    return all_logs_vtab::line_stmt_mapped{
        // Empty when the statement went away before its details were
        // looked up, in a source scan.
        has_src ? std::make_optional(st.s_src) : std::nullopt,
        has_src ? std::make_optional(st.s_file) : std::nullopt,
        has_src ? st.s_begin_line : 0,
        st.s_schema,
        st.s_kind,
    };
}

/**
 * Checks a message against a logline table's data_parser schema.  Only a
 * message-kind schema is the text's, and that doesn't depend on the source,
 * so it holds even when the statements have changed since the line was
 * mapped.
 */
static log_data_table::schema_check
check_schema(const logfile* lf, uint64_t line_number, const std::string& schema)
{
    const auto& sm = get_map();
    const auto& ids = lf->get_stmt_ids().si_ids;
    if (!sm.sm_active || line_number >= ids.size()) {
        return log_data_table::schema_check::unknown;
    }
    const auto id = ids[logfile::to_file_line(line_number)].index();
    if (id < FIRST_STATEMENT) {
        return log_data_table::schema_check::unknown;
    }

    const auto& st = sm.sm_statements[id];
    if (st.s_kind != all_logs_vtab::schema_kind::message) {
        return log_data_table::schema_check::unknown;
    }
    return st.s_pairs_schema == schema
        ? log_data_table::schema_check::same
        : log_data_table::schema_check::different;
}

static const auto REGISTER_SCHEMA_LINES = []() {
    all_logs_vtab::alv_schema_lines = schema_lines;
    all_logs_vtab::alv_line_stmt = line_stmt;
    all_logs_vtab::alv_scan_started = check_statements;
    all_logs_vtab::alv_statements_busy = statements_busy;
    log_data_table::ldt_check_schema = check_schema;
    log_data_table::ldt_start_map = start_map;
    return true;
}();

namespace lnav::stmt_stats {

/**
 * Checks if the map should start without being asked, so messages without
 * levels of their own, like plain dmesg lines, get the levels of their
 * statements (see logfile::apply_stmt_level()).  That's when a file with
 * such messages is open and log2src has found statements in the source
 * paths.
 */
static bool
wants_levels(stmt_map& sm, logfile_sub_source& lss)
{
    auto has_file = false;
    for (const auto& ld : lss) {
        const auto* lf = ld->get_file_ptr();
        if (lf == nullptr) {
            continue;
        }
        const auto* format = lf->get_format_ptr();
        if (format != nullptr && format->lf_has_body && lf->may_lack_levels()) {
            has_file = true;
            break;
        }
    }
    if (!has_file) {
        return false;
    }

#ifdef HAVE_RUST_DEPS
    // Asking for the languages takes the matcher, which a scan holds for as
    // long as it runs, so wait for the scan, and only ask once per scan.
    auto ext = lnav_rs_ext::get_status();
    if (ext.status == lnav_rs_ext::Status::working) {
        return false;
    }
    if (sm.sm_levels_checked_version != lnav_rs_ext::statements_version()) {
        sm.sm_levels_checked_version = lnav_rs_ext::statements_version();
        sm.sm_levels_have_statements = !lnav_rs_ext::source_languages().empty();
    }
    return sm.sm_levels_have_statements;
#else
    return false;
#endif
}

/**
 * Whether the file is mapped now: all of them, unless the map was only
 * started for the levels of the messages without them.
 */
static bool
in_scope(const stmt_map& sm, const logfile* lf)
{
    if (!sm.sm_levels_only) {
        return true;
    }
    return lf->may_lack_levels();
}

bool
map_levels_headless()
{
    auto& sm = get_map();
    auto& lss = lnav_data.ld_log_source;
    // A full map is driven by the queries that want it.
    if (sm.sm_active && !sm.sm_levels_only) {
        return false;
    }
    auto has_file = false;
    for (const auto& ld : lss) {
        const auto* lf = ld->get_file_ptr();
        if (lf != nullptr && lf->get_format_ptr() != nullptr
            && lf->get_format_ptr()->lf_has_body && lf->may_lack_levels())
        {
            has_file = true;
            break;
        }
    }
    if (!has_file) {
        return false;
    }

    // wants_levels() doesn't look at the statements while log2src is
    // scanning the source, so wait for the scan, as the queries do.
    lnav::progress_tracker::instance().wait_for_completion(
        &lnav_data.ld_status_refresher);
    const auto before = sm.sm_level_updates;
    step(std::chrono::steady_clock::time_point::max());
    return sm.sm_level_updates != before;
}

bool
step(std::chrono::steady_clock::time_point deadline)
{
    auto& sm = get_map();
    auto& lss = lnav_data.ld_log_source;
    if (!sm.sm_active) {
        if (!wants_levels(sm, lss)) {
            return false;
        }
        log_info(
            "starting the statement map for the levels of a format "
            "without them");
        sm.sm_active = true;
        sm.sm_levels_only = true;
    }

#ifdef HAVE_RUST_DEPS
    // While log2src is scanning the source, the statements are in flux, so
    // wait.  Once it's done, everything is matched again; until a line is, it
    // keeps the statement it had.
    auto ext = lnav_rs_ext::get_status();
    if (ext.status == lnav_rs_ext::Status::working) {
        return false;
    }
    const auto stmts_version = lnav_rs_ext::statements_version();
    if (sm.sm_scan_version != stmts_version) {
        lnav::stack_trace::format_set formats;
        for (const auto& lang : lnav_rs_ext::source_languages()) {
            auto format = lnav::stack_trace::format_for_language(
                string_fragment::from_bytes(lang.data(), lang.size()));
            if (format) {
                formats.set(format.value());
            } else {
                log_warning("unknown log2src language: %.*s",
                            (int) lang.size(),
                            lang.data());
            }
        }
        if (formats.bs_data != sm.sm_frame_formats.bs_data) {
            sm.sm_frame_formats = formats;
            for (const auto& ld : lss) {
                if (auto* lf = ld->get_file_ptr()) {
                    lf->get_stmt_ids().reset_frames();
                }
            }
            sm.sm_frame_changes += 1;
            sm.sm_frame_resets += 1;
        }
        if (sm.sm_scan_version) {
            log_info("statements changed, checking the log messages again");
            // The files whose lines were all mapped with the last version.
            std::vector<logfile*> up_to_date;
            for (const auto& ld : lss) {
                auto* lf = ld->get_file_ptr();
                if (lf != nullptr) {
                    auto& si = lf->get_stmt_ids();
                    // Partway through checking them after an earlier
                    // re-scan, the rest of the lines are still from the
                    // version before that.
                    if (si.si_recheck_since == 0) {
                        si.si_recheck_since = *sm.sm_scan_version;
                        if (si.si_verified == si.si_ids.size()) {
                            up_to_date.emplace_back(lf);
                        }
                    }
                    si.si_verified = 0;
                }
            }
            sm.update_rechecks(lss);
            // The files that none of the changes matter to keep their lines
            // as they are, without a pass over them.
            size_t unchanged = 0;
            for (auto* lf : up_to_date) {
                auto& si = lf->get_stmt_ids();
                const auto* rc = sm.recheck_for(si);
                if (rc != nullptr
                    && rc->nothing_to_recheck(has_src_location(lf)))
                {
                    si.si_verified = si.si_ids.size();
                    si.si_recheck_since = 0;
                    unchanged += 1;
                }
            }
            if (unchanged > 0) {
                log_info("  %zu of the files need no checking", unchanged);
            }
            // So the stats of checking them again are logged.
            sm.sm_pass_logged = false;
        }
        sm.sm_scan_version = stmts_version;
    }
#endif

    stmt_map::sync_files(lss);

    // Each file with lines left goes to its own worker, which maps until the
    // deadline.  A file's line buffer and format are only used by its worker,
    // and this thread waits, as when the files are indexed.
    std::vector<logfile*> work;
    for (const auto& ld : lss) {
        auto* lf = ld->get_file_ptr();
        if (lf == nullptr || !in_scope(sm, lf)) {
            continue;
        }
        auto& si = lf->get_stmt_ids();
        // A format without a body has parsed every part of its messages into
        // fields, so the whole file has nothing to match.  Its frames aren't
        // looked for either: a format like that with stack traces in a field
        // seems unlikely.
        const auto* format = lf->get_format_ptr();
        if (format != nullptr && !format->lf_has_body) {
            // The lines filled in here count as mapped, like the workers'.
            if (si.si_verified < si.si_ids.size()) {
                std::fill(si.si_ids.begin() + si.si_verified,
                          si.si_ids.end(),
                          stmt_line(NO_STATEMENT));
                si.si_verified = si.si_ids.size();
                si.si_recheck_since = 0;
                sm.sm_changes += 1;
            }
            if (si.si_frames_verified < si.si_ids.size()) {
                si.si_frames_verified = si.si_ids.size();
                sm.sm_frame_changes += 1;
            }
            continue;
        }
        if (si.si_verified < si.si_ids.size()
            || si.si_frames_verified < si.si_ids.size())
        {
            work.emplace_back(lf);
        }
    }

    // The workers read every message of their files, which, for a compressed
    // file, grows its line buffer and the spare one for the preload to the
    // most a compressed file is allowed.  Decompressing the files into the
    // cache first lets them be read with small buffers instead.  This holds
    // the main loop until the files are cached, so the status bar shows the
    // progress and CTRL+] can stop it.
    if (!work.empty() && !sm.sm_caching_interrupted) {
        auto cache_progress = [](file_off_t off, file_off_t total) {
            auto& fp = lnav::foreground_progress::instance();
            if (total > 0 && off < total) {
                fp.update("stmt-cache", "Caching", off, total);
            } else {
                fp.update("stmt-cache", "Caching", 1, 1);
            }
            if (lnav_data.ld_window == nullptr) {
                return lnav::progress_result_t::ok;
            }
            if (!lnav_data.ld_looping) {
                return lnav::progress_result_t::interrupt;
            }
            lnav_data.ld_status[LNS_BOTTOM].set_needs_update();
            return lnav_data.ld_status_refresher(lnav::func::op_type::blocking);
        };
        auto needs_cache = std::any_of(work.begin(), work.end(), [](auto* lf) {
            return lf->needs_cache();
        });
        if (needs_cache) {
            log_info("caching the compressed files before mapping them");
            if (!lnav::logfile_enable_caches(work, cache_progress)) {
                log_info("caching interrupted, mapping without the cache");
                sm.sm_caching_interrupted = true;
            }
            lnav::foreground_progress::instance().finish();
            if (lnav_data.ld_window != nullptr) {
                lnav_data.ld_status[LNS_BOTTOM].set_needs_update();
            }
        }
    }

    // A different file goes first each slice, so the ones at the end of the
    // list aren't always the ones a slice runs out of time for.
    if (work.size() > 1) {
        std::rotate(work.begin(),
                    work.begin() + (sm.sm_slices % work.size()),
                    work.end());
    }
    sm.sm_slices += 1;

    std::vector<char> unfinished(work.size(), 0);
    std::vector<char> changed(work.size(), 0);
    std::vector<char> remapped(work.size(), 0);
    // Whether a worker looked at any line's frames, found or not.
    std::vector<char> frames_checked(work.size(), 0);
    // Whether a worker changed the level of any line to its statement's.
    std::vector<char> levels_changed(work.size(), 0);
    // Whether this slice has mapped anything yet: past the deadline, a worker
    // only starts another file while nothing has been.
    std::atomic<bool> progressed{false};
    if (!work.empty()) {
        if (!sm.sm_pass.pc_start) {
            sm.sm_pass.pc_start = std::chrono::steady_clock::now();
        }
        const auto width = lnav::logfile_indexing_width(work.size());
        sm.sm_pass.pc_max_width
            = std::max<uint64_t>(sm.sm_pass.pc_max_width, width);
        sm.sm_pass.pc_files += work.size();
        const auto slice_start = std::chrono::steady_clock::now();
        lnav::parallel_for_each(work.size(), width, [&](size_t index) {
            auto* lf = work[index];
            auto& si = lf->get_stmt_ids();
            const auto* rc = sm.recheck_for(si);
            stmt_map::match_scratch ms;
            ms.ms_src_location = has_src_location(lf);
            size_t done = 0;
            const auto worker_start = std::chrono::steady_clock::now();
            // Whatever way the worker leaves, its counts go in the map's.
            auto merge_counters = lnav::finally([&] {
                ms.ms_counters.mc_worker_ns += ns_since(worker_start);
                // Only this worker has the file during the slice.
                si.si_counters.merge(ms.ms_counters);
                std::lock_guard<std::mutex> lg(sm.sm_counters_mutex);
                sm.sm_counters.merge(ms.ms_counters);
            });

            // Out of time already (the workers went through the other
            // files): leave this one for the next slice, so the time the
            // main loop is held doesn't grow with the number of files.
            if (progressed.load(std::memory_order_relaxed)
                && std::chrono::steady_clock::now() >= deadline)
            {
                unfinished[index] = 1;
                return;
            }
            // A source scan invalidates statements. Frames only need
            // rescanning if the set of trace formats changed.
            while (true) {
                auto line = std::min(si.si_verified, si.si_frames_verified);
                if (line >= si.si_ids.size()) {
                    break;
                }
                // Check the clock every few lines: a line can take a
                // millisecond (a JSON message parsed, then matched by
                // log2src), so checking rarely overruns the slice.
                if (done > 0 && done % STEP_CLOCK_LINES == 0
                    && std::chrono::steady_clock::now() >= deadline)
                {
                    unfinished[index] = 1;
                    break;
                }
                auto want_stmt = line == si.si_verified;
                auto want_frames = line == si.si_frames_verified;
                auto id
                    = sm.match_line(lf, line, ms, want_stmt, want_frames, rc);
                if (want_stmt && !ms.ms_kept) {
                    const auto fline = logfile::to_file_line(line);
                    auto old_id = si.si_ids[fline];
                    if (old_id != id) {
                        changed[index] = 1;
                        if (old_id.index() != UNMAPPED) {
                            remapped[index] = 1;
                        }
                    }
                    // Even for the same statement, since how it was found
                    // might have changed.
                    si.si_ids[fline] = id;
                    // Only this worker has the file during the slice, so its
                    // lines can be changed here.
                    if (lf->apply_stmt_level(line, ms.ms_level)) {
                        levels_changed[index] = 1;
                    }
                }
                if (want_stmt) {
                    si.si_verified += 1;
                    if (si.si_verified == si.si_ids.size()) {
                        // Every line is from this version now.
                        si.si_recheck_since = 0;
                    }
                }
                if (want_frames) {
                    si.add_frames(ms.ms_frames);
                    frames_checked[index] = 1;
                }
                done += 1;
                progressed.store(true, std::memory_order_relaxed);
            }
        });
        const auto slice_end = std::chrono::steady_clock::now();
        const auto slice_ns
            = std::chrono::duration_cast<steady_ns>(slice_end - slice_start);
        sm.sm_pass.pc_slices += 1;
        sm.sm_pass.pc_slice_ns += slice_ns;
        sm.sm_pass.pc_max_slice_ns
            = std::max(sm.sm_pass.pc_max_slice_ns, slice_ns);
        if (slice_end > deadline) {
            const auto overrun_ns
                = std::chrono::duration_cast<steady_ns>(slice_end - deadline);
            sm.sm_pass.pc_overrun_ns += overrun_ns;
            sm.sm_pass.pc_max_overrun_ns
                = std::max(sm.sm_pass.pc_max_overrun_ns, overrun_ns);
        }
        const auto deferred
            = std::count(unfinished.begin(), unfinished.end(), 1);
        sm.sm_pass.pc_files_deferred += deferred;
        if (deferred > 0) {
            sm.sm_pass.pc_short_slices += 1;
        }
    }

    auto more = std::find(unfinished.begin(), unfinished.end(), 1)
        != unfinished.end();
    if (std::find(changed.begin(), changed.end(), 1) != changed.end()) {
        sm.sm_changes += 1;
    }
    if (std::find(remapped.begin(), remapped.end(), 1) != remapped.end()) {
        sm.sm_remaps += 1;
    }
    if (std::find(frames_checked.begin(), frames_checked.end(), 1)
        != frames_checked.end())
    {
        sm.sm_frame_changes += 1;
    }
    if (std::find(levels_changed.begin(), levels_changed.end(), 1)
        != levels_changed.end())
    {
        sm.sm_levels_pending = true;
    }
    if (sm.sm_levels_pending) {
        const auto now = std::chrono::steady_clock::now();
        if (!more
            || now - sm.sm_last_level_rebuild
                >= stmt_map::LEVEL_REBUILD_INTERVAL)
        {
            log_info(
                "stmt map: updating the log index for the levels of "
                "the statements");
            sm.sm_levels_pending = false;
            sm.sm_last_level_rebuild = now;
            sm.sm_level_updates += 1;
            lss.set_levels_changed();
        }
    }
    size_t completed = 0;
    size_t total = 0;
    for (const auto& ld : lss) {
        const auto* lf = ld->get_file_ptr();
        if (lf != nullptr && in_scope(sm, lf)) {
            const auto& si = lf->get_stmt_ids();
            completed += std::min(si.si_verified, si.si_frames_verified);
            total += si.si_ids.size();
        }
    }
    // The versions no file is being checked against anymore.
    if (!sm.sm_rechecks.empty()) {
        std::set<uint64_t> in_use;
        for (const auto& ld : lss) {
            const auto* lf = ld->get_file_ptr();
            if (lf != nullptr) {
                in_use.insert(lf->get_stmt_ids().si_recheck_since);
            }
        }
        for (auto iter = sm.sm_rechecks.begin(); iter != sm.sm_rechecks.end();)
        {
            if (in_use.count(iter->first) == 0) {
                iter = sm.sm_rechecks.erase(iter);
            } else {
                ++iter;
            }
        }
    }

    // Report progress in steps of about a percent, so pollers aren't woken
    // for every slice.
    auto old_completed = sm.sm_completed.load();
    auto old_total = sm.sm_total.load();
    auto was_working = sm.sm_working.load();
    // The initial pass is over once a slice leaves nothing to do, even one
    // with no work left, as when the last file being mapped was closed.
    if (!more && sm.sm_pass.pc_start && !sm.sm_pass_logged) {
        sm.sm_pass_logged = true;
        size_t with_frames = 0;
        size_t frame_refs = 0;
        for (const auto& ld : lss) {
            const auto* lf = ld->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            const auto& si = lf->get_stmt_ids();
            frame_refs += si.si_frame_ids.size();
            with_frames += si.si_frame_lines.size();
        }
        log_info(
            "mapped %zu lines; %zu messages have stack frames, %zu "
            "frames in all, %zu different",
            total,
            with_frames,
            frame_refs,
            sm.sm_frames.size());
        sm.log_pass_stats(lss);
#ifdef HAVE_RUST_DEPS
        lnav_rs_ext::log_match_stats();
#endif
    }
    sm.sm_completed = completed;
    sm.sm_total = total;
    if (was_working != more) {
        sm.sm_working = more;
        sm.sm_status_change_time = std::chrono::steady_clock::now();
    }
    if (was_working != more || (total == 0 && old_total != 0)
        || (total > 0
            && (completed - std::min(completed, old_completed)) * 100 >= total))
    {
        sm.sm_version += 1;
    }

    return more;
}

int
register_schema_rows(sqlite3* db)
{
    static vtab_module<tvt_no_update<log_stmt_schema_rows>> SCHEMA_ROWS_MODULE;
    static auto schema_rows_help
        = help_text(log_stmt_schema_rows::NAME,
                    "A table-valued function that lists the LOG view rows of "
                    "the messages mapped to a log statement, in order and "
                    "numbered from 0.  Constraints on log_line and msg_index "
                    "are found by a search, not by reading the messages, so "
                    "a page of a statement's messages, or where a row falls "
                    "among them, costs the same anywhere in the log.  While "
                    "the messages are still being mapped to statements, it "
                    "fails as busy: find them in all_logs with "
                    "log_stmt_schema then.")
              .sql_table_valued_function()
              .with_parameter({"schema",
                               "The statement's schema, as log_stmt_schema "
                               "has it."})
              .with_result({"log_line", "The row of one of its messages."})
              .with_result({"msg_index",
                            "The message's position among the statement's "
                            "messages, from 0."})
              .with_tags({"text"})
              .with_example({
                  "To get the third page of 25 of a statement's messages",
                  "SELECT log_line, log_body FROM all_logs WHERE log_line IN "
                  "(SELECT log_line FROM log_stmt_schema_rows("
                  "'0123456789abcdef0123456789abcdef') WHERE msg_index "
                  "BETWEEN 50 AND 74)",
              })
              .with_example({
                  "To find how many of a statement's messages are before the "
                  "focused one",
                  "SELECT msg_index FROM log_stmt_schema_rows("
                  "'0123456789abcdef0123456789abcdef') WHERE log_line >= "
                  "log_msg_line() LIMIT 1",
              });

    auto rc = SCHEMA_ROWS_MODULE.create(db, log_stmt_schema_rows::NAME);
    ensure(rc == SQLITE_OK);
    sqlite_function_help.emplace(log_stmt_schema_rows::NAME, &schema_rows_help);
    schema_rows_help.index_tags();

    return rc;
}

namespace {

/**
 * What the fingerprints were worked out from: the files and
 * their ID maps (as all_opids' rows are keyed), and how far each file's
 * lines are mapped and with which statements.
 */
struct fingerprint_key {
    uint32_t fk_index_generation{0};
    size_t fk_index_size{0};
    int fk_files_generation{0};
    uint64_t fk_id_edits{0};
    bool fk_mapping{false};
    std::optional<size_t> fk_scan_version;
    size_t fk_remaps{0};
    size_t fk_statements{0};
    /** Every file's si_verified, added up. */
    size_t fk_verified{0};

    bool operator==(const fingerprint_key& rhs) const
    {
        return std::tie(this->fk_index_generation,
                        this->fk_index_size,
                        this->fk_files_generation,
                        this->fk_id_edits,
                        this->fk_mapping,
                        this->fk_scan_version,
                        this->fk_remaps,
                        this->fk_statements,
                        this->fk_verified)
            == std::tie(rhs.fk_index_generation,
                        rhs.fk_index_size,
                        rhs.fk_files_generation,
                        rhs.fk_id_edits,
                        rhs.fk_mapping,
                        rhs.fk_scan_version,
                        rhs.fk_remaps,
                        rhs.fk_statements,
                        rhs.fk_verified);
    }
};

/** Whether the lines below si_verified can be taken from the map now. */
bool
fingerprint_lines_mapped()
{
    const auto& sm = get_map();
    return sm.sm_active && !sm.sm_levels_only && statements_current();
}

fingerprint_key
current_fingerprint_key()
{
    auto& lss = injector::get<logfile_sub_source&>();
    const auto& fc = injector::get<file_collection&>();
    const auto& sm = get_map();
    fingerprint_key retval{
        lss.lss_index_generation,
        lss.index_size(),
        fc.fc_files_generation,
        logfile::ID_EDITS.load(),
        fingerprint_lines_mapped(),
#ifdef HAVE_RUST_DEPS
        sm.sm_scan_version,
#else
        std::nullopt,
#endif
        sm.sm_remaps,
        sm.sm_statements.size(),
    };
    for (const auto& lf : fc.fc_files) {
        retval.fk_verified += lf->get_stmt_ids().si_verified;
    }
    return retval;
}

// (group number << 32 | statement index), once per distinct combination.
using group_statements = robin_hood::unordered_flat_set<uint64_t>;

void
index_fingerprints(fingerprints& fps,
                   group_statements& pairs,
                   std::vector<uint32_t>& index,
                   const char* name)
{
    const auto& sm = get_map();
    std::vector<uint64_t> sorted(pairs.begin(), pairs.end());
    pairs = {};
    std::sort(sorted.begin(), sorted.end());

    // Every numbered group has at least one statement, so the sorted
    // groups fill the index in order, starting at one.
    index.emplace_back(0);
    std::vector<stmt_index> ids;
    for (size_t start = 0; start < sorted.size();) {
        const auto num = (uint32_t) (sorted[start] >> 32);
        auto stop = start;
        ids.clear();
        for (; stop < sorted.size() && (uint32_t) (sorted[stop] >> 32) == num;
             stop++)
        {
            ids.emplace_back((uint32_t) sorted[stop]);
        }
        start = stop;

        // As group_spooky_hash(DISTINCT log_stmt_schema ORDER BY
        // log_stmt_schema) over non-NULL schemas: length then bytes,
        // in SQLite's BINARY order.
        const auto schema_of
            = [&sm](stmt_index id) { return sm.sm_statements[id].s_schema; };
        std::sort(ids.begin(), ids.end(), [&](stmt_index lhs, stmt_index rhs) {
            return schema_of(lhs).to_string_view()
                < schema_of(rhs).to_string_view();
        });
        ids.erase(std::unique(ids.begin(),
                              ids.end(),
                              [&](stmt_index lhs, stmt_index rhs) {
                                  return schema_of(lhs) == schema_of(rhs);
                              }),
                  ids.end());
        hasher h;
        for (const auto id : ids) {
            const auto schema = schema_of(id);
            h.update((int64_t) schema.length());
            h.update(schema);
        }
        const auto bits = h.to_array();
        std::pair<uint64_t, uint64_t> key;
        memcpy(&key.first, bits.in(), sizeof(key.first));
        memcpy(&key.second, bits.in() + sizeof(key.first), sizeof(key.second));
        auto [hash_iter, inserted]
            = fps.f_hash_nums.try_emplace(key, (uint32_t) fps.f_hashes.size());
        if (inserted) {
            constexpr auto hex_len = decltype(bits)::STRING_SIZE - 1;
            auto* hex = fps.f_allocator.allocate(hex_len);
            bits.to_string(hex);
            fps.f_hashes.emplace_back(
                string_fragment::from_bytes(hex, hex_len));
            auto& stmts = fps.f_stmts.emplace_back();
            stmts.reserve(ids.size());
            for (const auto id : ids) {
                stmts.emplace_back(type_safe::get(id));
            }
        }
        require(num == index.size());
        index.emplace_back(hash_iter->second);
    }

    log_info("%s fingerprints: %zu groups, %zu distinct group/statement pairs",
             name,
             index.size() - 1,
             sorted.size());
}

void
build_fingerprints(fingerprints& fps, fingerprint_group group)
{
    const auto all = group == fingerprint_group::all;
    const auto by_opid
        = (all || group == fingerprint_group::opid) && fps.f_by_opid.empty();
    const auto by_thread = (all || group == fingerprint_group::thread)
        && fps.f_by_thread.empty();
    const auto by_pair = (all || group == fingerprint_group::thread_opid)
        && fps.f_by_pair.empty();
    if (!by_opid && !by_thread && !by_pair) {
        return;
    }
    if (!fingerprint_lines_mapped()) {
        return;
    }

    // For the catalog, gather all remaining groupings in one pass.  A
    // single column skips the other indexes and any IDs it doesn't need.
    const auto need_opid = by_opid || by_pair;
    const auto need_thread = by_thread || by_pair;
    const auto& fc = injector::get<file_collection&>();
    const auto& sm = get_map();
    group_statements opids, threads, pairs;
    logline_value_vector values;
    string_attrs_t sa;
    size_t read_messages = 0;
    auto start = std::chrono::steady_clock::now();

    for (const auto& lf : fc.fc_files) {
        const auto* format = lf->get_format_ptr();
        if (format == nullptr) {
            continue;
        }
        const auto& si = lf->get_stmt_ids();
        const auto& line_ids = lf->get_line_ids();
        const auto& bm = lf->get_bookmark_metadata();
        const auto user_opids = need_opid && lf->may_have_user_opids();
        const auto end = std::min(
            {si.si_verified, (size_t) si.si_ids.size(), (size_t) lf->size()});

        // Translate each recorded ID to its cross-file number just once.
        std::vector<uint32_t> opid_nums(
            need_opid ? line_ids.li_opids.ir_values.size() : 0, UINT32_MAX);
        std::vector<uint32_t> thread_nums(
            need_thread ? line_ids.li_tids.ir_values.size() : 0, UINT32_MAX);
        auto recorded = [&fps](const string_key* key,
                               const logfile::line_id_runs& runs,
                               std::vector<uint32_t>& nums,
                               fingerprints::id_map& ids) {
            auto& num = nums[key - runs.ir_values.data()];
            if (num == UINT32_MAX) {
                num = fps.intern(ids, *key);
            }
            return num;
        };

        for (size_t line = 0; line < end; line++) {
            const auto id = si.si_ids[logfile::to_file_line(line)].index();
            if (id < FIRST_STATEMENT
                || sm.sm_statements[id].s_kind
                    == all_logs_vtab::schema_kind::message)
            {
                continue;
            }
            const auto ll = lf->begin() + line;
            if (ll->is_continued() || ll->is_ignored()) {
                continue;
            }

            const auto* tid = need_thread ? line_ids.li_tids.get(line)
                                          : nullptr;
            const auto* op = need_opid ? line_ids.li_opids.get(line) : nullptr;
            string_key user_opid;
            if (user_opids) {
                auto it = bm.find(line);
                if (it != bm.end() && !it->second.bm_opid.empty()) {
                    user_opid = string_key::from(
                        string_fragment::from_str(it->second.bm_opid));
                }
            }
            // A null pointer means the scan didn't record the ID.  An
            // invalid key means the scan found the message had no ID.
            if ((need_thread && !tid)
                || (need_opid && !op && !user_opid.is_valid()))
            {
                values.clear();
                sa.clear();
                lf->read_full_message(
                    ll,
                    values.lvv_sbr,
                    logfile::read_message_options::erasing_ansi());
                format->annotate(lf.get(), line, sa, values);
                read_messages += 1;
            }

            uint32_t thread = 0;
            uint32_t opid = 0;
            if (tid) {
                thread = recorded(
                    tid, line_ids.li_tids, thread_nums, fps.f_threads);
            } else if (need_thread && values.lvv_thread_id_value) {
                thread
                    = fps.intern(fps.f_threads,
                                 string_key::from(*values.lvv_thread_id_value));
            }
            if (user_opid.is_valid()) {
                opid = fps.intern(fps.f_opids, user_opid);
            } else if (op) {
                opid = recorded(op, line_ids.li_opids, opid_nums, fps.f_opids);
            } else if (need_opid && values.lvv_opid_value) {
                opid = fps.intern(fps.f_opids,
                                  string_key::from(*values.lvv_opid_value));
            }

            const auto stmt = type_safe::get(id);
            if (by_opid && opid != 0) {
                opids.emplace((uint64_t{opid} << 32) | stmt);
            }
            if (by_thread && thread != 0) {
                threads.emplace((uint64_t{thread} << 32) | stmt);
            }
            if (by_pair) {
                auto iter = fps.f_pairs.try_emplace(
                    fingerprints::pair_key(thread, opid),
                    static_cast<uint32_t>(fps.f_pairs.size() + 1));
                pairs.emplace((uint64_t{iter.first->second} << 32) | stmt);
            }
        }
    }

    if (by_opid) {
        index_fingerprints(fps, opids, fps.f_by_opid, "opid");
    }
    if (by_thread) {
        index_fingerprints(fps, threads, fps.f_by_thread, "thread");
    }
    if (by_pair) {
        index_fingerprints(fps, pairs, fps.f_by_pair, "thread/opid");
    }
    log_info(
        "fingerprints: %zu distinct sets, %zu messages read for IDs "
        "in %lld ms",
        fps.f_hashes.size(),
        read_messages,
        (long long) std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start)
            .count());
}

}  // namespace

static std::shared_ptr<const fingerprints>
get_fingerprints(fingerprint_group group)
{
    static std::optional<fingerprint_key> key;
    static std::shared_ptr<fingerprints> cached;

    auto& lss = lnav_data.ld_log_source;
    start_map();
    if (lnav_data.ld_flags.is_set<lnav_flags::headless>()) {
        // As in log_stack_frames: no main loop to map in slices.
        lnav::progress_tracker::instance().wait_for_completion(
            &lnav_data.ld_status_refresher);
        lnav::stmt_stats::step(std::chrono::steady_clock::time_point::max());
    } else if (stmt_map::is_behind(lss)) {
        // Only a slice: the rest counts once the main loop has mapped it.
        lnav::stmt_stats::step(std::chrono::steady_clock::now()
                               + std::chrono::milliseconds(100));
    }
    // As an all_logs scan does when it starts, since this may be read
    // without one.
    check_statements();
    auto current = current_fingerprint_key();
    if (!cached || !key || !(key.value() == current)) {
        cached = std::make_shared<fingerprints>();
        key = current;
    }
    build_fingerprints(*cached, group);
    return cached;
}

bool
fingerprint_lookup::is_busy(sqlite3_context* ctx) const
{
    if (this->fl_snapshot || !lnav::fail_when_busy()) {
        return false;
    }
    const auto busy_um = statements_busy(true);
    if (!busy_um) {
        return false;
    }
    to_sqlite(ctx, busy_um.value());
    return true;
}

string_fragment
fingerprint_lookup::for_opid(const string_key& opid)
{
    if (!this->fl_snapshot) {
        this->fl_snapshot = get_fingerprints(fingerprint_group::opid);
    }
    const auto& fps = *this->fl_snapshot;
    return fps.lookup(fps.f_by_opid, fingerprints::number(fps.f_opids, opid));
}

string_fragment
fingerprint_lookup::for_thread(const string_key& thread)
{
    if (!this->fl_snapshot) {
        this->fl_snapshot = get_fingerprints(fingerprint_group::thread);
    }
    const auto& fps = *this->fl_snapshot;
    return fps.lookup(fps.f_by_thread,
                      fingerprints::number(fps.f_threads, thread));
}

string_fragment
fingerprint_lookup::for_thread_opid(const string_key& thread,
                                    const string_key& opid)
{
    if (!this->fl_snapshot) {
        this->fl_snapshot = get_fingerprints(fingerprint_group::thread_opid);
    }
    const auto& fps = *this->fl_snapshot;
    const auto key
        = fingerprints::pair_key(fingerprints::number(fps.f_threads, thread),
                                 fingerprints::number(fps.f_opids, opid));
    auto iter = fps.f_pairs.find(key);
    return iter == fps.f_pairs.end() ? string_fragment::invalid()
                                     : fps.lookup(fps.f_by_pair, iter->second);
}

int
register_frame_rows(sqlite3* db)
{
    static vtab_module<tvt_no_update<log_stack_frame_rows>> FRAME_ROWS_MODULE;
    static auto frame_rows_help
        = help_text(log_stack_frame_rows::NAME,
                    "A table-valued function that lists the LOG view rows of "
                    "the messages with a stack frame in a file in their stack "
                    "trace, in order, for finding them in all_logs with "
                    "log_line IN (...).  A message is listed once for each "
                    "of the file's lines in its trace, however many of its "
                    "frames are at it, with that line in the line column; "
                    "filter with line = ... or line IN (...) for some of "
                    "them.  Until the background task that finds the frames "
                    "is done, only the messages looked at so far.")
              .sql_table_valued_function()
              .with_parameter({"src_path",
                               "The file under the source paths, as "
                               "log_stack_frames.src_path has it."})
              .with_result({"log_line",
                            "The row of a message with a frame in the file "
                            "in its stack trace."})
              .with_result({"line", "The line of the frame."})
              .with_result(
                  {"log_time_usecs", "The message's time, as all_logs has it."})
              .with_result({"log_thread_id",
                            "The message's thread ID, as all_logs has it."})
              .with_result({"log_opid",
                            "The message's operation ID, as all_logs has "
                            "it."})
              .with_tags({"text"})
              .with_example({
                  "To get the messages with a frame at a line of a file in "
                  "their stack trace",
                  "SELECT log_line, log_body FROM all_logs WHERE log_line IN "
                  "(SELECT log_line FROM "
                  "log_stack_frame_rows('/src/app/Foo.java') WHERE line = 83)",
              });

    auto rc = FRAME_ROWS_MODULE.create(db, log_stack_frame_rows::NAME);
    ensure(rc == SQLITE_OK);
    sqlite_function_help.emplace(log_stack_frame_rows::NAME, &frame_rows_help);
    frame_rows_help.index_tags();

    return rc;
}

}  // namespace lnav::stmt_stats
