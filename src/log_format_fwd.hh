/**
 * Copyright (c) 2020, Timothy Stack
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
 *
 * @file log_format_fwd.hh
 */

#ifndef lnav_log_format_fwd_hh
#define lnav_log_format_fwd_hh

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <sys/types.h>
#include <time.h>

#include "ArenaAlloc/arenaalloc.h"
#include "base/date_time_scanner.hh"
#include "base/file_range.hh"
#include "base/humanize.hh"
#include "base/intern_string.hh"
#include "base/lazy_vector.hh"
#include "base/log_level_enum.hh"
#include "base/map_util.hh"
#include "base/small_string_map.hh"
#include "base/string_attr_type.hh"
#include "base/time_util.hh"
#include "byte_array.hh"
#include "digestible/digestible.h"
#include "hyperloglog.hpp"
#include "log_level.hh"
#include "mapbox/variant.hpp"
#include "pcrepp/pcre2pp.hh"
#include "robin_hood/robin_hood.h"
#include "shared_buffer.hh"
#include "yajlpp/yajlpp.hh"

class log_format;

enum class timestamp_point_of_reference_t : uint8_t {
    end,
    start,
};

struct log_level_stats {
    uint32_t lls_error_count{0};
    uint32_t lls_warning_count{0};
    uint32_t lls_total_count{0};

    log_level_stats& operator|=(const log_level_stats& rhs);
    void update_msg_count(log_level_t lvl, int32_t amount = 1);
};

struct log_op_description {
    /**
     * Which of the format's description blocks matched.
     *
     * An index into log_format::lf_opid_description_def_vec, so it is bounded
     * by the number of blocks a format declares -- eight is the most any
     * shipped format has.  Narrow because one of these is held per operation,
     * and a big file has hundreds of thousands of them.
     */
    std::optional<uint16_t> lod_index;
    lnav::map::small<size_t, std::string> lod_elements;

    log_op_description& operator|=(const log_op_description& rhs);
};

struct opid_sub_time_range {
    string_fragment ostr_subid;
    time_range ostr_range;
    bool ostr_open{true};
    log_level_stats ostr_level_stats;
    std::string ostr_description;

    bool operator<(const opid_sub_time_range& rhs) const
    {
        return this->ostr_range < rhs.ostr_range;
    }
};

struct opid_time_range {
    time_range otr_range;
    log_level_stats otr_level_stats;
    log_op_description otr_description;
    /**
     * Empty unless the format declares an opid/subid, which only vmw_log and
     * esx_syslog_log do.  Lazy because one of these is held per operation and
     * a big file has hundreds of thousands of them, so the common case should
     * not carry a vector's worth of pointers to hold nothing.
     */
    lnav::lazy_vector<opid_sub_time_range> otr_sub_ops;

    void clear();

    void close_sub_ops(const string_fragment& subid);

    bool operator<(const opid_time_range& rhs) const
    {
        return this->otr_range < rhs.otr_range;
    }

    opid_time_range& operator|=(const opid_time_range& rhs);
};

using log_opid_map = robin_hood::
    unordered_map<string_key, opid_time_range, frag_hasher, frag_equal>;

using sub_opid_map = robin_hood::
    unordered_map<string_fragment, string_key, frag_hasher, frag_equal>;

/**
 * A correction to the times of the lines before one that shows the date
 * rolled over, for timestamps that leave out part of the date.
 *
 * @see log_format::check_for_new_year()
 */
struct time_rollover {
    int tr_off_year{0};
    int tr_off_month{0};
    int tr_off_day{0};
    int tr_off_hour{0};
    /**
     * The offset of the line whose time went backward.  The correction is for
     * that line and every one before it.
     */
    file_off_t tr_offset{0};

    /**
     * @param offset The adjustment that has been made to the given time, which
     * the correction is not for.
     * @return The given time with this correction applied.
     */
    std::chrono::microseconds apply(std::chrono::microseconds t,
                                    std::chrono::microseconds offset
                                    = std::chrono::microseconds::zero()) const;
};

/**
 * The latest times that the out-of-time-order messages of an ID are shown at.
 *
 * The time range kept for an opid or thread ID has the times in its messages.
 * A message that is out of order is moved to the time of the one before it
 * (see logline::set_time_skew()), which can be past the end of the range, so a
 * search for the ID's messages has to look until here as well.  The range
 * isn't extended instead since that would change the ID's duration.
 *
 * The keys are string_key hashes: there is no string to keep alive, and the
 * worst a collision can do is have a search cover more lines.
 */
struct skewed_id_times {
    robin_hood::unordered_map<uint32_t, std::chrono::microseconds> sit_ends;

    void add(uint32_t id_hash, std::chrono::microseconds us)
    {
        auto emplace_res = this->sit_ends.emplace(id_hash, us);
        if (!emplace_res.second && emplace_res.first->second < us) {
            emplace_res.first->second = us;
        }
    }

    std::optional<std::chrono::microseconds> end_for(const string_key& id) const
    {
        auto iter = this->sit_ends.find(id.hash());
        if (iter == this->sit_ends.end()) {
            return std::nullopt;
        }
        return iter->second;
    }

    void merge(const skewed_id_times& other)
    {
        for (const auto& pair : other.sit_ends) {
            this->add(pair.first, pair.second);
        }
    }

    void clear() { this->sit_ends.clear(); }
};

struct log_opid_state {
    log_opid_map los_opid_ranges;
    skewed_id_times los_skewed;
    sub_opid_map los_sub_in_use;

    /** Move the times of the operations, after the file's lines were. */
    void shift_times(std::chrono::microseconds delta);

    /** @see time_rollover::apply() */
    void roll_over_times(const time_rollover& rollover,
                         std::chrono::microseconds offset);

    log_opid_map::iterator insert_op(ArenaAlloc::Alloc<char>& alloc,
                                     const string_key& opid,
                                     const std::chrono::microseconds& us,
                                     timestamp_point_of_reference_t poref,
                                     std::chrono::microseconds duration
                                     = std::chrono::microseconds(0));

    opid_sub_time_range* sub_op_in_use(ArenaAlloc::Alloc<char>& alloc,
                                       log_opid_map::iterator& op_iter,
                                       const string_fragment& subid,
                                       const std::chrono::microseconds& us,
                                       log_level_t level);

    void clear()
    {
        this->los_opid_ranges.clear();
        this->los_skewed.clear();
        this->los_sub_in_use.clear();
    }
};

struct thread_id_time_range {
    time_range titr_range;
    log_level_stats titr_level_stats;

    void clear();

    bool operator<(const thread_id_time_range& rhs) const
    {
        return this->titr_range < rhs.titr_range;
    }

    thread_id_time_range& operator|=(const thread_id_time_range& rhs);
};

using log_thread_id_map = robin_hood::unordered_map<string_key,
                                                    thread_id_time_range,
                                                    frag_hasher,
                                                    frag_equal>;

struct log_thread_id_state {
    log_thread_id_map ltis_tid_ranges;
    skewed_id_times ltis_skewed;
    /**
     * The lines that have no thread ID.  They are counted here and moved into
     * ltis_tid_ranges by flush_no_tid() so the map is not searched for every
     * line.
     */
    std::optional<thread_id_time_range> ltis_no_tid;

    /** Move the times of the threads, after the file's lines were. */
    void shift_times(std::chrono::microseconds delta);

    /** @see time_rollover::apply() */
    void roll_over_times(const time_rollover& rollover,
                         std::chrono::microseconds offset);

    log_thread_id_map::iterator insert_tid(ArenaAlloc::Alloc<char>& alloc,
                                           const string_key& tid,
                                           const std::chrono::microseconds& us);

    void add_no_tid(std::chrono::microseconds us, log_level_t level)
    {
        if (this->ltis_no_tid) {
            this->ltis_no_tid->titr_range.extend_to(us);
        } else {
            this->ltis_no_tid = thread_id_time_range{time_range{us, us}};
        }
        this->ltis_no_tid->titr_level_stats.update_msg_count(level);
    }

    void flush_no_tid(ArenaAlloc::Alloc<char>& alloc);

    void clear()
    {
        this->ltis_tid_ranges.clear();
        this->ltis_skewed.clear();
        this->ltis_no_tid.reset();
    }
};

struct logline_value_stats {
    /** The compression factor for the t-digest. */
    static constexpr size_t TDIGEST_SIZE = 200;

    /** Stats that keep no t-digest, so they have no percentiles. */
    static logline_value_stats without_digest()
    {
        logline_value_stats retval;
        retval.lvs_keep_digest = false;
        return retval;
    }

    void merge(const logline_value_stats& other);

    void add_value(double value);

    // Feed a non-numeric cell into the per-column distinct-count
    // estimator.  Lazy-initializes `lvs_distinct` on first call so
    // numeric-only columns don't pay the ~4KB register-vector cost.
    void add_text(string_fragment sf);

    // HLL cardinality estimate for the column, or std::nullopt if no
    // text cells were ever fed in.
    std::optional<double> distinct_estimate() const;

    // Compact the t-digest's pending buffer into ordered centroids so
    // `lvs_tdigest->quantile(p)` returns accurate percentiles.  Call
    // once after the per-file scan completes; no-op for repeated
    // calls, and for a column that never took a number.
    void finalize();

    int64_t lvs_width{0};
    int64_t lvs_count{0};
    int64_t lvs_text_count{0};
    double lvs_total{0};
    double lvs_min_value{std::numeric_limits<double>::max()};
    double lvs_max_value{-std::numeric_limits<double>::max()};
    /**
     * Built on the first value that goes in, which only happens for numeric
     * fields.  Constructing one reserves a few thousand centroids, and a stats
     * object is made for every value of every format that is tried while a
     * file's format is being worked out, so the ones that will never hold a
     * number must not pay for it.
     */
    std::optional<digestible::tdigest<double>> lvs_tdigest;
    /** Whether lvs_tdigest is kept, see without_digest(). */
    bool lvs_keep_digest{true};
    // p=12 → ~4KB registers, ~1.6% standard error.  Right size for
    // typical metrics text columns (HTTP methods, status codes,
    // hostnames, op IDs all ≪ 2^52 — the post-XXH3 ceiling).
    std::optional<hll::HyperLogLog> lvs_distinct;
};

/**
 * The metrics seen in a file whose lines are each one sample of a metric:
 * the stats for each metric's values, in the order the metrics were first
 * seen.  The stats leave out the t-digest, since a file can have thousands
 * of metrics and a digest reserves about 13KB.
 *
 * A counter's samples are running totals, so what it keeps for one is the
 * change since the previous sample of the same metric: the stats are of the
 * changes.  The previous sample is the one before it in the file.  The
 * change on a given line is not kept, see logfile::metric_sample_as_shown().
 */
class metric_table {
public:
    /**
     * Adds the sample on the line at `line_index`.  Returns the change for a
     * counter, or nullopt for a gauge or for a counter's first sample.  The
     * unit is what the value is shown with, see
     * logline_value_meta::to_humanized_value(), which sets how wide the
     * metric's column is.
     */
    std::optional<double> add_sample(intern_string_t name,
                                     double value,
                                     bool counter,
                                     size_t line_index,
                                     std::chrono::microseconds time,
                                     string_fragment unit_suffix,
                                     double unit_divisor);

    /**
     * Takes in what a later pass over the same file saw.  `other` must
     * have been filled in with this table as its prior.
     */
    void merge(const metric_table& other);

    void clear();

    /**
     * Sets the table of the passes before this one, which is where the
     * previous sample of a counter is found when this pass hasn't seen one.
     */
    void set_prior(const metric_table* prior) { this->mt_prior = prior; }

    /**
     * Undoes the samples on lines from `line_count` on, which are being
     * dropped from the index.  Only the last sample added can be undone,
     * which covers a line dropped right after it was scanned.
     */
    void drop_samples_from(size_t line_count);

    /**
     * Gives the sample on the line at `line_index`, if it is the last one
     * added, the time the line ended up with, which differs from the scanned
     * one when the line was out of order.
     */
    void retime_sample(size_t line_index, std::chrono::microseconds time);

    /**
     * Notes that lines were dropped from the front, which can leave a
     * counter's earliest remaining sample without a change.
     */
    void discard_front_lines();

    bool empty() const { return this->mt_names.empty(); }

    /** The metrics, in the order they were first seen. */
    const std::vector<intern_string_t>& get_names() const
    {
        return this->mt_names;
    }

    std::optional<size_t> slot_for(intern_string_t name) const;

    const logline_value_stats* stats_for(intern_string_t name) const;

    const logline_value_stats& stats_at(size_t slot) const
    {
        return this->mt_slot_info[slot].si_stats;
    }

    bool is_counter(intern_string_t name) const;

    /** The times of the first and last samples of a metric. */
    struct time_range {
        std::chrono::microseconds tr_first;
        std::chrono::microseconds tr_last;
    };

    /** In the times the samples were added with, see logfile::metric_times(). */
    std::optional<time_range> time_range_for(intern_string_t name) const;

    /** Move the times of the samples, after the file's lines were. */
    void shift_times(std::chrono::microseconds delta);

    /**
     * Changes whenever the table does, so what is worked out from it can be
     * kept until then.
     */
    size_t get_generation() const { return this->mt_generation; }

private:
    struct slot_info {
        logline_value_stats si_stats{logline_value_stats::without_digest()};
        bool si_counter{false};
        /** The last sample, for working out a counter's next change. */
        std::optional<double> si_last;
        /** When the metric was first and last sampled. */
        std::optional<time_range> si_times;
    };

    size_t insert_slot(intern_string_t name);

    /** The slot as it was before the last sample, to undo that sample. */
    struct last_sample {
        size_t ls_line;
        size_t ls_slot;
        bool ls_new_slot;
        slot_info ls_before;
    };

    std::vector<intern_string_t> mt_names;
    std::vector<slot_info> mt_slot_info;
    robin_hood::unordered_map<intern_string_t,
                              size_t,
                              intern_hasher,
                              std::equal_to<intern_string_t>>
        mt_slots;
    std::optional<last_sample> mt_last_sample;
    const metric_table* mt_prior{nullptr};
    size_t mt_generation{0};
};

struct pattern_for_lines {
    pattern_for_lines(uint32_t pfl_line, uint32_t pfl_pat_index);

    uint32_t pfl_line;
    int pfl_pat_index;
    uint32_t pfl_timestamp_flags{0};
};

struct pattern_locks {
    std::vector<pattern_for_lines> pl_lines;

    bool empty() const { return this->pl_lines.empty(); }

    int pattern_index_for_line(uint64_t line_number) const;

    std::optional<pattern_for_lines> get_pattern_for_line(
        uint64_t line_number) const;

    int last_pattern_index() const
    {
        if (this->pl_lines.empty()) {
            return -1;
        }

        return this->pl_lines.back().pfl_pat_index;
    }
};

/**
 * Scratch a format subclass discovers from the file it is reading -- header
 * column names, field definitions, and the like.
 *
 * A format only needs one of these while it is a *candidate*.  Detection runs
 * every open file against the same shared root format objects, so a root must
 * not be written to on behalf of one particular file; it writes here instead.
 * A specialized copy is already private to its file and writes to itself.
 *
 * When a candidate wins, log_format::adopt_scan_state() moves what was
 * discovered here onto the specialized copy that ends up doing the reading.
 */
struct format_scan_state {
    virtual ~format_scan_state() = default;
};

/**
 * A metric sample a format found while scanning a line, for the file's
 * metric cache (see metric_cache).
 */
struct scanned_metric_sample {
    /** A cell that is empty or has no number. */
    struct null_value {};
    /**
     * The scan could not work out the line's samples, though annotate() may
     * find some, so the line has to be read.
     */
    struct unknown_value {};
    struct float_value {
        double fv_value{0.0};
        /** The unit suffix a humanized cell was written with, e.g. "B". */
        intern_string_t fv_unit_suffix;
    };
    using value_t = mapbox::util::variant<null_value,
                                          unknown_value,
                                          int64_t,
                                          float_value,
                                          std::string>;

    /** The line's position in the file's index. */
    size_t sms_line{0};
    union {
        /** The column, for a format whose metrics are columns. */
        size_t sms_column{0};
        /** The metric, for a format whose metrics are not columns. */
        intern_string_t sms_name;
    };
    value_t sms_value;

    bool is_unknown() const { return this->sms_value.is<unknown_value>(); }
};

struct scan_batch_context {
    ArenaAlloc::Alloc<char>& sbc_allocator;
    pattern_locks& sbc_pattern_locks;
    /**
     * The scanner the formats parse timestamps with.  It belongs to whoever
     * built this context -- the file being indexed, or a scratch instance
     * while a format is still being worked out -- so that a format object is
     * never written to on behalf of one particular file.
     */
    date_time_scanner& sbc_time_scanner;
    /**
     * The format this context is currently set up for.  A format reseeds when
     * it sees this is not itself, which is what keeps the candidates in a
     * detection pass from inheriting each other's settings, format lock, or
     * discovered state.
     */
    const log_format* sbc_format_owner{nullptr};
    /** @see format_scan_state -- null for formats that discover nothing. */
    std::unique_ptr<format_scan_state> sbc_format_state;
    /**
     * The base time the file's timestamps are relative to, for the formats
     * whose timestamps leave out the date.  It is carried here rather than set
     * on the format so that a candidate being tried out does not write one
     * file's base time into an object every other file also scans with.
     */
    std::optional<std::chrono::microseconds> sbc_base_time;
    tm sbc_base_tm{};
    /**
     * The timestamp flags a candidate accumulates while it is being tried
     * out.  A specialized format keeps its own; a root cannot, since every
     * file is probed against the same one.
     */
    uint32_t sbc_timestamp_flags{0};
    std::vector<logline_value_stats> sbc_value_stats;
    /** @see metric_table -- empty unless the format declares a metric. */
    metric_table sbc_metrics;
    /**
     * The samples on the lines scanned with this context, in line order,
     * from formats whose scans_metric_samples() is true.
     */
    std::vector<scanned_metric_sample> sbc_metric_samples;

    /** Drops the samples of the lines from `line_count` on. */
    void drop_metric_samples_from(size_t line_count)
    {
        while (!this->sbc_metric_samples.empty()
               && this->sbc_metric_samples.back().sms_line >= line_count)
        {
            this->sbc_metric_samples.pop_back();
        }
    }
    std::vector<time_rollover> sbc_time_rollovers;
    /**
     * The adjustment made to the times of the file's lines.  The line being
     * scanned, and everything collected in this context, has the times in the
     * file; logfile::process_prefix() adjusts the line after the scan.  Only a
     * scan that changes the time of an earlier line needs this.
     */
    std::chrono::microseconds sbc_time_offset{0};
    log_opid_state sbc_opids;
    log_thread_id_state sbc_tids;
    /**
     * The thread id and opid the format's scan settled on for the line it
     * just matched (the opid it filed the line under in sbc_opids, after any
     * synthesized one replaced the line's own), for the file's per-line cache
     * (logfile::line_ids).  Only formats that fill them in set
     * sbc_line_ids_set; logfile::process_prefix() clears it before the scan.
     * The keys only need to last until the scan returns.
     */
    bool sbc_line_ids_set{false};
    std::optional<string_key> sbc_line_tid;
    std::optional<string_key> sbc_line_opid;
    lnav::small_string_map sbc_level_cache;

    /** Fills in the line's ids for the per-line cache (nullopt for none). */
    void set_line_ids(std::optional<string_key> tid,
                      std::optional<string_key> opid)
    {
        this->sbc_line_ids_set = true;
        this->sbc_line_tid = tid;
        this->sbc_line_opid = opid;
    }

    /**
     * Configure this context for the given format, if it is not already.
     * Call at the top of scan(); the reseed is what keeps a scratch context
     * usable for one candidate format after another.
     */
    void seed_for(const log_format* format);

    /** The scratch the given format made, which it is on the format to know. */
    template<typename T>
    T& format_state()
    {
        return *static_cast<T*>(this->sbc_format_state.get());
    }
};

struct log_format_file_state {
    const std::vector<logline_value_stats>& lffs_value_stats;
    const pattern_locks& lffs_pattern_locks;
    /** @see logfile::get_time_scanner() */
    date_time_scanner& lffs_time_scanner;
};

extern const string_attr_type<void> L_PREFIX;
extern const string_attr_type<void> L_TIMESTAMP;
extern const string_attr_type<void> L_LEVEL;
extern const string_attr_type<std::shared_ptr<logfile>> L_FILE;
extern const string_attr_type<bookmark_metadata*> L_PARTITION;
extern const string_attr_type<void> L_OPID;
extern const string_attr_type<bookmark_metadata*> L_META;
// Source file of a metric column.  Spans the rendered `name=value`
// region of one metric column in a composed metric line; the overlay
// resolves the file name on demand rather than allocating a string
// per cell.
extern const string_attr_type<logfile*> L_METRIC_SOURCE;

/**
 * Metadata for a single line in a log file.
 */
class logline {
public:
    /**
     * Construct a logline object with the given values.
     *
     * @param off The offset of the line in the file.
     * @param t The timestamp for the line.
     * @param millis The millisecond timestamp for the line.
     * @param l The logging level.
     */
    logline(file_off_t off, std::chrono::microseconds t, log_level_t lev)
        : ll_time(t), ll_offset(off), ll_sub_line(false),
          ll_far_sub_line(false), ll_valid_utf(1), ll_has_ansi(false),
          ll_ignore(false), ll_continued(false), ll_time_skew(false),
          ll_mark(false), ll_meta_mark(0), ll_expr_mark(0), ll_level(lev),
          ll_filter_bits(0)
    {
    }

    logline(logline&&) = default;
    logline& operator=(logline&&) = default;

    /** The largest offset a line can start at, so files up to 4 TiB. */
    static constexpr file_off_t MAX_OFFSET = (file_off_t{1} << 42) - 1;

    /** @return The offset of the line in the file. */
    file_off_t get_offset() const { return this->ll_offset; }

    /**
     * A sub-line at or past this index in its message is marked "far", so a
     * search back for the message's first line can skip this many lines at
     * a time from it (see logfile::line_base()).
     */
    static constexpr size_t SUB_LINE_STRIDE = 64;

    /**
     * True if this is one of the extra lines a message was rendered into
     * (a JSON or tabular message), which share the first line's offset.
     */
    bool is_sub_line() const { return this->ll_sub_line; }

    /** True if this sub-line's index is at least SUB_LINE_STRIDE. */
    bool is_far_sub_line() const { return this->ll_far_sub_line; }

    /** Sets which of its message's rendered lines this is, 0 for the first. */
    logline& set_sub_line(size_t index)
    {
        this->ll_sub_line = index > 0;
        this->ll_far_sub_line = index >= SUB_LINE_STRIDE;
        return *this;
    }

    template<typename S = std::chrono::microseconds>
    S get_time() const
    {
        return std::chrono::duration_cast<S>(this->ll_time);
    }

    template<typename S>
    S get_subsecond_time() const
    {
        static constexpr auto ONE_SEC = std::chrono::seconds(1);

        return std::chrono::duration_cast<S>(this->ll_time % ONE_SEC);
    }

    void to_exttm(struct exttm& tm_out) const
    {
        const auto secs = static_cast<time_t>(
            this->get_time<std::chrono::seconds>().count());

        gmtime_r(&secs, &tm_out.et_tm);
        tm_out.et_nsec
            = this->get_subsecond_time<std::chrono::nanoseconds>().count();
    }

    template<typename T>
    void set_time(T t)
    {
        this->ll_time
            = std::chrono::duration_cast<std::chrono::microseconds>(t);
    }

    timeval get_timeval() const
    {
        return timeval{
            static_cast<decltype(timeval::tv_sec)>(
                this->get_time<std::chrono::seconds>().count()),
            static_cast<decltype(timeval::tv_usec)>(
                this->get_subsecond_time<std::chrono::microseconds>().count()),
        };
    }

    void set_time(const timeval& tv) { this->ll_time = to_us(tv); }

    template<typename T>
    void set_subsecond_time(T sub)
    {
        this->ll_time
            += std::chrono::duration_cast<std::chrono::microseconds>(sub);
    }

    logline& set_ignore(bool val)
    {
        this->ll_ignore = val;
        return *this;
    }

    bool is_ignored() const { return this->ll_ignore; }

    logline& set_mark(bool val)
    {
        this->ll_mark = val;
        return *this;
    }

    bool is_marked() const { return this->ll_mark; }

    logline& set_meta_mark(bool val)
    {
        this->ll_meta_mark = val;
        return *this;
    }

    bool is_meta_marked() const { return this->ll_meta_mark; }

    logline& set_expr_mark(bool val)
    {
        this->ll_expr_mark = val;
        return *this;
    }

    bool is_expr_marked() const { return this->ll_expr_mark; }

    logline& set_time_skew(bool val)
    {
        this->ll_time_skew = val;
        return *this;
    }

    bool is_time_skewed() const { return this->ll_time_skew; }

    logline& set_valid_utf(bool v)
    {
        this->ll_valid_utf = v;
        return *this;
    }

    bool is_valid_utf() const { return this->ll_valid_utf; }

    logline& set_has_ansi(bool v)
    {
        this->ll_has_ansi = v;
        return *this;
    }

    bool has_ansi() const { return this->ll_has_ansi; }

    /** @param l The logging level. */
    void set_level(log_level_t l) { this->ll_level = l; };

    log_level_t get_msg_level() const { return log_level_t{this->ll_level}; }

    const string_fragment& get_level_name() const
    {
        return level_names[this->ll_level];
    }

    bool is_message() const
    {
        return !this->ll_ignore && !this->ll_continued
            && !this->ll_sub_line && this->ll_level != LEVEL_HEADER;
    }

    logline& set_continued(bool val)
    {
        this->ll_continued = val;
        return *this;
    }

    bool is_continued() const { return this->ll_continued; }

    /**
     * The number of filters, by index, whose results for this line are kept
     * here; logfile_filter_state keeps the rest.
     */
    static constexpr size_t FILTER_BITS = 8;

    /** Bit N is set if filter N matched this line's message. */
    uint8_t get_filter_bits() const { return this->ll_filter_bits; }

    void set_filter_bit(size_t index, bool val)
    {
        const auto mask = uint8_t(1U << index);
        if (val) {
            this->ll_filter_bits |= mask;
        } else {
            this->ll_filter_bits &= ~mask;
        }
    }

    void keep_filter_bits(uint8_t mask) { this->ll_filter_bits &= mask; }

    /**
     * Compare loglines based on their timestamp.
     */
    bool operator<(const logline& rhs) const
    {
        return (this->ll_time < rhs.ll_time)
            || (this->ll_time == rhs.ll_time && this->ll_offset < rhs.ll_offset);
    }

    bool operator<(const std::chrono::microseconds& rhs) const
    {
        return this->ll_time < rhs;
    }

    bool operator<=(const std::chrono::microseconds& rhs) const
    {
        return this->ll_time <= rhs;
    }

    bool operator<(const timeval& rhs) const
    {
        return this->get_timeval() < rhs;
    }

    bool operator<=(const timeval& rhs) const
    {
        return this->get_timeval() <= rhs;
    }

    logline clone() const { return *this; }

    void replace(const logline& ll) { *this = ll; }

private:
    logline(const logline&) = default;
    logline& operator=(const logline&) = default;

    std::chrono::microseconds ll_time;
    uint64_t ll_offset : 42;
    uint8_t ll_sub_line : 1;
    uint8_t ll_far_sub_line : 1;
    uint8_t ll_valid_utf : 1;
    uint8_t ll_has_ansi : 1;
    uint8_t ll_ignore : 1;
    uint8_t ll_continued : 1;
    uint8_t ll_time_skew : 1;
    uint8_t ll_mark : 1;
    uint8_t ll_meta_mark : 1;
    uint8_t ll_expr_mark : 1;
    uint8_t ll_level : 4;
    uint8_t ll_filter_bits : FILTER_BITS;
};

/**
 * Whether [line] is a sample in a metrics log at the same time as [prev], the
 * line before it in the same file.  The LOG view folds those samples into one
 * row, so the thread tables count them as one message, as all_logs does.
 */
inline bool
is_metric_sibling(const logline& prev, const logline& line)
{
    return !prev.is_ignored() && !prev.is_continued()
        && prev.get_time<>() == line.get_time<>();
}

static_assert(LEVEL__MAX <= 16, "log_level_t must fit in logline::ll_level");

static_assert(sizeof(logline) == 16);

struct format_tag_def {
    explicit format_tag_def(std::string name) : ftd_name(std::move(name)) {}

    struct path_restriction {
        std::string p_glob;

        bool matches(const char* fn) const;
    };

    std::string ftd_name;
    std::string ftd_description;
    std::vector<path_restriction> ftd_paths;
    factory_container<lnav::pcre2pp::code, int>::with_default_args<PCRE2_DOTALL>
        ftd_pattern;
    log_level_t ftd_level{LEVEL_UNKNOWN};
};

struct format_partition_def {
    explicit format_partition_def(std::string name) : fpd_name(std::move(name))
    {
    }

    struct path_restriction {
        std::string p_glob;

        bool matches(const char* fn) const;
    };

    std::string fpd_name;
    std::string fpd_description;
    std::vector<path_restriction> fpd_paths;
    factory_container<lnav::pcre2pp::code, int>::with_default_args<PCRE2_DOTALL>
        fpd_pattern;
    log_level_t fpd_level{LEVEL_UNKNOWN};
};

struct subline_options {
    friend bool operator==(const subline_options& lhs,
                           const subline_options& rhs)
    {
        return lhs.full_message == rhs.full_message
            && lhs.hash_hack == rhs.hash_hack
            && lhs.scrub_invalid_utf8 == rhs.scrub_invalid_utf8
            && lhs.erase_ansi == rhs.erase_ansi;
    }

    friend bool operator!=(const subline_options& lhs,
                           const subline_options& rhs)
    {
        return !(lhs == rhs);
    }

    bool full_message{false};
    bool hash_hack{false};
    bool scrub_invalid_utf8{true};
    /**
     * Take the ANSI escapes out of the rendering, moving the attrs and the
     * values' origins along with the text.
     */
    bool erase_ansi{false};
};

enum class value_kind_t : int {
    VALUE_UNKNOWN = -1,
    VALUE_NULL,
    VALUE_TEXT,
    VALUE_INTEGER,
    VALUE_FLOAT,
    VALUE_BOOLEAN,
    VALUE_JSON,
    VALUE_STRUCT,
    VALUE_QUOTED,
    VALUE_W3C_QUOTED,
    VALUE_TIMESTAMP,
    VALUE_XML,
    VALUE_ANY,

    VALUE__MAX
};

enum class scale_op_t {
    SO_IDENTITY,
    SO_MULTIPLY,
    SO_DIVIDE
};

struct scaling_factor {
    template<typename T>
    void scale(T& val) const
    {
        switch (this->sf_op) {
            case scale_op_t::SO_IDENTITY:
                break;
            case scale_op_t::SO_DIVIDE:
                val = val / (T) this->sf_value;
                break;
            case scale_op_t::SO_MULTIPLY:
                val = val * (T) this->sf_value;
                break;
        }
    }

    scale_op_t sf_op{scale_op_t::SO_IDENTITY};
    double sf_value{1};
};

enum class chart_type_t {
    none,
    hist,
    spectro,
};

struct logline_value_meta {
    struct internal_column {
        bool operator==(const internal_column&) const { return true; }
    };
    struct external_column {
        bool operator==(const external_column&) const { return true; }
    };
    struct table_column {
        size_t value;

        bool operator==(const table_column& rhs) const
        {
            return this->value == rhs.value;
        }
    };

    using column_t
        = mapbox::util::variant<internal_column, external_column, table_column>;

    logline_value_meta(intern_string_t name,
                       value_kind_t kind,
                       column_t col = external_column{},
                       const std::optional<log_format*>& format = std::nullopt)
        : lvm_name(name), lvm_kind(kind), lvm_column(col), lvm_format(format)
    {
    }

    bool is_hidden() const
    {
        if (this->lvm_user_hidden) {
            return this->lvm_user_hidden.value();
        }
        return this->lvm_hidden;
    }

    bool is_numeric() const;

    logline_value_meta& with_struct_name(intern_string_t name)
    {
        this->lvm_struct_name = name;
        return *this;
    }

    chart_type_t to_chart_type() const;

    std::string to_humanized_value(int64_t i) const;

    std::string to_humanized_value(
        double d, humanize::alignment align = humanize::alignment::none) const;

    intern_string_t lvm_name;
    value_kind_t lvm_kind;
    column_t lvm_column{external_column{}};
    std::optional<size_t> lvm_values_index;
    bool lvm_identifier{false};
    bool lvm_foreign_key{false};
    bool lvm_hidden{false};
    std::optional<bool> lvm_user_hidden;
    intern_string_t lvm_struct_name;
    std::optional<log_format*> lvm_format;
    // Display suffix for humanized rendering (e.g. "B" for bytes,
    // "s" for seconds, "Hz" for frequency).  Empty ⇒ no
    // humanization, rendering passes the raw numeric value through.
    // Render sites that want humanization call
    // `humanize::format(value / lvm_unit_divisor, lvm_unit_suffix, ...)`.
    intern_string_t lvm_unit_suffix;
    // Divisor applied to the raw numeric value to normalize it to the
    // base unit implied by the suffix.  For example, a field that
    // stores milliseconds with `suffix: "s"` carries `divisor: 1000`
    // so rendering divides by 1000 before humanizing.
    double lvm_unit_divisor{1.0};
};

class logline_value {
public:
    logline_value(logline_value_meta lvm) : lv_meta(std::move(lvm))
    {
        this->lv_meta.lvm_kind = value_kind_t::VALUE_NULL;
    }

    logline_value(logline_value_meta lvm, bool b)
        : lv_meta(std::move(lvm)), lv_value((int64_t) (b ? 1 : 0))
    {
        this->lv_meta.lvm_kind = value_kind_t::VALUE_BOOLEAN;
    }

    logline_value(logline_value_meta lvm, int64_t i)
        : lv_meta(std::move(lvm)), lv_value(i)
    {
        this->lv_meta.lvm_kind = value_kind_t::VALUE_INTEGER;
    }

    logline_value(logline_value_meta lvm, double i)
        : lv_meta(std::move(lvm)), lv_value(i)
    {
        this->lv_meta.lvm_kind = value_kind_t::VALUE_FLOAT;
    }

    logline_value(logline_value_meta lvm, string_fragment frag)
        : lv_meta(std::move(lvm)), lv_frag(frag)
    {
    }

    logline_value(logline_value_meta lvm, const intern_string_t val)
        : lv_meta(std::move(lvm)),
          lv_permanent_frag(val.empty() ? permanent_fragment{}
                                        : val.unwrap()->to_permanent_fragment())
    {
    }

    logline_value(logline_value_meta lvm, permanent_fragment pf)
        : lv_meta(std::move(lvm)), lv_permanent_frag(pf)
    {
    }

    logline_value(logline_value_meta lvm, std::string val)
        : lv_meta(std::move(lvm)), lv_str(std::move(val))
    {
    }

    logline_value(logline_value_meta lvm,
                  shared_buffer_ref& sbr,
                  line_range origin);

    void apply_scaling(const scaling_factor* sf);

    std::string to_string() const;

    std::string to_humanized_string() const;

    string_fragment to_string_fragment(ArenaAlloc::Alloc<char>& alloc) const;

    const char* text_value() const;

    /**
     * Whether the text lasts as long as lnav does (lv_permanent_frag), so
     * SQLite can take it without a copy (SQLITE_STATIC).
     */
    bool has_permanent_text() const
    {
        return !this->lv_str && this->lv_frag.empty()
            && !this->lv_permanent_frag.pf_frag.empty();
    }

    size_t text_length() const;

    string_fragment text_value_fragment() const;

    line_range origin_in_full_msg(const char* msg, ssize_t len) const;

    logline_value_meta lv_meta;
    union value_u {
        int64_t i;
        double d;

        value_u() : i(0) {}
        value_u(int64_t i) : i(i) {}
        value_u(double d) : d(d) {}
    } lv_value;
    std::optional<std::string> lv_str;
    string_fragment lv_frag;
    int lv_sub_offset{0};
    /**
     * Text that lasts as long as lnav (an interned string, the statement
     * map's), used when there's no lv_str or lv_frag.
     */
    permanent_fragment lv_permanent_frag;
    line_range lv_origin;
    bool lv_highlighted{false};
};

struct logline_value_vector {
    enum class opid_provenance : uint8_t {
        none,
        file,
        user,
    };

    void clear();

    logline_value_vector() = default;

    logline_value_vector(const logline_value_vector& other);

    logline_value_vector& operator=(const logline_value_vector& other);

    void shift_origins_by(const line_range& cover, int32_t amount);

    ArenaAlloc::Alloc<char> lvv_allocator{8 * 1024};
    shared_buffer_ref lvv_sbr;
    std::vector<logline_value> lvv_values;
    std::optional<string_fragment> lvv_time_value;
    std::optional<exttm> lvv_time_exttm;
    std::optional<string_fragment> lvv_opid_value;
    opid_provenance lvv_opid_provenance{opid_provenance::none};
    std::optional<string_fragment> lvv_thread_id_value;
    std::optional<string_fragment> lvv_src_file_value;
    std::optional<string_fragment> lvv_src_line_value;
    std::optional<std::chrono::microseconds> lvv_duration_value;
};

struct log_format_scan_match {
    uint32_t sm_quality{0};
    uint32_t sm_strikes{0};
    uint32_t sm_precision{0};

    // Higher quality wins, then higher precision, then fewer strikes.
    bool is_better_than(const log_format_scan_match& other) const
    {
        if (this->sm_quality != other.sm_quality) {
            return this->sm_quality > other.sm_quality;
        }
        if (this->sm_precision != other.sm_precision) {
            return this->sm_precision > other.sm_precision;
        }
        return this->sm_strikes < other.sm_strikes;
    }

    // Take the best of each field independently.
    void merge_best(const log_format_scan_match& other)
    {
        if (other.sm_quality > this->sm_quality) {
            this->sm_quality = other.sm_quality;
        }
        if (other.sm_precision > this->sm_precision) {
            this->sm_precision = other.sm_precision;
        }
        if (other.sm_strikes < this->sm_strikes) {
            this->sm_strikes = other.sm_strikes;
        }
    }
};

#endif
