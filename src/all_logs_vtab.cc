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
 */

#include "all_logs_vtab.hh"

#include "base/attr_line.hh"
#include "base/intern_string.hh"
#include "config.h"
#include "data_parser.hh"
#include "elem_to_json.hh"
#include "hasher.hh"
#include "scn/scan.h"
#include "vtab_module.hh"
#include "yajlpp/yajlpp.hh"

#ifdef HAVE_RUST_DEPS
#    include "lnav_rs_ext.cxx.hh"
#endif

static auto intern_lifetime = intern_string::get_table_lifetime();

all_logs_vtab::schema_lines_t all_logs_vtab::alv_schema_lines = nullptr;
all_logs_vtab::line_stmt_t all_logs_vtab::alv_line_stmt = nullptr;
all_logs_vtab::scan_started_t all_logs_vtab::alv_scan_started = nullptr;
all_logs_vtab::statements_busy_t all_logs_vtab::alv_statements_busy = nullptr;

void
all_logs_vtab::filter(log_cursor& lc, logfile_sub_source& lss)
{
    log_stmt_columns::scan_started();
}

void
all_logs_vtab::lines_for_values(int col,
                                const std::vector<std::string>& values,
                                logfile_sub_source& lss,
                                std::vector<vis_line_t>& lines_out,
                                std::vector<std::string>& unknown_out)
{
    this->alv_stmt_columns->lines_for_values(
        col, values, lss, lines_out, unknown_out);
}

bool
all_logs_vtab::knows_lines_for(int col) const
{
    return this->alv_stmt_columns->knows_lines_for(col);
}

std::optional<lnav::console::user_message>
all_logs_vtab::busy_error(const log_cursor::extract_context& ec,
                          bool by_value) const
{
    return this->alv_stmt_columns->busy_error(ec, by_value);
}

bool
all_logs_vtab::cached_column(int col,
                             logfile* lf,
                             uint64_t line_number,
                             sqlite3_context* ctx)
{
    return this->alv_stmt_columns->cached_column(col, lf, line_number, ctx);
}

all_logs_vtab::all_logs_vtab()
    : log_vtab_impl(intern_string::lookup("all_logs")),
      alv_stmt_columns(std::make_unique<log_stmt_columns>(
          0, log_stmt_columns::table_kind::all_logs)),
      alv_format_values_meta(
          intern_string::lookup("log_format_values"),
          value_kind_t::VALUE_JSON,
          logline_value_meta::table_column{log_stmt_columns::COUNT}),
      alv_src_schema_meta(
          intern_string::lookup("log_src_schema"),
          value_kind_t::VALUE_TEXT,
          logline_value_meta::table_column{log_stmt_columns::COUNT + 1})
{
}

all_logs_vtab::~all_logs_vtab() = default;

void
all_logs_vtab::get_columns(std::vector<vtab_column>& cols) const
{
    this->alv_stmt_columns->get_columns(cols);
    // Hidden, so SELECT * isn't widened by a copy of every message's values.
    cols.emplace_back(
        this->alv_format_values_meta.lvm_name,
        SQLITE3_TEXT,
        intern_string_t{},
        true,
        "The non-null values the message's log format extracted, as a JSON object"_frag);
    cols.emplace_back(
        this->alv_src_schema_meta.lvm_name,
        SQLITE3_TEXT,
        intern_string_t{},
        true,
        "The source-location breakpoint ID from log_format, log_src_file, and log_src_line, independent of source matching"_frag);
}

/**
 * The values the format extracted from a message, as a JSON object of the
 * non-null ones, the way :write-json-to writes them: numbers and booleans keep
 * their type, JSON values go in as JSON, and hidden values are left out.
 */
static std::string
format_values_json(const logline_value_vector& values)
{
    yajlpp_gen gen;
    yajl_gen_config(gen, yajl_gen_beautify, false);
    {
        yajlpp_map obj(gen);
        for (const auto& lv : values.lvv_values) {
            if (lv.lv_meta.lvm_hidden
                || lv.lv_meta.lvm_column
                       .is<logline_value_meta::internal_column>()
                || lv.lv_meta.lvm_kind == value_kind_t::VALUE_NULL)
            {
                continue;
            }

            obj.gen(lv.lv_meta.lvm_name.get());
            switch (lv.lv_meta.lvm_kind) {
                case value_kind_t::VALUE_BOOLEAN:
                    obj.gen(lv.lv_value.i ? true : false);
                    break;
                case value_kind_t::VALUE_INTEGER:
                    obj.gen(lv.lv_value.i);
                    break;
                case value_kind_t::VALUE_FLOAT:
                    obj.gen(lv.lv_value.d);
                    break;
                case value_kind_t::VALUE_JSON:
                    yajl_gen_number(gen, lv.text_value(), lv.text_length());
                    break;
                default:
                    obj.gen(lv.text_value(), lv.text_length());
                    break;
            }
        }
    }
    return gen.to_string_fragment().to_string();
}

void
all_logs_vtab::extract(const log_cursor::extract_context& ec,
                       logfile* lf,
                       uint64_t line_number,
                       string_attrs_t& sa,
                       logline_value_vector& values)
{
    auto& line = values.lvv_sbr;
    auto* format = lf->get_format_ptr();

    logline_value_vector sub_values;

    sa.clear();
    sub_values.lvv_sbr = line.clone();
    format->annotate(lf, line_number, sa, sub_values);

    values.lvv_thread_id_value
        = to_owned(sub_values.lvv_thread_id_value, values.lvv_allocator);
    values.lvv_opid_value
        = to_owned(sub_values.lvv_opid_value, values.lvv_allocator);
    values.lvv_opid_provenance = sub_values.lvv_opid_provenance;
    values.lvv_src_file_value
        = to_owned(sub_values.lvv_src_file_value, values.lvv_allocator);
    values.lvv_src_line_value
        = to_owned(sub_values.lvv_src_line_value, values.lvv_allocator);
    values.lvv_duration_value = sub_values.lvv_duration_value;

    if (ec.is_column_used(this->alv_format_values_meta)) {
        values.lvv_values.emplace_back(this->alv_format_values_meta,
                                       format_values_json(sub_values));
    }

    if (ec.is_column_used(this->alv_src_schema_meta)) {
        if (auto schema = src_location_schema(format, sub_values)) {
            values.lvv_values.emplace_back(this->alv_src_schema_meta,
                                           std::move(*schema));
        }
    }

    this->alv_stmt_columns->extract(
        ec, lf, line_number, sa, sub_values, values);
}

std::optional<std::string>
all_logs_vtab::src_location_schema(const log_format* format,
                                   const logline_value_vector& values)
{
    if (!values.lvv_src_file_value || !values.lvv_src_line_value) {
        return std::nullopt;
    }

    auto h = hasher();
    h.update(format->get_name().c_str());
    h.update(values.lvv_src_file_value.value());
    h.update(values.lvv_src_line_value.value());
    return h.to_string();
}

string_fragment
all_logs_vtab::schema_body(const shared_buffer_ref& sbr,
                           const string_attrs_t& sa)
{
    auto body = find_string_attr_range(sa, &SA_BODY);
    if (!body.is_valid()) {
        return {};
    }
    return sbr.to_string_fragment(body);
}

std::optional<all_logs_vtab::src_location>
all_logs_vtab::statement_location_at(logfile& lf, logfile::const_iterator ll)
{
    const auto line_number = std::distance(lf.cbegin(), ll);
    const auto stmt = alv_line_stmt != nullptr
        ? alv_line_stmt(&lf, line_number)
        : line_stmt{line_stmt_unmapped{}};
    if (stmt.is<line_stmt_mapped>()) {
        // The map's copy, which it has even while a source scan runs.
        const auto& mapped = stmt.get<line_stmt_mapped>();
        if (mapped.lsm_kind != schema_kind::statement || !mapped.lsm_file) {
            return std::nullopt;
        }
        return src_location{mapped.lsm_file->to_string(),
                            mapped.lsm_begin_line};
    }
    if (stmt.is<line_stmt_unmatched>()) {
        return std::nullopt;
    }

#ifdef HAVE_RUST_DEPS
    auto schema = statement_schema_at(lf, ll);
    if (!schema.is<std::string>()) {
        return std::nullopt;
    }
    ArenaAlloc::Alloc<char> arena{1024};
    auto busy = false;
    auto src = statement_src(
        string_fragment::from(schema.get<std::string>()), arena, &busy);
    if (!src.found) {
        return std::nullopt;
    }
    return src_location{src.file.to_string(), src.begin_line};
#else
    return std::nullopt;
#endif
}

all_logs_vtab::stmt_lookup
all_logs_vtab::statement_schema_at(logfile& lf, logfile::const_iterator ll)
{
    const auto line_number = std::distance(lf.cbegin(), ll);
    const auto stmt = alv_line_stmt != nullptr
        ? alv_line_stmt(&lf, line_number)
        : line_stmt{line_stmt_unmapped{}};
    if (stmt.is<line_stmt_mapped>()) {
        const auto& mapped = stmt.get<line_stmt_mapped>();
        if (mapped.lsm_kind != schema_kind::statement) {
            return stmt_lookup_none{};
        }
        return mapped.lsm_schema.to_string();
    }
    if (stmt.is<line_stmt_unmatched>()) {
        return stmt_lookup_none{};
    }

#ifdef HAVE_RUST_DEPS
    // The map hasn't matched this line yet (it's new, or the source was
    // scanned again since), so match it here.
    logline_value_vector values;
    auto& sbr = values.lvv_sbr;
    lf.read_full_message(ll,
                         sbr,
                         logfile::read_message_options::erasing_ansi());
    string_attrs_t sa;
    lf.get_format_ptr()->annotate(&lf, line_number, sa, values);
    auto busy = false;
    // Only the schema is wanted.
    auto find_res = find_statement(sbr,
                                   sa,
                                   values,
                                   level_hint(lf, ll),
                                   lnav_rs_ext::FindLogOptions{},
                                   values.lvv_allocator,
                                   &busy);
    if (busy) {
        return stmt_lookup_busy{};
    }
    if (!find_res) {
        return stmt_lookup_none{};
    }
    return find_res->schema.to_string();
#else
    return stmt_lookup_none{};
#endif
}

log_level_t
all_logs_vtab::level_hint(const logfile& lf, logfile::const_iterator ll)
{
    if (!lf.msg_has_level(std::distance(lf.begin(), ll))) {
        return LEVEL_UNKNOWN;
    }
    return ll->get_msg_level();
}

#ifdef HAVE_RUST_DEPS
/** The line number in the message's source location, or 0. */
static unsigned long
src_lineno(const logline_value_vector& values)
{
    auto lineno = 0UL;
    if (values.lvv_src_line_value) {
        auto scan_res = scn::scan_int<decltype(lineno)>(
            values.lvv_src_line_value->to_string_view());
        if (scan_res) {
            lineno = scan_res->value();
        }
    }
    return lineno;
}

bool
all_logs_vtab::added_statements_match(
    const lnav_rs_ext::StatementChanges& changes,
    const shared_buffer_ref& sbr,
    const string_attrs_t& sa,
    const logline_value_vector& values,
    log_level_t level,
    const lnav_rs_ext::FindLogOptions& parts)
{
    // Not matched by find_statement() either, see there.
    if (!sbr.get_metadata().m_valid_utf) {
        return false;
    }
    auto body_sf = schema_body(sbr, sa);
    if (body_sf.empty()) {
        return false;
    }

    try {
        return changes.added_match(
            lnav_rs_ext::to_rust_str(values.lvv_src_file_value),
            src_lineno(values),
            to_stmt_level(level),
            lnav_rs_ext::to_rust_str(sbr.to_string_fragment()),
            lnav_rs_ext::to_rust_str(body_sf),
            parts);
    } catch (const rust::Error& e) {
        log_error("added_statements_match failed: %s", e.what());
        return true;
    }
}

std::optional<lnav_rs_ext::FindLogResultJson>
all_logs_vtab::find_statement(const shared_buffer_ref& sbr,
                              const string_attrs_t& sa,
                              const logline_value_vector& values,
                              log_level_t level,
                              const lnav_rs_ext::FindLogOptions& parts,
                              ArenaAlloc::Alloc<char>& arena,
                              bool* busy)
{
    if (!sbr.get_metadata().m_valid_utf) {
        return std::nullopt;
    }

    auto body_sf = schema_body(sbr, sa);
    if (body_sf.empty()) {
        return std::nullopt;
    }

    auto lineno = src_lineno(values);

    try {
        auto file_rust_str
            = lnav_rs_ext::to_rust_str(values.lvv_src_file_value);
        // All of the message too, since a statement can have written the
        // header that the format read along with the body, like a
        // printf("%s:INFO:...", now).
        auto text_str = lnav_rs_ext::to_rust_str(sbr.to_string_fragment());
        auto body_str = lnav_rs_ext::to_rust_str(body_sf);

        auto res = busy != nullptr
            ? lnav_rs_ext::try_find_log_statement_json(file_rust_str,
                                                       lineno,
                                                       to_stmt_level(level),
                                                       text_str,
                                                       body_str,
                                                       parts,
                                                       arena,
                                                       *busy)
            : lnav_rs_ext::find_log_statement_json(file_rust_str,
                                                   lineno,
                                                   to_stmt_level(level),
                                                   text_str,
                                                   body_str,
                                                   parts,
                                                   arena);
        if (!res.found) {
            return std::nullopt;
        }
        return res;
    } catch (const std::exception& e) {
        log_error("find_log_statement_json failed: %s", e.what());
        return std::nullopt;
    }
}

lnav_rs_ext::StatementSrc
all_logs_vtab::statement_src(const string_fragment& schema,
                             ArenaAlloc::Alloc<char>& arena,
                             bool* busy)
{
    try {
        auto schema_str = lnav_rs_ext::to_rust_str(schema);
        return busy != nullptr
            ? lnav_rs_ext::try_log_statement_src(schema_str, arena, *busy)
            : lnav_rs_ext::log_statement_src(schema_str, arena);
    } catch (const std::exception& e) {
        log_error("log_statement_src failed: %s", e.what());
        return lnav_rs_ext::StatementSrc{};
    }
}

std::optional<lnav_rs_ext::FindLogResultJson>
all_logs_vtab::find_statement_by_schema(
    const string_fragment& schema,
    const shared_buffer_ref& sbr,
    const string_attrs_t& sa,
    const lnav_rs_ext::FindLogOptions& parts,
    ArenaAlloc::Alloc<char>& arena)
{
    // The same body find_statement() matched, so the values are found in
    // the same text.
    auto body_sf = schema_body(sbr, sa);
    if (body_sf.empty()) {
        return std::nullopt;
    }

    try {
        auto res = lnav_rs_ext::find_log_statement_by_schema_json(
            lnav_rs_ext::to_rust_str(schema),
            lnav_rs_ext::to_rust_str(sbr.to_string_fragment()),
            lnav_rs_ext::to_rust_str(body_sf),
            parts,
            arena);
        if (!res.found) {
            return std::nullopt;
        }
        return res;
    } catch (const std::exception& e) {
        log_error("find_log_statement_by_schema_json failed: %s", e.what());
        return std::nullopt;
    }
}

lnav_rs_ext::StmtLevel
all_logs_vtab::to_stmt_level(log_level_t level)
{
    switch (level) {
        case LEVEL_TRACE:
            return lnav_rs_ext::StmtLevel::trace;
        case LEVEL_DEBUG5:
        case LEVEL_DEBUG4:
        case LEVEL_DEBUG3:
        case LEVEL_DEBUG2:
        case LEVEL_DEBUG:
            return lnav_rs_ext::StmtLevel::debug;
        case LEVEL_INFO:
        case LEVEL_STATS:
        case LEVEL_NOTICE:
            return lnav_rs_ext::StmtLevel::info;
        case LEVEL_WARNING:
            return lnav_rs_ext::StmtLevel::warning;
        case LEVEL_ERROR:
            return lnav_rs_ext::StmtLevel::error;
        case LEVEL_CRITICAL:
        case LEVEL_FATAL:
            return lnav_rs_ext::StmtLevel::fatal;
        default:
            return lnav_rs_ext::StmtLevel::unknown;
    }
}

log_level_t
all_logs_vtab::from_stmt_level(lnav_rs_ext::StmtLevel level)
{
    switch (level) {
        case lnav_rs_ext::StmtLevel::trace:
            return LEVEL_TRACE;
        case lnav_rs_ext::StmtLevel::debug:
            return LEVEL_DEBUG;
        case lnav_rs_ext::StmtLevel::info:
            return LEVEL_INFO;
        case lnav_rs_ext::StmtLevel::warning:
            return LEVEL_WARNING;
        case lnav_rs_ext::StmtLevel::error:
            return LEVEL_ERROR;
        case lnav_rs_ext::StmtLevel::fatal:
            return LEVEL_FATAL;
        default:
            return LEVEL_UNKNOWN;
    }
}
#endif

bool
all_logs_vtab::next(log_cursor& lc, logfile_sub_source& lss)
{
    return true;
}

log_stmt_columns::log_stmt_columns(size_t first, table_kind kind)
    : lsc_with_msg(kind == table_kind::all_logs),
      lsc_msg_format_meta(intern_string::lookup("log_msg_format"),
                          value_kind_t::VALUE_TEXT,
                          logline_value_meta::table_column{first}),
      lsc_msg_schema_meta(intern_string::lookup("log_msg_schema"),
                          value_kind_t::VALUE_TEXT,
                          logline_value_meta::table_column{first + 1}),
      lsc_msg_values_meta(intern_string::lookup("log_msg_values"),
                          value_kind_t::VALUE_JSON,
                          logline_value_meta::table_column{first + 2}),
      lsc_stmt_format_meta(intern_string::lookup("log_stmt_format"),
                           value_kind_t::VALUE_TEXT,
                           logline_value_meta::table_column{first + 3}),
      lsc_stmt_schema_meta(intern_string::lookup("log_stmt_schema"),
                           value_kind_t::VALUE_TEXT,
                           logline_value_meta::table_column{first + 4}),
      lsc_stmt_values_meta(intern_string::lookup("log_stmt_values"),
                           value_kind_t::VALUE_JSON,
                           logline_value_meta::table_column{first + 5}),
      lsc_stmt_src_meta(intern_string::lookup("log_stmt_src"),
                        value_kind_t::VALUE_JSON,
                        logline_value_meta::table_column{first + 6})
{
    this->lsc_msg_format_meta.lvm_identifier = true;
    this->lsc_msg_schema_meta.lvm_identifier = true;
    this->lsc_stmt_format_meta.lvm_identifier = true;
    this->lsc_stmt_schema_meta.lvm_identifier = true;
}

void
log_stmt_columns::set_first(size_t first)
{
    logline_value_meta* const metas[COUNT] = {
        &this->lsc_msg_format_meta,
        &this->lsc_msg_schema_meta,
        &this->lsc_msg_values_meta,
        &this->lsc_stmt_format_meta,
        &this->lsc_stmt_schema_meta,
        &this->lsc_stmt_values_meta,
        &this->lsc_stmt_src_meta,
    };
    // Without the log_msg_* columns, the rest start at [first].  Those keep
    // positions past the table's, but are never asked about (lsc_with_msg).
    const auto skip = this->lsc_with_msg ? 0 : 3;
    for (size_t lpc = 0; lpc < COUNT; lpc++) {
        metas[lpc]->lvm_column = logline_value_meta::table_column{
            lpc < skip ? first + COUNT + lpc : first + lpc - skip};
    }
}

int
log_stmt_columns::table_col(const logline_value_meta& lvm) const
{
    return VT_COL_COUNT
        + (int) lvm.lvm_column.get<logline_value_meta::table_column>().value;
}

void
log_stmt_columns::scan_started()
{
    if (all_logs_vtab::alv_scan_started != nullptr) {
        all_logs_vtab::alv_scan_started();
    }
}

void
log_stmt_columns::get_columns(
    std::vector<log_vtab_impl::vtab_column>& cols) const
{
    using vtab_column = log_vtab_impl::vtab_column;
    const auto hidden = !this->lsc_with_msg;

    // A format's table leaves them out, since only all_logs needs them.
    if (this->lsc_with_msg) {
        cols.emplace_back(
            vtab_column(this->lsc_msg_format_meta.lvm_name,
                        SQLITE3_TEXT,
                        intern_string_t{},
                        false)
                .with_comment(
                    "The message's text with its values replaced by hash marks"_frag));
        cols.emplace_back(
            this->lsc_msg_schema_meta.lvm_name,
            SQLITE3_TEXT,
            intern_string_t{},
            true,
            "The ID of the message's format, from its text, as log_msg_format has it"_frag);
        cols.emplace_back(this->lsc_msg_values_meta.lvm_name,
                          SQLITE3_TEXT,
                          intern_string_t{},
                          false,
                          "The values found in the message's text"_frag);
    }
    cols.emplace_back(
        this->lsc_stmt_format_meta.lvm_name,
        SQLITE3_TEXT,
        intern_string_t{},
        hidden,
        "The pattern of the log statement in the source that logged the message"_frag);
    cols.emplace_back(
        this->lsc_stmt_schema_meta.lvm_name,
        SQLITE3_TEXT,
        intern_string_t{},
        true,
        "The ID of the log statement that logged the message: found in the source, or from the format's source file and line fields"_frag);
    cols.emplace_back(
        this->lsc_stmt_values_meta.lvm_name,
        SQLITE3_TEXT,
        intern_string_t{},
        hidden,
        "The values of the log statement's variables in the message"_frag);
    cols.emplace_back(
        this->lsc_stmt_src_meta.lvm_name,
        SQLITE3_TEXT,
        intern_string_t{},
        hidden,
        "The source code of the log statement that logged the message"_frag);
}

bool
log_stmt_columns::knows_lines_for(int col) const
{
    return all_logs_vtab::alv_schema_lines != nullptr
        && col == this->table_col(this->lsc_stmt_schema_meta);
}

std::optional<lnav::console::user_message>
log_stmt_columns::busy_error(const log_cursor::extract_context& ec,
                             bool by_value) const
{
    if (all_logs_vtab::alv_statements_busy == nullptr
        || !ec.are_columns_used(this->lsc_stmt_format_meta,
                                this->lsc_stmt_schema_meta,
                                this->lsc_stmt_values_meta,
                                this->lsc_stmt_src_meta))
    {
        return std::nullopt;
    }
    return all_logs_vtab::alv_statements_busy(by_value);
}

void
log_stmt_columns::lines_for_values(int col,
                                   const std::vector<std::string>& values,
                                   logfile_sub_source& lss,
                                   std::vector<vis_line_t>& lines_out,
                                   std::vector<std::string>& unknown_out) const
{
    if (!this->knows_lines_for(col)) {
        unknown_out.insert(unknown_out.end(), values.begin(), values.end());
        return;
    }

    // The rows are every format's: a format's table drops the others' in
    // next(), as it does for a scan.
    all_logs_vtab::alv_schema_lines(values, lss, lines_out, unknown_out);
}

bool
log_stmt_columns::cached_column(int col,
                                logfile* lf,
                                uint64_t line_number,
                                sqlite3_context* ctx) const
{
    using line_stmt_mapped = all_logs_vtab::line_stmt_mapped;
    using line_stmt_unmatched = all_logs_vtab::line_stmt_unmatched;
    using schema_kind = all_logs_vtab::schema_kind;

    if (all_logs_vtab::alv_line_stmt == nullptr) {
        return false;
    }

    const auto is_src = col == this->table_col(this->lsc_stmt_src_meta);
    const auto is_stmt_schema
        = col == this->table_col(this->lsc_stmt_schema_meta);
    const auto is_msg_schema = this->lsc_with_msg
        && col == this->table_col(this->lsc_msg_schema_meta);
    if (!is_src && !is_stmt_schema && !is_msg_schema) {
        return false;
    }

    // What the statement map knows, as extract() takes it.
    auto stmt = all_logs_vtab::alv_line_stmt(lf, line_number);
    if (stmt.is<line_stmt_mapped>()) {
        // The statement map's strings are never freed or changed, so SQLite
        // can take them without a copy.
        const auto& mapped = stmt.get<line_stmt_mapped>();
        const auto is_message = mapped.lsm_kind == schema_kind::message;
        if (is_msg_schema) {
            if (!is_message) {
                // The map kept the statement's schema, not the text's.
                return false;
            }
            sqlite3_result_text(ctx,
                                mapped.lsm_schema.data(),
                                mapped.lsm_schema.length(),
                                SQLITE_STATIC);
            return true;
        }
        if (is_src) {
            if (!mapped.lsm_src) {
                // Not a statement, so there's no source to describe.
                sqlite3_result_null(ctx);
                return true;
            }
            sqlite3_result_text(ctx,
                                mapped.lsm_src->data(),
                                mapped.lsm_src->length(),
                                SQLITE_STATIC);
            sqlite3_result_subtype(ctx, JSON_SUBTYPE);
            return true;
        }
        if (is_message) {
            sqlite3_result_null(ctx);
        } else {
            sqlite3_result_text(ctx,
                                mapped.lsm_schema.data(),
                                mapped.lsm_schema.length(),
                                SQLITE_STATIC);
        }
        return true;
    }
    if (stmt.is<line_stmt_unmatched>()) {
        // No statement.  With source fields in the format, a source location
        // can still give log_stmt_schema, which takes reading the message.
        if (is_src
            || (is_stmt_schema && !lf->get_format_ptr()->lf_has_src_location))
        {
            sqlite3_result_null(ctx);
            return true;
        }
    }

    return false;
}

void
log_stmt_columns::extract(const log_cursor::extract_context& ec,
                          logfile* lf,
                          uint64_t line_number,
                          const string_attrs_t& sa,
                          const logline_value_vector& msg_values,
                          logline_value_vector& values) const
{
    using line_stmt = all_logs_vtab::line_stmt;
    using line_stmt_unmapped = all_logs_vtab::line_stmt_unmapped;

    const auto want_msg = this->lsc_with_msg
        && ec.are_columns_used(this->lsc_msg_format_meta,
                               this->lsc_msg_schema_meta,
                               this->lsc_msg_values_meta);
    const auto want_stmt = ec.are_columns_used(this->lsc_stmt_format_meta,
                                               this->lsc_stmt_schema_meta,
                                               this->lsc_stmt_values_meta,
                                               this->lsc_stmt_src_meta);
    if (!want_msg && !want_stmt) {
        return;
    }
    // A message without a body is all fields, which the format has parsed
    // already, so there's no statement to find or message format to parse.
    const auto body = all_logs_vtab::schema_body(msg_values.lvv_sbr, sa);
    if (body.empty()) {
        return;
    }

    // The statement map already looked at most messages, so take what it
    // knows instead of matching or parsing the message again.
    const auto stmt = all_logs_vtab::alv_line_stmt != nullptr
        ? all_logs_vtab::alv_line_stmt(lf, line_number)
        : line_stmt{line_stmt_unmapped{}};
    // The statement first: it reads msg_values, which, for a format's table,
    // is the vector that values are appended to.
    if (want_stmt) {
        this->extract_stmt(ec, lf, line_number, stmt, sa, msg_values, values);
    }
    if (want_msg) {
        this->extract_msg(ec, stmt, body, values);
    }
}

void
log_stmt_columns::extract_stmt(const log_cursor::extract_context& ec,
                               logfile* lf,
                               uint64_t line_number,
                               const all_logs_vtab::line_stmt& stmt,
                               const string_attrs_t& sa,
                               const logline_value_vector& msg_values,
                               logline_value_vector& values) const
{
    using line_stmt_mapped = all_logs_vtab::line_stmt_mapped;
    using line_stmt_unmatched = all_logs_vtab::line_stmt_unmatched;
    using schema_kind = all_logs_vtab::schema_kind;

    const auto want_parts = ec.are_columns_used(this->lsc_stmt_format_meta,
                                                this->lsc_stmt_values_meta);
    auto is_statement = false;
    if (stmt.is<line_stmt_mapped>()) {
        const auto& mapped = stmt.get<line_stmt_mapped>();
        if (mapped.lsm_kind == schema_kind::message) {
            // The map found neither a statement nor a source location.
            return;
        }
        is_statement = mapped.lsm_kind == schema_kind::statement;
        if (!is_statement || !want_parts) {
            // The statement map's strings are never freed or changed.
            values.lvv_values.emplace_back(
                this->lsc_stmt_schema_meta,
                permanent_fragment{mapped.lsm_schema});
            if (mapped.lsm_src) {
                values.lvv_values.emplace_back(
                    this->lsc_stmt_src_meta,
                    permanent_fragment{*mapped.lsm_src});
            }
            return;
        }
    }
    // The map knows log2src has no statement for these, though a source
    // location may still give a schema.
    const auto unmatched = stmt.is<line_stmt_unmatched>();

#ifdef HAVE_RUST_DEPS
    if (!unmatched) {
        // The statement's strings go in the row's arena, which lasts as long
        // as the values do, so they become values without a copy.
        const auto want_pattern
            = ec.is_column_used(this->lsc_stmt_format_meta);
        const auto parts = lnav_rs_ext::FindLogOptions{
            .extract_variables
            = ec.is_column_used(this->lsc_stmt_values_meta),
            .pattern = want_pattern,
        };
        const auto& line = msg_values.lvv_sbr;
        std::optional<lnav_rs_ext::FindLogResultJson> find_res;
        // The map's copy of the statement's source details, when find_res
        // is the map's statement.
        std::optional<string_fragment> map_src;
        if (is_statement) {
            // A statement's schema is log2src's ID for it, so its pattern and
            // the values in this message don't take matching the message
            // again.
            const auto& mapped = stmt.get<line_stmt_mapped>();
            find_res = all_logs_vtab::find_statement_by_schema(
                mapped.lsm_schema, line, sa, parts, values.lvv_allocator);
            if (find_res) {
                map_src = mapped.lsm_src;
            }
        }
        if (!find_res) {
            find_res = all_logs_vtab::find_statement(
                line,
                sa,
                msg_values,
                all_logs_vtab::level_hint(*lf, lf->begin() + line_number),
                parts,
                values.lvv_allocator);
        }
        if (find_res) {
            if (want_pattern) {
                values.lvv_values.emplace_back(this->lsc_stmt_format_meta,
                                               find_res->pattern);
            }
            values.lvv_values.emplace_back(this->lsc_stmt_schema_meta,
                                           find_res->schema);
            if (parts.extract_variables) {
                values.lvv_values.emplace_back(this->lsc_stmt_values_meta,
                                               find_res->variables);
            }
            // Not in what was found, since it's the same for each message of
            // the statement: from the map, or looked up when the column is
            // read.
            if (map_src) {
                values.lvv_values.emplace_back(
                    this->lsc_stmt_src_meta, permanent_fragment{*map_src});
            } else if (ec.is_column_used(this->lsc_stmt_src_meta)) {
                values.lvv_values.emplace_back(
                    this->lsc_stmt_src_meta,
                    all_logs_vtab::statement_src(find_res->schema,
                                                 values.lvv_allocator)
                        .json);
            }
            return;
        }
    }
#endif

    auto loc_schema = all_logs_vtab::src_location_schema(lf->get_format_ptr(),
                                                         msg_values);
    if (loc_schema) {
        values.lvv_values.emplace_back(this->lsc_stmt_schema_meta,
                                       std::move(*loc_schema));
    }
}

void
log_stmt_columns::extract_msg(const log_cursor::extract_context& ec,
                              const all_logs_vtab::line_stmt& stmt,
                              const string_fragment& body,
                              logline_value_vector& values) const
{
    using line_stmt_mapped = all_logs_vtab::line_stmt_mapped;
    using schema_kind = all_logs_vtab::schema_kind;

    if (stmt.is<line_stmt_mapped>()
        && !ec.are_columns_used(this->lsc_msg_format_meta,
                                this->lsc_msg_values_meta))
    {
        // For a message without a statement, the map kept the text's
        // schema.
        const auto& mapped = stmt.get<line_stmt_mapped>();
        if (mapped.lsm_kind == schema_kind::message) {
            values.lvv_values.emplace_back(
                this->lsc_msg_schema_meta,
                permanent_fragment{mapped.lsm_schema});
            return;
        }
    }

    data_scanner ds(body);
    data_parser dp(&ds);
    std::string str;

    dp.dp_msg_format = &str;
    dp.parse();

    yajlpp_gen gen;
    yajl_gen_config(gen, yajl_gen_beautify, false);

    elements_to_json(gen, dp, &dp.dp_pairs);

    values.lvv_values.emplace_back(this->lsc_msg_format_meta, std::move(str));
    values.lvv_values.emplace_back(this->lsc_msg_schema_meta,
                                   dp.dp_schema_id.to_string());
    values.lvv_values.emplace_back(
        this->lsc_msg_values_meta,
        json_string(gen).to_string_fragment().to_string());
}
