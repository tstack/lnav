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

#ifndef vtab_impl_hh
#define vtab_impl_hh

#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include <sqlite3.h>

#include "ArenaAlloc/arenaalloc.h"
#include "base/lnav.console.hh"
#include "base/log_level_enum.hh"
#include "base/progress.hh"
#include "base/simple_bloom_set.hh"
#include "base/string_attr_type.hh"
#include "log_format_fwd.hh"
#include "pcrepp/pcre2pp.hh"
#include "robin_hood/robin_hood.h"
#include "sqlitepp.hh"
#include "vis_line.hh"

class textview_curses;

enum {
    VT_COL_LINE_NUMBER,
    VT_COL_LOG_TIME,
    VT_COL_LEVEL,
    VT_COL_COUNT,
};

class logfile;
class logfile_sub_source;

struct msg_range {
    struct valid {
        bool contains(const vis_line_t vl) const
        {
            return this->v_min_line <= vl && vl < this->v_max_line;
        }

        void expand_to(const vis_line_t vl)
        {
            if (vl < this->v_min_line) {
                this->v_min_line = vl;
            }
            if (vl >= this->v_max_line) {
                this->v_max_line = vl + 1_vl;
            }
        }

        vis_line_t v_min_line;
        vis_line_t v_max_line;
    };

    struct empty_t {};

    using range_t = mapbox::util::variant<valid, empty_t>;

    static msg_range invalid() { return msg_range{{mapbox::util::no_init{}}}; }

    static msg_range empty() { return msg_range{empty_t()}; }

    std::optional<valid> get_valid() const
    {
        if (this->mr_value.is<valid>()) {
            return this->mr_value.get<valid>();
        }
        return std::nullopt;
    }

    bool contains(vis_line_t vl) const
    {
        return this->mr_value.match(
            [vl](const valid& v) { return v.contains(vl); },
            [](const empty_t&) { return false; });
    }

    msg_range& expand_to(vis_line_t vl)
    {
        this->mr_value = this->mr_value.match(
            [vl](valid v) {
                v.expand_to(vl);
                return v;
            },
            [vl](empty_t) { return valid{vl, vl + 1_vl}; });
        return *this;
    }

    /** Drops the lines at or after `end`. */
    msg_range& truncate_at(vis_line_t end)
    {
        this->mr_value = this->mr_value.match(
            [end](valid v) -> range_t {
                if (end <= v.v_min_line) {
                    return empty_t{};
                }
                v.v_max_line = std::min(v.v_max_line, end);
                return v;
            },
            [](empty_t e) -> range_t { return e; });
        return *this;
    }

    msg_range& intersect(const msg_range& rhs)
    {
        if (this->mr_value.valid()) {
            if (rhs.mr_value.valid()) {
                this->mr_value = this->mr_value.match(
                    [&rhs](const valid& v) {
                        return rhs.mr_value.match(
                            [&v](const valid& rv) {
                                return range_t{valid{
                                    std::max(v.v_min_line, rv.v_min_line),
                                    std::min(v.v_max_line, rv.v_max_line),
                                }};
                            },
                            [](const empty_t&) { return range_t{empty_t()}; });
                    },
                    [](const empty_t&) { return range_t{empty_t{}}; });
            }
        } else {
            this->mr_value = rhs.mr_value;
        }

        return *this;
    }

    range_t mr_value;
};

struct log_cursor_summary {
    vis_line_t lcs_curr_line;
};

struct log_cursor {
    struct extract_context {
        sqlite3_uint64 ec_cols_used;

        bool is_column_used(int column_index) const;

        bool is_column_used(const logline_value_meta& lvm) const;

        template<typename... Args>
        bool are_columns_used(Args... args) const
        {
            return (this->is_column_used(args) || ...);
        }
    };

    struct string_constraint {
        unsigned char sc_op;
        std::string sc_value;
        std::shared_ptr<lnav::pcre2pp::code> sc_pattern;

        string_constraint(unsigned char op, std::string value);

        bool matches(const std::string& sf) const;

        /**
         * A REGEXP, LIKE, or GLOB constraint on a message's text (log_text,
         * log_body): REGEXP as SQL's regexp() matches it, the same compiled
         * pattern and find_in(), so invalid UTF-8 doesn't match here either;
         * LIKE and GLOB as PCRE patterns that match at least what they do
         * (lnav::wildcards::like_to_pcre(), glob_to_pcre()), true for invalid
         * UTF-8, which they match as bytes.
         * The text is a reference into the message, not a copy.  When lnav
         * already validated these exact bytes ([valid_utf]), PCRE's own
         * check is skipped: it cost about as much as the match.
         */
        bool matches_text(string_fragment sf, bool valid_utf) const;
    };

    template<typename T>
    struct integral_constraint {
        unsigned char ic_op;
        T ic_value;

        static bool op_is_supported(unsigned char op)
        {
            switch (op) {
                case SQLITE_INDEX_CONSTRAINT_EQ:
                case SQLITE_INDEX_CONSTRAINT_IS:
                case SQLITE_INDEX_CONSTRAINT_NE:
                case SQLITE_INDEX_CONSTRAINT_ISNOT:
                case SQLITE_INDEX_CONSTRAINT_GT:
                case SQLITE_INDEX_CONSTRAINT_LE:
                case SQLITE_INDEX_CONSTRAINT_LT:
                case SQLITE_INDEX_CONSTRAINT_GE:
                    return true;
                default:
                    return false;
            }
        }

        integral_constraint(unsigned char op, T value)
            : ic_op(op), ic_value(value)
        {
        }

        bool matches(const T& value) const
        {
            switch (this->ic_op) {
                case SQLITE_INDEX_CONSTRAINT_EQ:
                case SQLITE_INDEX_CONSTRAINT_IS:
                    return value == this->ic_value;
                case SQLITE_INDEX_CONSTRAINT_NE:
                case SQLITE_INDEX_CONSTRAINT_ISNOT:
                    return value != this->ic_value;
                case SQLITE_INDEX_CONSTRAINT_GT:
                    return value > this->ic_value;
                case SQLITE_INDEX_CONSTRAINT_LE:
                    return value <= this->ic_value;
                case SQLITE_INDEX_CONSTRAINT_LT:
                    return value < this->ic_value;
                case SQLITE_INDEX_CONSTRAINT_GE:
                    return value >= this->ic_value;
                default:
                    return false;
            }
        }
    };

    struct column_constraint {
        column_constraint(int32_t col, string_constraint cons)
            : cc_column(col), cc_constraint(std::move(cons))
        {
        }

        column_constraint(int32_t col, std::vector<std::string> in_values)
            : cc_column(col),
              cc_constraint(SQLITE_INDEX_CONSTRAINT_EQ, std::string{}),
              cc_in_values(std::move(in_values)), cc_in(true)
        {
        }

        int32_t cc_column;
        string_constraint cc_constraint;
        /**
         * For `col IN (...)`: the list's values, taken all at once (see
         * LNAV_INDEX_CONSTRAINT_IN).  Once vt_filter() has the rows the
         * table knows, only the values left for the column index.
         */
        std::vector<std::string> cc_in_values;
        bool cc_in{false};
    };

    vis_line_t lc_curr_line;
    int lc_sub_index;
    vis_line_t lc_end_line;
    vis_line_t lc_direction{1_vl};

    using level_constraint = integral_constraint<log_level_t>;

    extract_context lc_extract_context;
    std::optional<level_constraint> lc_level_constraint;
    intern_string_t lc_format_name;
    intern_string_t lc_pattern_name;
    std::optional<simple_bloom_set> lc_opid_bloom_set;
    std::optional<simple_bloom_set> lc_tid_bloom_set;
    /** From `IS NULL` (true) or `IS NOT NULL` (false) constraints. */
    std::optional<bool> lc_opid_is_null;
    std::optional<bool> lc_tid_is_null;
    std::vector<string_constraint> lc_log_path;
    logfile* lc_last_log_path_match{nullptr};
    logfile* lc_last_log_path_mismatch{nullptr};
    std::vector<string_constraint> lc_unique_path;
    logfile* lc_last_unique_path_match{nullptr};
    logfile* lc_last_unique_path_mismatch{nullptr};
    /**
     * `REGEXP ?`, `LIKE ?`, and `GLOB ?` on log_text and log_body: checked in
     * vt_next() on the message, so rows that don't match never reach SQLite.
     * SQLite still applies them to the rows that do (the constraints aren't
     * omitted), so LIKE and GLOB are checked as patterns that match at least
     * what they do.
     */
    std::vector<string_constraint> lc_text;
    std::vector<string_constraint> lc_body;

    std::vector<column_constraint> lc_indexed_columns;
    std::vector<vis_line_t> lc_indexed_lines;
    msg_range lc_indexed_lines_range = msg_range::empty();
    /**
     * Ranges, [first, second), inside of lc_indexed_lines_range that the index
     * says nothing about, so every line in them has to be visited.  They're in
     * the order the cursor takes them, from the back, don't overlap, and have
     * no line that is also in lc_indexed_lines.
     */
    std::vector<std::pair<vis_line_t, vis_line_t>> lc_unindexed_ranges;

    size_t lc_scanned_rows{0};

    log_cursor_summary summarize() const
    {
        return log_cursor_summary{this->lc_curr_line};
    }

    enum class constraint_t {
        none,
        unique,
    };

    /**
     * Drops the constraints from the last filter and sets the range back to
     * all of the view's lines, in lc_direction.
     */
    void reset(vis_line_t line_count);

    void update(unsigned char op, vis_line_t vl, constraint_t cons);

    /**
     * Move to the next line that could produce a row: the next line from
     * the column index while the index covers the cursor, otherwise the next
     * line in the scan direction.
     */
    void advance();

    /**
     * Move to the first of the indexed lines and the lines of
     * lc_unindexed_ranges that is at or after the given one in the scan
     * direction.  There must be indexed lines left.
     */
    void take_indexed_line(vis_line_t from);

    void set_eof() { this->lc_curr_line = this->lc_end_line = 0_vl; }

    /**
     * True if is_valid() can skip a row because of this query's own
     * constraints, rather than because the row can never be a row of the table
     * (e.g. a continuation line).  Rows skipped for the latter reason can still
     * count as covered by a column index.
     */
    bool has_row_constraints() const
    {
        return this->lc_level_constraint || !this->lc_format_name.empty()
            || !this->lc_pattern_name.empty() || this->lc_opid_bloom_set
            || this->lc_tid_bloom_set || this->lc_opid_is_null
            || this->lc_tid_is_null || !this->lc_log_path.empty()
            || !this->lc_unique_path.empty() || !this->lc_text.empty()
            || !this->lc_body.empty();
    }

    bool is_eof() const
    {
        return this->lc_indexed_lines.empty()
            && ((this->lc_direction > 0
                 && this->lc_curr_line >= this->lc_end_line)
                || (this->lc_direction < 0
                    && this->lc_curr_line <= this->lc_end_line));
    }
};

const std::string LOG_BODY = "log_body";
const std::string LOG_TIME = "log_time";

class log_vtab_impl {
public:
    static const std::unordered_set<string_fragment, frag_hasher>
        RESERVED_COLUMNS;

    enum class provenance_t {
        format,
        user,
        /** Created alongside a named search and owned by it. */
        named_search,
    };

    struct vtab_column {
        vtab_column(intern_string_t name = intern_string_t{},
                    int type = SQLITE3_TEXT,
                    intern_string_t collator = intern_string_t{},
                    bool hidden = false,
                    string_fragment comment = string_fragment{},
                    unsigned int subtype = 0)
            : vc_name(name), vc_collator(collator), vc_comment(comment),
              vc_type(type), vc_subtype(subtype), vc_hidden(hidden)
        {
        }

        vtab_column& with_comment(string_fragment comment)
        {
            this->vc_comment = comment;
            return *this;
        }

        intern_string_t vc_name;
        intern_string_t vc_collator;
        /**
         * Points at a string literal or at text owned by the format, both of
         * which outlive any column built from them.
         */
        string_fragment vc_comment;
        int vc_type;
        int vc_subtype;
        bool vc_hidden;
    };

    static std::pair<int, unsigned int> logline_value_to_sqlite_type(
        value_kind_t kind);

    explicit log_vtab_impl(intern_string_t name);

    virtual ~log_vtab_impl() = default;

    intern_string_t get_name() const { return this->vi_name; }

    intern_string_t get_tags_name() const { return this->vi_tags_name; }

    virtual std::optional<std::string> get_command() const
    {
        return std::nullopt;
    }

    void init();

    std::string get_table_statement();

    virtual bool is_valid(log_cursor& lc, logfile_sub_source& lss);

    virtual void filter(log_cursor& lc, logfile_sub_source& lss) {}

    /**
     * Appends the rows (LOG view lines) where the column has one of the
     * values, for the values the table knows without scanning, and appends
     * the rest of the values to unknown_out, for a scan and the column's
     * value index to find.  Each value's rows are in ascending order.
     */
    virtual void lines_for_values(int col,
                                  const std::vector<std::string>& values,
                                  logfile_sub_source& lss,
                                  std::vector<vis_line_t>& lines_out,
                                  std::vector<std::string>& unknown_out);

    /**
     * Whether lines_for_values() can answer for the column, so that a
     * `col IN (...)` constraint can be taken as a whole list of values (one
     * lookup each, the rows merged) instead of SQLite asking once per value
     * and reading every row of each before it can sort and LIMIT.
     */
    virtual bool knows_lines_for(int col) const { return false; }

    /**
     * The error for a scan that uses the columns and would have to wait for
     * lnav's work in the background, or nullopt to go ahead.  Only asked while
     * lnav::fail_when_busy().  [by_value] is whether the scan looks up the
     * rows for a value of a column that knows_lines_for() is true for.
     */
    virtual std::optional<lnav::console::user_message> busy_error(
        const log_cursor::extract_context& ec, bool by_value) const
    {
        return std::nullopt;
    }

    /**
     * Sets the column's value for the message at the line, if the table
     * knows it without reading the message, and says whether it did.  Asked
     * only when the message hasn't been read for the row.
     */
    virtual bool cached_column(int col,
                               logfile* lf,
                               uint64_t line_number,
                               sqlite3_context* ctx)
    {
        return false;
    }

    virtual bool next(log_cursor& lc, logfile_sub_source& lss) = 0;

    virtual void get_columns(std::vector<vtab_column>& cols) const {}

    virtual void get_foreign_keys(
        std::unordered_set<std::string>& keys_inout) const;

    virtual void get_primary_keys(std::vector<std::string>& keys_out) const {}

    virtual void extract(const log_cursor::extract_context& ec,
                         logfile* lf,
                         uint64_t line_number,
                         string_attrs_t& sa,
                         logline_value_vector& values);

    struct column_index {
        robin_hood::
            unordered_map<string_fragment, std::deque<vis_line_t>, frag_hasher>
                ci_value_to_lines;
        uint32_t ci_index_generation{0};
        /** logfile_sub_source::lss_index_change_seq this index is current with.
         */
        uint64_t ci_index_change_seq{0};
        msg_range ci_indexed_range = msg_range::empty();

        ArenaAlloc::Alloc<char> ci_string_arena;
    };

    std::map<int32_t, column_index> vi_column_indexes;

    void expand_indexes_to(
        const std::vector<log_cursor::column_constraint>& cons,
        const vis_line_t vl)
    {
        for (const auto& cc : cons) {
            this->vi_column_indexes[cc.cc_column].ci_indexed_range.expand_to(
                vl);
        }
    }

    provenance_t vi_provenance{provenance_t::format};
    /**
     * What the table is for, written as comment lines before the CREATE
     * TABLE statement.
     */
    std::string vi_description;
    bool vi_supports_indexes{true};
    std::vector<intern_string_t> vi_column_names;
    int vi_column_count{0};

    string_fragment get_column_name(int col) const;

protected:
    const intern_string_t vi_name;
    const intern_string_t vi_tags_name;
};

class log_stmt_columns;

/**
 * A log format's table: the format's own columns, from get_format_columns()
 * and extract_format(), and then the hidden log_stmt_* columns that describe
 * the log statement a message came from (log_stmt_columns in
 * all_logs_vtab.hh).
 */
class log_format_vtab_impl : public log_vtab_impl {
public:
    explicit log_format_vtab_impl(std::shared_ptr<const log_format> format);
    ~log_format_vtab_impl() override;

    const log_format* get_format() const { return this->lfvi_format.get(); }

    bool next(log_cursor& lc, logfile_sub_source& lss) override;

    void get_columns(std::vector<vtab_column>& cols) const final;

    void extract(const log_cursor::extract_context& ec,
                 logfile* lf,
                 uint64_t line_number,
                 string_attrs_t& sa,
                 logline_value_vector& values) final;

    void filter(log_cursor& lc, logfile_sub_source& lss) override;

    void lines_for_values(int col,
                          const std::vector<std::string>& values,
                          logfile_sub_source& lss,
                          std::vector<vis_line_t>& lines_out,
                          std::vector<std::string>& unknown_out) override;

    bool knows_lines_for(int col) const override;

    std::optional<lnav::console::user_message> busy_error(
        const log_cursor::extract_context& ec, bool by_value) const override;

    bool cached_column(int col,
                       logfile* lf,
                       uint64_t line_number,
                       sqlite3_context* ctx) override;

    /**
     * The format's own columns, which come first.  A logline table is made
     * of these and its own columns, without the statement columns.
     */
    virtual void get_format_columns(std::vector<vtab_column>& cols) const {}

    /** The format's own values for the message: annotate()'s by default. */
    virtual void extract_format(const log_cursor::extract_context& ec,
                                logfile* lf,
                                uint64_t line_number,
                                string_attrs_t& sa,
                                logline_value_vector& values);

protected:
    std::shared_ptr<const log_format> lfvi_format;
    std::unique_ptr<log_stmt_columns> lfvi_stmt_columns;
};

using sql_progress_callback_t = int (*)(const log_cursor_summary&);
using sql_progress_finished_callback_t = void (*)();
using sql_cache_progress_callback_t
    = lnav::progress_result_t (*)(file_off_t, file_off_t);

struct _log_vtab_data {
    bool lvd_looping{true};
    sql_progress_callback_t lvd_progress;
    sql_progress_finished_callback_t lvd_finished;
    sql_cache_progress_callback_t lvd_cache_progress;
    source_location lvd_location;
    attr_line_t lvd_content;
    /**
     * Set while an external-access request runs: its client can cancel it
     * from another thread, so SQL stops when this is true.
     */
    const std::atomic<bool>* lvd_cancelled{nullptr};
    /** Set while an external-access request with a time limit runs. */
    std::optional<std::chrono::steady_clock::time_point> lvd_deadline;
    /** Counts the progress handler's calls, to read the clock less often. */
    uint32_t lvd_deadline_calls{0};
};

extern thread_local _log_vtab_data log_vtab_data;

/**
 * True when the external-access request running SQL was cancelled or ran
 * past its time limit.  With check_clock false, the clock is only read on
 * every 16th call, for callers that run very often, like SQLite's progress
 * handler.
 */
bool log_vtab_stop_requested(bool check_clock = true);

/**
 * Stops SQL run on this thread when a request is cancelled or its deadline
 * passes, for as long as it lives.
 */
class sql_stop_guard {
public:
    sql_stop_guard(
        const std::atomic<bool>* cancelled,
        std::optional<std::chrono::steady_clock::time_point> deadline)
        : ssg_prev_cancelled(log_vtab_data.lvd_cancelled),
          ssg_prev_deadline(log_vtab_data.lvd_deadline)
    {
        log_vtab_data.lvd_cancelled = cancelled;
        log_vtab_data.lvd_deadline = deadline;
    }

    ~sql_stop_guard()
    {
        log_vtab_data.lvd_cancelled = this->ssg_prev_cancelled;
        log_vtab_data.lvd_deadline = this->ssg_prev_deadline;
    }

    sql_stop_guard(const sql_stop_guard&) = delete;
    sql_stop_guard& operator=(const sql_stop_guard&) = delete;

private:
    const std::atomic<bool>* ssg_prev_cancelled;
    std::optional<std::chrono::steady_clock::time_point> ssg_prev_deadline;
};

/**
 * Record the LOG view row that a virtual table other than a log table is
 * scanning, so the SQL progress display can show how far a query has got.
 */
void log_vtab_set_progress_line(vis_line_t vl);

class sql_progress_guard {
public:
    sql_progress_guard(sql_progress_callback_t cb,
                       sql_progress_finished_callback_t fcb,
                       sql_cache_progress_callback_t ccb,
                       source_location loc,
                       const attr_line_t& content,
                       bool run_cb)
    {
        log_vtab_data.lvd_looping = true;
        if (run_cb) {
            log_vtab_data.lvd_progress = cb;
            log_vtab_data.lvd_finished = fcb;
            log_vtab_data.lvd_cache_progress = ccb;
        }
        log_vtab_data.lvd_location = loc;
        log_vtab_data.lvd_content = content;
    }

    ~sql_progress_guard()
    {
        log_vtab_data.lvd_looping = true;
        log_vtab_data.lvd_progress = nullptr;
        log_vtab_data.lvd_cache_progress = nullptr;
        log_vtab_data.lvd_location = source_location{};
        log_vtab_data.lvd_content.clear();
        if (log_vtab_data.lvd_finished) {
            log_vtab_data.lvd_finished();
        }
        log_vtab_data.lvd_finished = nullptr;
    }
};

class log_vtab_manager {
public:
    using iterator = std::map<string_fragment,
                              std::shared_ptr<log_vtab_impl>>::const_iterator;

    log_vtab_manager(auto_sqlite3& db, logfile_sub_source& lss);
    ~log_vtab_manager();

    using injectable = log_vtab_manager(auto_sqlite3&, logfile_sub_source&);

    logfile_sub_source* get_source() { return &this->vm_source; }

    std::string register_vtab(std::shared_ptr<log_vtab_impl> vi);
    std::string unregister_vtab(string_fragment name);

    std::shared_ptr<log_vtab_impl> lookup_impl(string_fragment name) const;

    std::shared_ptr<log_vtab_impl> lookup_impl(intern_string_t name) const
    {
        return this->lookup_impl(name.to_string_fragment());
    }

    iterator begin() const { return this->vm_impls.begin(); }

    iterator end() const { return this->vm_impls.end(); }

    // Returns true if any name in the given set refers to a table
    // backed by log data: a per-format vtab registered here, or one
    // of the fixed cross-log tables (all_logs, all_logs_vtab,
    // all_opids, all_thread_ids).
    bool has_log_backed_table(const std::set<std::string>& table_names) const;

private:
    auto_sqlite3& vm_db;
    logfile_sub_source& vm_source;
    std::map<string_fragment, std::shared_ptr<log_vtab_impl>> vm_impls;
};

#endif
