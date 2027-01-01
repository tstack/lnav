/**
 * Copyright (c) 2015, Timothy Stack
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

#ifndef lnav_all_logs_vtab_hh
#define lnav_all_logs_vtab_hh

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "config.h"
#include "hasher.hh"
#include "log_format.hh"
#include "log_vtab_impl.hh"
#include "logfile.hh"

#ifdef HAVE_RUST_DEPS
namespace lnav_rs_ext {
struct FindLogResultJson;
struct FindLogOptions;
struct StatementChanges;
struct StatementSrc;
enum class StmtLevel : std::uint8_t;
}
#endif

class log_stmt_columns;

/**
 * A virtual table that provides access to all log messages from all formats.
 *
 * @feature f0:sql.tables.all_logs
 */
class all_logs_vtab : public log_vtab_impl {
public:
    all_logs_vtab();
    ~all_logs_vtab() override;

    void get_columns(std::vector<vtab_column>& cols) const override;

    void extract(const log_cursor::extract_context& ec,
                 logfile* lf,
                 uint64_t line_number,
                 string_attrs_t& sa,
                 logline_value_vector& values) override;

    bool next(log_cursor& lc, logfile_sub_source& lss) override;

    void lines_for_values(int col,
                          const std::vector<std::string>& values,
                          logfile_sub_source& lss,
                          std::vector<vis_line_t>& lines_out,
                          std::vector<std::string>& unknown_out) override;

    bool knows_lines_for(int col) const override;

    std::optional<lnav::console::user_message> busy_error(
        const log_cursor::extract_context& ec, bool by_value) const override;

    /** Has the statement map check its statements for the scan (alv_scan_started). */
    void filter(log_cursor& lc, logfile_sub_source& lss) override;

    bool cached_column(int col,
                       logfile* lf,
                       uint64_t line_number,
                       sqlite3_context* ctx) override;

    /**
     * Appends the rows logged by the statements with the log_stmt_schemas,
     * from lnav's per-line statement map (log_stmt_stats.cc), and appends
     * the schemas the map can't answer for to unknown_out.  Set by the lnav
     * binary; unset, schema constraints use the column index.
     */
    using schema_lines_t = void (*)(const std::vector<std::string>& schemas,
                                    logfile_sub_source& lss,
                                    std::vector<vis_line_t>& lines_out,
                                    std::vector<std::string>& unknown_out);
    static schema_lines_t alv_schema_lines;

    /**
     * Called as a scan starts (each cursor's xFilter, after any lookup in
     * the statement map), so the map checks once per scan, not once per row,
     * whether its statements are still current.  Set by the lnav binary.
     */
    using scan_started_t = void (*)();
    static scan_started_t alv_scan_started;

    /**
     * The error for reading the messages' statements when that would wait for
     * a source scan or, with [whole_map], for every message to be mapped;
     * nullopt when it wouldn't.  Set by the lnav binary.
     */
    using statements_busy_t
        = std::optional<lnav::console::user_message> (*)(bool whole_map);
    static statements_busy_t alv_statements_busy;

    /**
     * What the statement map found for a message: a log_stmt_schema, from a
     * statement or a source location, or, for neither, the log_msg_schema.
     */
    enum class schema_kind : uint8_t {
        /** A log statement in the source, found by log2src. */
        statement,
        /** The format's source file and line fields. */
        src_location,
        /**
         * No statement: the schema is the message's text's, as data_parser
         * parses it, which is log_msg_schema.
         */
        message,
    };

    /** The statement map hasn't matched the line yet, or its answer is stale. */
    struct line_stmt_unmapped {};
    /** The statement map looked at the line and it has no schema. */
    struct line_stmt_unmatched {};
    /** The statement map's answer for a line: its schema's details. */
    struct line_stmt_mapped {
        /**
         * log2src's description of the statement, like log_stmt_src, or
         * nullopt when the schema isn't a statement's, or log2src no longer
         * had the statement when the map looked its description up.  The
         * statement map keeps its strings for good, in place, so all_logs
         * passes them on as fragments, without copying.
         */
        std::optional<string_fragment> lsm_src;
        /**
         * The statement's file and first line, from the same details as
         * lsm_src, so they needn't be parsed out of it; nullopt and 0 when
         * lsm_src is absent.
         */
        std::optional<string_fragment> lsm_file;
        size_t lsm_begin_line;
        /**
         * Like log_stmt_schema, or, for lsm_kind message, like
         * log_msg_schema.
         */
        string_fragment lsm_schema;
        schema_kind lsm_kind;
    };
    using line_stmt = mapbox::util::
        variant<line_stmt_unmapped, line_stmt_unmatched, line_stmt_mapped>;

    /**
     * Gives what the statement map knows about the message at a line, so
     * log_stmt_src and log_stmt_schema don't need log2src to match the
     * message again, nor log_msg_schema data_parser to parse it.  Set by
     * the lnav binary; unset, every message is matched.
     */
    using line_stmt_t = line_stmt (*)(const logfile* lf, uint64_t line_number);
    static line_stmt_t alv_line_stmt;


    /**
     * The log_src_schema of a message with a source file and line: a hash
     * of the format's name and those fields.  Also used as log_stmt_schema
     * when log2src found no statement.
     */
    static std::optional<std::string> src_location_schema(
        const log_format* format, const logline_value_vector& values);

    /**
     * The part of a message its schema comes from, the body, or an empty
     * fragment when the format didn't mark one: then every part of the
     * message is a field, and there's nothing to match or parse.
     */
    static string_fragment schema_body(const shared_buffer_ref& sbr,
                                       const string_attrs_t& sa);

    /** The message has no statement. */
    struct stmt_lookup_none {};
    /**
     * A source scan holds log2src's statements, so the message couldn't be
     * matched without waiting for it to finish.
     */
    struct stmt_lookup_busy {};
    /** What a statement lookup found: none, busy, or the string asked for. */
    using stmt_lookup = mapbox::util::
        variant<stmt_lookup_none, stmt_lookup_busy, std::string>;

    /**
     * The log_stmt_schema of the message at [ll] when log2src matched it to a
     * log statement.  From the statement map when it has the line, else by
     * reading the message and matching it, as all_logs does for a row the
     * map doesn't know.  Never waits for a source scan: busy while one runs
     * and the map doesn't have the line.  Safe to call from the filter
     * threads, which don't run while the map changes.
     */
    static stmt_lookup statement_schema_at(logfile& lf,
                                           logfile::const_iterator ll);

    /** Where a log statement is in the source. */
    struct src_location {
        std::string sl_file;
        size_t sl_line;
    };

    /**
     * The file and first line of the statement that logged the message at
     * [ll], found like statement_schema_at(), or nullopt when there's none
     * or a source scan holds log2src's statements.
     */
    static std::optional<src_location> statement_location_at(
        logfile& lf, logfile::const_iterator ll);

    /**
     * The level to give find_statement() for a message: its own, or
     * LEVEL_UNKNOWN for a message without a level of its own (see
     * logfile::msg_has_level()).  Such a message has either the format's
     * default level or the level the statement map took from its
     * statement, and neither says which statement it came from.
     */
    static log_level_t level_hint(const logfile& lf,
                                  logfile::const_iterator ll);

#ifdef HAVE_RUST_DEPS
    /**
     * Finds the source statement that logged a message, or nullopt.  The
     * sbr is the message, sa and values are what the format's annotate()
     * gave for it, and level is the message's level, which breaks ties
     * between statements that match equally well.  The statement's strings
     * are copied into [arena], so they last until it's reset; its pattern
     * and variables only with [parts]' pattern and extract_variables.  With
     * [busy], it doesn't wait for a source scan: while one runs, it sets
     * *busy and returns nullopt.
     */
    static std::optional<lnav_rs_ext::FindLogResultJson> find_statement(
        const shared_buffer_ref& sbr,
        const string_attrs_t& sa,
        const logline_value_vector& values,
        log_level_t level,
        const lnav_rs_ext::FindLogOptions& parts,
        ArenaAlloc::Alloc<char>& arena,
        bool* busy = nullptr);

    /**
     * Whether a statement log2src found since [changes] were made might have
     * logged all or part of the message, which is given like to
     * find_statement(), so the message has to be matched again.  True when
     * log2src doesn't know the changes, or can't tell.
     */
    static bool added_statements_match(
        const lnav_rs_ext::StatementChanges& changes,
        const shared_buffer_ref& sbr,
        const string_attrs_t& sa,
        const logline_value_vector& values,
        log_level_t level,
        const lnav_rs_ext::FindLogOptions& parts);

    /**
     * What find_statement() gives for the message in sbr, from the schema of
     * the statement it found for the message before, without matching the
     * message again: the statement's strings, as [parts] asks for them, and,
     * with its extract_variables, the values of its variables in the
     * message.  nullopt when the schema
     * names no statement any more (its file changed), or the statement didn't
     * produce the message; then find_statement() has to match it.  The level
     * is always unknown, since telling whether the statement is good evidence
     * for the message's level takes the match.
     */
    static std::optional<lnav_rs_ext::FindLogResultJson>
    find_statement_by_schema(
        const string_fragment& schema,
        const shared_buffer_ref& sbr,
        const string_attrs_t& sa,
        const lnav_rs_ext::FindLogOptions& parts,
        ArenaAlloc::Alloc<char>& arena);

    /**
     * log2src's description of the statement whose messages have [schema],
     * copied into [arena]: find_statement() leaves it out, since it's the
     * same for every message of the statement.  Not found for a schema that
     * isn't a statement's, or names none any more.  With [busy], it doesn't
     * wait for a source scan: while one runs, it sets *busy.
     */
    static lnav_rs_ext::StatementSrc statement_src(
        const string_fragment& schema,
        ArenaAlloc::Alloc<char>& arena,
        bool* busy = nullptr);

    /**
     * The level of a message as log2src tells them apart.  The levels it
     * doesn't have are folded into the nearest one it does.
     */
    static lnav_rs_ext::StmtLevel to_stmt_level(log_level_t level);

    /** The level of a log statement found by log2src. */
    static log_level_t from_stmt_level(lnav_rs_ext::StmtLevel level);
#endif

private:
    std::unique_ptr<log_stmt_columns> alv_stmt_columns;
    logline_value_meta alv_format_values_meta;
    logline_value_meta alv_src_schema_meta;
};

/**
 * The columns that describe a message's text and the log statement it came
 * from, from a table's column [first] on, in this order:
 *
 * - log_msg_format, log_msg_schema, and log_msg_values: the message as
 *   data_parser parses its text, whatever logged it;
 * - log_stmt_format, log_stmt_schema, log_stmt_values, and log_stmt_src: the
 *   log statement log2src found for it, or, for log_stmt_schema, the format's
 *   source location; NULL when there's neither.
 *
 * all_logs has them all.  Each format's table has only the log_stmt_*
 * ones, hidden, so a statement logged in one format can be read along with
 * that format's own fields without widening the table more than that: SQLite
 * limits how many columns a table, and a query's result, can have.  Those
 * names are in log_vtab_impl::RESERVED_COLUMNS, so a format's values can't
 * take them.
 */
class log_stmt_columns {
public:
    /** How many columns all_logs has. */
    static constexpr size_t COUNT = 7;

    /** The table the columns are for. */
    enum class table_kind : uint8_t {
        /** all of them, with the two schemas hidden. */
        all_logs,
        /** only the log_stmt_* ones, all hidden. */
        format,
    };

    log_stmt_columns(size_t first, table_kind kind);

    /** How many columns the table gets. */
    size_t column_count() const
    {
        return this->lsc_with_msg ? COUNT : COUNT - 3;
    }

    /** Moves the columns to start at the table's column [first]. */
    void set_first(size_t first);

    void get_columns(std::vector<log_vtab_impl::vtab_column>& cols) const;

    /**
     * Appends the columns the query uses for the message to values.  The sa
     * and msg_values are what the format's annotate() gave for the message
     * (msg_values may be values itself).
     */
    void extract(const log_cursor::extract_context& ec,
                 logfile* lf,
                 uint64_t line_number,
                 const string_attrs_t& sa,
                 const logline_value_vector& msg_values,
                 logline_value_vector& values) const;

    /** Like log_vtab_impl::cached_column(), from the statement map. */
    bool cached_column(int col,
                       logfile* lf,
                       uint64_t line_number,
                       sqlite3_context* ctx) const;

    /** Whether col is log_stmt_schema and the statement map can answer. */
    bool knows_lines_for(int col) const;

    /** Like log_vtab_impl::lines_for_values(), from the statement map. */
    void lines_for_values(int col,
                          const std::vector<std::string>& values,
                          logfile_sub_source& lss,
                          std::vector<vis_line_t>& lines_out,
                          std::vector<std::string>& unknown_out) const;

    /** Like log_vtab_impl::busy_error(), for the log_stmt_* columns. */
    std::optional<lnav::console::user_message> busy_error(
        const log_cursor::extract_context& ec, bool by_value) const;

    /** For a table's filter(): see all_logs_vtab::alv_scan_started. */
    static void scan_started();

private:
    int table_col(const logline_value_meta& lvm) const;

    /** Appends the log_stmt_* columns the query uses; see extract(). */
    void extract_stmt(const log_cursor::extract_context& ec,
                      logfile* lf,
                      uint64_t line_number,
                      const all_logs_vtab::line_stmt& stmt,
                      const string_attrs_t& sa,
                      const logline_value_vector& msg_values,
                      logline_value_vector& values) const;

    /** Appends the log_msg_* columns the query uses; see extract(). */
    void extract_msg(const log_cursor::extract_context& ec,
                     const all_logs_vtab::line_stmt& stmt,
                     const string_fragment& body,
                     logline_value_vector& values) const;

    /** all_logs': it has the log_msg_* columns, and the rest aren't hidden. */
    bool lsc_with_msg;
    logline_value_meta lsc_msg_format_meta;
    logline_value_meta lsc_msg_schema_meta;
    logline_value_meta lsc_msg_values_meta;
    logline_value_meta lsc_stmt_format_meta;
    logline_value_meta lsc_stmt_schema_meta;
    logline_value_meta lsc_stmt_values_meta;
    logline_value_meta lsc_stmt_src_meta;
};

#endif  // LNAV_ALL_LOGS_VTAB_HH
