/**
 * Copyright (c) 2007-2012, Timothy Stack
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
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "log_vtab_impl.hh"

#include "all_logs_vtab.hh"
#include "base/ansi_scrubber.hh"
#include "base/error_type.hh"
#include "base/intern_string.hh"
#include "base/itertools.hh"
#include "base/lnav_log.hh"
#include "base/string_util.hh"
#include "bookmarks.json.hh"
#include "config.h"
#include "fmt/ranges.h"
#include "lnav_util.hh"
#include "logfile_sub_source.hh"
#include "logline_window.hh"
#include "pcrepp/wildcards.hh"
#include "sql_util.hh"
#include "vtab_module.hh"
#include "vtab_module_json.hh"
#include "yajlpp/json_op.hh"
#include "yajlpp/yajlpp_def.hh"

// #define DEBUG_INDEXING 1

using namespace lnav::roles::literals;

static auto intern_lifetime = intern_string::get_table_lifetime();

static log_cursor_summary log_cursor_latest;

thread_local _log_vtab_data log_vtab_data;

void
log_vtab_set_progress_line(vis_line_t vl)
{
    log_cursor_latest.lcs_curr_line = vl;
}

const std::unordered_set<string_fragment, frag_hasher>
    log_vtab_impl::RESERVED_COLUMNS = {
        "log_line"_frag,
        "log_time"_frag,
        "log_level"_frag,
        "log_part"_frag,
        "log_actual_time"_frag,
        "log_idle_msecs"_frag,
        "log_mark"_frag,
        "log_sticky_mark"_frag,
        "log_comment"_frag,
        "log_tags"_frag,
        "log_user_tags"_frag,
        "log_annotations"_frag,
        "log_filters"_frag,
        "log_opid"_frag,
        "log_user_opid"_frag,
        "log_opid_definition"_frag,
        "log_format"_frag,
        "log_format_regex"_frag,
        "log_time_msecs"_frag,
        "log_path"_frag,
        "log_unique_path"_frag,
        "log_text"_frag,
        "log_body"_frag,
        "log_raw_text"_frag,
        "log_line_hash"_frag,
        "log_line_link"_frag,
        "log_src_file"_frag,
        "log_src_line"_frag,
        "log_thread_id"_frag,
        "log_duration"_frag,
        "log_named_searches"_frag,
        "log_msg_line_count"_frag,
        "log_time_usecs"_frag,
        "log_file_line"_frag,
        "log_file_line_count"_frag,
        // A format's table has the statement columns (log_stmt_columns).
        "log_stmt_format"_frag,
        "log_stmt_schema"_frag,
        "log_stmt_values"_frag,
        "log_stmt_src"_frag,
};

static const char* const LOG_COLUMNS = R"(  (
  log_line        INTEGER,                         -- The line number for the log message
  log_time        DATETIME,                        -- The adjusted timestamp for the log message
  log_level       TEXT     COLLATE loglevel,       -- The log message level
  -- BEGIN Format-specific fields:
)";

static const char* const LOG_FOOTER_COLUMNS = R"(
  -- END Format-specific fields
  log_part         TEXT     COLLATE naturalnocase,    -- The partition the message is in
  log_actual_time  DATETIME HIDDEN,                   -- The timestamp from the original log file for this message
  log_idle_msecs   INTEGER,                           -- The difference in time between this messages and the previous
  log_mark         BOOLEAN,                           -- True if the log message was marked
  log_sticky_mark  BOOLEAN HIDDEN,                    -- True if the log message is a sticky header
  log_comment      TEXT,                              -- The comment for this message
  log_tags         TEXT,                              -- A JSON list of tags for this message
  log_user_tags    TEXT HIDDEN,                       -- A JSON list of the tags added by the user
  log_annotations  TEXT,                              -- A JSON object of annotations for this messages
  log_filters      TEXT,                              -- A JSON list of filter IDs that matched this message
  log_opid         TEXT HIDDEN,                       -- The message's OPID from the log message or user
  log_user_opid    TEXT HIDDEN,                       -- The message's OPID as set by the user
  log_opid_definition TEXT HIDDEN,                    -- The matching OPID description definition
  log_format       TEXT HIDDEN,                       -- The name of the log file format
  log_format_regex TEXT HIDDEN,                       -- The name of the regex used to parse this log message
  log_time_msecs   INTEGER HIDDEN,                    -- The adjusted timestamp for the log message as the number of milliseconds from the epoch
  log_path         TEXT HIDDEN COLLATE naturalnocase, -- The path to the log file this message is from
  log_unique_path  TEXT HIDDEN COLLATE naturalnocase, -- The unique portion of the path this message is from
  log_text         TEXT HIDDEN,                       -- The full text of the log message
  log_body         TEXT HIDDEN,                       -- The body of the log message
  log_raw_text     TEXT HIDDEN,                       -- The raw text from the log file
  log_line_hash    TEXT HIDDEN,                       -- A hash of the first line of the log message
  log_line_link    TEXT HIDDEN,                       -- The permalink for the log message
  log_src_file     TEXT HIDDEN,                       -- The source file the log message came from
  log_src_line     TEXT HIDDEN,                       -- The source line the log message came from
  log_thread_id    TEXT HIDDEN,                       -- The ID of the thread that generated this message
  log_duration     REAL HIDDEN,                       -- The duration associated with this log message
  log_named_searches TEXT HIDDEN,                     -- A JSON list of the named searches that matched this message
  log_msg_line_count INTEGER HIDDEN,                  -- The number of lines in the log message
  log_time_usecs   INTEGER HIDDEN,                    -- The adjusted timestamp for the log message as the number of microseconds from the epoch
  log_file_line    INTEGER HIDDEN,                    -- The line in the log file where the message starts, counting from one
  log_file_line_count INTEGER HIDDEN                  -- The number of lines the message takes up in the log file
)";

enum class log_footer_columns : uint32_t {
    partition,
    actual_time,
    idle_msecs,
    mark,
    sticky_mark,
    comment,
    tags,
    user_tags,
    annotations,
    filters,
    opid,
    user_opid,
    opid_definition,
    format,
    format_regex,
    time_msecs,
    path,
    unique_path,
    text,
    body,
    raw_text,
    line_hash,
    line_link,
    src_file,
    src_line,
    thread_id,
    duration,
    named_searches,
    msg_line_count,
    time_usecs,
    file_line,
    file_line_count,
};

static const string_fragment log_footer_column_names[] = {
    "log_partition"_frag,
    "log_actual_time"_frag,
    "log_idle_msecs"_frag,
    "log_mark"_frag,
    "log_sticky_mark"_frag,
    "log_comment"_frag,
    "log_tags"_frag,
    "log_user_tags"_frag,
    "log_annotations"_frag,
    "log_filters"_frag,
    "log_opid"_frag,
    "log_user_opid"_frag,
    "log_opid_definition"_frag,
    "log_format"_frag,
    "log_format_regex"_frag,
    "log_time_msecs"_frag,
    "log_path"_frag,
    "log_unique_path"_frag,
    "log_text"_frag,
    "log_body"_frag,
    "log_raw_text"_frag,
    "log_line_hash"_frag,
    "log_line_link"_frag,
    "log_src_file"_frag,
    "log_src_line"_frag,
    "log_thread_id"_frag,
    "log_duration"_frag,
    "log_named_searches"_frag,
    "log_msg_line_count"_frag,
    "log_time_usecs"_frag,
    "log_file_line"_frag,
    "log_file_line_count"_frag,
};

static_assert(std::size(log_footer_column_names)
              == static_cast<size_t>(log_footer_columns::file_line_count) + 1);

void
log_vtab_impl::init()
{
    std::vector<vtab_column> cols;
    this->get_columns(cols);
    this->vi_column_count = cols.size();
    for (const auto& col : cols) {
        this->vi_column_names.emplace_back(col.vc_name);
    }
}

std::string
log_vtab_impl::get_table_statement()
{
    std::vector<vtab_column> cols;
    std::ostringstream oss;
    size_t max_name_len = 15;

    for (const auto& line :
         string_fragment::from_str(this->vi_description).split_lines())
    {
        auto trimmed = line.trim();
        if (trimmed.empty()) {
            continue;
        }
        oss << "-- " << trimmed << "\n";
    }
    oss << "CREATE TABLE lnav_db." << this->get_name().to_string()
        << LOG_COLUMNS;
    this->get_columns(cols);
    for (const auto& col : cols) {
        max_name_len = std::max(max_name_len, col.vc_name.size());
    }
    for (const auto& col : cols) {
        std::string comment;

        require(!col.vc_name.empty());

        if (!col.vc_comment.empty()) {
            comment.append(" -- ").append(col.vc_comment.data(),
                                          col.vc_comment.length());
        }

        auto colname = sql_quote_ident(col.vc_name.get());
        auto coldecl = lnav::sql::mprintf(
            "  %-*s %-7s %s COLLATE %-15Q,%s\n",
            max_name_len,
            colname.in(),
            sqlite3_type_to_string(col.vc_type),
            col.vc_hidden ? "hidden" : "",
            col.vc_collator.empty() ? "BINARY" : col.vc_collator.get(),
            comment.c_str());
        oss << coldecl;
    }
    oss << LOG_FOOTER_COLUMNS;

    {
        std::vector<std::string> primary_keys;

        this->get_primary_keys(primary_keys);
        if (!primary_keys.empty()) {
            auto first = true;

            oss << ", PRIMARY KEY (";
            for (const auto& pkey : primary_keys) {
                if (!first) {
                    oss << ", ";
                }
                oss << pkey;
                first = false;
            }
            oss << ")\n";
        } else {
            oss << ", PRIMARY KEY (log_line)\n";
        }
    }

    oss << ");\n";

    log_trace("log_vtab_impl.get_table_statement() -> %s", oss.str().c_str());

    return oss.str();
}

std::pair<int, unsigned int>
log_vtab_impl::logline_value_to_sqlite_type(value_kind_t kind)
{
    int type = 0;
    unsigned int subtype = 0;

    switch (kind) {
        case value_kind_t::VALUE_JSON:
            type = SQLITE3_TEXT;
            subtype = JSON_SUBTYPE;
            break;
        case value_kind_t::VALUE_NULL:
        case value_kind_t::VALUE_TEXT:
        case value_kind_t::VALUE_STRUCT:
        case value_kind_t::VALUE_QUOTED:
        case value_kind_t::VALUE_W3C_QUOTED:
        case value_kind_t::VALUE_TIMESTAMP:
        case value_kind_t::VALUE_XML:
        case value_kind_t::VALUE_ANY:
            type = SQLITE3_TEXT;
            break;
        case value_kind_t::VALUE_FLOAT:
            type = SQLITE_FLOAT;
            break;
        case value_kind_t::VALUE_BOOLEAN:
        case value_kind_t::VALUE_INTEGER:
            type = SQLITE_INTEGER;
            break;
        case value_kind_t::VALUE_UNKNOWN:
        case value_kind_t::VALUE__MAX:
            ensure(0);
            break;
    }
    return std::make_pair(type, subtype);
}

log_vtab_impl::log_vtab_impl(const intern_string_t name)
    : vi_name(name), vi_tags_name(intern_string::lookup(
                         fmt::format(FMT_STRING("{}.log_tags"), name)))
{
}

void
log_vtab_impl::get_foreign_keys(
    std::unordered_set<std::string>& keys_inout) const
{
    keys_inout.emplace("id");
    keys_inout.emplace("parent");
    keys_inout.emplace("notused");

    keys_inout.emplace("log_line");
    keys_inout.emplace("min(log_line)");
    keys_inout.emplace("log_mark");
    keys_inout.emplace("log_time_msecs");
    keys_inout.emplace("log_time_usecs");
    keys_inout.emplace("log_top_line()");
    keys_inout.emplace("log_msg_line()");
    keys_inout.emplace("log_src_line");
    keys_inout.emplace("log_thread_id");
    keys_inout.emplace("log_duration");
}

void
log_vtab_impl::extract(const log_cursor::extract_context& ec,
                       logfile* lf,
                       uint64_t line_number,
                       string_attrs_t& sa,
                       logline_value_vector& values)
{
    const auto* format = lf->get_format_ptr();

    format->annotate(lf, line_number, sa, values);
}

bool
log_vtab_impl::is_valid(log_cursor& lc, logfile_sub_source& lss)
{
    if (lc.lc_curr_line < 0_vl) {
        return false;
    }

    content_line_t cl(lss.at(lc.lc_curr_line));
    auto* lf = lss.find_file_ptr(cl);
    auto lf_iter = lf->begin() + cl;

    if (!lf_iter->is_message()) {
        return false;
    }

    if (!lc.lc_format_name.empty()
        && lc.lc_format_name != lf->get_format_name())
    {
        return false;
    }

    if (!lc.lc_pattern_name.empty()
        && lc.lc_pattern_name
            != lf->get_format_ptr()->get_pattern_name(
                lf->get_format_file_state().lffs_pattern_locks, cl))
    {
        return false;
    }

    if (lc.lc_level_constraint
        && !lc.lc_level_constraint->matches(lf_iter->get_msg_level()))
    {
        return false;
    }

    if (!lc.lc_log_path.empty()) {
        if (lf == lc.lc_last_log_path_match) {
        } else if (lf == lc.lc_last_log_path_mismatch) {
            return false;
        } else {
            for (const auto& path_cons : lc.lc_log_path) {
                if (!path_cons.matches(lf->get_filename())) {
                    lc.lc_last_log_path_mismatch = lf;
                    return false;
                }
            }
            lc.lc_last_log_path_match = lf;
        }
    }

    if (!lc.lc_unique_path.empty()) {
        if (lf == lc.lc_last_unique_path_match) {
        } else if (lf == lc.lc_last_unique_path_mismatch) {
            return false;
        } else {
            for (const auto& path_cons : lc.lc_unique_path) {
                if (!path_cons.matches(lf->get_unique_path())) {
                    lc.lc_last_unique_path_mismatch = lf;
                    return false;
                }
            }
            lc.lc_last_unique_path_match = lf;
        }
    }

    if (lc.lc_opid_bloom_set) {
        const auto& line_ids = lf->get_line_ids();
        const auto* opid_key = line_ids.li_opids.get(cl);
        if (opid_key == nullptr
            || !lc.lc_opid_bloom_set->contains(opid_key->hash()))
        {
            // A user's opid (bookmark metadata) isn't in the line ids.
            if (!lf->may_have_user_opids()) {
                return false;
            }
            const auto& bm = lf->get_bookmark_metadata();
            auto bm_iter = bm.find(cl);
            if (bm_iter == bm.end() || bm_iter->second.bm_opid.empty()
                || !lc.lc_opid_bloom_set->contains(string_key::hash_of(
                    string_fragment::from_str(bm_iter->second.bm_opid))))
            {
                return false;
            }
        }
    }

    if (lc.lc_tid_bloom_set) {
        const auto& line_ids = lf->get_line_ids();
        const auto* tid_key = line_ids.li_tids.get(cl);
        if (tid_key == nullptr) {
            return false;
        }

        if (!lc.lc_tid_bloom_set->contains(tid_key->hash())) {
            return false;
        }
    }

    // Lines whose ids weren't recorded can't be ruled out.
    if (lc.lc_opid_is_null) {
        const auto* opid_key = lf->get_line_ids().li_opids.get(cl);
        if (opid_key != nullptr) {
            auto has_opid = opid_key->is_valid();
            if (!has_opid && lf->may_have_user_opids()) {
                // A user's opid is the column's value when there is one.
                const auto& bm = lf->get_bookmark_metadata();
                auto bm_iter = bm.find(cl);
                has_opid
                    = bm_iter != bm.end() && !bm_iter->second.bm_opid.empty();
            }
            if (has_opid == lc.lc_opid_is_null.value()) {
                return false;
            }
        }
    }

    if (lc.lc_tid_is_null) {
        const auto* tid_key = lf->get_line_ids().li_tids.get(cl);
        if (tid_key != nullptr
            && tid_key->is_valid() == lc.lc_tid_is_null.value())
        {
            return false;
        }
    }

    return true;
}

void
log_vtab_impl::lines_for_values(int col,
                                const std::vector<std::string>& values,
                                logfile_sub_source& lss,
                                std::vector<vis_line_t>& lines_out,
                                std::vector<std::string>& unknown_out)
{
    unknown_out.insert(unknown_out.end(), values.begin(), values.end());
}

struct log_vtab {
    sqlite3_vtab base;
    sqlite3* db;
    textview_curses* tc{nullptr};
    logfile_sub_source* lss{nullptr};
    std::shared_ptr<log_vtab_impl> vi;

    size_t footer_index(log_footer_columns col) const
    {
        return VT_COL_COUNT + this->vi->vi_column_count
            + lnav::enums::to_underlying(col);
    }
};

struct vtab_cursor {
    /** Whether this row's message is in line_values.lvv_sbr (read_msg()). */
    bool is_msg_read() const
    {
        return this->log_msg_line == this->log_cursor.lc_curr_line;
    }

    /**
     * Whether this row's message was read and extract()ed into line_values,
     * which the columns that need its values check.
     */
    bool is_msg_cached() const
    {
        return this->is_msg_read() && this->log_msg_extracted;
    }

    /**
     * Reads this row's message into line_values.lvv_sbr, with its ANSI
     * escapes removed, once a row: for log_text and the REGEXP constraints on
     * it, which don't need its values.
     */
    void read_msg(logfile* lf, logfile::const_iterator ll)
    {
        if (this->is_msg_read()) {
            return;
        }
        this->invalidate();
        auto& sbr = this->line_values.lvv_sbr;
        logfile::read_message_options opts;
        if (this->log_cursor.lc_direction < 0) {
            opts.rmo_direction = line_buffer::scan_direction::backward;
        }
        opts.rmo_erase_ansi = true;
        line_buffer::read_ahead_hint hint;
        if (!this->log_cursor.lc_indexed_lines.empty()
            && this->log_cursor.lc_unindexed_ranges.empty()
            && this->log_cursor.lc_direction >= 0)
        {
            hint = [this, lf](file_off_t after) {
                return this->next_row_offset(lf, after);
            };
            opts.rmo_read_ahead = &hint;
        }
        lf->read_full_message(ll, sbr, opts);
        this->log_msg_line = this->log_cursor.lc_curr_line;
        this->log_msg_extracted = false;
    }

    /**
     * When the cursor steps through rows from an index (a statement's, an
     * opid's, ...), the offset of the next of them in the given file at or
     * after the given one, for the file's preload to skip what lies between
     * them.  Those rows are often far apart, and spread over many files, so
     * loading every byte of each file in order mostly loads lines nobody
     * reads.  Nullopt when there are no more, or they're too far ahead to
     * tell: the cursor may still step through the file's lines after the
     * indexed ones, so the preload goes on as it would without a hint.
     */
    std::optional<file_off_t> next_row_offset(const logfile* lf,
                                              file_off_t after);

    /**
     * Reads this row's message, if it hasn't been, and extract()s its values
     * into line_values, once a row: for the columns that need them.
     */
    void extract_msg(log_vtab* vt,
                     logfile* lf,
                     logfile::const_iterator ll,
                     uint64_t line_number);

    void invalidate()
    {
        this->attrs.clear();
        this->line_values.clear();
        this->log_msg_line = -1_vl;
        this->log_msg_extracted = false;
    }

    /**
     * Drops this row's values but keeps its message, in case the next row is
     * another match in it: reading a large message again for each of its
     * matches takes far longer than finding them.  read_msg() reads the
     * message for a row on another line.
     */
    void invalidate_values()
    {
        auto sbr = std::move(this->line_values.lvv_sbr);

        this->attrs.clear();
        this->line_values.clear();
        this->line_values.lvv_sbr = std::move(sbr);
        this->log_msg_extracted = false;
    }

    sqlite3_vtab_cursor base;
    struct log_cursor log_cursor;
    vis_line_t log_msg_line{-1_vl};
    /** Whether extract() ran on the message read for log_msg_line. */
    bool log_msg_extracted{false};
    string_attrs_t attrs;
    logline_value_vector line_values;
    /**
     * Where next_row_offset() left off in lc_indexed_lines for a file, so
     * the next call for it, which is for a later offset, picks up from there
     * instead of looking through the same rows again.
     */
    struct read_ahead_position {
        const logfile* rap_file;
        /** The offset that call was for. */
        file_off_t rap_after;
        /** The rows it hadn't passed: lc_indexed_lines[0, rap_index). */
        size_t rap_index;
    };
    std::vector<read_ahead_position> read_ahead_positions;
};

/**
 * How many of the cursor's next rows a read-ahead hint looks through for the
 * next one in a file.  Past that, the file's buffer preloads as it would
 * without a hint.  Rows usually come from one file at a time (a log's
 * rotations follow each other in time), so the next is usually close.
 */
static constexpr size_t READ_AHEAD_HINT_REACH = 4096;

std::optional<file_off_t>
vtab_cursor::next_row_offset(const logfile* lf, file_off_t after)
{
    // The rows left are in lc_indexed_lines from the back, in order.
    const auto& lines = this->log_cursor.lc_indexed_lines;
    auto* vt = (log_vtab*) this->base.pVtab;
    const auto line_count = vis_line_t(vt->lss->text_line_count());

    read_ahead_position* pos = nullptr;
    for (auto& rap : this->read_ahead_positions) {
        if (rap.rap_file == lf) {
            pos = &rap;
            break;
        }
    }
    if (pos == nullptr) {
        pos = &this->read_ahead_positions.emplace_back(
            read_ahead_position{lf, after, lines.size()});
    }

    // The rows passed before are in this file before that call's offset, or
    // in other files, so none of them is wanted after a later offset.
    auto end = lines.size();
    if (after >= pos->rap_after) {
        end = std::min(end, pos->rap_index);
    }
    pos->rap_after = after;

    for (size_t looked = 0; end > 0; looked++, end--) {
        if (looked >= READ_AHEAD_HINT_REACH) {
            // Too far to tell.
            pos->rap_index = end;
            return std::nullopt;
        }
        const auto vl = lines[end - 1];
        // Skips the end sentinel, which isn't a row: the scan only goes
        // forward here, and stops before lc_end_line.  A named search's
        // range takes in the sentinel, so the range check alone won't do.
        if (vl < 0_vl || vl >= line_count
            || vl >= this->log_cursor.lc_end_line
            || !this->log_cursor.lc_indexed_lines_range.contains(vl))
        {
            continue;
        }
        uint64_t line_number;
        auto ld = vt->lss->find_data(vt->lss->at(vl), line_number);
        if ((*ld)->get_file_ptr() != lf) {
            continue;
        }
        const auto offset = (lf->begin() + line_number)->get_offset();
        if (offset >= after) {
            pos->rap_index = end;
            return offset;
        }
    }
    pos->rap_index = 0;
    return std::nullopt;
}

static int vt_destructor(sqlite3_vtab* p_svt);

static int
vt_create(sqlite3* db,
          void* pAux,
          int argc,
          const char* const* argv,
          sqlite3_vtab** pp_vt,
          char** pzErr)
{
    auto* vm = (log_vtab_manager*) pAux;
    int rc = SQLITE_OK;
    /* Allocate the sqlite3_vtab/vtab structure itself */
    auto p_vt = std::make_unique<log_vtab>();

    p_vt->db = db;

    /* Declare the vtable's structure */
    p_vt->vi = vm->lookup_impl(intern_string::lookup(argv[3]));
    if (p_vt->vi == nullptr) {
        return SQLITE_ERROR;
    }
    p_vt->lss = vm->get_source();
    p_vt->tc = p_vt->lss->get_view();
    p_vt->vi->init();
    rc = sqlite3_declare_vtab(db, p_vt->vi->get_table_statement().c_str());

    if (rc == SQLITE_OK) {
        /* Success. Set *pp_vt and return */
        auto loose_p_vt = p_vt.release();
        *pp_vt = &loose_p_vt->base;
        log_debug("creating log format table: %s = %p", argv[3], loose_p_vt);
    } else {
        log_error("sqlite3_declare_vtab(%s) failed: %s",
                  p_vt->vi->get_name().c_str(),
                  sqlite3_errmsg(db));
    }

    return rc;
}

static int
vt_destructor(sqlite3_vtab* p_svt)
{
    log_vtab* p_vt = (log_vtab*) p_svt;

    log_debug("deleting log format table: %p", p_vt);

    delete p_vt;

    return SQLITE_OK;
}

static int
vt_connect(sqlite3* db,
           void* p_aux,
           int argc,
           const char* const* argv,
           sqlite3_vtab** pp_vt,
           char** pzErr)
{
    return vt_create(db, p_aux, argc, argv, pp_vt, pzErr);
}

static int
vt_disconnect(sqlite3_vtab* pVtab)
{
    return vt_destructor(pVtab);
}

static int
vt_destroy(sqlite3_vtab* p_vt)
{
    return vt_destructor(p_vt);
}

void
vtab_cursor::extract_msg(log_vtab* vt,
                         logfile* lf,
                         logfile::const_iterator ll,
                         uint64_t line_number)
{
    this->read_msg(lf, ll);
    if (this->log_msg_extracted) {
        return;
    }
    require(this->line_values.lvv_sbr.get_data() != nullptr);
    vt->vi->extract(this->log_cursor.lc_extract_context,
                    lf,
                    line_number,
                    this->attrs,
                    this->line_values);
    this->log_msg_extracted = true;
}

static int vt_next(sqlite3_vtab_cursor* cur);

static int
vt_open(sqlite3_vtab* p_svt, sqlite3_vtab_cursor** pp_cursor)
{
    log_vtab* p_vt = (log_vtab*) p_svt;

    p_vt->base.zErrMsg = nullptr;

    vtab_cursor* p_cur = new vtab_cursor();

    *pp_cursor = (sqlite3_vtab_cursor*) p_cur;

    p_cur->base.pVtab = p_svt;
    p_cur->log_cursor.lc_direction = 1_vl;
    p_cur->log_cursor.reset(vis_line_t(p_vt->lss->text_line_count()));
    p_cur->log_cursor.lc_sub_index = 0;
    p_cur->log_cursor.lc_extract_context.ec_cols_used = -1;

    std::vector<logfile*> files;
    for (auto& ld : *p_vt->lss) {
        if (ld->is_visible()) {
            files.emplace_back(ld->get_file_ptr());
        }
    }
    lnav::logfile_enable_caches(files, log_vtab_data.lvd_cache_progress);

    return SQLITE_OK;
}

static int
vt_close(sqlite3_vtab_cursor* cur)
{
    auto* p_cur = (vtab_cursor*) cur;

    /* Free cursor struct. */
    delete p_cur;

    return SQLITE_OK;
}

static int
vt_eof(sqlite3_vtab_cursor* cur)
{
    auto* vc = (vtab_cursor*) cur;

    return vc->log_cursor.is_eof();
}

/**
 * Brings a column index up to date with the LOG view's index.  Appends leave
 * the indexed lines valid; any other change (a partial rebuild from some row,
 * a full rebuild, a filter change) invalidates them from its first changed row
 * onward, so the index is truncated there instead of thrown away.  If the
 * change log no longer reaches back to this index, it's cleared.
 */
static void
sync_column_index(log_vtab_impl::column_index& coli,
                  const logfile_sub_source& lss)
{
    if (coli.ci_index_change_seq == lss.lss_index_change_seq
        && coli.ci_index_generation == lss.lss_index_generation)
    {
        return;
    }

    std::optional<vis_line_t> trim_from;
    const auto& changes = lss.lss_index_changes;
    if (coli.ci_index_change_seq != lss.lss_index_change_seq) {
        if (changes.empty()
            || changes.front().ic_seq > coli.ci_index_change_seq + 1)
        {
            trim_from = 0_vl;
        } else {
            for (const auto& ic : changes) {
                if (ic.ic_seq <= coli.ci_index_change_seq) {
                    continue;
                }
                trim_from = std::min(trim_from.value_or(ic.ic_from_row),
                                     ic.ic_from_row);
            }
        }
    }
    if (!trim_from && coli.ci_index_generation != lss.lss_index_generation) {
        // A generation change is always recorded, but don't trust that.
        trim_from = 0_vl;
    }

    if (trim_from) {
        const auto end = trim_from.value();
        size_t dropped = 0;
        if (end <= 0_vl) {
            for (const auto& [value, lines] : coli.ci_value_to_lines) {
                dropped += lines.size();
            }
            coli.ci_value_to_lines.clear();
            coli.ci_indexed_range = msg_range::empty();
            coli.ci_string_arena.reset();
        } else {
            for (auto iter = coli.ci_value_to_lines.begin();
                 iter != coli.ci_value_to_lines.end();)
            {
                auto& lines = iter->second;
                const auto before = lines.size();
                lines.erase(
                    std::remove_if(lines.begin(),
                                   lines.end(),
                                   [end](auto vl) { return vl >= end; }),
                    lines.end());
                dropped += before - lines.size();
                if (lines.empty()) {
                    iter = coli.ci_value_to_lines.erase(iter);
                } else {
                    ++iter;
                }
            }
            coli.ci_indexed_range.truncate_at(end);
        }
        if (dropped > 0) {
            log_debug("column index truncated at row %d, dropped %zu entries",
                      (int) end,
                      dropped);
        }
    }
    coli.ci_index_change_seq = lss.lss_index_change_seq;
    coli.ci_index_generation = lss.lss_index_generation;
}

static void
populate_indexed_columns(vtab_cursor* vc, log_vtab* vt)
{
    if (vc->log_cursor.is_eof() || vc->log_cursor.lc_indexed_columns.empty()) {
        return;
    }

    logfile* lf = nullptr;

    for (const auto& ic : vc->log_cursor.lc_indexed_columns) {
        auto& ci = vt->vi->vi_column_indexes[ic.cc_column];
        const auto vl = vc->log_cursor.lc_curr_line;

        if (ci.ci_indexed_range.contains(vl)) {
            // the index already contains this column, nothing to do
            continue;
        }

        if (lf == nullptr) {
            const auto cl = vt->lss->at(vl);
            uint64_t line_number;
            auto ld = vt->lss->find_data(cl, line_number);
            lf = (*ld)->get_file_ptr();
            auto ll = lf->begin() + line_number;

            // Once a row: the log_body REGEXP check may have extracted it.
            vc->extract_msg(vt, lf, ll, line_number);
        }

        auto sub_col = logline_value_meta::table_column{
            (size_t) (ic.cc_column - VT_COL_COUNT)};
        auto lv_iter = find_if(vc->line_values.lvv_values.begin(),
                               vc->line_values.lvv_values.end(),
                               logline_value_col_eq(sub_col));
        if (lv_iter == vc->line_values.lvv_values.end()
            || lv_iter->lv_meta.lvm_kind == value_kind_t::VALUE_NULL)
        {
            continue;
        }

        const auto arena_cp = ci.ci_string_arena.getCheckpoint();
        auto value = lv_iter->to_string_fragment(ci.ci_string_arena);

#ifdef DEBUG_INDEXING
        log_debug("updated index for column %d %.*s -> %d",
                  ic.cc_column,
                  value.length(),
                  value.data(),
                  (int) vc->log_cursor.lc_curr_line);
#endif

        auto find_res = ci.ci_value_to_lines.find(value);
        if (find_res == ci.ci_value_to_lines.end()) {
            find_res
                = ci.ci_value_to_lines.emplace(value, std::deque<vis_line_t>{})
                      .first;
        } else {
            // the key already owns a copy, drop this one
            ci.ci_string_arena.rollback(arena_cp);
        }
        auto& line_deq = find_res->second;
        if (line_deq.empty()
            || (line_deq.front() != vl && line_deq.back() != vl))
        {
            if (vc->log_cursor.lc_direction < 0) {
                line_deq.push_front(vl);
            } else {
                line_deq.push_back(vl);
            }
        }
    }
}

/**
 * The text of the body, given its range in the message.  A cell of a tabular
 * format can have CSV escapes, like doubled quotes, and its value has the text
 * without them.
 */
static string_fragment
body_text(const logline_value_vector& values, const line_range& body_range)
{
    for (const auto& lv : values.lvv_values) {
        if (lv.lv_str && lv.lv_origin == body_range) {
            return string_fragment::from_str(lv.lv_str.value());
        }
    }
    return string_fragment::from_bytes(
        values.lvv_sbr.get_data() + body_range.lr_start, body_range.length());
}

/**
 * Whether the cursor's row passes its log_text and log_body REGEXP
 * constraints, as SQLite's regexp() would decide, so a row that doesn't is
 * skipped before SQLite reads its columns.  The text is matched in place,
 * not copied into SQLite.  A row whose body is NULL can't match.
 */
static bool
text_constraints_match(vtab_cursor* vc, log_vtab* vt)
{
    const auto& lc = vc->log_cursor;
    if (lc.lc_text.empty() && lc.lc_body.empty()) {
        return true;
    }

    const auto cl = vt->lss->at(lc.lc_curr_line);
    uint64_t line_number;
    auto ld = vt->lss->find_data(cl, line_number);
    auto* lf = (*ld)->get_file_ptr();
    auto ll = lf->begin() + line_number;
    const auto& text = vc->line_values.lvv_sbr;
    const auto& text_meta = text.get_metadata();

    if (!lc.lc_text.empty()) {
        // Read, not extract()ed: the columns that need the values do that.
        vc->read_msg(lf, ll);
        auto sf = text.to_string_fragment();
        for (const auto& cons : lc.lc_text) {
            if (!cons.matches_text(sf, text_meta.m_valid_utf)) {
                return false;
            }
        }
    }

    if (!lc.lc_body.empty()) {
        vc->extract_msg(vt, lf, ll, line_number);
        auto body_range = find_string_attr_range(vc->attrs, &SA_BODY);
        if (!body_range.is_valid()) {
            return false;
        }
        auto sf = body_text(vc->line_values, body_range);
        // The format's regexes are UTF mode, so the body starts and ends on
        // characters: a slice of valid UTF-8 is valid.
        for (const auto& cons : lc.lc_body) {
            if (!cons.matches_text(sf, text_meta.m_valid_utf)) {
                return false;
            }
        }
    }

    return true;
}

static int
vt_next(sqlite3_vtab_cursor* cur)
{
    auto* vc = (vtab_cursor*) cur;
    auto* vt = (log_vtab*) cur->pVtab;
    auto done = false;

#ifdef DEBUG_INDEXING
    log_debug("vt_next([%d:%d:%d])",
              vc->log_cursor.lc_curr_line,
              vc->log_cursor.lc_end_line,
              vc->log_cursor.lc_direction);
#endif

    vc->invalidate();
    vc->log_cursor.advance();
    do {
        log_cursor_latest = vc->log_cursor.summarize();
        if (((log_cursor_latest.lcs_curr_line % 1024) == 0)
            && ((log_vtab_data.lvd_progress != nullptr
                 && log_vtab_data.lvd_progress(log_cursor_latest))
                || log_vtab_stop_requested()))
        {
            // The cursor is on a line that hasn't been checked, which might
            // not be a row at all (e.g. a continuation), so SQLite must not
            // read any columns from it.
            return SQLITE_INTERRUPT;
        }

        // Skipping a line has to go through the index too: stepping to the
        // next line number would visit lines the index already ruled out,
        // and could walk off the end since is_eof() is false while indexed
        // lines remain.
        while (vc->log_cursor.lc_curr_line != -1_vl && !vc->log_cursor.is_eof()
               && !vt->vi->is_valid(vc->log_cursor, *vt->lss))
        {
            // A row that can't be a row of this table (e.g. a continuation
            // line) has been looked at as far as the indexes are concerned.
            // Otherwise trailing rows like that would leave the indexed
            // range one short of the scan and force a rescan every time.
            if (!vc->log_cursor.has_row_constraints()) {
                vt->vi->expand_indexes_to(vc->log_cursor.lc_indexed_columns,
                                          vc->log_cursor.lc_curr_line);
            }
            vc->log_cursor.advance();
        }
        if (vc->log_cursor.is_eof()) {
            log_info("vt_next at EOF (%d:%d:%d), scanned rows %lu",
                     (int) vc->log_cursor.lc_curr_line,
                     (int) vc->log_cursor.lc_end_line,
                     (int) vc->log_cursor.lc_direction,
                     vc->log_cursor.lc_scanned_rows);
            done = true;
        } else {
            done = vt->vi->next(vc->log_cursor, *vt->lss)
                && text_constraints_match(vc, vt);
            if (done) {
                if (vc->log_cursor.lc_curr_line % 10000 == 0) {
                    log_debug("scanned %d", (int) vc->log_cursor.lc_curr_line);
                }
#ifdef DEBUG_INDEXING
                log_debug("scanned %d", vc->log_cursor.lc_curr_line);
#endif
                vc->log_cursor.lc_scanned_rows += 1;
                populate_indexed_columns(vc, vt);
                vt->vi->expand_indexes_to(vc->log_cursor.lc_indexed_columns,
                                          vc->log_cursor.lc_curr_line);
            } else {
                if (!vc->log_cursor.has_row_constraints()) {
                    vt->vi->expand_indexes_to(vc->log_cursor.lc_indexed_columns,
                                              vc->log_cursor.lc_curr_line);
                }
                // A row the text didn't match leaves its message read.
                vc->invalidate();
                vc->log_cursor.advance();
            }
        }
    } while (!done);

#ifdef DEBUG_INDEXING
    log_debug("vt_next() -> [%d:%d:%d]",
              vc->log_cursor.lc_curr_line,
              vc->log_cursor.lc_end_line,
              vc->log_cursor.lc_direction);
#endif

    return SQLITE_OK;
}

static int
vt_next_no_rowid(sqlite3_vtab_cursor* cur)
{
    auto* vc = (vtab_cursor*) cur;
    auto* vt = (log_vtab*) cur->pVtab;
    auto done = false;

    if (vt->vi->vi_provenance == log_vtab_impl::provenance_t::format) {
        // The message's text is replaced by its values' when they're read.
        vc->invalidate();
    } else {
        vc->invalidate_values();
    }
    do {
        log_cursor_latest = vc->log_cursor.summarize();
        if (((log_cursor_latest.lcs_curr_line % 1024) == 0)
            && ((log_vtab_data.lvd_progress != nullptr
                 && log_vtab_data.lvd_progress(log_cursor_latest))
                || log_vtab_stop_requested()))
        {
            // The cursor is on a line that hasn't been checked, which might
            // not be a row at all (e.g. a continuation), so SQLite must not
            // read any columns from it.
            return SQLITE_INTERRUPT;
        }

        auto vl_before = vc->log_cursor.lc_curr_line;
        done = vt->vi->next(vc->log_cursor, *vt->lss);
        if (vl_before != vc->log_cursor.lc_curr_line) {
            vt->vi->expand_indexes_to(vc->log_cursor.lc_indexed_columns,
                                      vl_before);
        }
        // At the end, next() returns true but there's no row to check.
        if (done && !vc->log_cursor.is_eof()
            && !text_constraints_match(vc, vt))
        {
            // Not a row SQLite sees; as with the other row constraints, the
            // indexes don't take it as looked at.
            vc->invalidate();
            vc->log_cursor.advance();
            done = false;
            continue;
        }
        if (done) {
            populate_indexed_columns(vc, vt);
        } else if (vc->log_cursor.is_eof()) {
            done = true;
        } else {
            require(vc->log_cursor.lc_curr_line
                    < (ssize_t) vt->lss->text_line_count());

            vt->vi->expand_indexes_to(vc->log_cursor.lc_indexed_columns,
                                      vc->log_cursor.lc_curr_line);
            vc->log_cursor.advance();
        }
    } while (!done);

#ifdef DEBUG_INDEXING
    log_debug("vt_next_no_rowid() -> %d:%d",
              vc->log_cursor.lc_curr_line,
              vc->log_cursor.lc_end_line);
#endif

    return SQLITE_OK;
}

static int
vt_column(sqlite3_vtab_cursor* cur, sqlite3_context* ctx, int col)
{
    auto* vc = (vtab_cursor*) cur;
    auto* vt = (log_vtab*) cur->pVtab;

#ifdef DEBUG_INDEXING
    log_debug("vt_column(%s, %d:%d)",
              vt->vi->get_name().get(),
              (int) vc->log_cursor.lc_curr_line,
              col);
#endif

    content_line_t cl(vt->lss->at(vc->log_cursor.lc_curr_line));
    uint64_t line_number;
    auto ld = vt->lss->find_data(cl, line_number);
    auto* lf = (*ld)->get_file_ptr();
    auto ll = lf->begin() + line_number;

    require(col >= 0);

    /* Just return the ordinal of the column requested. */
    switch (col) {
        case VT_COL_LINE_NUMBER: {
            sqlite3_result_int64(ctx, vc->log_cursor.lc_curr_line);
            break;
        }

        case VT_COL_LOG_TIME: {
            char buffer[64];

            sql_strftime(buffer, sizeof(buffer), ll->get_timeval());
            sqlite3_result_text(ctx, buffer, strlen(buffer), SQLITE_TRANSIENT);
            break;
        }

        case VT_COL_LEVEL: {
            const auto& level_name = ll->get_level_name();

            sqlite3_result_text(
                ctx, level_name.data(), level_name.length(), SQLITE_STATIC);
            break;
        }

        default:
            if (col > (VT_COL_COUNT + vt->vi->vi_column_count - 1)) {
                auto footer_column = static_cast<log_footer_columns>(
                    col - (VT_COL_COUNT + vt->vi->vi_column_count - 1) - 1);

                switch (footer_column) {
                    case log_footer_columns::partition: {
                        auto& vb = vt->tc->get_bookmarks();
                        const auto& bv = vb[&textview_curses::BM_PARTITION];

                        if (bv.empty()) {
                            sqlite3_result_null(ctx);
                        } else {
                            vis_line_t curr_line(vc->log_cursor.lc_curr_line);
                            auto iter
                                = bv.bv_tree.lower_bound(curr_line + 1_vl);

                            if (iter != bv.bv_tree.begin()) {
                                --iter;
                                auto line_meta_opt
                                    = vt->lss->find_bookmark_metadata(*iter);
                                if (line_meta_opt
                                    && !line_meta_opt.value()->bm_name.empty())
                                {
                                    sqlite3_result_text(
                                        ctx,
                                        line_meta_opt.value()->bm_name.c_str(),
                                        line_meta_opt.value()->bm_name.size(),
                                        SQLITE_TRANSIENT);
                                } else {
                                    sqlite3_result_null(ctx);
                                }
                            } else {
                                sqlite3_result_null(ctx);
                            }
                        }
                        break;
                    }
                    case log_footer_columns::actual_time: {
                        char buffer[64] = "";

                        if (ll->is_time_skewed()) {
                            vc->extract_msg(vt, lf, ll, line_number);

                            // The message can be a rendering of the original
                            // line, with a timestamp that is already in local
                            // time, so prefer the timestamp from the file.
                            const auto& values = vc->line_values;
                            const auto& sbr = values.lvv_sbr;
                            auto ts_sf = values.lvv_time_value;
                            struct timeval actual_tv;
                            struct exttm tm;

                            if (!ts_sf && values.lvv_time_exttm
                                && values.lvv_time_exttm->et_flags
                                    & ETF_MACHINE_ORIENTED)
                            {
                                // A numeric timestamp, converted to local time
                                // when the message was parsed.
                                const auto& et = *values.lvv_time_exttm;

                                actual_tv.tv_sec = tm2sec(&et.et_tm);
                                actual_tv.tv_usec = et.et_nsec / 1000;
                                sql_strftime(buffer, sizeof(buffer), actual_tv);
                            } else if (!ts_sf) {
                                // The format might not have marked where the
                                // timestamp is, so check before reading from
                                // it.
                                const auto time_range = find_string_attr_range(
                                    vc->attrs, &L_TIMESTAMP);
                                const auto time_end = time_range.lr_end == -1
                                    ? (int) sbr.length()
                                    : time_range.lr_end;

                                if (time_range.is_valid()
                                    && time_range.lr_start <= time_end
                                    && time_end <= (int) sbr.length())
                                {
                                    ts_sf = string_fragment::from_byte_range(
                                        sbr.get_data(),
                                        time_range.lr_start,
                                        time_end);
                                }
                            }
                            if (ts_sf
                                && lf->get_time_scanner().scan(
                                    ts_sf->data(),
                                    ts_sf->length(),
                                    lf->get_format_ptr()
                                        ->get_timestamp_formats(),
                                    &tm,
                                    actual_tv))
                            {
                                sql_strftime(buffer, sizeof(buffer), actual_tv);
                            }
                        } else {
                            sql_strftime(
                                buffer, sizeof(buffer), ll->get_timeval());
                        }
                        sqlite3_result_text(
                            ctx, buffer, strlen(buffer), SQLITE_TRANSIENT);
                        break;
                    }
                    case log_footer_columns::idle_msecs: {
                        if (vc->log_cursor.lc_curr_line == 0) {
                            sqlite3_result_int64(ctx, 0);
                        } else {
                            content_line_t prev_cl(vt->lss->at(
                                vis_line_t(vc->log_cursor.lc_curr_line - 1)));
                            auto prev_lf = vt->lss->find(prev_cl);
                            auto prev_ll = prev_lf->begin() + prev_cl;

                            auto prev_time
                                = prev_ll
                                      ->get_time<std::chrono::milliseconds>();
                            auto curr_line_time
                                = ll->get_time<std::chrono::milliseconds>();
                            // require(curr_line_time >= prev_time);
                            sqlite3_result_int64(
                                ctx,
                                curr_line_time.count() - prev_time.count());
                        }
                        break;
                    }
                    case log_footer_columns::mark: {
                        sqlite3_result_int(ctx, ll->is_marked());
                        break;
                    }
                    case log_footer_columns::sticky_mark: {
                        auto& sticky_bv = vt->tc->get_bookmarks()
                                              [&textview_curses::BM_STICKY];
                        sqlite3_result_int(
                            ctx,
                            sticky_bv.bv_tree.find(vc->log_cursor.lc_curr_line)
                                != sticky_bv.bv_tree.end());
                        break;
                    }
                    case log_footer_columns::comment: {
                        auto line_meta_opt = vt->lss->find_bookmark_metadata(
                            vc->log_cursor.lc_curr_line);
                        if (!line_meta_opt
                            || line_meta_opt.value()->bm_comment.empty())
                        {
                            sqlite3_result_null(ctx);
                        } else {
                            const auto& meta = *(line_meta_opt.value());
                            sqlite3_result_text(ctx,
                                                meta.bm_comment.c_str(),
                                                meta.bm_comment.length(),
                                                SQLITE_TRANSIENT);
                        }
                        break;
                    }
                    case log_footer_columns::tags: {
                        auto line_meta_opt = vt->lss->find_bookmark_metadata(
                            vc->log_cursor.lc_curr_line);
                        if (!line_meta_opt
                            || line_meta_opt.value()->bm_tags.empty())
                        {
                            sqlite3_result_null(ctx);
                        } else {
                            const auto& meta = *(line_meta_opt.value());

                            yajlpp_gen gen;

                            yajl_gen_config(gen, yajl_gen_beautify, false);

                            {
                                yajlpp_array arr(gen);

                                for (const auto& entry : meta.bm_tags) {
                                    arr.gen(entry.te_tag);
                                }
                            }

                            to_sqlite(ctx, json_string(gen));
                        }
                        break;
                    }
                    case log_footer_columns::user_tags: {
                        auto line_meta_opt = vt->lss->find_bookmark_metadata(
                            vc->log_cursor.lc_curr_line);
                        if (!line_meta_opt
                            || line_meta_opt.value()->user_tag_count() == 0)
                        {
                            sqlite3_result_null(ctx);
                        } else {
                            const auto& meta = *(line_meta_opt.value());

                            yajlpp_gen gen;

                            yajl_gen_config(gen, yajl_gen_beautify, false);

                            {
                                yajlpp_array arr(gen);

                                for (const auto& entry : meta.bm_tags) {
                                    if (entry.te_source
                                        == bookmark_metadata::meta_source::user)
                                    {
                                        arr.gen(entry.te_tag);
                                    }
                                }
                            }

                            to_sqlite(ctx, json_string(gen));
                        }
                        break;
                    }
                    case log_footer_columns::annotations: {
                        if (sqlite3_vtab_nochange(ctx)) {
                            return SQLITE_OK;
                        }

                        auto line_meta_opt = vt->lss->find_bookmark_metadata(
                            vc->log_cursor.lc_curr_line);
                        if (!line_meta_opt
                            || line_meta_opt.value()
                                   ->bm_annotations.la_pairs.empty())
                        {
                            sqlite3_result_null(ctx);
                        } else {
                            const auto& meta = *(line_meta_opt.value());
                            to_sqlite(
                                ctx,
                                logmsg_annotations_handlers.to_json_string(
                                    meta.bm_annotations));
                        }
                        break;
                    }
                    case log_footer_columns::filters: {
                        const auto filter_mask
                            = (*ld)->ld_filter_state.lfo_filter_state.mask_at(
                                line_number);

                        if (!filter_mask) {
                            sqlite3_result_null(ctx);
                        } else {
                            const auto& filters = vt->lss->get_filters();
                            yajlpp_gen gen;

                            yajl_gen_config(gen, yajl_gen_beautify, false);

                            {
                                yajlpp_array arr(gen);

                                for (const auto& filter : filters) {
                                    if (filter->lf_deleted) {
                                        continue;
                                    }

                                    uint32_t mask
                                        = (1UL << filter->get_index());

                                    if (filter_mask & mask) {
                                        arr.gen(filter->get_index());
                                    }
                                }
                            }

                            to_sqlite(ctx, gen.to_string_fragment());
                            sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                        }
                        break;
                    }
                    case log_footer_columns::opid: {
                        // What the scan recorded, unless the message was read
                        // for this row anyway; a user's opid (bookmark
                        // metadata) is left to annotate().
                        const auto* cached_id = vc->is_msg_cached()
                            ? nullptr
                            : lf->get_line_ids().li_opids.get(line_number);
                        if (cached_id != nullptr) {
                            const auto& bm = lf->get_bookmark_metadata();
                            auto bm_iter = bm.find(line_number);
                            if (bm_iter != bm.end()
                                && !bm_iter->second.bm_opid.empty())
                            {
                                cached_id = nullptr;
                            }
                        }
                        if (cached_id != nullptr) {
                            if (!cached_id->is_valid()) {
                                sqlite3_result_null(ctx);
                            } else {
                                // An empty fragment may have no data, which
                                // SQLite would take for NULL.
                                const auto sf = cached_id->to_frag();
                                sqlite3_result_text(ctx,
                                                    sf.empty() ? "" : sf.data(),
                                                    sf.length(),
                                                    SQLITE_TRANSIENT);
                            }
                            break;
                        }
                        vc->extract_msg(vt, lf, ll, line_number);

                        if (vc->line_values.lvv_opid_value) {
                            to_sqlite(ctx,
                                      vc->line_values.lvv_opid_value.value());
                        } else {
                            sqlite3_result_null(ctx);
                        }
                        break;
                    }
                    case log_footer_columns::user_opid: {
                        vc->extract_msg(vt, lf, ll, line_number);

                        if (vc->line_values.lvv_opid_value
                            && vc->line_values.lvv_opid_provenance
                                == logline_value_vector::opid_provenance::user)
                        {
                            to_sqlite(ctx,
                                      vc->line_values.lvv_opid_value.value());
                        } else {
                            sqlite3_result_null(ctx);
                        }
                        break;
                    }
                    case log_footer_columns::opid_definition: {
                        vc->extract_msg(vt, lf, ll, line_number);

                        if (vc->line_values.lvv_opid_value) {
                            auto opids = lf->get_opids().readAccess();

                            auto iter = opids->los_opid_ranges.find(
                                vc->line_values.lvv_opid_value.value());
                            if (iter != opids->los_opid_ranges.end()
                                && iter->second.otr_description.lod_index)
                            {
                                const auto& opid_def
                                    = (*lf->get_format_ptr()
                                            ->lf_opid_description_def_vec)
                                        [iter->second.otr_description.lod_index
                                             .value()];
                                to_sqlite(ctx, opid_def->od_name);
                            } else {
                                sqlite3_result_null(ctx);
                            }
                        } else {
                            sqlite3_result_null(ctx);
                        }
                        break;
                    }
                    case log_footer_columns::format: {
                        auto format_name = lf->get_format_name();
                        sqlite3_result_text(ctx,
                                            format_name.get(),
                                            format_name.size(),
                                            SQLITE_STATIC);
                        break;
                    }
                    case log_footer_columns::format_regex: {
                        auto pat_name = lf->get_format_ptr()->get_pattern_name(
                            lf->get_format_file_state().lffs_pattern_locks,
                            line_number);
                        sqlite3_result_text(ctx,
                                            pat_name.get(),
                                            pat_name.size(),
                                            SQLITE_STATIC);
                        break;
                    }
                    case log_footer_columns::time_msecs: {
                        sqlite3_result_int64(
                            ctx,
                            ll->get_time<std::chrono::milliseconds>().count());
                        break;
                    }
                    case log_footer_columns::path: {
                        const auto& fn = lf->get_filename();

                        sqlite3_result_text(ctx,
                                            fn.c_str(),
                                            fn.native().length(),
                                            SQLITE_STATIC);
                        break;
                    }
                    case log_footer_columns::unique_path: {
                        const auto& fn = lf->get_unique_path();

                        sqlite3_result_text(ctx,
                                            fn.c_str(),
                                            fn.native().length(),
                                            SQLITE_STATIC);
                        break;
                    }
                    case log_footer_columns::text: {
                        // Read once a row: the REGEXP check may have.
                        vc->read_msg(lf, ll);
                        const auto& sbr = vc->line_values.lvv_sbr;
                        sqlite3_result_text(ctx,
                                            sbr.get_data(),
                                            sbr.length(),
                                            SQLITE_TRANSIENT);
                        break;
                    }
                    case log_footer_columns::body: {
                        vc->extract_msg(vt, lf, ll, line_number);

                        auto body_range
                            = find_string_attr_range(vc->attrs, &SA_BODY);
                        if (!body_range.is_valid()) {
                            sqlite3_result_null(ctx);
                        } else {
                            const auto body_sf
                                = body_text(vc->line_values, body_range);

                            sqlite3_result_text(ctx,
                                                body_sf.data(),
                                                body_sf.length(),
                                                SQLITE_TRANSIENT);
                        }
                        break;
                    }
                    case log_footer_columns::raw_text: {
                        auto read_res = lf->read_raw_message(ll);

                        if (read_res.isErr()) {
                            auto msg = fmt::format(
                                FMT_STRING("unable to read line -- {}"),
                                read_res.unwrapErr());
                            sqlite3_result_error(
                                ctx, msg.c_str(), msg.length());
                        } else {
                            auto sbr = read_res.unwrap();

                            sqlite3_result_text(ctx,
                                                sbr.get_data(),
                                                sbr.length(),
                                                SQLITE_TRANSIENT);
                        }
                        break;
                    }
                    case log_footer_columns::line_hash: {
                        auto lw
                            = vt->lss->window_at(vc->log_cursor.lc_curr_line);
                        for (const auto& li : *lw) {
                            auto hash_res = li.get_line_hash();
                            if (hash_res.isErr()) {
                                auto msg = fmt::format(
                                    FMT_STRING("unable to read line -- {}"),
                                    hash_res.unwrapErr());
                                sqlite3_result_error(
                                    ctx, msg.c_str(), msg.length());
                            } else {
                                to_sqlite(ctx,
                                          text_auto_buffer{hash_res.unwrap()});
                            }
                            break;
                        }
                        break;
                    }
                    case log_footer_columns::line_link: {
                        auto anchor_opt = vt->lss->anchor_for_row(
                            vc->log_cursor.lc_curr_line);
                        if (anchor_opt) {
                            to_sqlite(ctx, anchor_opt.value());
                        } else {
                            sqlite3_result_null(ctx);
                        }
                        break;
                    }
                    case log_footer_columns::src_file: {
                        vc->extract_msg(vt, lf, ll, line_number);

                        to_sqlite(ctx, vc->line_values.lvv_src_file_value);
                        break;
                    }
                    case log_footer_columns::src_line: {
                        vc->extract_msg(vt, lf, ll, line_number);

                        to_sqlite(ctx, vc->line_values.lvv_src_line_value);
                        break;
                    }
                    case log_footer_columns::thread_id: {
                        // What the scan recorded, unless the message was read
                        // for this row anyway.
                        const auto* cached_id = vc->is_msg_cached()
                            ? nullptr
                            : lf->get_line_ids().li_tids.get(line_number);
                        if (cached_id != nullptr) {
                            if (!cached_id->is_valid()) {
                                sqlite3_result_null(ctx);
                            } else {
                                // An empty fragment may have no data, which
                                // SQLite would take for NULL.
                                const auto sf = cached_id->to_frag();
                                sqlite3_result_text(ctx,
                                                    sf.empty() ? "" : sf.data(),
                                                    sf.length(),
                                                    SQLITE_TRANSIENT);
                            }
                            break;
                        }
                        vc->extract_msg(vt, lf, ll, line_number);

                        to_sqlite(ctx, vc->line_values.lvv_thread_id_value);
                        break;
                    }
                    case log_footer_columns::duration: {
                        vc->extract_msg(vt, lf, ll, line_number);

                        std::optional<double> duration_opt;
                        if (vc->line_values.lvv_duration_value) {
                            auto duration_secs
                                = (double) vc->line_values.lvv_duration_value
                                      .value()
                                      .count();
                            duration_secs /= 1000000.0;
                            duration_opt = duration_secs;
                        }
                        to_sqlite(ctx, duration_opt);
                        break;
                    }
                    case log_footer_columns::named_searches: {
                        // The search match vectors are keyed by the view's
                        // line numbers, which is the same space as log_line
                        // (note that this is not `line_number`, which is
                        // relative to the file).  A multi-line message has to
                        // be tested across all of its lines: the hit may well
                        // be on a continuation line rather than the first one.
                        auto msg_lines = vis_line_t(lf->message_line_count(ll));
                        auto matches = vt->tc->named_search_matches(
                            vc->log_cursor.lc_curr_line,
                            vc->log_cursor.lc_curr_line + msg_lines);

                        if (matches == 0) {
                            sqlite3_result_null(ctx);
                        } else {
                            yajlpp_gen gen;

                            yajl_gen_config(gen, yajl_gen_beautify, false);

                            {
                                yajlpp_array arr(gen);

                                for (const auto& ns :
                                     vt->tc->get_named_searches())
                                {
                                    if (matches & grep_pattern_bit(ns.ns_slot))
                                    {
                                        arr.gen(ns.ns_name);
                                    }
                                }
                            }

                            to_sqlite(ctx, gen.to_string_fragment());
                            sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                        }
                        break;
                    }
                    case log_footer_columns::msg_line_count: {
                        to_sqlite(ctx, (int64_t) lf->message_line_count(ll));
                        break;
                    }
                    case log_footer_columns::time_usecs: {
                        sqlite3_result_int64(
                            ctx,
                            ll->get_time<std::chrono::microseconds>().count());
                        break;
                    }
                    case log_footer_columns::file_line: {
                        // For a format that renders a message into several
                        // lines (JSON), this counts the file's lines from
                        // its start, so it's meant for a few rows at a time.
                        sqlite3_result_int64(ctx,
                                             (int64_t) lf->get_line_number(ll));
                        break;
                    }
                    case log_footer_columns::file_line_count: {
                        // The message's lines, less the ones a format
                        // rendered it into (sub-lines), which aren't in the
                        // file.
                        int64_t count = 1;
                        for (auto next = std::next(ll);
                             next != lf->end() && next->is_continued();
                             ++next)
                        {
                            if (!next->is_sub_line()) {
                                count += 1;
                            }
                        }
                        sqlite3_result_int64(ctx, count);
                        break;
                    }
                }
            } else {
                // A table can answer some columns from what lnav keeps per
                // line, without reading the message (all_logs' log_stmt_src).
                if (!vc->is_msg_cached()
                    && vt->vi->cached_column(col, lf, line_number, ctx))
                {
                    break;
                }
                vc->extract_msg(vt, lf, ll, line_number);

                auto sub_col = logline_value_meta::table_column{
                    (size_t) (col - VT_COL_COUNT)};
                auto lv_iter = find_if(vc->line_values.lvv_values.begin(),
                                       vc->line_values.lvv_values.end(),
                                       logline_value_col_eq(sub_col));

                if (lv_iter != vc->line_values.lvv_values.end()) {
                    if (!lv_iter->lv_meta.lvm_struct_name.empty()) {
                        yajlpp_gen gen;
                        yajl_gen_config(gen, yajl_gen_beautify, false);

                        {
                            yajlpp_map root(gen);

                            for (const auto& lv_struct :
                                 vc->line_values.lvv_values)
                            {
                                if (lv_struct.lv_meta.lvm_column != sub_col) {
                                    continue;
                                }

                                root.gen(lv_struct.lv_meta.lvm_name);
                                switch (lv_struct.lv_meta.lvm_kind) {
                                    case value_kind_t::VALUE_NULL:
                                        root.gen();
                                        break;
                                    case value_kind_t::VALUE_BOOLEAN:
                                        root.gen((bool) lv_struct.lv_value.i);
                                        break;
                                    case value_kind_t::VALUE_INTEGER:
                                        root.gen(lv_struct.lv_value.i);
                                        break;
                                    case value_kind_t::VALUE_FLOAT:
                                        root.gen(lv_struct.lv_value.d);
                                        break;
                                    case value_kind_t::VALUE_JSON: {
                                        auto_mem<yajl_handle_t> parse_handle(
                                            yajl_free);
                                        json_ptr jp("");
                                        json_op jo(jp);

                                        jo.jo_ptr_callbacks
                                            = json_op::gen_callbacks;
                                        jo.jo_ptr_data = gen;
                                        parse_handle.reset(
                                            yajl_alloc(&json_op::ptr_callbacks,
                                                       nullptr,
                                                       &jo));

                                        const auto* json_in
                                            = (const unsigned char*)
                                                  lv_struct.text_value();
                                        auto json_len = lv_struct.text_length();

                                        if (yajl_parse(parse_handle.in(),
                                                       json_in,
                                                       json_len)
                                                != yajl_status_ok
                                            || yajl_complete_parse(
                                                   parse_handle.in())
                                                != yajl_status_ok)
                                        {
                                            log_error(
                                                "failed to parse json value: "
                                                "%.*s",
                                                (int) lv_struct.text_length(),
                                                lv_struct.text_value());
                                            root.gen(lv_struct.to_string());
                                        }
                                        break;
                                    }
                                    default:
                                        root.gen(lv_struct.to_string());
                                        break;
                                }
                            }
                        }

                        auto sf = gen.to_string_fragment();
                        sqlite3_result_text(
                            ctx, sf.data(), sf.length(), SQLITE_TRANSIENT);
                        sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                    } else {
                        switch (lv_iter->lv_meta.lvm_kind) {
                            case value_kind_t::VALUE_NULL:
                                sqlite3_result_null(ctx);
                                break;
                            case value_kind_t::VALUE_JSON: {
                                sqlite3_result_text(
                                    ctx,
                                    lv_iter->text_value(),
                                    lv_iter->text_length(),
                                    lv_iter->has_permanent_text()
                                        ? SQLITE_STATIC
                                        : SQLITE_TRANSIENT);
                                sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                                break;
                            }
                            case value_kind_t::VALUE_ANY:
                            case value_kind_t::VALUE_STRUCT:
                            case value_kind_t::VALUE_TEXT:
                            case value_kind_t::VALUE_XML: {
                                // Permanent text outlives the statement.
                                sqlite3_result_text(
                                    ctx,
                                    lv_iter->text_value(),
                                    lv_iter->text_length(),
                                    lv_iter->has_permanent_text()
                                        ? SQLITE_STATIC
                                        : SQLITE_TRANSIENT);
                                break;
                            }
                            case value_kind_t::VALUE_TIMESTAMP: {
                                auto* fmt = lf->get_format_ptr();
                                auto dts = fmt->build_time_scanner(
                                    lf->get_time_scanner());
                                exttm tm;
                                timeval tv;

                                if (dts.scan(lv_iter->text_value(),
                                             lv_iter->text_length(),
                                             fmt->get_timestamp_formats(),
                                             &tm,
                                             tv))
                                {
                                    char buffer[64];
                                    sql_strftime(buffer, sizeof(buffer), tv);
                                    sqlite3_result_text(ctx,
                                                        buffer,
                                                        strlen(buffer),
                                                        SQLITE_TRANSIENT);
                                } else {
                                    sqlite3_result_text(ctx,
                                                        lv_iter->text_value(),
                                                        lv_iter->text_length(),
                                                        SQLITE_TRANSIENT);
                                }
                                break;
                            }
                            case value_kind_t::VALUE_W3C_QUOTED:
                            case value_kind_t::VALUE_QUOTED:
                                if (lv_iter->text_length() == 0) {
                                    sqlite3_result_text(
                                        ctx, "", 0, SQLITE_STATIC);
                                } else {
                                    const char* text_value
                                        = lv_iter->text_value();
                                    size_t text_len = lv_iter->text_length();

                                    switch (text_value[0]) {
                                        case '\'':
                                        case '"': {
                                            char* val = (char*) sqlite3_malloc(
                                                text_len);

                                            if (val == nullptr) {
                                                sqlite3_result_error_nomem(ctx);
                                            } else {
                                                auto unquote_func
                                                    = lv_iter->lv_meta.lvm_kind
                                                        == value_kind_t::
                                                            VALUE_W3C_QUOTED
                                                    ? unquote_w3c
                                                    : unquote;

                                                size_t unquoted_len
                                                    = unquote_func(val,
                                                                   text_value,
                                                                   text_len);
                                                sqlite3_result_text(
                                                    ctx,
                                                    val,
                                                    unquoted_len,
                                                    sqlite3_free);
                                            }
                                            break;
                                        }
                                        default: {
                                            sqlite3_result_text(
                                                ctx,
                                                text_value,
                                                lv_iter->text_length(),
                                                SQLITE_TRANSIENT);
                                            break;
                                        }
                                    }
                                }
                                break;

                            case value_kind_t::VALUE_BOOLEAN:
                            case value_kind_t::VALUE_INTEGER:
                                sqlite3_result_int64(ctx, lv_iter->lv_value.i);
                                break;

                            case value_kind_t::VALUE_FLOAT:
                                sqlite3_result_double(ctx, lv_iter->lv_value.d);
                                break;

                            case value_kind_t::VALUE_UNKNOWN:
                            case value_kind_t::VALUE__MAX:
                                require(0);
                                break;
                        }
                    }
                } else {
                    sqlite3_result_null(ctx);
                }
            }
            break;
    }

    return SQLITE_OK;
}

static int
vt_rowid(sqlite3_vtab_cursor* cur, sqlite_int64* p_rowid)
{
    vtab_cursor* p_cur = (vtab_cursor*) cur;

    *p_rowid = (((uint64_t) p_cur->log_cursor.lc_curr_line) << 8)
        | (p_cur->log_cursor.lc_sub_index & 0xff);

    return SQLITE_OK;
}

void
log_cursor::reset(vis_line_t line_count)
{
    this->lc_format_name.clear();
    this->lc_pattern_name.clear();
    this->lc_opid_bloom_set = std::nullopt;
    this->lc_tid_bloom_set = std::nullopt;
    this->lc_opid_is_null = std::nullopt;
    this->lc_tid_is_null = std::nullopt;
    this->lc_level_constraint = std::nullopt;
    this->lc_log_path.clear();
    this->lc_last_log_path_match = nullptr;
    this->lc_last_log_path_mismatch = nullptr;
    this->lc_unique_path.clear();
    this->lc_last_unique_path_match = nullptr;
    this->lc_last_unique_path_mismatch = nullptr;
    this->lc_text.clear();
    this->lc_body.clear();
    if (this->lc_direction < 0) {
        this->lc_curr_line = line_count - 1_vl;
        this->lc_end_line = -1_vl;
    } else {
        this->lc_curr_line = 0_vl;
        this->lc_end_line = line_count;
    }
    this->lc_scanned_rows = 0;
    this->lc_indexed_columns.clear();
    this->lc_indexed_lines.clear();
    this->lc_indexed_lines_range = msg_range::empty();
    this->lc_unindexed_ranges.clear();
}

void
log_cursor::take_indexed_line(vis_line_t from)
{
    const auto indexed = this->lc_indexed_lines.back();

    while (!this->lc_unindexed_ranges.empty()) {
        const auto& range = this->lc_unindexed_ranges.back();
        const auto forward = this->lc_direction > 0;

        if (forward ? from >= range.second : from < range.first) {
            this->lc_unindexed_ranges.pop_back();
            continue;
        }

        const auto vl = forward ? std::max(from, range.first)
                                : std::min(from, range.second - 1_vl);
        if (forward ? vl < indexed : vl > indexed) {
            this->lc_curr_line = vl;
            return;
        }
        break;
    }

    this->lc_curr_line = indexed;
    this->lc_indexed_lines.pop_back();
}

void
log_cursor::update(unsigned char op, vis_line_t vl, constraint_t cons)
{
    // The constraint is turned into an inclusive range of lines, and the scan
    // is narrowed to it.  Which end of the scan each side of the range limits
    // depends on the direction: a forward scan goes up from lc_curr_line to
    // just before lc_end_line, a reverse scan goes down from lc_curr_line to
    // just after it.  When a line can hold more than one row, the bounds of
    // GT and LT are kept inclusive and the rows are left for SQLite to check.
    const auto unique = cons == constraint_t::unique;
    std::optional<vis_line_t> low;
    std::optional<vis_line_t> high;

    switch (op) {
        case SQLITE_INDEX_CONSTRAINT_EQ:
            low = vl;
            high = vl;
            break;
        case SQLITE_INDEX_CONSTRAINT_GE:
            low = vl;
            break;
        case SQLITE_INDEX_CONSTRAINT_GT:
            low = unique ? vl + 1_vl : vl;
            break;
        case SQLITE_INDEX_CONSTRAINT_LE:
            high = vl;
            break;
        case SQLITE_INDEX_CONSTRAINT_LT:
            high = unique ? vl - 1_vl : vl;
            break;
        default:
            return;
    }

    if (this->lc_direction > 0) {
        if (low && this->lc_curr_line < low.value()) {
            this->lc_curr_line = low.value();
        }
        if (high && high.value() + 1_vl < this->lc_end_line) {
            this->lc_end_line = high.value() + 1_vl;
        }
    } else {
        if (high && high.value() < this->lc_curr_line) {
            this->lc_curr_line = high.value();
        }
        if (low && this->lc_end_line < low.value() - 1_vl) {
            this->lc_end_line = low.value() - 1_vl;
        }
    }
#ifdef DEBUG_INDEXING
    log_debug("log_cursor::update(%s, %d) -> (%d:%d:%d)",
              sql_constraint_op_name(op),
              vl,
              this->lc_curr_line,
              this->lc_end_line,
              this->lc_direction);
#endif
}

void
log_cursor::advance()
{
    if (!this->lc_indexed_lines.empty()
        && this->lc_indexed_lines_range.contains(this->lc_curr_line))
    {
#ifdef DEBUG_INDEXING
        log_debug("going to next line from index %d", (int) this->lc_curr_line);
#endif
        this->take_indexed_line(this->lc_curr_line + this->lc_direction);
    } else {
#ifdef DEBUG_INDEXING
        log_debug("stepping to next line %d + %d",
                  (int) this->lc_curr_line,
                  (int) this->lc_direction);
#endif
        this->lc_curr_line += this->lc_direction;
        // A scan that starts outside of the indexed range can step onto the
        // first of the indexed lines, which must not be visited again.
        if (!this->lc_indexed_lines.empty()
            && this->lc_indexed_lines.back() == this->lc_curr_line)
        {
            this->lc_indexed_lines.pop_back();
        }
    }
    this->lc_sub_index = 0;
}

bool
log_cursor::extract_context::is_column_used(int column_index) const
{
    if (column_index >= 63) {
        column_index = 63;
    }

    return this->ec_cols_used & (1ULL << column_index);
}
bool
log_cursor::extract_context::is_column_used(const logline_value_meta& lvm) const
{
    if (!lvm.lvm_column.is<logline_value_meta::table_column>()) {
        return true;  // XXX
    }

    return this->is_column_used(
        lvm.lvm_column.get<logline_value_meta::table_column>().value
        + VT_COL_COUNT);
}

log_cursor::string_constraint::string_constraint(unsigned char op,
                                                 std::string value)
    : sc_op(op), sc_value(std::move(value))
{
    // REGEXP's pattern as is; LIKE's and GLOB's translated to PCRE, so
    // that matches() and matches_text() search with the same pattern.
    std::optional<std::string> pattern;
    switch (op) {
        case SQLITE_INDEX_CONSTRAINT_REGEXP:
            pattern = this->sc_value;
            break;
        case SQLITE_INDEX_CONSTRAINT_LIKE:
            pattern = lnav::wildcards::like_to_pcre(
                string_fragment::from_str(this->sc_value));
            break;
        case SQLITE_INDEX_CONSTRAINT_GLOB:
            pattern = lnav::wildcards::glob_to_pcre(
                string_fragment::from_str(this->sc_value));
            break;
        default:
            break;
    }
    if (!pattern) {
        return;
    }

    auto compile_res = lnav::pcre2pp::code::from(pattern.value());
    if (compile_res.isErr()) {
        auto ce = compile_res.unwrapErr();
        log_error("unable to compile the pattern of a constraint: %s -- %s",
                  pattern->c_str(),
                  ce.get_message().c_str());
    } else {
        this->sc_pattern = compile_res.unwrap().to_shared();
    }
}

bool
log_cursor::string_constraint::matches(const std::string& sf) const
{
    switch (this->sc_op) {
        case SQLITE_INDEX_CONSTRAINT_EQ:
        case SQLITE_INDEX_CONSTRAINT_IS:
            return sf == this->sc_value;
        case SQLITE_INDEX_CONSTRAINT_NE:
        case SQLITE_INDEX_CONSTRAINT_ISNOT:
            return sf != this->sc_value;
        case SQLITE_INDEX_CONSTRAINT_GT:
            return sf > this->sc_value;
        case SQLITE_INDEX_CONSTRAINT_LE:
            return sf <= this->sc_value;
        case SQLITE_INDEX_CONSTRAINT_LT:
            return sf < this->sc_value;
        case SQLITE_INDEX_CONSTRAINT_GE:
            return sf >= this->sc_value;
        case SQLITE_INDEX_CONSTRAINT_LIKE:
        case SQLITE_INDEX_CONSTRAINT_GLOB:
        case SQLITE_INDEX_CONSTRAINT_REGEXP:
            if (this->sc_pattern == nullptr) {
                switch (this->sc_op) {
                    case SQLITE_INDEX_CONSTRAINT_LIKE:
                        return sqlite3_strlike(
                                   this->sc_value.c_str(), sf.c_str(), 0)
                            == 0;
                    case SQLITE_INDEX_CONSTRAINT_GLOB:
                        return sqlite3_strglob(this->sc_value.c_str(),
                                               sf.c_str())
                            == 0;
                    default:
                        // So that SQLite runs the regexp and reports the
                        // error.
                        return true;
                }
            }
            // The strings here, like paths, aren't known to be valid UTF-8,
            // so PCRE checks them.  As with the message text, LIKE's pattern
            // can match more than SQLite's, which applies the constraint
            // too.
            return this->matches_text(string_fragment::from_str(sf), false);
        case SQLITE_INDEX_CONSTRAINT_ISNOTNULL:
            return true;
        default:
            return false;
    }
}

bool
log_cursor::string_constraint::matches_text(string_fragment sf,
                                            bool valid_utf) const
{
    switch (this->sc_op) {
        case SQLITE_INDEX_CONSTRAINT_REGEXP:
        case SQLITE_INDEX_CONSTRAINT_LIKE:
        case SQLITE_INDEX_CONSTRAINT_GLOB:
            break;
        default:
            return true;
    }
    if (this->sc_pattern == nullptr) {
        // The pattern didn't compile or translate: SQLite decides (and
        // reports a bad one).
        return true;
    }
    // PCRE2_NO_UTF_CHECK only for text lnav has validated: on invalid UTF-8
    // it's undefined behavior.
    return this->sc_pattern->find_in(sf, valid_utf ? PCRE2_NO_UTF_CHECK : 0)
        .match([](lnav::pcre2pp::matcher::found) { return true; },
               [](lnav::pcre2pp::matcher::not_found) { return false; },
               [this](lnav::pcre2pp::matcher::error) {
                   // Invalid UTF-8: sql regexp() doesn't match it, but LIKE
                   // and GLOB match bytes whatever they are, so SQLite
                   // decides those.
                   return this->sc_op != SQLITE_INDEX_CONSTRAINT_REGEXP;
               });
}

struct vtab_time_range {
    std::optional<std::chrono::microseconds> vtr_begin;
    std::optional<std::chrono::microseconds> vtr_end;

    bool empty() const { return !this->vtr_begin && !this->vtr_end; }

    void add(const std::chrono::microseconds& us)
    {
        if (!this->vtr_begin || us < this->vtr_begin) {
            this->vtr_begin = us;
        }
        if (!this->vtr_end || this->vtr_end < us) {
            this->vtr_end = us;
        }
    }
};

/**
 * Turns the constraints vt_filter() was given into the cursor's scan: its
 * range of lines, the rows from an index, and the checks is_valid() does on
 * each row.  The line number, level, format, pattern, and indexed column
 * constraints go straight to the cursor as they are added.  The rest are
 * collected here, since choosing how to use an index can throw them out, and
 * handed to the cursor by apply().
 */
class vt_filter_constraints {
public:
    vt_filter_constraints(log_vtab* vt, log_cursor& lc)
        : fc_vt(vt), fc_cursor(lc)
    {
    }

    /** Adds one of the constraints vt_best_index() kept, with its value. */
    void add(const sqlite3_index_info::sqlite3_index_constraint& cons,
             int argc,
             sqlite3_value** argv,
             int argi);

    /** Sets up the cursor's scan from the constraints that were added. */
    void apply();

private:
    void add_time(unsigned char op, std::chrono::microseconds us);
    void add_log_time(unsigned char op, sqlite3_value* val);
    void add_footer(int32_t orig_col,
                    log_footer_columns footer_column,
                    unsigned char op,
                    int argc,
                    sqlite3_value** argv,
                    int argi);
    void add_opid(string_key opid);
    void add_thread_id(string_key tid);
    void add_path(unsigned char op, const std::string& path, bool unique);
    void add_file_line(unsigned char op, sqlite3_value* val);
    /**
     * `log_mark = 1` (or `IS 1`): the marked rows, from the view's user
     * bookmarks, become a row list like `log_line IN (...)`'s, so the scan
     * visits only them instead of every row.  Any other value is left to
     * SQLite.
     */
    void add_mark(unsigned char op, sqlite3_value* val);
    /**
     * `log_comment`, `log_tags`, `log_user_tags`, or `log_annotations IS
     * NOT NULL`: the rows with notes, from the view's meta bookmarks, become
     * a row list like add_mark()'s.  SQLite still checks the column on each
     * of them, since the bookmarks hold the rows with any of the notes.
     */
    void add_meta(unsigned char op);
    /** Narrows the row list to [lines] (sorted, without duplicates). */
    void add_line_list(std::vector<vis_line_t> lines);
    void add_indexed_column(int col, unsigned char op, sqlite3_value* val);

    /**
     * Narrows the scan to the rows that can hold the log_file_line range in
     * the files the path constraints allow.  A file's lines are in time
     * order, so the rows for its lines in the range sit between the first row
     * at the time of the lowest line and the last row at the time of the
     * highest.  Rows from other files in there are left for the path
     * constraints and SQLite to reject.
     */
    void narrow_by_file_line();

    /**
     * Picks the rows from a table that knows them or from the column
     * indexes, or a scan that fills in the indexes.
     */
    void narrow_by_index();

    /** Narrows the cursor's range of lines to the time range. */
    void narrow_by_time();

    /**
     * Makes the cursor's indexed rows cover the whole scan, for rows that are
     * known up front (a table's, or a log_line IN list's): add_known_lines()
     * puts them in once the time range has narrowed the scan.
     */
    void cover_scan();

    /** Puts the rows the table knew that are inside the scan on the cursor. */
    void add_known_lines();

    vtab_time_range& time_range();

    log_vtab* fc_vt;
    log_cursor& fc_cursor;
    std::optional<vtab_time_range> fc_time_range;
    std::optional<simple_bloom_set> fc_opid_bloom_set;
    std::optional<simple_bloom_set> fc_tid_bloom_set;
    std::optional<bool> fc_opid_is_null;
    std::optional<bool> fc_tid_is_null;
    std::vector<log_cursor::string_constraint> fc_log_path;
    std::vector<log_cursor::string_constraint> fc_unique_path;
    // Rows a table gave for an indexed column (see lines_for_values()), in
    // order, when it knew all of the column's values.
    const std::vector<vis_line_t>* fc_known_lines{nullptr};
    // The rows the table gave, for some or all of the values.
    std::vector<vis_line_t> fc_table_lines;
    // The rows of a `log_line IN (...)` list or of `log_mark = 1` (in both,
    // when there are both), sorted, without duplicates, or nullopt without
    // either.
    std::optional<std::vector<vis_line_t>> fc_line_list;
    // The inclusive range of log_file_line from its constraints.
    std::optional<int64_t> fc_file_line_low;
    std::optional<int64_t> fc_file_line_high;
};

vtab_time_range&
vt_filter_constraints::time_range()
{
    if (!this->fc_time_range) {
        this->fc_time_range = vtab_time_range{};
    }
    return this->fc_time_range.value();
}

void
vt_filter_constraints::add(
    const sqlite3_index_info::sqlite3_index_constraint& cons,
    int argc,
    sqlite3_value** argv,
    int argi)
{
    auto col = cons.iColumn;
    auto op = cons.op;

#ifdef DEBUG_INDEXING
    auto colname = this->fc_vt->vi->get_column_name(col);
    log_info("adding constraint (%d) %.*s %s",
             col,
             (int) colname.length(),
             colname.data(),
             sql_constraint_op_name(op));
#endif
    switch (col) {
        case VT_COL_LINE_NUMBER: {
            if (op == LNAV_INDEX_CONSTRAINT_IN) {
                // The whole list at once (vt_best_index asked for it with
                // sqlite3_vtab_in()): its rows are the scan's, in order, so
                // ORDER BY log_line ... LIMIT stops early.
                std::vector<vis_line_t> lines;
                sqlite3_value* in_val = nullptr;
                for (auto rc = sqlite3_vtab_in_first(argv[argi], &in_val);
                     rc == SQLITE_OK && in_val != nullptr;
                     rc = sqlite3_vtab_in_next(argv[argi], &in_val))
                {
                    // NULL = anything is never true, so it matches no rows.
                    if (sqlite3_value_type(in_val) == SQLITE_NULL) {
                        continue;
                    }
                    lines.emplace_back(sqlite3_value_int64(in_val));
                }
                std::sort(lines.begin(), lines.end());
                lines.erase(std::unique(lines.begin(), lines.end()),
                            lines.end());
                if (this->fc_line_list) {
                    // Another list for log_line: the rows in both.
                    std::vector<vis_line_t> both;
                    std::set_intersection(this->fc_line_list->begin(),
                                          this->fc_line_list->end(),
                                          lines.begin(),
                                          lines.end(),
                                          std::back_inserter(both));
                    lines = std::move(both);
                }
                this->fc_line_list = std::move(lines);
                break;
            }

            auto vl = vis_line_t(sqlite3_value_int64(argv[argi]));

            this->fc_cursor.update(op, vl, log_cursor::constraint_t::unique);
            break;
        }
        case VT_COL_LEVEL: {
            if (sqlite3_value_type(argv[argi]) != SQLITE3_TEXT) {
                return;
            }

            auto sf = from_sqlite<string_fragment>()(argc, argv, argi);
            auto level = string2level(sf.data(), sf.length());

            this->fc_cursor.lc_level_constraint = log_cursor::level_constraint{
                op,
                level,
            };
            break;
        }
        case VT_COL_LOG_TIME:
            this->add_log_time(op, argv[argi]);
            break;
        default: {
            const auto footer_start
                = VT_COL_COUNT + this->fc_vt->vi->vi_column_count;
            if (col >= footer_start) {
                auto footer_col
                    = static_cast<log_footer_columns>(col - footer_start);
                this->add_footer(col, footer_col, op, argc, argv, argi);
            } else {
                this->add_indexed_column(col, op, argv[argi]);
            }
            break;
        }
    }
}

void
vt_filter_constraints::add_time(unsigned char op, std::chrono::microseconds us)
{
    switch (op) {
        case SQLITE_INDEX_CONSTRAINT_EQ:
        case SQLITE_INDEX_CONSTRAINT_IS:
            this->time_range().add(us);
            break;
        case SQLITE_INDEX_CONSTRAINT_GT:
        case SQLITE_INDEX_CONSTRAINT_GE:
            this->time_range().vtr_begin = us;
            break;
        case SQLITE_INDEX_CONSTRAINT_LT:
        case SQLITE_INDEX_CONSTRAINT_LE:
            this->time_range().vtr_end = us;
            break;
    }
}

void
vt_filter_constraints::add_log_time(unsigned char op, sqlite3_value* val)
{
    if (sqlite3_value_type(val) != SQLITE3_TEXT) {
        log_warning(
            "  log_time constraint is not text, index will not be "
            "applied: value_type=%d",
            sqlite3_value_type(val));
        return;
    }

    const auto* datestr = (const char*) sqlite3_value_text(val);
    auto datelen = sqlite3_value_bytes(val);
    date_time_scanner dts;
    timeval tv;
    exttm mytm;

    const auto* date_end = dts.scan(datestr, datelen, nullptr, &mytm, tv);
    if (date_end != (datestr + datelen)) {
        log_warning(
            "  log_time constraint is not a valid datetime, "
            "index will not be applied: %s",
            datestr);
        return;
    }

    this->add_time(op, to_us(tv));
}

void
vt_filter_constraints::add_footer(int32_t orig_col,
                                  log_footer_columns footer_column,
                                  unsigned char op,
                                  int argc,
                                  sqlite3_value** argv,
                                  int argi)
{
    switch (footer_column) {
        case log_footer_columns::time_msecs: {
            // A millisecond covers a thousand microseconds, and a message
            // anywhere in it has that log_time_msecs, so the range runs to
            // the end of the millisecond for an upper bound.  SQLite still
            // checks the constraint itself, so the range only has to hold
            // every row that can match.
            const auto value = sqlite3_value_int64(argv[argi]);
            const auto first_us
                = std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::milliseconds{value});
            const auto last_us = first_us + std::chrono::microseconds{999};
            switch (op) {
                case SQLITE_INDEX_CONSTRAINT_EQ:
                case SQLITE_INDEX_CONSTRAINT_IS:
                    this->add_time(op, first_us);
                    this->add_time(op, last_us);
                    break;
                case SQLITE_INDEX_CONSTRAINT_LT:
                case SQLITE_INDEX_CONSTRAINT_LE:
                    this->add_time(op, last_us);
                    break;
                default:
                    this->add_time(op, first_us);
                    break;
            }
            break;
        }
        case log_footer_columns::time_usecs: {
            this->add_time(
                op, std::chrono::microseconds{sqlite3_value_int64(argv[argi])});
            break;
        }
        case log_footer_columns::format: {
            const auto* format_name_str
                = (const char*) sqlite3_value_text(argv[argi]);

            if (format_name_str != nullptr) {
                this->fc_cursor.lc_format_name
                    = intern_string::lookup(format_name_str);
            }
            break;
        }
        case log_footer_columns::format_regex: {
            const auto* pattern_name_str
                = (const char*) sqlite3_value_text(argv[argi]);

            if (pattern_name_str != nullptr) {
                this->fc_cursor.lc_pattern_name
                    = intern_string::lookup(pattern_name_str);
            }
            break;
        }
        case log_footer_columns::opid:
        case log_footer_columns::user_opid: {
            if (op == SQLITE_INDEX_CONSTRAINT_ISNULL
                || op == SQLITE_INDEX_CONSTRAINT_ISNOTNULL)
            {
                this->fc_opid_is_null = op == SQLITE_INDEX_CONSTRAINT_ISNULL;
            } else if (op == LNAV_INDEX_CONSTRAINT_IN) {
                if (!this->fc_opid_bloom_set) {
                    this->fc_opid_bloom_set = simple_bloom_set{};
                }
                sqlite3_value* in_val = nullptr;
                size_t count = 0;
                auto rc = sqlite3_vtab_in_first(argv[argi], &in_val);
                for (; rc == SQLITE_OK && in_val != nullptr;
                     rc = sqlite3_vtab_in_next(argv[argi], &in_val))
                {
                    // NULL = anything is never true, so it matches no rows.
                    if (sqlite3_value_type(in_val) == SQLITE_NULL) {
                        continue;
                    }
                    auto opid_sk = from_sqlite<string_key>()(1, &in_val, 0);
                    this->add_opid(opid_sk);
                    count += 1;
                }
                log_info("added %zu opids for IN constraint -- %d", count, rc);
            } else {
                if (sqlite3_value_type(argv[argi]) != SQLITE3_TEXT) {
                    return;
                }
                if (!this->fc_opid_bloom_set) {
                    this->fc_opid_bloom_set = simple_bloom_set{};
                }
                auto opid_sf = from_sqlite<string_key>()(argc, argv, argi);
                this->add_opid(opid_sf);
            }
            break;
        }
        case log_footer_columns::path:
        case log_footer_columns::unique_path: {
            if (sqlite3_value_type(argv[argi]) != SQLITE3_TEXT) {
                return;
            }
            this->add_path(op,
                           from_sqlite<std::string>()(argc, argv, argi),
                           footer_column == log_footer_columns::unique_path);
            break;
        }
        case log_footer_columns::file_line:
            this->add_file_line(op, argv[argi]);
            break;
        case log_footer_columns::mark:
            this->add_mark(op, argv[argi]);
            break;
        case log_footer_columns::comment:
        case log_footer_columns::tags:
        case log_footer_columns::user_tags:
        case log_footer_columns::annotations:
            this->add_meta(op);
            break;
        case log_footer_columns::partition:
        case log_footer_columns::actual_time:
        case log_footer_columns::idle_msecs:
        case log_footer_columns::sticky_mark:
        case log_footer_columns::filters:
        case log_footer_columns::named_searches:
        case log_footer_columns::msg_line_count:
        case log_footer_columns::file_line_count:
        case log_footer_columns::raw_text:
        case log_footer_columns::line_hash:
        case log_footer_columns::opid_definition:
        case log_footer_columns::src_file:
        case log_footer_columns::src_line:
        case log_footer_columns::duration:
            break;
        case log_footer_columns::text:
        case log_footer_columns::body: {
            // REGEXP, LIKE, and GLOB are taken (see vt_best_index); a pattern
            // that isn't text is left to SQLite.
            if ((op != SQLITE_INDEX_CONSTRAINT_REGEXP
                 && op != SQLITE_INDEX_CONSTRAINT_LIKE
                 && op != SQLITE_INDEX_CONSTRAINT_GLOB)
                || sqlite3_value_type(argv[argi]) != SQLITE3_TEXT)
            {
                return;
            }
            auto& conses = footer_column == log_footer_columns::text
                ? this->fc_cursor.lc_text
                : this->fc_cursor.lc_body;
            conses.emplace_back(op,
                                from_sqlite<std::string>()(argc, argv, argi));
            break;
        }
        case log_footer_columns::line_link: {
            if (sqlite3_value_type(argv[argi]) != SQLITE3_TEXT) {
                return;
            }
            auto permalink = from_sqlite<std::string>()(argc, argv, argi);
            auto row_opt = this->fc_vt->lss->row_for_anchor(permalink);
            if (row_opt) {
                this->fc_cursor.update(
                    op, row_opt.value(), log_cursor::constraint_t::unique);
            } else {
                // No row has the link, so `log_line_link = ?` has no rows.
                // Left unconstrained, SQLite would compute every row's link
                // (a hash of its line) to compare: a scan of the whole log.
                // A row before the first narrows the scan to nothing, and
                // later constraints can only narrow it further.
                log_trace("could not find link: %s", permalink.c_str());
                if (op == SQLITE_INDEX_CONSTRAINT_EQ) {
                    this->fc_cursor.update(SQLITE_INDEX_CONSTRAINT_EQ,
                                           -1_vl,
                                           log_cursor::constraint_t::unique);
                }
            }
            break;
        }
        case log_footer_columns::thread_id: {
            if (op == SQLITE_INDEX_CONSTRAINT_ISNULL
                || op == SQLITE_INDEX_CONSTRAINT_ISNOTNULL)
            {
                this->fc_tid_is_null = op == SQLITE_INDEX_CONSTRAINT_ISNULL;
            } else if (op == LNAV_INDEX_CONSTRAINT_IN) {
                if (!this->fc_tid_bloom_set) {
                    this->fc_tid_bloom_set = simple_bloom_set{};
                }
                sqlite3_value* in_val = nullptr;
                for (auto rc = sqlite3_vtab_in_first(argv[argi], &in_val);
                     rc == SQLITE_OK && in_val != nullptr;
                     rc = sqlite3_vtab_in_next(argv[argi], &in_val))
                {
                    // NULL = anything is never true, so it matches no rows.
                    if (sqlite3_value_type(in_val) == SQLITE_NULL) {
                        continue;
                    }
                    this->add_thread_id(
                        from_sqlite<string_key>()(1, &in_val, 0));
                }
            } else {
                if (sqlite3_value_type(argv[argi]) != SQLITE3_TEXT) {
                    return;
                }
                if (!this->fc_tid_bloom_set) {
                    this->fc_tid_bloom_set = simple_bloom_set{};
                }
                this->add_thread_id(
                    from_sqlite<string_key>()(argc, argv, argi));
            }
            break;
        }
    }
}

void
vt_filter_constraints::add_opid(string_key opid)
{
    log_debug("adding opid constraint: %.*s", (int) opid.length(), opid.data());
    auto& tr = this->time_range();
    auto found = false;
    for (const auto& file_data : *this->fc_vt->lss) {
        auto* lf = file_data->get_file_ptr();
        if (lf == nullptr) {
            continue;
        }
        safe::ReadAccess<logfile::safe_opid_state> r_opid_map(lf->get_opids());
        const auto& iter = r_opid_map->los_opid_ranges.find(opid);
        if (iter == r_opid_map->los_opid_ranges.end()) {
            continue;
        }
#ifdef DEBUG_INDEXING
        log_info("constraining range to opid time: %lld - %lld",
                 iter->second.otr_range.tr_begin.count(),
                 iter->second.otr_range.tr_end.count());
#endif
        tr.add(iter->second.otr_range.tr_begin);
        tr.add(iter->second.otr_range.tr_end);
        // A message that was out of order is shown later than its own time.
        if (auto skewed_end = r_opid_map->los_skewed.end_for(opid)) {
            tr.add(skewed_end.value());
        }
        found = true;
    }

    if (found) {
        this->fc_opid_bloom_set->insert(opid.hash());
    } else {
        log_warning("no log files had an opid matching %.*s",
                    (int) opid.length(),
                    opid.data());
    }
}

void
vt_filter_constraints::add_thread_id(string_key tid)
{
    auto& tr = this->time_range();
    auto found = false;
    for (const auto& file_data : *this->fc_vt->lss) {
        auto* lf = file_data->get_file_ptr();
        if (lf == nullptr) {
            continue;
        }
        safe::ReadAccess<logfile::safe_thread_id_state> r_tid_map(
            lf->get_thread_ids());
        const auto& iter = r_tid_map->ltis_tid_ranges.find(tid);
        if (iter == r_tid_map->ltis_tid_ranges.end()) {
            continue;
        }
        tr.add(iter->second.titr_range.tr_begin);
        tr.add(iter->second.titr_range.tr_end);
        if (auto skewed_end = r_tid_map->ltis_skewed.end_for(tid)) {
            tr.add(skewed_end.value());
        }
        found = true;
    }

    if (found) {
        this->fc_tid_bloom_set->insert(tid.hash());
    }
}

void
vt_filter_constraints::add_path(unsigned char op,
                                const std::string& path,
                                bool unique)
{
    auto fn_constraint = log_cursor::string_constraint{op, path};
    auto found = false;

    auto& tr = this->time_range();
    for (const auto& file_data : *this->fc_vt->lss) {
        auto* lf = file_data->get_file_ptr();
        if (lf == nullptr) {
            continue;
        }
        const auto& lf_path = unique ? lf->get_unique_path()
                                     : lf->get_filename();
        if (fn_constraint.matches(lf_path)) {
            found = true;
            tr.add(lf->front().get_time<>());
            tr.add(lf->back().get_time<>());
        }
    }
    if (found) {
        auto& constraints = unique ? this->fc_unique_path : this->fc_log_path;
        constraints.emplace_back(std::move(fn_constraint));
    }
}

void
vt_filter_constraints::add_file_line(unsigned char op, sqlite3_value* val)
{
    auto set_low = [this](int64_t low) {
        if (!this->fc_file_line_low || this->fc_file_line_low.value() < low) {
            this->fc_file_line_low = low;
        }
    };
    auto set_high = [this](int64_t high) {
        if (!this->fc_file_line_high || high < this->fc_file_line_high.value())
        {
            this->fc_file_line_high = high;
        }
    };

    // SQLite still checks the constraint on each row, so the range only has
    // to hold every line that matches: a value with a fraction is rounded
    // outward, and a value that isn't a number doesn't narrow anything.
    double value;
    switch (sqlite3_value_numeric_type(val)) {
        case SQLITE_INTEGER:
            value = (double) sqlite3_value_int64(val);
            break;
        case SQLITE_FLOAT:
            value = sqlite3_value_double(val);
            break;
        case SQLITE_NULL:
            // A comparison with NULL is never true, so no line matches.
            set_low(1);
            set_high(0);
            return;
        default:
            return;
    }

    switch (op) {
        case SQLITE_INDEX_CONSTRAINT_EQ:
            set_low((int64_t) std::floor(value));
            set_high((int64_t) std::ceil(value));
            break;
        case SQLITE_INDEX_CONSTRAINT_GT:
        case SQLITE_INDEX_CONSTRAINT_GE:
            set_low((int64_t) std::floor(value));
            break;
        case SQLITE_INDEX_CONSTRAINT_LT:
        case SQLITE_INDEX_CONSTRAINT_LE:
            set_high((int64_t) std::ceil(value));
            break;
    }
}

void
vt_filter_constraints::narrow_by_file_line()
{
    if (!this->fc_file_line_low && !this->fc_file_line_high) {
        return;
    }

    auto low = std::max(this->fc_file_line_low.value_or(1), (int64_t) 1);
    auto high = this->fc_file_line_high.value_or(INT64_MAX);
    auto& lss = *this->fc_vt->lss;
    std::optional<vis_line_t> min_vl;
    std::optional<vis_line_t> max_vl;
    const auto path_matches
        = [](const std::vector<log_cursor::string_constraint>& conses,
             const std::string& path) {
              return std::all_of(
                  conses.begin(), conses.end(), [&path](const auto& cons) {
                      return cons.matches(path);
                  });
          };

    for (auto iter = lss.begin(); low <= high && iter != lss.end(); ++iter) {
        if (!(*iter)->is_visible()) {
            continue;
        }
        auto* lf = (*iter)->get_file_ptr();
        if (lf->size() == 0
            || !path_matches(this->fc_log_path, lf->get_filename())
            || !path_matches(this->fc_unique_path, lf->get_unique_path()))
        {
            continue;
        }

        auto first_ll = lf->find_line_number(low);
        if (first_ll == lf->end()) {
            continue;
        }
        // The line before the first one past the range is the last in it.
        auto past_ll = high == INT64_MAX ? lf->end()
                                         : lf->find_line_number(high + 1);
        if (past_ll == first_ll) {
            continue;
        }
        auto last_ll = std::prev(past_ll);

        auto lo_opt = lss.find_from_time(first_ll->get_timeval());
        if (!lo_opt) {
            continue;
        }
        auto hi_opt = lss.find_from_time(
            to_timeval(last_ll->get_time<>() + std::chrono::microseconds{1}));
        auto hi = hi_opt ? hi_opt.value() - 1_vl
                         : vis_line_t(lss.text_line_count()) - 1_vl;
        if (hi < lo_opt.value()) {
            continue;
        }
        if (!min_vl || lo_opt.value() < min_vl.value()) {
            min_vl = lo_opt.value();
        }
        if (!max_vl || max_vl.value() < hi) {
            max_vl = hi;
        }
    }

    if (!min_vl) {
        log_info("log_file_line range [%lld:%lld] has no rows",
                 (long long) low,
                 (long long) high);
        // A row before the first narrows the scan to nothing.
        this->fc_cursor.update(SQLITE_INDEX_CONSTRAINT_EQ,
                               -1_vl,
                               log_cursor::constraint_t::unique);
        return;
    }

    log_info("log_file_line range [%lld:%lld] is in rows [%d:%d]",
             (long long) low,
             (long long) high,
             (int) min_vl.value(),
             (int) max_vl.value());
    this->fc_cursor.update(SQLITE_INDEX_CONSTRAINT_GE,
                           min_vl.value(),
                           log_cursor::constraint_t::unique);
    this->fc_cursor.update(SQLITE_INDEX_CONSTRAINT_LE,
                           max_vl.value(),
                           log_cursor::constraint_t::unique);
}

void
vt_filter_constraints::add_indexed_column(int col,
                                          unsigned char op,
                                          sqlite3_value* val)
{
    if (op == LNAV_INDEX_CONSTRAINT_IN) {
        // The whole IN list at once (vt_best_index asked for it with
        // sqlite3_vtab_in()): each value's rows are looked up and merged
        // by narrow_by_index().
        std::vector<std::string> in_values;
        sqlite3_value* in_val = nullptr;
        for (auto rc = sqlite3_vtab_in_first(val, &in_val);
             rc == SQLITE_OK && in_val != nullptr;
             rc = sqlite3_vtab_in_next(val, &in_val))
        {
            const auto* text = (const char*) sqlite3_value_text(in_val);
            if (text != nullptr) {
                in_values.emplace_back(text,
                                       (size_t) sqlite3_value_bytes(in_val));
            }
        }
        this->fc_cursor.lc_indexed_columns.emplace_back(col,
                                                        std::move(in_values));
        return;
    }

    const auto* value = (const char*) sqlite3_value_text(val);
    if (value == nullptr) {
        return;
    }

    auto value_len = (size_t) sqlite3_value_bytes(val);

#ifdef DEBUG_INDEXING
    log_debug("adding index request for column %d = %s", col, value);
#endif

    this->fc_cursor.lc_indexed_columns.emplace_back(
        col,
        log_cursor::string_constraint{
            op,
            std::string{value, value_len},
        });
}

void
vt_filter_constraints::add_mark(unsigned char op, sqlite3_value* val)
{
    if (op != SQLITE_INDEX_CONSTRAINT_EQ && op != SQLITE_INDEX_CONSTRAINT_IS) {
        return;
    }
    const auto type = sqlite3_value_numeric_type(val);
    if ((type != SQLITE_INTEGER && type != SQLITE_FLOAT)
        || sqlite3_value_double(val) != 1.0)
    {
        // `log_mark = 0` is nearly every row, so a scan is what it needs.
        return;
    }

    // The view's user bookmarks are the marked rows, sorted and without
    // duplicates.  A row they miss would be a row log_mark misses, since
    // both are kept by textview_curses::set_user_mark() and
    // logfile_sub_source::text_mark().
    const auto& bv
        = this->fc_vt->tc->get_bookmarks()[&textview_curses::BM_USER];
    std::vector<vis_line_t> lines{bv.bv_tree.begin(), bv.bv_tree.end()};
    log_debug("log_mark = 1: %zu marked rows", lines.size());
    this->add_line_list(std::move(lines));
}

void
vt_filter_constraints::add_meta(unsigned char op)
{
    if (op != SQLITE_INDEX_CONSTRAINT_ISNOTNULL) {
        return;
    }

    // The view's meta bookmarks are the rows with a comment, tags (the
    // user's or a format's), or annotations, kept with them by
    // textview_curses::set_user_mark() and, for a format's tags, by
    // logfile_sub_source's rebuild.  A row they miss would be a row whose
    // notes don't show in the view either.
    const auto& bv
        = this->fc_vt->tc->get_bookmarks()[&textview_curses::BM_META];
    std::vector<vis_line_t> lines{bv.bv_tree.begin(), bv.bv_tree.end()};
    log_debug("notes IS NOT NULL: %zu rows with notes", lines.size());
    this->add_line_list(std::move(lines));
}

void
vt_filter_constraints::add_line_list(std::vector<vis_line_t> lines)
{
    if (this->fc_line_list) {
        std::vector<vis_line_t> both;
        std::set_intersection(this->fc_line_list->begin(),
                              this->fc_line_list->end(),
                              lines.begin(),
                              lines.end(),
                              std::back_inserter(both));
        lines = std::move(both);
    }
    this->fc_line_list = std::move(lines);
}

void
vt_filter_constraints::apply()
{
    this->narrow_by_file_line();
    if (this->fc_line_list) {
        // A log_line IN list says which rows; the indexed columns are left
        // to SQLite's own check of their constraints on those rows, rather
        // than looking them up (or scanning to index them) as well.
        this->fc_cursor.lc_indexed_columns.clear();
        this->cover_scan();
    }
    this->narrow_by_index();
    this->narrow_by_time();
    if (this->fc_line_list) {
        this->fc_known_lines = &this->fc_line_list.value();
    }
    this->add_known_lines();

    this->fc_cursor.lc_opid_bloom_set = this->fc_opid_bloom_set;
    this->fc_cursor.lc_tid_bloom_set = this->fc_tid_bloom_set;
    this->fc_cursor.lc_opid_is_null = this->fc_opid_is_null;
    this->fc_cursor.lc_tid_is_null = this->fc_tid_is_null;
    this->fc_cursor.lc_log_path = std::move(this->fc_log_path);
    this->fc_cursor.lc_unique_path = std::move(this->fc_unique_path);
}

void
vt_filter_constraints::narrow_by_index()
{
    if (this->fc_cursor.lc_curr_line == this->fc_cursor.lc_end_line) {
    } else if (!this->fc_cursor.lc_indexed_columns.empty()) {
        auto min_index_range = msg_range::invalid();
        auto scan_range
            = msg_range::empty()
                  .expand_to(this->fc_cursor.lc_curr_line)
                  .expand_to(
                      this->fc_cursor.lc_end_line
                      - (this->fc_cursor.lc_direction > 0 ? 1_vl : -1_vl))
                  .get_valid()
                  .value();
        // A table may already know the rows with a value (all_logs knows a
        // log statement's rows from the statement map), which saves scanning
        // to fill the column's index.  The values it doesn't know are left
        // for the column index.
        if (this->fc_cursor.lc_indexed_columns.size() == 1) {
            auto& icol = this->fc_cursor.lc_indexed_columns.front();
            std::vector<std::string> unknown;
            if (icol.cc_in) {
                this->fc_vt->vi->lines_for_values(icol.cc_column,
                                                  icol.cc_in_values,
                                                  *this->fc_vt->lss,
                                                  this->fc_table_lines,
                                                  unknown);
                if (icol.cc_in_values.size() > 1) {
                    auto& lines = this->fc_table_lines;
                    std::sort(lines.begin(), lines.end());
                    lines.erase(std::unique(lines.begin(), lines.end()),
                                lines.end());
                }
                icol.cc_in_values = std::move(unknown);
                if (icol.cc_in_values.empty()) {
                    this->fc_known_lines = &this->fc_table_lines;
                }
            } else if (icol.cc_constraint.sc_op == SQLITE_INDEX_CONSTRAINT_EQ) {
                this->fc_vt->vi->lines_for_values(icol.cc_column,
                                                  {icol.cc_constraint.sc_value},
                                                  *this->fc_vt->lss,
                                                  this->fc_table_lines,
                                                  unknown);
                if (unknown.empty()) {
                    this->fc_known_lines = &this->fc_table_lines;
                }
            }
        }
        if (this->fc_known_lines != nullptr) {
            log_info("table knows the %zu lines for column %d",
                     this->fc_known_lines->size(),
                     this->fc_cursor.lc_indexed_columns.front().cc_column);
            // The rows are added once the other constraints have narrowed
            // the scan, below.
            this->fc_cursor.lc_indexed_columns.clear();
            this->cover_scan();
        } else {
            for (const auto& icol : this->fc_cursor.lc_indexed_columns) {
                auto& coli = this->fc_vt->vi->vi_column_indexes[icol.cc_column];
                sync_column_index(coli, *this->fc_vt->lss);

                {
                    auto col_valid_opt = coli.ci_indexed_range.get_valid();
                    if (col_valid_opt) {
                        log_debug("column %d valid range [%d:%d)",
                                  icol.cc_column,
                                  (int) col_valid_opt->v_min_line,
                                  (int) col_valid_opt->v_max_line);
                    }
                }

                min_index_range.intersect(coli.ci_indexed_range);
            }

            auto add_indexed_lines = [&](const auto& lines) {
                for (auto vl : lines) {
                    if (!scan_range.contains(vl)) {
#ifdef DEBUG_INDEXING
                        log_debug(
                            "indexed line %d is outside of scan range [%d:%d)",
                            vl,
                            scan_range.v_min_line,
                            scan_range.v_max_line);
#endif
                        continue;
                    }

                    if (!min_index_range.contains(vl)) {
#ifdef DEBUG_INDEXING
                        log_debug(
                            "indexed line %d is outside of the min index range",
                            vl);
#endif
                        continue;
                    }

#ifdef DEBUG_INDEXING
                    log_debug("adding indexed line %d", vl);
#endif
                    this->fc_cursor.lc_indexed_lines.push_back(vl);
                }
            };
            // The rows the table knew for some of an IN list's values, the
            // same as the column index's rows for the others.
            add_indexed_lines(this->fc_table_lines);
            for (const auto& icol : this->fc_cursor.lc_indexed_columns) {
                const auto& coli
                    = this->fc_vt->vi->vi_column_indexes[icol.cc_column];
                auto add_value = [&](const std::string& value) {
                    auto iter = coli.ci_value_to_lines.find(value);
                    if (iter != coli.ci_value_to_lines.end()) {
                        add_indexed_lines(iter->second);
                    }
                };

                if (icol.cc_in) {
                    for (const auto& value : icol.cc_in_values) {
                        add_value(value);
                    }
                } else {
                    add_value(icol.cc_constraint.sc_value);
                }
            }
            this->fc_cursor.lc_indexed_lines_range = min_index_range;

#if 0
            if (max_indexed_line && max_indexed_line.value() > 0_vl) {
                this->fc_cursor.lc_indexed_lines.push_back(
                    max_indexed_line.value());
            }
#endif

            auto index_valid_opt = min_index_range.get_valid();
            const auto index_covers_scan
                = min_index_range.contains(scan_range.v_min_line)
                && min_index_range.contains(scan_range.v_max_line - 1_vl);
            if (!index_covers_scan && this->fc_time_range
                && !this->fc_time_range->empty())
            {
                // Populating the index means scanning every line of the range,
                // so the other constraints would have to go, the time range
                // included.  A time range already narrows the scan to a window,
                // which is usually far cheaper than a full scan, so scan that
                // instead and leave the index as it is.  SQLite still checks
                // the indexed constraints itself, so the rows are the same.
                log_debug(
                    "time range given, scanning it instead of populating "
                    "the index scan_range[%d:%d)",
                    (int) scan_range.v_min_line,
                    (int) scan_range.v_max_line);
                this->fc_cursor.lc_indexed_columns.clear();
                this->fc_cursor.lc_indexed_lines.clear();
                this->fc_cursor.lc_indexed_lines_range = msg_range::empty();
            } else if (!index_covers_scan) {
                log_debug(
                    "scan needed to populate index, clearing other indexes "
                    "scan_range[%d:%d)",
                    (int) scan_range.v_min_line,
                    (int) scan_range.v_max_line);
                this->fc_cursor.lc_level_constraint = std::nullopt;
                this->fc_opid_bloom_set = std::nullopt;
                this->fc_tid_bloom_set = std::nullopt;
                this->fc_opid_is_null = std::nullopt;
                this->fc_tid_is_null = std::nullopt;
                this->fc_time_range = std::nullopt;
                this->fc_log_path.clear();
                this->fc_unique_path.clear();

                if (index_valid_opt) {
                    log_debug("  min_index_range[%d:%d)",
                              (int) index_valid_opt->v_min_line,
                              (int) index_valid_opt->v_max_line);
                    auto drop_indexes = [this]() {
                        for (const auto& icol :
                             this->fc_cursor.lc_indexed_columns)
                        {
                            this->fc_vt->vi->vi_column_indexes.erase(
                                icol.cc_column);
                        }
                        this->fc_cursor.lc_indexed_lines.clear();
                        this->fc_cursor.lc_indexed_lines_range
                            = msg_range::empty();
                    };
                    auto dropped = false;

                    if (scan_range.v_min_line < index_valid_opt->v_min_line
                        && index_valid_opt->v_max_line < scan_range.v_max_line)
                    {
                        drop_indexes();
                        dropped = true;
                    } else if (scan_range.v_max_line
                                   < index_valid_opt->v_min_line
                               || scan_range.v_min_line
                                   >= index_valid_opt->v_max_line)
                    {
                        this->fc_cursor.lc_indexed_lines.clear();
                        this->fc_cursor.lc_indexed_lines_range
                            = msg_range::empty();
                        if (this->fc_cursor.lc_direction < 0) {
                            if (scan_range.v_max_line
                                < index_valid_opt->v_min_line)
                            {
                                this->fc_cursor.lc_curr_line
                                    = index_valid_opt->v_min_line - 1_vl;
                            } else {
                                this->fc_cursor.lc_end_line
                                    = index_valid_opt->v_max_line - 1_vl;
                            }
                        } else {
                            if (scan_range.v_max_line
                                < index_valid_opt->v_min_line)
                            {
                                this->fc_cursor.lc_end_line
                                    = index_valid_opt->v_min_line;
                            } else {
                                this->fc_cursor.lc_curr_line
                                    = index_valid_opt->v_max_line;
                            }
                        }
                    }

                    // The indexed range is a single span that grows to each
                    // line the scan reaches.  A scan that starts away from it
                    // would stretch it over the lines in between as soon as it
                    // starts, and if it stops before getting there (a LIMIT),
                    // the index claims lines it never saw.  Start over from
                    // this scan so the range only covers what was scanned.
                    const auto scan_start = this->fc_cursor.lc_curr_line;
                    if (!dropped
                        && (scan_start < index_valid_opt->v_min_line - 1_vl
                            || index_valid_opt->v_max_line < scan_start))
                    {
                        log_debug("  scan starts at %d, away from the index",
                                  (int) scan_start);
                        drop_indexes();
                    }
                } else {
                    log_debug("  min_index_range::empty");
                    this->fc_cursor.lc_indexed_lines.clear();
                }
            } else if (index_valid_opt) {
                log_info("using existing index over range [%d:%d)",
                         (int) index_valid_opt->v_min_line,
                         (int) index_valid_opt->v_max_line);
                if (this->fc_cursor.lc_direction < 0) {
                    this->fc_cursor.lc_indexed_lines.push_back(
                        index_valid_opt->v_min_line - 1_vl);
                } else {
                    this->fc_cursor.lc_indexed_lines.push_back(
                        index_valid_opt->v_max_line);
                }
            }
        }

        if (this->fc_cursor.lc_direction < 0) {
            log_debug("ORDER BY is DESC, reversing indexed lines");
            std::sort(this->fc_cursor.lc_indexed_lines.begin(),
                      this->fc_cursor.lc_indexed_lines.end(),
                      std::less<>());
        } else {
            std::sort(this->fc_cursor.lc_indexed_lines.begin(),
                      this->fc_cursor.lc_indexed_lines.end(),
                      std::greater<>());
        }

#ifdef DEBUG_INDEXING
        log_debug("indexed lines:");
        for (auto indline : this->fc_cursor.lc_indexed_lines) {
            log_debug("  %d", (int) indline);
        }
#endif
    }
}

void
vt_filter_constraints::narrow_by_time()
{
    if (!this->fc_time_range) {
#ifdef DEBUG_INDEXING
        log_info("not constrained by time");
#endif
    } else if (this->fc_time_range->empty()) {
#ifdef DEBUG_INDEXING
        log_warning("time range is empty");
#endif
        this->fc_cursor.lc_curr_line = this->fc_cursor.lc_end_line;
    } else {
#ifdef DEBUG_INDEXING
        log_info("constraining by time");
#endif
        // The time range is narrowed to a range of lines with update() so
        // that it is applied the right way around for the scan direction.
        if (this->fc_time_range->vtr_begin) {
            auto vl_opt = this->fc_vt->lss->row_for_time(
                to_timeval(this->fc_time_range->vtr_begin.value()));
            if (!vl_opt) {
#ifdef DEBUG_INDEXING
                log_warning("cannot find row with begin time: %d",
                            this->fc_time_range->vtr_begin.value().count());
#endif
                this->fc_cursor.lc_curr_line = this->fc_cursor.lc_end_line;
            } else {
#ifdef DEBUG_INDEXING
                log_debug("found row with begin time: %d -> %d",
                          this->fc_time_range->vtr_begin.value().count(),
                          vl_opt.value());
#endif
                this->fc_cursor.update(SQLITE_INDEX_CONSTRAINT_GE,
                                       vl_opt.value(),
                                       log_cursor::constraint_t::unique);
            }
        }
        if (this->fc_time_range->vtr_end) {
            auto vl_max_opt = this->fc_vt->lss->row_for_time(
                to_timeval(this->fc_time_range->vtr_end.value()));
            if (vl_max_opt) {
                auto last_line = vl_max_opt.value() - 1_vl;
                auto win = this->fc_vt->lss->window_at(
                    vl_max_opt.value(),
                    vis_line_t(this->fc_vt->lss->text_line_count()));
                for (const auto& msg_info : *win) {
                    if (this->fc_time_range->vtr_end.value()
                        < msg_info.get_logline().get_time<>())
                    {
                        break;
                    }
                    last_line = msg_info.get_vis_line();
                }
                this->fc_cursor.update(SQLITE_INDEX_CONSTRAINT_LE,
                                       last_line,
                                       log_cursor::constraint_t::unique);
            }
        }
    }
}

void
vt_filter_constraints::cover_scan()
{
    auto& lc = this->fc_cursor;
    if (lc.lc_curr_line == lc.lc_end_line) {
        return;
    }
    auto scan_range
        = msg_range::empty()
              .expand_to(lc.lc_curr_line)
              .expand_to(lc.lc_end_line - (lc.lc_direction > 0 ? 1_vl : -1_vl))
              .get_valid()
              .value();
    lc.lc_indexed_lines_range = msg_range::empty()
                                    .expand_to(scan_range.v_min_line)
                                    .expand_to(scan_range.v_max_line - 1_vl);
}

void
vt_filter_constraints::add_known_lines()
{
    if (this->fc_known_lines != nullptr) {
        // The known rows inside the scan, which the time range may have
        // narrowed, in the order the cursor takes them (from the back).
        auto& lc = this->fc_cursor;
        const auto scan_is_empty = lc.lc_direction > 0
            ? lc.lc_curr_line >= lc.lc_end_line
            : lc.lc_curr_line <= lc.lc_end_line;
        lc.lc_indexed_lines.clear();
        if (scan_is_empty) {
            // Without any indexed lines, is_eof() ends the scan right away.
            // The end sentinel would otherwise sit outside the indexed range,
            // so advance() would step past it and off the end of the view.
            lc.lc_indexed_lines_range = msg_range::empty();
        } else {
            auto lo = std::min(lc.lc_curr_line, lc.lc_end_line);
            auto hi = std::max(lc.lc_curr_line, lc.lc_end_line);
            if (lc.lc_direction < 0) {
                // A reverse scan's range is (end, curr].
                lo += 1_vl;
                hi += 1_vl;
            }
            const auto& known_lines = *this->fc_known_lines;
            auto first
                = std::lower_bound(known_lines.begin(), known_lines.end(), lo);
            auto last = std::lower_bound(first, known_lines.end(), hi);

            // Where the cursor stops, past the last known row.
            lc.lc_indexed_lines.push_back(lc.lc_end_line);
            if (lc.lc_direction < 0) {
                lc.lc_indexed_lines.insert(
                    lc.lc_indexed_lines.end(), first, last);
            } else {
                lc.lc_indexed_lines.insert(lc.lc_indexed_lines.end(),
                                           std::make_reverse_iterator(last),
                                           std::make_reverse_iterator(first));
            }
        }
    }
}

static int
vt_filter(sqlite3_vtab_cursor* p_vtc,
          int idxNum,
          const char* idxStr,
          int argc,
          sqlite3_value** argv)
{
    auto* p_cur = (vtab_cursor*) p_vtc;
    auto* vt = (log_vtab*) p_vtc->pVtab;
    const sqlite3_index_info* index = nullptr;

    if (idxStr != nullptr) {
        auto* index_storage = idxStr + idxNum;
        index = reinterpret_cast<const sqlite3_index_info*>(index_storage);
        p_cur->log_cursor.lc_direction = vis_line_t(index->orderByConsumed);
        p_cur->log_cursor.lc_extract_context.ec_cols_used = index->colUsed;
    } else {
        p_cur->log_cursor.lc_extract_context.ec_cols_used = -1;
        p_cur->log_cursor.lc_direction = 1_vl;
    }

    log_info("vt_filter(%s, %d, (%p) %s {cols_used=0x%llx; direction=%d})",
             vt->vi->get_name().get(),
             idxNum,
             idxStr,
             idxStr,
             p_cur->log_cursor.lc_extract_context.ec_cols_used,
             (int) p_cur->log_cursor.lc_direction);
    p_cur->read_ahead_positions.clear();
    p_cur->log_cursor.reset(vis_line_t(vt->lss->text_line_count()));

    if (lnav::fail_when_busy()) {
        auto by_value = false;
        auto by_line = false;
        for (int lpc = 0; index != nullptr && lpc < index->nConstraint; lpc++) {
            const auto& cons = index->aConstraint[lpc];
            if (cons.op != SQLITE_INDEX_CONSTRAINT_EQ
                && cons.op != LNAV_INDEX_CONSTRAINT_IN)
            {
                continue;
            }
            if (cons.iColumn == VT_COL_LINE_NUMBER) {
                // The value is only checked on these rows, not looked up.
                by_line = true;
            } else if (vt->vi->knows_lines_for(cons.iColumn)) {
                by_value = true;
            }
        }
        const auto busy_um = vt->vi->busy_error(
            p_cur->log_cursor.lc_extract_context, by_value && !by_line);
        if (busy_um) {
            log_info("vt_filter(%s): busy: %s",
                     vt->vi->get_name().get(),
                     busy_um->um_reason.al_string.c_str());
            set_vtable_errmsg(&vt->base, busy_um.value());
            return SQLITE_ERROR;
        }
    }

    vt_filter_constraints constraints{vt, p_cur->log_cursor};
    for (int lpc = 0; index != nullptr && lpc < index->nConstraint; lpc++) {
        constraints.add(index->aConstraint[lpc], argc, argv, lpc);
    }
    constraints.apply();

#if 0
    if (p_cur->log_cursor.lc_indexed_lines.empty()) {
        p_cur->log_cursor.lc_indexed_lines.push_back(
            p_cur->log_cursor.lc_curr_line);
    }
#endif
    log_debug("before table filter [%d:%d)",
              (int) p_cur->log_cursor.lc_curr_line,
              (int) p_cur->log_cursor.lc_end_line);
    vt->vi->filter(p_cur->log_cursor, *vt->lss);

    log_debug("before initial next [%d:%d)",
              (int) p_cur->log_cursor.lc_curr_line,
              (int) p_cur->log_cursor.lc_end_line);
    // vt_next() moves before it looks at a line.  From inside of the indexed
    // range, that goes to the first indexed line, otherwise it would skip the
    // line the scan starts on.
    if (vt->base.pModule->xNext != vt_next_no_rowid
        && (p_cur->log_cursor.lc_indexed_lines.empty()
            || !p_cur->log_cursor.lc_indexed_lines_range.contains(
                p_cur->log_cursor.lc_curr_line)))
    {
        p_cur->log_cursor.lc_curr_line -= p_cur->log_cursor.lc_direction;
    }
    const auto rc = vt->base.pModule->xNext(p_vtc);

#ifdef DEBUG_INDEXING
    log_debug("vt_filter() -> cursor_range(%d:%d:%d)",
              (int) p_cur->log_cursor.lc_curr_line,
              (int) p_cur->log_cursor.lc_end_line,
              p_cur->log_cursor.lc_direction);
#endif

    return rc;
}

static int
vt_best_index(sqlite3_vtab* tab, sqlite3_index_info* p_info)
{
    std::vector<sqlite3_index_info::sqlite3_index_constraint> indexes;
    std::vector<std::string> index_desc;
    int argvInUse = 0;
    auto* vt = (log_vtab*) tab;
    char direction = 1;

    log_info("vt_best_index(%s, nConstraint=%d, nOrderBy=%d)",
             vt->vi->get_name().get(),
             p_info->nConstraint,
             p_info->nOrderBy);
    if (p_info->nOrderBy > 0) {
        log_info("  ORDER BY");
        for (int i = 0; i < p_info->nOrderBy; i++) {
            const auto& orderby_info = p_info->aOrderBy[i];
            log_info("    %d %s",
                     orderby_info.iColumn,
                     orderby_info.desc ? "DESC" : "ASC");
        }

        if (p_info->aOrderBy[0].iColumn == 0) {
            if (p_info->aOrderBy[0].desc) {
                log_info("  consuming ORDER BY log_line DESC");
                direction = -1;
            } else {
                log_info("  consuming ORDER BY log_line ASC");
                direction = 1;
            }
            p_info->orderByConsumed = 1;
        }
    }
    for (int lpc = 0; lpc < p_info->nConstraint; lpc++) {
        const auto& constraint = p_info->aConstraint[lpc];
        if (!constraint.usable || constraint.op == SQLITE_INDEX_CONSTRAINT_MATCH
#ifdef SQLITE_INDEX_CONSTRAINT_OFFSET
            || constraint.op == SQLITE_INDEX_CONSTRAINT_OFFSET
            || constraint.op == SQLITE_INDEX_CONSTRAINT_LIMIT
#endif
        )
        {
            log_debug("  column %d: is not usable (usable=%d, op: %s)",
                      lpc,
                      constraint.usable,
                      sql_constraint_op_name(constraint.op));
            continue;
        }

        auto col = constraint.iColumn;
        auto op = constraint.op;
        // A table without indexes (a logline table) still takes log_line's
        // bounds and IN lists: they only narrow the rows the cursor steps
        // through, and SQLite checks them on each row as well.
        if (!vt->vi->vi_supports_indexes && col != VT_COL_LINE_NUMBER) {
            continue;
        }
        auto colname = vt->vi->get_column_name(col);
        log_debug("  column (%d) %.*s: op: %s",
                  col,
                  (int) colname.length(),
                  colname.data(),
                  sql_constraint_op_name(op));
        switch (col) {
            case VT_COL_LINE_NUMBER: {
                argvInUse += 1;
                indexes.push_back(constraint);
                p_info->aConstraintUsage[lpc].argvIndex = argvInUse;
                // An IN list (of rows from a subquery, like a stack frame's
                // from log_stack_frame_rows()) is taken whole: its rows are
                // read in order, so ORDER BY log_line ... LIMIT stops early.
                // Asked one value at a time, every row was read first.
                if (op == SQLITE_INDEX_CONSTRAINT_EQ
                    && sqlite3_vtab_in(p_info, lpc, -1))
                {
                    sqlite3_vtab_in(p_info, lpc, 1);
                    indexes.back().op = LNAV_INDEX_CONSTRAINT_IN;
                    index_desc.emplace_back("log_line IN (?)");
                } else {
                    index_desc.emplace_back(
                        fmt::format(FMT_STRING("log_line {} ?"),
                                    sql_constraint_op_name(op)));
                }
                break;
            }
            case VT_COL_LOG_TIME: {
                argvInUse += 1;
                indexes.push_back(p_info->aConstraint[lpc]);
                p_info->aConstraintUsage[lpc].argvIndex = argvInUse;
                index_desc.emplace_back(fmt::format(
                    FMT_STRING("log_time {} ?"), sql_constraint_op_name(op)));
                break;
            }
            case VT_COL_LEVEL: {
                if (log_cursor::level_constraint::op_is_supported(op)) {
                    argvInUse += 1;
                    indexes.push_back(constraint);
                    p_info->aConstraintUsage[lpc].argvIndex = argvInUse;
                    index_desc.emplace_back(
                        fmt::format(FMT_STRING("log_level {} ?"),
                                    sql_constraint_op_name(op)));
                }
                break;
            }
            default: {
                if (col > (VT_COL_COUNT + vt->vi->vi_column_count - 1)) {
                    auto footer_column = static_cast<log_footer_columns>(
                        col - (VT_COL_COUNT + vt->vi->vi_column_count - 1) - 1);

                    switch (footer_column) {
                        case log_footer_columns::time_msecs:
                        case log_footer_columns::time_usecs: {
                            argvInUse += 1;
                            indexes.push_back(p_info->aConstraint[lpc]);
                            p_info->aConstraintUsage[lpc].argvIndex = argvInUse;
                            index_desc.emplace_back(fmt::format(
                                FMT_STRING("{} {} ?"),
                                footer_column == log_footer_columns::time_msecs
                                    ? "log_time_msecs"
                                    : "log_time_usecs",
                                sql_constraint_op_name(op)));
                            break;
                        }
                        case log_footer_columns::format: {
                            if (op == SQLITE_INDEX_CONSTRAINT_EQ) {
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                index_desc.emplace_back("log_format = ?");
                            }
                            break;
                        }
                        case log_footer_columns::format_regex: {
                            if (op == SQLITE_INDEX_CONSTRAINT_EQ) {
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                index_desc.emplace_back("log_format_regex = ?");
                            }
                            break;
                        }
                        case log_footer_columns::opid:
                        case log_footer_columns::user_opid: {
                            if (op == SQLITE_INDEX_CONSTRAINT_EQ) {
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                if (sqlite3_vtab_in(p_info, lpc, -1)) {
                                    sqlite3_vtab_in(p_info, lpc, 1);
                                    indexes.back().op
                                        = LNAV_INDEX_CONSTRAINT_IN;
                                    index_desc.emplace_back("log_opid IN (?)");
                                } else {
                                    index_desc.emplace_back("log_opid = ?");
                                }
                            } else if (
                                footer_column == log_footer_columns::opid
                                && (op == SQLITE_INDEX_CONSTRAINT_ISNULL
                                    || op == SQLITE_INDEX_CONSTRAINT_ISNOTNULL))
                            {
                                // SQLite passes NULL for the argument.
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                index_desc.emplace_back(
                                    fmt::format(FMT_STRING("log_opid {}"),
                                                sql_constraint_op_name(op)));
                            }
                            break;
                        }
                        case log_footer_columns::path: {
                            argvInUse += 1;
                            indexes.push_back(constraint);
                            p_info->aConstraintUsage[lpc].argvIndex = argvInUse;
                            index_desc.emplace_back(
                                fmt::format(FMT_STRING("log_path {} ?"),
                                            sql_constraint_op_name(op)));
                            break;
                        }
                        case log_footer_columns::unique_path: {
                            argvInUse += 1;
                            indexes.push_back(constraint);
                            p_info->aConstraintUsage[lpc].argvIndex = argvInUse;
                            index_desc.emplace_back(
                                fmt::format(FMT_STRING("log_unique_path {} ?"),
                                            sql_constraint_op_name(op)));
                            break;
                        }
                        case log_footer_columns::mark: {
                            // `log_mark = 1` reads the marked rows from the
                            // view's bookmarks (see add_mark()); SQLite still
                            // checks the constraint on each row.
                            if (op == SQLITE_INDEX_CONSTRAINT_EQ
                                || op == SQLITE_INDEX_CONSTRAINT_IS)
                            {
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                index_desc.emplace_back(
                                    fmt::format(FMT_STRING("log_mark {} ?"),
                                                sql_constraint_op_name(op)));
                            }
                            break;
                        }
                        case log_footer_columns::comment:
                        case log_footer_columns::tags:
                        case log_footer_columns::user_tags:
                        case log_footer_columns::annotations: {
                            // `IS NOT NULL` reads the rows with notes from
                            // the view's meta bookmarks (see add_meta());
                            // SQLite still checks the column on each row.
                            if (op == SQLITE_INDEX_CONSTRAINT_ISNOTNULL) {
                                // SQLite passes NULL for the argument.
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                index_desc.emplace_back(fmt::format(
                                    FMT_STRING("{} IS NOT NULL"),
                                    footer_column == log_footer_columns::comment
                                        ? "log_comment"
                                        : footer_column
                                            == log_footer_columns::tags
                                        ? "log_tags"
                                        : footer_column
                                            == log_footer_columns::user_tags
                                        ? "log_user_tags"
                                        : "log_annotations"));
                            }
                            break;
                        }
                        case log_footer_columns::partition:
                        case log_footer_columns::actual_time:
                        case log_footer_columns::idle_msecs:
                        case log_footer_columns::sticky_mark:
                        case log_footer_columns::filters:
                        case log_footer_columns::named_searches:
                        case log_footer_columns::msg_line_count:
                            break;
                        case log_footer_columns::text:
                        case log_footer_columns::body: {
                            // `log_text REGEXP ?` (or `regexp(?, log_text)`,
                            // which SQLite offers the same way), `LIKE ?`,
                            // and `GLOB ?`: matched in vt_next() on the
                            // message, without copying it into SQLite, LIKE
                            // and GLOB as PCRE patterns that match at least
                            // what they do.  SQLite still applies them to
                            // the rows that pass.
                            const char* op_name = nullptr;
                            switch (op) {
                                case SQLITE_INDEX_CONSTRAINT_REGEXP:
                                    op_name = "REGEXP";
                                    break;
                                case SQLITE_INDEX_CONSTRAINT_LIKE:
                                    op_name = "LIKE";
                                    break;
                                case SQLITE_INDEX_CONSTRAINT_GLOB:
                                    op_name = "GLOB";
                                    break;
                            }
                            if (op_name != nullptr) {
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                index_desc.emplace_back(fmt::format(
                                    FMT_STRING("{} {} ?"),
                                    footer_column == log_footer_columns::text
                                        ? "log_text"
                                        : "log_body",
                                    op_name));
                            }
                            break;
                        }
                        case log_footer_columns::file_line: {
                            // The bounds narrow the scan to the rows that
                            // can hold those lines (see
                            // vt_filter_constraints::narrow_by_file_line()).
                            switch (op) {
                                case SQLITE_INDEX_CONSTRAINT_EQ:
                                case SQLITE_INDEX_CONSTRAINT_GT:
                                case SQLITE_INDEX_CONSTRAINT_GE:
                                case SQLITE_INDEX_CONSTRAINT_LT:
                                case SQLITE_INDEX_CONSTRAINT_LE:
                                    argvInUse += 1;
                                    indexes.push_back(constraint);
                                    p_info->aConstraintUsage[lpc].argvIndex
                                        = argvInUse;
                                    index_desc.emplace_back(fmt::format(
                                        FMT_STRING("log_file_line {} ?"),
                                        sql_constraint_op_name(op)));
                                    break;
                            }
                            break;
                        }
                        case log_footer_columns::file_line_count:
                        case log_footer_columns::raw_text:
                        case log_footer_columns::line_hash:
                        case log_footer_columns::opid_definition:
                        case log_footer_columns::src_file:
                        case log_footer_columns::src_line:
                        case log_footer_columns::duration:
                            break;
                        case log_footer_columns::line_link: {
                            argvInUse += 1;
                            indexes.push_back(constraint);
                            p_info->aConstraintUsage[lpc].argvIndex = argvInUse;
                            index_desc.emplace_back("log_line_link = ?");
                            break;
                        }
                        case log_footer_columns::thread_id: {
                            if (op == SQLITE_INDEX_CONSTRAINT_EQ) {
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                if (sqlite3_vtab_in(p_info, lpc, -1)) {
                                    sqlite3_vtab_in(p_info, lpc, 1);
                                    indexes.back().op
                                        = LNAV_INDEX_CONSTRAINT_IN;
                                    index_desc.emplace_back(
                                        "log_thread_id IN (?)");
                                } else {
                                    index_desc.emplace_back(
                                        "log_thread_id = ?");
                                }
                            } else if (op == SQLITE_INDEX_CONSTRAINT_ISNULL
                                       || op
                                           == SQLITE_INDEX_CONSTRAINT_ISNOTNULL)
                            {
                                // SQLite passes NULL for the argument.
                                argvInUse += 1;
                                indexes.push_back(constraint);
                                p_info->aConstraintUsage[lpc].argvIndex
                                    = argvInUse;
                                index_desc.emplace_back(
                                    fmt::format(FMT_STRING("log_thread_id {}"),
                                                sql_constraint_op_name(op)));
                            }
                            break;
                        }
                    }
                } else if (op == SQLITE_INDEX_CONSTRAINT_EQ) {
                    argvInUse += 1;
                    p_info->aConstraintUsage[lpc].argvIndex = argvInUse;
                    // An IN list on a column the table can look up (all_logs'
                    // log_stmt_schema, from the statement map): the whole
                    // list in one xFilter, the values' rows merged in order,
                    // so ORDER BY log_line ... LIMIT stops early.  Asked one
                    // value at a time, every row of each was read first.
                    if (vt->vi->knows_lines_for(col)
                        && sqlite3_vtab_in(p_info, lpc, -1))
                    {
                        sqlite3_vtab_in(p_info, lpc, 1);
                        auto in_cons = constraint;
                        in_cons.op = LNAV_INDEX_CONSTRAINT_IN;
                        indexes.push_back(in_cons);
                        index_desc.emplace_back(
                            fmt::format(FMT_STRING("col({}) IN (?)"), col));
                    } else {
                        indexes.push_back(constraint);
                        index_desc.emplace_back(
                            fmt::format(FMT_STRING("col({}) {} ?"),
                                        col,
                                        sql_constraint_op_name(op)));
                    }
                }
                break;
            }
        }
    }
    if (!vt->vi->vi_supports_indexes) {
        p_info->orderByConsumed = 0;
        direction = 1;
    }

    std::string full_desc;
    if (argvInUse) {
        full_desc = fmt::format(FMT_STRING("SEARCH {} USING {}"),
                                vt->vi->get_name().get(),
                                fmt::join(index_desc, " AND "));
        log_info("found index: %s", full_desc.c_str());
    } else {
        full_desc = "fullscan";
    }

    auto constraint_len
        = indexes.size() * sizeof(sqlite3_index_info::sqlite3_index_constraint);
    size_t len = full_desc.size() + 128 + sizeof(*p_info) + constraint_len;
    auto* storage = sqlite3_malloc(len);
    if (!storage) {
        return SQLITE_NOMEM;
    }

    auto* arena_storage = static_cast<char*>(storage);
    arena index_arena(arena_storage, len);

    auto* desc = index_arena.allocate(full_desc.size() + 1, 1);
    strcpy(desc, full_desc.c_str());

    auto* index_info_copy = index_arena.allocate<sqlite3_index_info>();
    *index_info_copy = *p_info;
    index_info_copy->aConstraintUsage = nullptr;
    index_info_copy->aOrderBy = nullptr;

    auto* index_constraints
        = index_arena.allocate<sqlite3_index_info::sqlite3_index_constraint>(
            indexes.size());
    memcpy(index_constraints, indexes.data(), constraint_len);
    index_info_copy->aConstraint = index_constraints;
    index_info_copy->nConstraint = indexes.size();
    index_info_copy->orderByConsumed = direction;
    p_info->idxNum = reinterpret_cast<char*>(index_info_copy) - arena_storage;
    p_info->idxStr = static_cast<char*>(storage);
    p_info->needToFreeIdxStr = 1;

    if (argvInUse) {
        p_info->estimatedCost = 10.0;
    } else {
        p_info->estimatedCost = 1000000000.0;
    }

#ifdef DEBUG_INDEXING
    log_info(
        "vt_best_index() -> idxNum=%d, idxStr=(%p) %s, orderByConsumed=%d, "
        "estimatedCost=%f",
        p_info->idxNum,
        p_info->idxStr,
        p_info->idxStr,
        p_info->orderByConsumed,
        p_info->estimatedCost);
#endif

    return SQLITE_OK;
}

struct parsed_tags {
    std::vector<std::string> pt_tags;
};

static const struct json_path_container tags_handler = {
    json_path_handler("#")
        .with_synopsis("tag")
        .with_description("A tag for the log line")
        .with_pattern(R"(^#[^\s]+$)")
        .for_field(&parsed_tags::pt_tags),
};

static int
vt_update(sqlite3_vtab* tab,
          int argc,
          sqlite3_value** argv,
          sqlite_int64* rowid_out)
{
    auto* vt = (log_vtab*) tab;
    int retval = SQLITE_READONLY;

    if (argc > 1 && sqlite3_value_type(argv[0]) != SQLITE_NULL
        && sqlite3_value_int64(argv[0]) == sqlite3_value_int64(argv[1]))
    {
        int64_t rowid = sqlite3_value_int64(argv[0]) >> 8;
        int val = sqlite3_value_int(
            argv[2 + vt->footer_index(log_footer_columns::mark)]);
        int sticky_val = sqlite3_value_int(
            argv[2 + vt->footer_index(log_footer_columns::sticky_mark)]);
        vis_line_t vrowid(rowid);
        auto win = vt->lss->window_at(vrowid);
        const auto msg_info = *win->begin();
        const auto* part_name = sqlite3_value_text(
            argv[2 + vt->footer_index(log_footer_columns::partition)]);
        const auto* log_comment = sqlite3_value_text(
            argv[2 + vt->footer_index(log_footer_columns::comment)]);
        const auto log_tags = from_sqlite<std::optional<string_fragment>>()(
            argc, argv, 2 + vt->footer_index(log_footer_columns::tags));
        const auto log_annos = from_sqlite<std::optional<string_fragment>>()(
            argc, argv, 2 + vt->footer_index(log_footer_columns::annotations));
        auto log_opid = from_sqlite<std::optional<string_fragment>>()(
            argc, argv, 2 + vt->footer_index(log_footer_columns::opid));
        bookmark_metadata tmp_bm;
        parsed_tags tmp_tags;

        if (log_tags) {
            std::vector<lnav::console::user_message> errors;
            yajlpp_parse_context ypc(vt->vi->get_tags_name(), &tags_handler);
            auto_mem<yajl_handle_t> handle(yajl_free);

            handle = yajl_alloc(&ypc.ypc_callbacks, nullptr, &ypc);
            ypc.ypc_userdata = &errors;
            ypc.ypc_line_number = log_vtab_data.lvd_location.sl_line_number;
            ypc.with_handle(handle)
                .with_error_reporter([](const yajlpp_parse_context& ypc,
                                        auto msg) {
                    auto& errors = *((std::vector<lnav::console::user_message>*)
                                         ypc.ypc_userdata);
                    errors.emplace_back(msg);
                })
                .with_obj(tmp_tags);
            ypc.parse_doc(log_tags.value());
            if (!errors.empty()) {
                auto top_error
                    = lnav::console::user_message::error(
                          attr_line_t("invalid value for ")
                              .append_quoted("log_tags"_symbol)
                              .append(" column of table ")
                              .append_quoted(lnav::roles::symbol(
                                  vt->vi->get_name().to_string())))
                          .with_reason(errors[0].to_attr_line(
                              lnav::console::user_message::render_flags::none))
                          .move();
                set_vtable_errmsg(tab, top_error);
                return SQLITE_ERROR;
            }
        }
        if (log_annos) {
            static const intern_string_t SRC
                = intern_string::lookup("log_annotations");

            auto parse_res = logmsg_annotations_handlers.parser_for(SRC).of(
                log_annos.value());
            if (parse_res.isErr()) {
                set_vtable_errmsg(tab, parse_res.unwrapErr()[0]);
                return SQLITE_ERROR;
            }

            tmp_bm.bm_annotations = parse_res.unwrap();
        }

        auto& bv_meta = vt->tc->get_bookmarks()[&textview_curses::BM_META];
        // Tags added by the format are not owned by the user, so an UPDATE
        // of log_tags only replaces the user's tags and leaves these alone.
        auto existing_meta_opt = vt->lss->find_bookmark_metadata(vrowid);
        bool has_format_tags = existing_meta_opt
            && existing_meta_opt.value()->bm_tags.size()
                > existing_meta_opt.value()->user_tag_count();
        bool has_meta = log_comment != nullptr || log_tags.has_value()
            || log_annos.has_value() || has_format_tags;

        if (bv_meta.bv_tree.exists(vrowid) && !has_meta) {
            vt->tc->set_user_mark(&textview_curses::BM_META, vrowid, false);
            vt->lss->set_line_meta_changed();
        }

        if (part_name) {
            auto& line_meta = vt->lss->get_bookmark_metadata(vrowid);
            line_meta.bm_name = std::string((const char*) part_name);
            vt->tc->set_user_mark(&textview_curses::BM_PARTITION, vrowid, true);
        } else {
            vt->tc->set_user_mark(
                &textview_curses::BM_PARTITION, vrowid, false);
        }

        if (log_opid) {
            auto& lvv = msg_info.get_values();
            if (!lvv.lvv_opid_value
                || lvv.lvv_opid_provenance
                    == logline_value_vector::opid_provenance::user)
            {
                msg_info.get_file_ptr()->set_logline_opid(
                    msg_info.get_file_line_number(), log_opid.value());
                vt->lss->set_line_meta_changed();
            }
        } else if (msg_info.get_values().lvv_opid_provenance
                   == logline_value_vector::opid_provenance::user)
        {
            msg_info.get_file_ptr()->clear_logline_opid(
                msg_info.get_file_line_number());
            vt->lss->set_line_meta_changed();
        }

        if (!has_meta && part_name == nullptr
            && (!log_opid
                || msg_info.get_values().lvv_opid_provenance
                    == logline_value_vector::opid_provenance::file))
        {
            vt->lss->erase_bookmark_metadata(vrowid);
        }

        if (has_meta) {
            auto& line_meta = vt->lss->get_bookmark_metadata(vrowid);

            vt->tc->set_user_mark(&textview_curses::BM_META, vrowid, true);
            if (part_name == nullptr) {
                line_meta.bm_name.clear();
            }
            if (log_comment) {
                line_meta.bm_comment = std::string((const char*) log_comment);
            } else {
                line_meta.bm_comment.clear();
            }
            line_meta.bm_tags.erase(
                std::remove_if(
                    line_meta.bm_tags.begin(),
                    line_meta.bm_tags.end(),
                    [](const auto& entry) {
                        return entry.te_source
                            == bookmark_metadata::meta_source::user;
                    }),
                line_meta.bm_tags.end());
            if (log_tags) {
                for (const auto& tag : tmp_tags.pt_tags) {
                    line_meta.add_tag(tag);
                }

                for (const auto& entry : line_meta.bm_tags) {
                    bookmark_metadata::KNOWN_TAGS.insert(entry.te_tag);
                }
            }
            if (log_annos) {
                line_meta.bm_annotations = std::move(tmp_bm.bm_annotations);
            } else if (!sqlite3_value_nochange(
                           argv[2
                                + vt->footer_index(
                                    log_footer_columns::annotations)]))
            {
                line_meta.bm_annotations.la_pairs.clear();
            }
            vt->lss->set_line_meta_changed();
        }

        vt->tc->set_user_mark(&textview_curses::BM_USER, vrowid, val);
        vt->tc->set_user_mark(&textview_curses::BM_STICKY, vrowid, sticky_val);
        rowid += 1;
        while ((size_t) rowid < vt->lss->text_line_count()) {
            vis_line_t vl(rowid);
            auto cl = vt->lss->at(vl);
            auto* ll = vt->lss->find_line(cl);
            if (ll->is_message()) {
                break;
            }
            vt->tc->set_user_mark(&textview_curses::BM_USER, vl, val);
            rowid += 1;
        }

        if (retval != SQLITE_ERROR) {
            retval = SQLITE_OK;
        }
    }

    return retval;
}

static const sqlite3_module generic_vtab_module = {
    0, /* iVersion */
    vt_create, /* xCreate       - create a vtable */
    vt_connect, /* xConnect      - associate a vtable with a connection */
    vt_best_index, /* xBestIndex    - best index */
    vt_disconnect, /* xDisconnect   - disassociate a vtable with a connection */
    vt_destroy, /* xDestroy      - destroy a vtable */
    vt_open, /* xOpen         - open a cursor */
    vt_close, /* xClose        - close a cursor */
    vt_filter, /* xFilter       - configure scan constraints */
    vt_next, /* xNext         - advance a cursor */
    vt_eof, /* xEof          - inidicate end of result set*/
    vt_column, /* xColumn       - read data */
    vt_rowid, /* xRowid        - read data */
    vt_update, /* xUpdate       - write data */
    nullptr, /* xBegin        - begin transaction */
    nullptr, /* xSync         - sync transaction */
    nullptr, /* xCommit       - commit transaction */
    nullptr, /* xRollback     - rollback transaction */
    nullptr, /* xFindFunction - function overloading */
};

static const sqlite3_module no_rowid_vtab_module = {
    0, /* iVersion */
    vt_create, /* xCreate       - create a vtable */
    vt_connect, /* xConnect      - associate a vtable with a connection */
    vt_best_index, /* xBestIndex    - best index */
    vt_disconnect, /* xDisconnect   - disassociate a vtable with a connection */
    vt_destroy, /* xDestroy      - destroy a vtable */
    vt_open, /* xOpen         - open a cursor */
    vt_close, /* xClose        - close a cursor */
    vt_filter, /* xFilter       - configure scan constraints */
    vt_next_no_rowid, /* xNext         - advance a cursor */
    vt_eof, /* xEof          - inidicate end of result set*/
    vt_column, /* xColumn       - read data */
    nullptr, /* xRowid        - read data */
    nullptr, /* xUpdate       - write data */
    nullptr, /* xBegin        - begin transaction */
    nullptr, /* xSync         - sync transaction */
    nullptr, /* xCommit       - commit transaction */
    nullptr, /* xRollback     - rollback transaction */
    nullptr, /* xFindFunction - function overloading */
};

bool
log_vtab_stop_requested(bool check_clock)
{
    auto& lvd = log_vtab_data;

    if (lvd.lvd_cancelled != nullptr
        && lvd.lvd_cancelled->load(std::memory_order_relaxed))
    {
        return true;
    }
    if (lvd.lvd_deadline) {
        lvd.lvd_deadline_calls += 1;
        if ((check_clock || (lvd.lvd_deadline_calls % 16) == 0)
            && std::chrono::steady_clock::now() >= lvd.lvd_deadline.value())
        {
            return true;
        }
    }
    return false;
}

static int
progress_callback(void* ptr)
{
    int retval = 0;

    if (log_vtab_data.lvd_progress != nullptr) {
        retval = log_vtab_data.lvd_progress(log_cursor_latest);
    }
    if (!log_vtab_data.lvd_looping || log_vtab_stop_requested(false)) {
        retval = 1;
    }

    return retval;
}

log_vtab_manager::log_vtab_manager(auto_sqlite3& memdb, logfile_sub_source& lss)
    : vm_db(memdb), vm_source(lss)
{
    sqlite3_create_module(
        this->vm_db, "log_vtab_impl", &generic_vtab_module, this);
    sqlite3_create_module(
        this->vm_db, "log_vtab_no_rowid_impl", &no_rowid_vtab_module, this);
    sqlite3_progress_handler(memdb, 32, progress_callback, nullptr);
}

log_vtab_manager::~log_vtab_manager()
{
    while (!this->vm_impls.empty()) {
        auto first_name = this->vm_impls.begin()->first;

        this->unregister_vtab(first_name);
    }
}

std::string
log_vtab_manager::register_vtab(std::shared_ptr<log_vtab_impl> vi)
{
    std::string retval;

    if (this->vm_impls.find(vi->get_name().to_string_fragment())
        == this->vm_impls.end())
    {
        std::vector<std::string> primary_keys;
        auto_mem<char, sqlite3_free> errmsg;
        auto_mem<char, sqlite3_free> sql;
        int rc;

        this->vm_impls[vi->get_name().to_string_fragment()] = vi;

        vi->get_primary_keys(primary_keys);

        sql = sqlite3_mprintf(
            "CREATE VIRTUAL TABLE lnav_db.%s "
            "USING %s(%s)",
            vi->get_name().get(),
            primary_keys.empty() ? "log_vtab_impl" : "log_vtab_no_rowid_impl",
            vi->get_name().get());
        rc = sqlite3_exec(this->vm_db, sql, nullptr, nullptr, errmsg.out());
        if (rc != SQLITE_OK) {
            retval = errmsg;
            // The impl was added before the CREATE so that the module could
            // find it.  Since the table was not made, take it back out again
            // or a retry will report that the name is taken instead of what
            // actually went wrong.
            this->vm_impls.erase(vi->get_name().to_string_fragment());
        }
    } else {
        retval = "a table with the given name already exists";
    }

    return retval;
}

std::string
log_vtab_manager::unregister_vtab(string_fragment name)
{
    std::string retval;

    if (this->vm_impls.find(name) == this->vm_impls.end()) {
        retval = fmt::format(FMT_STRING("unknown table -- {}"), name);
    } else {
        auto_mem<char, sqlite3_free> sql;
        __attribute((unused)) int rc;
        const auto name_str = name.to_string();

        sql = sqlite3_mprintf("DROP TABLE IF EXISTS lnav_db.\"%w\"",
                              name_str.c_str());
        log_debug("unregister_vtab: %s", sql.in());
        rc = sqlite3_exec(this->vm_db, sql, nullptr, nullptr, nullptr);

        this->vm_impls.erase(name);
    }

    return retval;
}

std::shared_ptr<log_vtab_impl>
log_vtab_manager::lookup_impl(string_fragment name) const
{
    const auto iter = this->vm_impls.find(name);
    if (iter != this->vm_impls.end()) {
        return iter->second;
    }
    return nullptr;
}

bool
log_vtab_manager::has_log_backed_table(
    const std::set<std::string>& table_names) const
{
    static const std::set<std::string> FIXED_LOG_TABLES = {
        "all_logs",
        "all_logs_vtab",
        "all_opids",
        "all_thread_ids",
    };

    for (const auto& name : table_names) {
        if (FIXED_LOG_TABLES.count(name) > 0) {
            return true;
        }
        if (this->lookup_impl(string_fragment::from_str(name)) != nullptr) {
            return true;
        }
    }
    return false;
}

string_fragment
log_vtab_impl::get_column_name(int col) const
{
    switch (col) {
        case VT_COL_LINE_NUMBER:
            return "log_line"_frag;
        case VT_COL_LOG_TIME:
            return "log_time"_frag;
        case VT_COL_LEVEL:
            return "log_level"_frag;
        default: {
            if (col < 0) {
                return "rowid"_frag;
            }
            col -= VT_COL_COUNT;
            if (col >= this->vi_column_count) {
                return log_footer_column_names[col - this->vi_column_count];
            }
            return this->vi_column_names[col].to_string_fragment();
        }
    }
}

log_format_vtab_impl::log_format_vtab_impl(
    std::shared_ptr<const log_format> format)
    : log_vtab_impl(format->get_name()), lfvi_format(format),
      lfvi_stmt_columns(std::make_unique<log_stmt_columns>(
          0, log_stmt_columns::table_kind::format))
{
    this->vi_description = format->lf_description;
}

log_format_vtab_impl::~log_format_vtab_impl() = default;

void
log_format_vtab_impl::get_columns(std::vector<vtab_column>& cols) const
{
    this->get_format_columns(cols);
    // The statement columns follow the format's, whose count is only known
    // here; a format's columns don't change once its table is made.
    this->lfvi_stmt_columns->set_first(cols.size());
    this->lfvi_stmt_columns->get_columns(cols);
}

void
log_format_vtab_impl::extract_format(const log_cursor::extract_context& ec,
                                     logfile* lf,
                                     uint64_t line_number,
                                     string_attrs_t& sa,
                                     logline_value_vector& values)
{
    log_vtab_impl::extract(ec, lf, line_number, sa, values);
}

void
log_format_vtab_impl::extract(const log_cursor::extract_context& ec,
                              logfile* lf,
                              uint64_t line_number,
                              string_attrs_t& sa,
                              logline_value_vector& values)
{
    this->extract_format(ec, lf, line_number, sa, values);
    this->lfvi_stmt_columns->extract(ec, lf, line_number, sa, values, values);
}

void
log_format_vtab_impl::filter(log_cursor& lc, logfile_sub_source& lss)
{
    log_stmt_columns::scan_started();
}

void
log_format_vtab_impl::lines_for_values(int col,
                                       const std::vector<std::string>& values,
                                       logfile_sub_source& lss,
                                       std::vector<vis_line_t>& lines_out,
                                       std::vector<std::string>& unknown_out)
{
    this->lfvi_stmt_columns->lines_for_values(
        col, values, lss, lines_out, unknown_out);
}

bool
log_format_vtab_impl::knows_lines_for(int col) const
{
    return this->lfvi_stmt_columns->knows_lines_for(col);
}

std::optional<lnav::console::user_message>
log_format_vtab_impl::busy_error(const log_cursor::extract_context& ec,
                                 bool by_value) const
{
    return this->lfvi_stmt_columns->busy_error(ec, by_value);
}

bool
log_format_vtab_impl::cached_column(int col,
                                    logfile* lf,
                                    uint64_t line_number,
                                    sqlite3_context* ctx)
{
    return this->lfvi_stmt_columns->cached_column(col, lf, line_number, ctx);
}

bool
log_format_vtab_impl::next(log_cursor& lc, logfile_sub_source& lss)
{
    if (lc.is_eof()) {
        return true;
    }

    auto cl = content_line_t(lss.at(lc.lc_curr_line));
    auto* lf = lss.find_file_ptr(cl);
    auto lf_iter = lf->begin() + cl;

    if (!lf_iter->is_message()) {
        return false;
    }

    if (lf->get_format_name() == this->lfvi_format->get_name()) {
        return true;
    }

    return false;
}
