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

#include <algorithm>
#include <set>
#include <vector>

#include "command_executor.hh"

#include "base/ansi_scrubber.hh"
#include "base/ansi_vars.hh"
#include "base/fs_util.hh"
#include "base/humanize.hh"
#include "base/humanize.time.hh"
#include "base/injector.hh"
#include "base/itertools.hh"
#include "base/itertools.similar.hh"
#include "base/paths.hh"
#include "base/progress.hh"
#include "base/string_util.hh"
#include "base/time_util.hh"
#include "bound_tags.hh"
#include "breadcrumb_curses.hh"
#include "CLI/App.hpp"
#include "config.h"
#include "curl_looper.hh"
#include "db_sub_source.hh"
#include "help_text_formatter.hh"
#include "lnav.hh"
#include "lnav.indexing.hh"
#include "lnav.prompt.hh"
#include "lnav_config.hh"
#include "lnav_util.hh"
#include "log_format_loader.hh"
#include "log_vtab_impl.hh"
#include "readline_highlighters.hh"
#include "service_tags.hh"
#include "shlex.hh"
#include "sql_help.hh"
#include "sql_util.hh"
#include "sqlitepp.client.hh"
#include "vtab_module.hh"

using namespace std::literals::chrono_literals;
using namespace lnav::roles::literals;

exec_context INIT_EXEC_CONTEXT;

static sig_atomic_t sql_counter = 0;

/**
 * How long an external query runs before its progress is reported, in UI
 * timer ticks.  The queries that an external-access client sends while
 * polling show up unbidden and are usually over in a moment, so short ones
 * should not make the screen flash.  Once it is reported, the progress is
 * quiet for lnav::task_progress::QUIET_PERIOD before the views are
 * disabled, so longer ones still explain why lnav is not responding.
 */
static constexpr size_t SQL_PROGRESS_HIDDEN_TICKS = 2;
static sig_atomic_t sql_progress_shown_at = 0;
static bool sql_progress_started = false;

/**
 * @return True if the progress should be reported right now.  The delay is
 * timed with UI timer ticks instead of with a clock since this is called
 * every few SQLite instructions.
 */
static bool
sql_progress_due()
{
    auto& timer = ui_periodic_timer::singleton();

    if (!sql_progress_started) {
        sql_progress_started = true;
        // Requests from external clients run in the main exec_context, so
        // its provenance says where the query came from.
        if (lnav_data.ld_exec_context
                .get_provenance<exec_context::external_access>())
        {
            timer.start_fade(sql_progress_shown_at, SQL_PROGRESS_HIDDEN_TICKS);
        } else {
            sql_progress_shown_at = 0;
        }
    }

    // sql_counter is only advanced once something is reported, which is what
    // sql_progress_finished() checks to see if there is anything to undo.
    return timer.fade_diff(sql_progress_shown_at) == 0
        && timer.time_to_update(sql_counter);
}

/**
 * Get the UI ready for a progress update, disabling the views once the
 * progress is no longer quiet.
 */
static void
prepare_sql_progress()
{
    if (lnav::foreground_progress::instance().get().is_quiet(
            std::chrono::steady_clock::now()))
    {
        return;
    }

    auto* breadcrumb_view = injector::get<breadcrumb_curses*>();
    breadcrumb_view->set_enabled(false);
    lnav_data.ld_status[LNS_TOP].set_enabled(false);
    lnav_data.ld_view_stack.top() | [](auto* tc) { tc->set_enabled(false); };
    lnav::prompt::get().p_editor.clear_alt_value();
}

int
sql_progress(const log_cursor_summary& lc)
{
    if (lnav_data.ld_window != nullptr && !lnav_data.ld_looping) {
        return 1;
    }

    if (!sql_progress_due()) {
        return 0;
    }

    ssize_t total = lnav_data.ld_log_source.text_line_count();
    off_t off = lc.lcs_curr_line;

    if (off >= 0 && off <= total) {
        lnav::foreground_progress::instance().update(
            "sql", "Loading", off, total);
    }
    if (lnav_data.ld_window == nullptr) {
        return 0;
    }

    prepare_sql_progress();
    lnav_data.ld_status[LNS_BOTTOM].set_needs_update();
    // The refresh also checks for CTRL+], so a query can be cancelled while
    // the progress is quiet, before the hint is shown.
    auto refresh_res
        = lnav_data.ld_status_refresher(lnav::func::op_type::blocking);
    if (refresh_res == lnav::progress_result_t::interrupt) {
        return 1;
    }

    return 0;
}

lnav::progress_result_t
sql_cache_progress(file_off_t off, file_off_t total)
{
    if (lnav_data.ld_window == nullptr) {
        return lnav::progress_result_t::ok;
    }

    if (!lnav_data.ld_looping) {
        return lnav::progress_result_t::interrupt;
    }

    if (sql_progress_due()) {
        auto& fp = lnav::foreground_progress::instance();
        if (total > 0 && off < total) {
            fp.update("sql", "Caching", off, total);
        } else {
            fp.update("sql", "Loading", 1, 1);
        }
        prepare_sql_progress();
        lnav_data.ld_status[LNS_BOTTOM].set_needs_update();
        return lnav_data.ld_status_refresher(lnav::func::op_type::blocking);
    }

    return lnav::progress_result_t::ok;
}

void
sql_progress_finished()
{
    sql_progress_started = false;
    if (sql_counter == 0) {
        return;
    }

    sql_counter = 0;

    lnav::foreground_progress::instance().finish();
    if (lnav_data.ld_window == nullptr) {
        return;
    }

    auto* breadcrumb_view = injector::get<breadcrumb_curses*>();
    breadcrumb_view->set_enabled(true);
    lnav_data.ld_status[LNS_TOP].set_enabled(true);
    lnav_data.ld_view_stack.top() | [](auto* tc) { tc->set_enabled(true); };
    lnav_data.ld_status[LNS_BOTTOM].set_needs_update();
    lnav_data.ld_status_refresher(lnav::func::op_type::blocking);
    lnav_data.ld_views[LNV_DB].redo_search();
}

static Result<std::string, lnav::console::user_message> execute_from_file(
    exec_context& ec,
    const std::string& src,
    int line_number,
    const std::string& cmdline);

Result<std::string, lnav::console::user_message>
execute_command(exec_context& ec, const std::string& cmdline)
{
    static auto op = lnav_operation{__FUNCTION__};

    std::vector<std::string> args;

    log_info("Executing command: %s", cmdline.c_str());

    auto op_guard = lnav_opid_guard::internal(op);
    split_ws(cmdline, args);

    if (!args.empty()) {
        lnav::commands::command_map_t::iterator iter;

        if ((iter = lnav_commands.find(args[0])) == lnav_commands.end()) {
            // Commands that only work in a script aren't suggested.
            auto cmd_names = std::vector<std::string>{};
            for (const auto& [name, cmd] : lnav_commands) {
                if (!cmd->c_help.ht_script_only) {
                    cmd_names.emplace_back(name.to_string());
                }
            }
            auto similar = cmd_names | lnav::itertools::similar_to(args[0], 10)
                | lnav::itertools::sorted();
            auto um = lnav::console::user_message::error(
                attr_line_t("unknown command: ").append_quoted(args[0]));
            if (!similar.empty()) {
                auto note = attr_line_t("did you mean one of the following:\n");
                for (const auto& name : similar) {
                    auto cmd_iter = lnav_commands.find(name);
                    note.append("  ").append(lnav::roles::symbol(name));
                    if (cmd_iter != lnav_commands.end()
                        && cmd_iter->second->c_help.ht_summary[0])
                    {
                        note.append(" - ").append(
                            cmd_iter->second->c_help.ht_summary);
                    }
                    note.append("\n");
                }
                um.with_note(note);
            }
            return Err(um);
        }

        TRY(ec.check_effect(iter->second->c_help.ht_effect, ":" + args[0]));
        ec.ec_current_help = &iter->second->c_help;
        auto help_guard
            = lnav::finally([&ec] { ec.ec_current_help = nullptr; });
        try {
            auto retval = iter->second->c_func(ec, cmdline, args);
            if (retval.isErr()) {
                auto um = retval.unwrapErr();

                ec.add_error_context(um);
                return Err(um);
            }

            return retval;
        } catch (const std::exception& e) {
            auto um = lnav::console::user_message::error(
                          attr_line_t("unexpected error while executing: ")
                              .append(lnav::roles::quoted_code(cmdline)))
                          .with_reason(e.what());
            return Err(um);
        }
    }

    return ec.make_error("no command to execute");
}

static Result<std::map<std::string, scoped_value_t>,
              lnav::console::user_message>
bind_sql_parameters(exec_context& ec, sqlite3_stmt* stmt)
{
    constexpr auto ZOOM_LEVEL_VAR = "$zoom_level"_frag;
    constexpr auto KEYPRESS_DELAY_VAR = "$keypress_delay_ms"_frag;

    std::map<std::string, scoped_value_t> retval;
    auto param_count = sqlite3_bind_parameter_count(stmt);
    for (int lpc = 0; lpc < param_count; lpc++) {
        const auto* name = sqlite3_bind_parameter_name(stmt, lpc + 1);
        if (name == nullptr) {
            auto um
                = lnav::console::user_message::error("invalid SQL statement")
                      .with_reason(
                          "using a question-mark (?) for bound variables "
                          "is not supported, only named bound parameters "
                          "are supported")
                      .with_help(
                          "named parameters start with a dollar-sign "
                          "($) or colon (:) followed by the variable name")
                      .move();
            ec.add_error_context(um);

            return Err(um);
        }

        if (name[0] == '$') {
            const auto& lvars = ec.ec_local_vars.top();
            const auto& gvars = ec.ec_global_vars;
            std::map<std::string, scoped_value_t>::const_iterator local_var,
                global_var;
            const char* env_value;

            if (lnav_data.ld_window) {
                char buf[32];
                unsigned int lines, cols;

                ncplane_dim_yx(lnav_data.ld_window, &lines, &cols);
                if (strcmp(name, "$LINES") == 0) {
                    snprintf(buf, sizeof(buf), "%d", lines);
                    sqlite3_bind_text(stmt, lpc + 1, buf, -1, SQLITE_TRANSIENT);
                } else if (strcmp(name, "$COLS") == 0) {
                    snprintf(buf, sizeof(buf), "%d", cols);
                    sqlite3_bind_text(stmt, lpc + 1, buf, -1, SQLITE_TRANSIENT);
                }
            }

            if ((local_var = lvars.find(&name[1])) != lvars.end()) {
                mapbox::util::apply_visitor(
                    sqlitepp::bind_visitor(stmt, lpc + 1), local_var->second);
                retval[name] = local_var->second;
            } else if ((global_var = gvars.find(&name[1])) != gvars.end()) {
                mapbox::util::apply_visitor(
                    sqlitepp::bind_visitor(stmt, lpc + 1), global_var->second);
                retval[name] = global_var->second;
            } else if ((env_value = getenv(&name[1])) != nullptr) {
                sqlite3_bind_text(stmt, lpc + 1, env_value, -1, SQLITE_STATIC);
                retval[name] = string_fragment::from_c_str(env_value);
            } else if (ZOOM_LEVEL_VAR == name) {
                if (ec.ec_label_source_stack.empty()) {
                    sqlite3_bind_null(stmt, lpc + 1);
                    log_warning(
                        "Cannot bind variable: %s because there is no "
                        "active label source",
                        name);
                    retval[name] = db_label_source::NULL_STR;
                } else {
                    auto zoom_level
                        = ec.ec_label_source_stack.back()->get_zoom_level();
                    auto zoom_level_str
                        = humanize::time::duration::from(zoom_level)
                              .with_compact(false)
                              .to_string();

                    bind_to_sqlite(stmt, lpc + 1, zoom_level_str);
                    retval[name] = zoom_level_str;
                }
            } else if (KEYPRESS_DELAY_VAR == name) {
                // The time since the last key was pressed.  For a command
                // that is bound to a key, that is the time between the key
                // before it and this one.
                const auto last_iter = gvars.find("last_keypress_ms");
                if (last_iter == gvars.end()
                    || !last_iter->second.is<int64_t>())
                {
                    sqlite3_bind_null(stmt, lpc + 1);
                    retval[name] = db_label_source::NULL_STR;
                } else {
                    const auto now_ms
                        = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now()
                                  .time_since_epoch())
                              .count();
                    const auto delay_ms = static_cast<int64_t>(now_ms)
                        - last_iter->second.get<int64_t>();

                    sqlite3_bind_int64(stmt, lpc + 1, delay_ms);
                    retval[name] = delay_ms;
                }
            }
        } else if (name[0] == ':' && ec.ec_line_values != nullptr) {
            for (auto& lv : ec.ec_line_values->lvv_values) {
                if (lv.lv_meta.lvm_name != &name[1]) {
                    continue;
                }
                switch (lv.lv_meta.lvm_kind) {
                    case value_kind_t::VALUE_BOOLEAN:
                        sqlite3_bind_int64(stmt, lpc + 1, lv.lv_value.i);
                        retval[name] = fmt::to_string(lv.lv_value.i);
                        break;
                    case value_kind_t::VALUE_FLOAT:
                        sqlite3_bind_double(stmt, lpc + 1, lv.lv_value.d);
                        retval[name] = fmt::to_string(lv.lv_value.d);
                        break;
                    case value_kind_t::VALUE_INTEGER:
                        sqlite3_bind_int64(stmt, lpc + 1, lv.lv_value.i);
                        retval[name] = fmt::to_string(lv.lv_value.i);
                        break;
                    case value_kind_t::VALUE_NULL:
                        sqlite3_bind_null(stmt, lpc + 1);
                        retval[name] = db_label_source::NULL_STR;
                        break;
                    default:
                        sqlite3_bind_text(stmt,
                                          lpc + 1,
                                          lv.text_value(),
                                          lv.text_length(),
                                          SQLITE_TRANSIENT);
                        retval[name] = lv.to_string();
                        break;
                }
            }
        } else {
            sqlite3_bind_null(stmt, lpc + 1);
            log_warning("Could not bind variable: %s", name);
            retval[name] = db_label_source::NULL_STR;
        }
    }

    return Ok(retval);
}

static void
execute_search(const std::string& search_cmd)
{
    textview_curses* tc = get_textview_for_mode(lnav_data.ld_mode);
    auto search_term = string_fragment(search_cmd)
                           .find_right_boundary(0, string_fragment::tag1{'\n'})
                           .to_string();
    tc->execute_search(search_term);
}

namespace {

/**
 * What SQLite used while running a script's statements, logged with the time
 * they took: the heap's peak over where it started (SQLite's allocations only,
 * not lnav's, like the log tables' scans), the statements' own counters, and
 * the connection's page cache.  The cache counts only the databases' pages:
 * sorting and materialized subqueries use their own temporary storage, in
 * files with the default temp_store, so their size shows only as a heap peak
 * when temp_store is MEMORY (a 1.23M-row GROUP BY: +7 MB with files, +135 MB
 * in memory, and about as fast).
 */
struct sql_resource_usage {
    sqlite3_int64 sru_heap_start{0};
    int64_t sru_vm_steps{0};
    int64_t sru_sorts{0};
    int64_t sru_fullscan_steps{0};
    int64_t sru_autoindexes{0};
    int sru_stmt_mem{0};

    void start(sqlite3* db)
    {
        sqlite3_int64 peak = 0;
        int cur = 0;
        int hi = 0;

        // Resetting makes the high-water mark the current use.
        sqlite3_status64(
            SQLITE_STATUS_MEMORY_USED, &this->sru_heap_start, &peak, 1);
        for (auto op : {SQLITE_DBSTATUS_CACHE_MISS,
                        SQLITE_DBSTATUS_CACHE_WRITE,
                        SQLITE_DBSTATUS_CACHE_SPILL})
        {
            sqlite3_db_status(db, op, &cur, &hi, 1);
        }
    }

    /** Adds [stmt]'s counters, once it's done stepping. */
    void add(sqlite3_stmt* stmt)
    {
        this->sru_vm_steps
            += sqlite3_stmt_status(stmt, SQLITE_STMTSTATUS_VM_STEP, 0);
        this->sru_sorts += sqlite3_stmt_status(stmt, SQLITE_STMTSTATUS_SORT, 0);
        this->sru_fullscan_steps
            += sqlite3_stmt_status(stmt, SQLITE_STMTSTATUS_FULLSCAN_STEP, 0);
        this->sru_autoindexes
            += sqlite3_stmt_status(stmt, SQLITE_STMTSTATUS_AUTOINDEX, 0);
        this->sru_stmt_mem
            = std::max(this->sru_stmt_mem,
                       sqlite3_stmt_status(stmt, SQLITE_STMTSTATUS_MEMUSED, 0));
    }

    void log(sqlite3* db) const
    {
        sqlite3_int64 cur = 0;
        sqlite3_int64 peak = 0;
        int misses = 0;
        int writes = 0;
        int spills = 0;
        int hi = 0;

        sqlite3_status64(SQLITE_STATUS_MEMORY_USED, &cur, &peak, 0);
        sqlite3_db_status(db, SQLITE_DBSTATUS_CACHE_MISS, &misses, &hi, 0);
        sqlite3_db_status(db, SQLITE_DBSTATUS_CACHE_WRITE, &writes, &hi, 0);
        sqlite3_db_status(db, SQLITE_DBSTATUS_CACHE_SPILL, &spills, &hi, 0);
        log_info(
            "SQL resources: sqlite heap peak +%lld bytes (now %+lld); "
            "statement memory %d bytes; vm steps %lld; sorts %lld; "
            "full-scan steps %lld; auto-indexes %lld; page cache misses %d, "
            "writes %d, spills %d",
            (long long) (peak - this->sru_heap_start),
            (long long) (cur - this->sru_heap_start),
            this->sru_stmt_mem,
            (long long) this->sru_vm_steps,
            (long long) this->sru_sorts,
            (long long) this->sru_fullscan_steps,
            (long long) this->sru_autoindexes,
            misses,
            writes,
            spills);
    }
};

}  // namespace

Result<std::string, lnav::console::user_message>
execute_sql(exec_context& ec, const std::string& sql, std::string& alt_msg)
{
    static auto op = lnav_operation{__FUNCTION__};

    auto_mem<sqlite3_stmt> stmt(sqlite3_finalize);
    timeval start_tv, end_tv;
    std::string stmt_str = trim(sql);
    std::string retval;
    int retcode = SQLITE_OK;

    if (lnav::sql::is_prql(stmt_str)) {
        log_info("compiling PRQL: %s", stmt_str.c_str());

        auto compile_res = lnav::prql::compile(stmt_str);
        if (compile_res.isErr()) {
            return Err(compile_res.unwrapErr());
        }
        stmt_str = compile_res.unwrap();
    }

    log_info("Executing SQL: %s", stmt_str.c_str());

    auto op_guard = lnav_opid_guard::internal(op);

    auto old_mode = lnav_data.ld_mode;
    lnav_data.ld_mode = ln_mode_t::BUSY;
    auto mode_fin
        = lnav::finally([old_mode]() { lnav_data.ld_mode = old_mode; });
    lnav_data.ld_bottom_source.grep_error("");
    lnav_data.ld_status[LNS_BOTTOM].set_needs_update();

    if (startswith(stmt_str, ".")) {
        std::vector<std::string> args;
        split_ws(stmt_str, args);

        const auto* sql_cmd_map
            = injector::get<lnav::commands::command_map_t*, sql_cmd_map_tag>();
        auto cmd_iter = sql_cmd_map->find(args[0]);

        if (cmd_iter != sql_cmd_map->end()) {
            TRY(ec.check_effect(cmd_iter->second->c_help.ht_effect, args[0]));
            ec.ec_current_help = &cmd_iter->second->c_help;
            auto retval = cmd_iter->second->c_func(ec, stmt_str, args);
            ec.ec_current_help = nullptr;

            return retval;
        }
    }

    ec.ec_accumulator->clear();

    require(!ec.ec_source.empty());
    const auto& source = ec.ec_source.back();
    sql_progress_guard progress_guard(
        sql_progress,
        sql_progress_finished,
        sql_cache_progress,
        source.s_location,
        source.s_content,
        !ec.get_provenance<exec_context::format_rewrite>().has_value());
    gettimeofday(&start_tv, nullptr);
    auto usage = sql_resource_usage{};
    usage.start(lnav_data.ld_db.in());

    const auto* curr_stmt = stmt_str.c_str();
    auto last_is_readonly = false;
    while (curr_stmt != nullptr) {
        const char* tail = nullptr;
        while (isspace(*curr_stmt)) {
            curr_stmt += 1;
        }
        std::set<std::string> touched_tables;
        {
            sql_table_capture_guard capture_guard(touched_tables);
            // Forget a refusal from SQL run elsewhere, e.g. by :filter-expr,
            // so it isn't reported for this statement.
            lnav::sql::take_external_denial();
            retcode = sqlite3_prepare_v2(
                lnav_data.ld_db.in(), curr_stmt, -1, stmt.out(), &tail);
        }
        if (retcode != SQLITE_OK) {
            auto denial = lnav::sql::take_external_denial();
            if (denial) {
                TRY(ec.check_effect(
                    help_effect_t::external, denial->ed_what, denial->ed_why));
            }

            alt_msg = "";

            auto um = lnav::console::user_message::error(
                          "failed to compile SQL statement")
                          .with_reason(
                              sqlite3_errmsg_to_attr_line(lnav_data.ld_db.in()))
                          .with_snippets(ec.ec_source)
                          .move();

            auto annotated_sql = annotate_sql_with_error(
                lnav_data.ld_db.in(), curr_stmt, tail);
            auto loc = um.um_snippets.back().s_location;
            if (curr_stmt == stmt_str.c_str()) {
                um.um_snippets.pop_back();
            } else {
                auto tail_iter = stmt_str.begin();

                std::advance(tail_iter, (curr_stmt - stmt_str.c_str()));
                loc.sl_line_number
                    += std::count(stmt_str.begin(), tail_iter, '\n');
            }

            um.with_snippet(lnav::console::snippet::from(loc, annotated_sql));

            return Err(um);
        }
        if (stmt == nullptr) {
            retcode = SQLITE_DONE;
            break;
        }
#ifdef HAVE_SQLITE3_STMT_READONLY
        last_is_readonly = sqlite3_stmt_readonly(stmt.in());
        if (ec.is_read_only() && !last_is_readonly) {
            return ec.make_error(
                "modifying statements are not allowed in this context: {}",
                sql);
        }
        if (!last_is_readonly) {
            TRY(ec.check_effect(help_effect_t::view,
                                "an SQL statement that changes data"));
        }
#endif
        bool done = false;

        auto bound_values = TRY(bind_sql_parameters(ec, stmt.in()));
        if (last_is_readonly) {
            ec.ec_sql_callback(ec, stmt.in());
            if (!ec.ec_label_source_stack.empty()) {
                auto& dls = *ec.ec_label_source_stack.back();
                dls.dls_user_query = sql;
                if (!ec.ec_source.empty()) {
                    dls.dls_user_query_src_loc = ec.ec_source.back().s_location;
                } else {
                    dls.dls_user_query_src_loc = std::nullopt;
                }
                if (!ec.ec_local_vars.empty()) {
                    dls.dls_user_query_vars = ec.ec_local_vars.top();
                } else {
                    dls.dls_user_query_vars.clear();
                }
                dls.dls_query_start = std::chrono::system_clock::now();
                auto* vtab_mgr = injector::get<log_vtab_manager*>();
                dls.dls_query_touches_log_data
                    = vtab_mgr->has_log_backed_table(touched_tables);
            }
        }
        while (!done) {
            retcode = sqlite3_step(stmt.in());

            if (!ec.ec_label_source_stack.empty()) {
                ec.ec_label_source_stack.back()->dls_step_rc = retcode;
            }

            switch (retcode) {
                case SQLITE_OK:
                case SQLITE_DONE: {
                    auto changes = sqlite3_changes(lnav_data.ld_db.in());

                    log_info("sqlite3_changes() -> %d", changes);
                    done = true;
                    break;
                }

                case SQLITE_ROW:
                    ec.ec_sql_callback(ec, stmt.in());
                    break;

                default: {
                    attr_line_t bound_note;

                    if (!bound_values.empty()) {
                        bound_note.append(
                            "the bound parameters are set as follows:\n");
                        for (const auto& bval : bound_values) {
                            auto val_as_str = fmt::to_string(bval.second);
                            auto sql_type = bval.second.match(
                                [](const std::string&) { return SQLITE_TEXT; },
                                [](const string_fragment&) {
                                    return SQLITE_TEXT;
                                },
                                [](bool) { return SQLITE_INTEGER; },
                                [](int64_t) { return SQLITE_INTEGER; },
                                [](null_value_t) { return SQLITE_NULL; },
                                [](double) { return SQLITE_FLOAT; });
                            auto scrubbed_val = scrub_ws(val_as_str.c_str());
                            truncate_to(scrubbed_val, 40);
                            bound_note.append("  ")
                                .append(lnav::roles::variable(bval.first))
                                .append(":")
                                .append(sqlite3_type_to_string(sql_type))
                                .append(" = ")
                                .append_quoted(scrubbed_val)
                                .append("\n");
                        }
                    }

                    log_error("sqlite3_step error code: %d", retcode);
                    // Refused while running, like the ATTACH that VACUUM
                    // INTO does.
                    auto denial = lnav::sql::take_external_denial();
                    if (denial) {
                        TRY(ec.check_effect(help_effect_t::external,
                                            denial->ed_what,
                                            denial->ed_why));
                    }
                    auto um = sqlite3_error_to_user_message(lnav_data.ld_db,
                                                            bound_note)
                                  .move();

                    if (ec.get_provenance<exec_context::keyboard_input>()
                        || ec.get_provenance<exec_context::mouse_input>())
                    {
                        auto um_copy = um;
                        um_copy.with_context_snippets(ec.ec_source);
                        auto err_al = um_copy.to_attr_line();
                        log_error("SQL error: %s", err_al.al_string.c_str());
                    } else {
                        um.with_context_snippets(ec.ec_source)
                            .remove_internal_snippets();
                    }

                    if (last_is_readonly && !ec.ec_label_source_stack.empty()) {
                        auto& dls = *ec.ec_label_source_stack.back();
                        dls.dls_query_end = std::chrono::system_clock::now();
                        dls.dls_log_gen_at_query
                            = lnav_data.ld_log_source.lss_index_generation;
                        dls.dls_log_line_count_at_query
                            = lnav_data.ld_log_source.text_line_count();
                        if (&dls == &lnav_data.ld_db_row_source
                            && lnav_data.ld_db_status_source
                                   .update_from_db_source())
                        {
                            lnav_data.ld_status[LNS_DB].set_needs_update();
                        }
                    }

                    return Err(um);
                }
            }
        }
        usage.add(stmt.in());

        curr_stmt = tail;
    }

    if (last_is_readonly && !ec.ec_label_source_stack.empty()) {
        auto& dls = *ec.ec_label_source_stack.back();
        dls.dls_query_end = std::chrono::system_clock::now();
        dls.dls_log_gen_at_query = lnav_data.ld_log_source.lss_index_generation;
        dls.dls_log_line_count_at_query
            = lnav_data.ld_log_source.text_line_count();
        if (&dls == &lnav_data.ld_db_row_source
            && lnav_data.ld_db_status_source.update_from_db_source())
        {
            lnav_data.ld_status[LNS_DB].set_needs_update();
        }

        size_t memory_usage = 0, total_size = 0, cached_chunks = 0;
        for (auto cc = dls.dls_cell_container.cc_first.get(); cc != nullptr;
             cc = cc->cc_next.get())
        {
            total_size += cc->cc_capacity;
            if (cc->cc_data) {
                cached_chunks += 1;
                memory_usage += cc->cc_capacity;
            } else {
                memory_usage += cc->cc_compressed_size;
            }
        }
        log_debug(
            "cell memory footprint: rows=%zu total=%zu; actual=%zu; "
            "cached-chunks=%zu",
            dls.dls_row_cursors.size(),
            total_size,
            memory_usage,
            cached_chunks);
    }
    gettimeofday(&end_tv, nullptr);
    {
        timeval diff_tv;

        timersub(&end_tv, &start_tv, &diff_tv);
        log_info("SQL execution took %ld.%06ld seconds",
                 (long) diff_tv.tv_sec,
                 (long) diff_tv.tv_usec);
    }
    usage.log(lnav_data.ld_db.in());
    lnav_data.ld_mode = old_mode;
    if (retcode == SQLITE_DONE) {
        if (lnav_data.ld_log_source.is_line_meta_changed()) {
            lnav_data.ld_log_source.text_filters_changed();
            lnav_data.ld_views[LNV_LOG].reload_data();
        }
        lnav_data.ld_filter_view.reload_data();
        lnav_data.ld_files_view.reload_data();

        lnav_data.ld_active_files.fc_files
            | lnav::itertools::for_each(&logfile::dump_stats);
        if (ec.ec_sql_callback != sql_callback) {
            retval = ec.ec_accumulator->get_string();
        } else {
            auto& dls = *(ec.ec_label_source_stack.back());
            if (!dls.dls_row_cursors.empty()) {
                dls.update_auto_hidden();
                lnav_data.ld_views[LNV_DB].reload_data();
                if (lnav_data.ld_flags.is_set<lnav_flags::headless>()) {
                    retval = "";
                    alt_msg = "";
                } else if (dls.dls_row_cursors.size() == 1) {
                    retval = dls.get_row_as_string(0_vl);
                } else {
                    int row_count = dls.dls_row_cursors.size();
                    char row_count_buf[128];
                    timeval diff_tv;

                    timersub(&end_tv, &start_tv, &diff_tv);
                    snprintf(row_count_buf,
                             sizeof(row_count_buf),
                             ANSI_BOLD("%'d") " row%s matched in " ANSI_BOLD(
                                 "%ld.%03ld") " seconds",
                             row_count,
                             row_count == 1 ? "" : "s",
                             diff_tv.tv_sec,
                             std::max((long) diff_tv.tv_usec / 1000, 1L));
                    retval = row_count_buf;
                    if (dls.has_log_time_column()) {
                        alt_msg
                            = HELP_MSG_1(Q,
                                         "to switch back to the previous view "
                                         "at the matching 'log_time' value");
                    } else {
                        alt_msg = "";
                    }
                }
            }
#ifdef HAVE_SQLITE3_STMT_READONLY
            else if (last_is_readonly)
            {
                retval = "info: No rows matched";
                alt_msg = "";
            }
#endif
        }
    }

    return Ok(retval);
}

Result<void, lnav::console::user_message>
multiline_executor::handle_command(const std::string& cmdline)
{
    this->me_last_result = TRY(execute_from_file(this->me_exec_context,
                                                 this->p_source,
                                                 this->p_starting_line_number,
                                                 cmdline));

    return Ok();
}

static Result<std::string, lnav::console::user_message>
execute_file_contents(exec_context& ec, const std::filesystem::path& path)
{
    static const std::filesystem::path stdin_path("-");
    static const std::filesystem::path dev_stdin_path("/dev/stdin");

    FILE* file;

    if (path == stdin_path || path == dev_stdin_path) {
        if (isatty(STDIN_FILENO)) {
            return ec.make_error("stdin has already been consumed");
        }
        file = stdin;
    } else if ((file = fopen(path.c_str(), "re")) == nullptr) {
        return ec.make_error("unable to open file");
    }

    std::string out_name;

    auto_mem<char> line;
    size_t line_max_size;
    ssize_t line_size;
    multiline_executor me(ec, path.string());
    // What the script reports with :progress is shown inside the progress of
    // the script that ran it, until it ends.
    auto pss = lnav::foreground_progress::script_scope{path.string()};

    ec.ec_local_vars.top()["0"] = path.string();
    ec.ec_path_stack.emplace_back(path.parent_path());
    exec_context::output_guard og(ec);
    while ((line_size = getline(line.out(), &line_max_size, file)) != -1) {
        TRY(me.push_back(string_fragment::from_bytes(line.in(), line_size)));
    }

    TRY(me.final());
    auto retval = std::move(me.me_last_result);

    if (file == stdin) {
        if (isatty(STDOUT_FILENO)) {
            log_perror(dup2(STDOUT_FILENO, STDIN_FILENO));
        }
    } else {
        fclose(file);
    }
    ec.ec_path_stack.pop_back();

    return Ok(retval);
}

Result<std::string, lnav::console::user_message>
execute_file(exec_context& ec, const std::string& path_and_args)
{
    static const intern_string_t SRC = intern_string::lookup("cmdline");
    static auto op = lnav_operation{__FUNCTION__};

    auto op_guard = lnav_opid_guard::internal(op);

    std::string retval, msg;
    shlex lexer(path_and_args);

    log_info("Executing file: %s", path_and_args.c_str());

    auto split_args_res = lexer.split(scoped_resolver{&ec.ec_local_vars.top()});
    if (split_args_res.isErr()) {
        auto split_err = split_args_res.unwrapErr();
        auto um = lnav::console::user_message::error(
                      "unable to parse script command-line")
                      .with_reason(split_err.se_error.te_msg)
                      .with_snippet(lnav::console::snippet::from(
                          SRC, lexer.to_attr_line(split_err.se_error)))
                      .move();

        return Err(um);
    }
    auto split_args = split_args_res.unwrap();
    if (split_args.empty()) {
        return ec.make_error("no script specified");
    }

    ec.ec_local_vars.emplace();
    auto vars_guard = lnav::finally([&ec]() { ec.ec_local_vars.pop(); });

    auto script_name = split_args[0].se_value;
    auto& vars = ec.ec_local_vars.top();
    std::string star, open_error = "file not found";
    // Whether the script was looked for and not found, and not unreadable.
    auto not_found = true;

    add_ansi_vars(vars);

    vars["#"] = fmt::to_string(split_args.size() - 1);
    for (size_t lpc = 0; lpc < split_args.size(); lpc++) {
        vars[fmt::to_string(lpc)] = split_args[lpc].se_value;
    }
    for (size_t lpc = 1; lpc < split_args.size(); lpc++) {
        if (lpc > 1) {
            star.append(" ");
        }
        star.append(split_args[lpc].se_value);
    }
    vars["__all__"] = star;

    std::vector<script_metadata> paths_to_exec;

    if (!ec.allows_effect(help_effect_t::external)) {
        // Without the external effect, only the scripts installed in lnav's
        // configuration directories can run, since anything else reads a
        // file the request picked.
        auto scripts = find_format_scripts(lnav_data.ld_config_paths);
        auto iter = scripts.as_scripts.find(script_name);
        if (iter == scripts.as_scripts.end()) {
            auto check_res = ec.check_effect(help_effect_t::external,
                                             "|" + script_name,
                                             "it is not an installed script");
            if (check_res.isErr()) {
                return Err(check_res.unwrapErr());
            }
        } else {
            paths_to_exec = iter->second;
        }
    } else {
        if (lnav::filesystem::is_url(script_name)) {
            auto_mem<CURLU> cu(curl_url_cleanup);
            cu = curl_url();
            auto set_rc
                = curl_url_set(cu, CURLUPART_URL, script_name.c_str(), 0);
            if (set_rc == CURLUE_OK) {
                auto_mem<char> scheme_part(curl_free);
                auto get_rc
                    = curl_url_get(cu, CURLUPART_SCHEME, scheme_part.out(), 0);
                if (get_rc == CURLUE_OK
                    && string_fragment::from_c_str(scheme_part.in()) == "file")
                {
                    auto_mem<char> path_part;
                    auto get_rc
                        = curl_url_get(cu, CURLUPART_PATH, path_part.out(), 0);
                    if (get_rc == CURLUE_OK) {
                        auto rp_res
                            = lnav::filesystem::realpath(path_part.in());
                        if (rp_res.isOk()) {
                            struct script_metadata meta;

                            meta.sm_path = rp_res.unwrap();
                            extract_metadata_from_file(meta);
                            paths_to_exec.push_back(meta);
                        }
                    }
                }
            }
        }
        if (script_name == "-" || script_name == "/dev/stdin") {
            paths_to_exec.push_back({script_name, "", "", ""});
        } else if (access(script_name.c_str(), R_OK) == 0) {
            struct script_metadata meta;
            auto rp_res = lnav::filesystem::realpath(script_name);

            if (rp_res.isErr()) {
                log_error("unable to get realpath() of %s -- %s",
                          script_name.c_str(),
                          rp_res.unwrapErr().c_str());
                meta.sm_path = script_name;
            } else {
                meta.sm_path = rp_res.unwrap();
            }
            extract_metadata_from_file(meta);
            paths_to_exec.push_back(meta);
        } else if (errno != ENOENT) {
            open_error = lnav::from_errno().message();
            not_found = false;
        } else {
            auto script_path = std::filesystem::path(script_name);

            if (!script_path.is_absolute()) {
                auto scripts = find_format_scripts(lnav_data.ld_config_paths);
                auto iter = scripts.as_scripts.find(script_name);
                if (iter != scripts.as_scripts.end()) {
                    paths_to_exec = iter->second;
                }

                script_path = ec.ec_path_stack.back() / script_path;
            }

            if (std::filesystem::is_regular_file(script_path)) {
                script_metadata meta;

                meta.sm_path = script_path;
                extract_metadata_from_file(meta);
                paths_to_exec.push_back(meta);
            } else if (errno != ENOENT) {
                open_error = lnav::from_errno().message();
                not_found = false;
            }
        }
    }

    if (!paths_to_exec.empty()) {
        for (auto& path_iter : paths_to_exec) {
            if (!ec.ec_output_stack.empty()) {
                ec.ec_output_stack.back().od_format
                    = path_iter.sm_output_format;
                log_info("%s: setting out format for '%s' to %d",
                         script_name.c_str(),
                         ec.ec_output_stack.back().od_name.c_str(),
                         ec.ec_output_stack.back().od_format);
            }
            retval = TRY(execute_file_contents(ec, path_iter.sm_path));
        }
    }

    if (paths_to_exec.empty()) {
        auto um = ec.make_error_msg(
            "unknown script -- {} -- {}", script_name, open_error);
        if (not_found) {
            um.with_error_type(lnav::ERR_FILE_NOT_FOUND);
        }
        return Err(um);
    }

    return Ok(retval);
}

static Result<std::string, lnav::console::user_message>
execute_entered_command(exec_context& ec,
                        const std::string& src,
                        int line_number,
                        const std::string& cmdline)
{
    std::string retval, alt_msg;

    lnav_data.ld_view_stack.top() | [&ec](auto* tc) {
        ec.ec_top_line = tc->get_selection().value_or(0_vl);
    };
    switch (cmdline[0]) {
        case ':':
            retval = TRY(execute_command(ec, cmdline.substr(1)));
            break;
        case '/':
            TRY(ec.check_effect(help_effect_t::view, "a search"));
            execute_search(cmdline.substr(1));
            break;
        case ';': {
            auto& editor = lnav::prompt::get().p_editor;
            const auto old_value = editor.tc_inactive_value;
            const auto old_seq = editor.get_inactive_value_seq();
            auto progress_seq = old_seq;
            // The message only applies while the statement is running, so
            // take it down afterward, unless something else replaced it.
            auto progress_guard = lnav::finally([&] {
                if (progress_seq != old_seq
                    && editor.get_inactive_value_seq() == progress_seq)
                {
                    editor.restore_inactive_value(old_value, old_seq);
                }
            });

            if (!ec.ec_msg_callback_stack.empty()) {
                auto src_slash = src.rfind('/');
                auto cmd_al
                    = attr_line_t(cmdline.substr(0, cmdline.find('\n')));
                readline_lnav_highlighter(cmd_al, std::nullopt);
                const auto um = lnav::console::user_message::info(
                                    attr_line_t("Executing command at ")
                                        .append(lnav::roles::file(
                                            src_slash != std::string::npos
                                                ? src.substr(src_slash + 1)
                                                : src))
                                        .append(":")
                                        .append(lnav::roles::number(
                                            fmt::to_string(line_number)))
                                        .append(" \u2014 ")
                                        .append(cmd_al))
                                    .move();
                ec.ec_msg_callback_stack.back()(um);
                progress_seq = editor.get_inactive_value_seq();
            }

            setup_logline_table(ec);
            retval = TRY(execute_sql(ec, cmdline.substr(1), alt_msg));
            break;
        }
        case '|':
            retval = TRY(execute_file(ec, cmdline.substr(1)));
            break;
        default:
            retval = TRY(execute_command(ec, cmdline));
            break;
    }

    log_info(
        "%s:%d:execute result -- %s", src.c_str(), line_number, retval.c_str());

    return Ok(retval);
}

Result<std::string, lnav::console::user_message>
execute_from_file(exec_context& ec,
                  const std::string& src,
                  int line_number,
                  const std::string& cmdline)
{
    static constexpr const char* STOPPED_MSG = "the script was stopped";

    auto _sg
        = ec.enter_source(intern_string::lookup(src), line_number, cmdline);

    // Commands other than SQL don't check for a stop, so check before each
    // one.  SQL that was stopped can end early without an error, so check
    // after it too.  The others have finished by then, or checked the SQL
    // they ran, and must not be reported as the command that was stopped.
    auto run = [&]() -> Result<std::string, lnav::console::user_message> {
        if (log_vtab_stop_requested()) {
            return ec.make_error(FMT_STRING("{}"), STOPPED_MSG);
        }
        auto output
            = TRY(execute_entered_command(ec, src, line_number, cmdline));
        if (cmdline[0] == ';' && log_vtab_stop_requested()) {
            return ec.make_error(FMT_STRING("{}"), STOPPED_MSG);
        }
        return Ok(output);
    };
    auto retval = run();
    if (retval.isErr()) {
        auto um = retval.unwrapErr();

        ec.add_error_context(um);
        ec.note_failure(um);
        return Err(um);
    }

    return retval;
}

Result<std::string, lnav::console::user_message>
execute_any(exec_context& ec, const std::string& cmdline_with_mode)
{
    if (cmdline_with_mode.empty()) {
        auto um = lnav::console::user_message::error("empty command")
                      .with_help(
                          "a command should start with ':', ';', '/', '|' and "
                          "followed by the operation to perform")
                      .move();
        if (!ec.ec_source.empty()) {
            um.with_snippet(ec.ec_source.back());
        }
        return Err(um);
    }

    std::string retval, alt_msg, cmdline = cmdline_with_mode.substr(1);
    auto _cleanup = lnav::finally([&ec] {
        if (ec.is_read_write() &&
            // only rebuild in a script or non-interactive mode so we don't
            // block the UI.
            lnav_data.ld_flags.is_set<lnav_flags::headless>())
        {
            rescan_files();
            wait_for_pipers(std::nullopt);
            rebuild_indexes_repeatedly();
        }
    });

    switch (cmdline_with_mode[0]) {
        case ':':
            retval = TRY(execute_command(ec, cmdline));
            break;
        case '/':
            TRY(ec.check_effect(help_effect_t::view, "a search"));
            execute_search(cmdline);
            break;
        case ';':
            setup_logline_table(ec);
            retval = TRY(execute_sql(ec, cmdline, alt_msg));
            break;
        case '|': {
            retval = TRY(execute_file(ec, cmdline));
            break;
        }
        default:
            retval = TRY(execute_command(ec, cmdline));
            break;
    }

    return Ok(retval);
}

void
execute_init_commands(
    exec_context& ec,
    std::vector<std::pair<Result<std::string, lnav::console::user_message>,
                          std::string>>& msgs)
{
    if (lnav_data.ld_cmd_init_done) {
        return;
    }

    std::string out_name;
    std::optional<exec_context::output_t> ec_out;
    auto_fd fd_copy;
    int option_index = 1;

    {
        log_info("Executing initial commands");
        exec_context::output_guard og(ec, out_name, ec_out);

        for (auto& cmd : lnav_data.ld_commands) {
            static const auto COMMAND_OPTION_SRC
                = intern_string::lookup("command-option");

            std::string alt_msg;

            wait_for_children();

            lnav_data.ld_view_stack.top() | [&ec](auto* tc) {
                ec.ec_top_line = tc->get_selection().value_or(0_vl);
            };
            log_debug("init cmd: %s", cmd.c_str());
            {
                auto top_view = lnav_data.ld_view_stack.top();
                auto _sg
                    = ec.enter_source(COMMAND_OPTION_SRC, option_index++, cmd);
                switch (cmd.at(0)) {
                    case ':':
                        msgs.emplace_back(execute_command(ec, cmd.substr(1)),
                                          alt_msg);
                        break;
                    case '/':
                        execute_search(cmd.substr(1));
                        break;
                    case ';':
                        setup_logline_table(ec);
                        msgs.emplace_back(
                            execute_sql(ec, cmd.substr(1), alt_msg), alt_msg);
                        break;
                    case '|':
                        msgs.emplace_back(execute_file(ec, cmd.substr(1)),
                                          alt_msg);
                        break;
                }

                rescan_files();
                auto deadline = ui_clock::now();
                if (lnav_data.ld_flags.is_set<lnav_flags::headless>()) {
                    deadline += 5s;
                } else {
                    deadline += 500ms;
                }
                wait_for_pipers(deadline);
                if (lnav_data.ld_flags.is_set<lnav_flags::headless>()
                    || lnav_data.ld_input_dispatcher.id_count == 0)
                {
                    rebuild_indexes_repeatedly();
                } else {
                    rebuild_indexes(deadline);
                }
                if (top_view == lnav_data.ld_view_stack.top()) {
                    setup_initial_view_stack();
                }

                lnav::progress_tracker::instance().wait_for_completion(
                    &lnav_data.ld_status_refresher);
            }
        }
    }
    lnav_data.ld_commands.clear();
    lnav_data.ld_cmd_init_done = true;
}

int
sql_callback(exec_context& ec, sqlite3_stmt* stmt)
{
    sqlite3_db_lock db_lock(stmt);
    auto& dls = *(ec.ec_label_source_stack.back());
    const int ncols = sqlite3_column_count(stmt);

    if (!sqlite3_stmt_busy(stmt)) {
        dls.clear();

        for (int lpc = 0; lpc < ncols; lpc++) {
            const int type = sqlite3_column_type(stmt, lpc);
            std::string colname = sqlite3_column_name(stmt, lpc);

            dls.push_header(colname, type);
        }
        return 0;
    }

    int retval = 0;
    auto set_vars = dls.dls_row_cursors.empty();

    if (dls.dls_row_cursors.empty()) {
        for (int lpc = 0; lpc < ncols; lpc++) {
            int type = sqlite3_column_type(stmt, lpc);
            std::string colname = sqlite3_column_name(stmt, lpc);

            bool graphable = (type == SQLITE_INTEGER || type == SQLITE_FLOAT);
            auto& hm = dls.dls_headers[lpc];
            hm.hm_column_type = type;
            if (lnav_data.ld_db_key_names.count(colname) > 0) {
                hm.hm_graphable = false;
            } else if (graphable) {
                dls.set_col_as_graphable(lpc);
            }
        }
    }

    dls.dls_row_cursors.push_row(dls.dls_cell_container.begin_row());
    dls.dls_push_column = 0;
    for (int lpc = 0; lpc < ncols; lpc++) {
        auto* raw_value = sqlite3_column_value(stmt, lpc);
        const auto value_type = sqlite3_value_type(raw_value);
        db_label_source::column_value_t value;
        auto& hm = dls.dls_headers[lpc];

        switch (value_type) {
            case SQLITE_INTEGER:
                value = (int64_t) sqlite3_value_int64(raw_value);
                hm.hm_align = text_align_t::end;
                hm.hm_non_null += 1;
                break;
            case SQLITE_FLOAT:
                value = sqlite3_value_double(raw_value);
                hm.hm_align = text_align_t::end;
                hm.hm_non_null += 1;
                break;
            case SQLITE_NULL:
                value = null_value_t{};
                break;
            default: {
                auto frag = sqlite3_value_fragment(raw_value);
                if (!frag.empty()) {
                    if (isdigit(frag[0])) {
                        hm.hm_align = text_align_t::end;
                        if (!hm.hm_graphable.has_value()) {
                            auto split_res = humanize::try_from<double>(frag);
                            if (split_res.has_value()) {
                                dls.set_col_as_graphable(lpc);
                            } else {
                                hm.hm_graphable = false;
                            }
                        }
                    } else if (!hm.hm_graphable.has_value()) {
                        hm.hm_graphable = false;
                    }
                    if (hm.hm_sub_type == 0 && hm.hm_non_null < 500) {
                        hm.hm_sub_type = sqlite3_value_subtype(raw_value);
                        if (hm.hm_sub_type != 0) {
                            hm.hm_column_type = SQLITE_TEXT;
                        }
                    }
                }
                hm.hm_non_null += 1;
                value = frag;
                break;
            }
        }
        dls.push_column(value);
        if (set_vars && !ec.ec_local_vars.empty() && !ec.ec_dry_run) {
            if (sql_ident_needs_quote(hm.hm_name.c_str())) {
                continue;
            }
            auto& vars = ec.ec_local_vars.top();

            vars[hm.hm_name] = value.match(
                [](const string_fragment& sf) {
                    return scoped_value_t{sf.to_string()};
                },
                [](int64_t i) { return scoped_value_t{i}; },
                [](double d) { return scoped_value_t{d}; },
                [](null_value_t) { return scoped_value_t{null_value_t{}}; });
        }
    }

    return retval;
}

int
internal_sql_callback(exec_context& ec, sqlite3_stmt* stmt)
{
    if (!sqlite3_stmt_busy(stmt)) {
        return 0;
    }

    sqlite3_db_lock db_lock(stmt);
    const int ncols = sqlite3_column_count(stmt);

    auto& vars = ec.ec_local_vars.top();

    for (int lpc = 0; lpc < ncols; lpc++) {
        const char* column_name = sqlite3_column_name(stmt, lpc);

        if (sql_ident_needs_quote(column_name)) {
            continue;
        }

        auto* raw_value = sqlite3_column_value(stmt, lpc);
        scoped_value_t value;
        switch (sqlite3_value_type(raw_value)) {
            case SQLITE_INTEGER:
                value = (int64_t) sqlite3_value_int64(raw_value);
                break;
            case SQLITE_FLOAT:
                value = sqlite3_value_double(raw_value);
                break;
            case SQLITE_NULL:
                value = null_value_t{};
                break;
            default:
                value = sqlite3_value_fragment(raw_value).to_string();
                break;
        }
        vars[column_name] = value;
    }

    return 0;
}

std::future<std::string>
pipe_callback(exec_context& ec, const std::string& cmdline, auto_fd& fd)
{
    static auto& prompt = lnav::prompt::get();
    auto out = ec.get_output();

    if (out) {
        FILE* file = *out;

        return std::async(std::launch::async, [fd = std::move(fd), file]() {
            char buffer[1024];
            ssize_t rc;

            if (file == stdout) {
                lnav_data.ld_stdout_used = true;
            }

            while ((rc = read(fd, buffer, sizeof(buffer))) > 0) {
                fwrite(buffer, rc, 1, file);
            }

            return std::string();
        });
    }
    std::error_code errc;
    std::filesystem::create_directories(lnav::paths::workdir(), errc);
    auto open_temp_res = lnav::filesystem::open_temp_file(lnav::paths::workdir()
                                                          / "exec.XXXXXX");
    if (open_temp_res.isErr()) {
        return lnav::futures::make_ready_future(
            fmt::format(FMT_STRING("error: cannot open temp file -- {}"),
                        open_temp_res.unwrapErr()));
    }

    auto tmp_pair = open_temp_res.unwrap();

    auto reader = std::thread(
        [in_fd = std::move(fd), out_fd = std::move(tmp_pair.second)]() {
            char buffer[1024];
            ssize_t rc;

            while ((rc = read(in_fd, buffer, sizeof(buffer))) > 0) {
                write(out_fd, buffer, rc);
            }
        });
    reader.detach();

    static int exec_count = 0;
    auto desc
        = fmt::format(FMT_STRING("exec-{}-output {}"), exec_count++, cmdline);
    lnav_data.ld_active_files.fc_file_names[tmp_pair.first]
        .with_filename(desc)
        .with_include_in_session(false)
        .with_detect_format(false)
        .with_init_location(0_vl);
    lnav_data.ld_files_to_front.emplace_back(desc);
    prompt.p_editor.set_alt_value(HELP_MSG_1(X, "to close the file"));

    return lnav::futures::make_ready_future(std::string());
}

void
add_global_vars(exec_context& ec)
{
    for (const auto& iter : lnav_config.lc_global_vars) {
        shlex subber(iter.second);
        std::string str;

        if (!subber.eval(str, scoped_resolver{&ec.ec_global_vars})) {
            log_error("Unable to evaluate global variable value: %s",
                      iter.second.c_str());
            continue;
        }

        ec.ec_global_vars[iter.first] = str;
    }
}

void
exec_context::set_output(const std::string& name,
                         FILE* file,
                         int (*closer)(FILE*))
{
    log_info("redirecting command output to: %s", name.c_str());
    this->ec_output_stack.back().od_output | [](auto out) {
        if (out.second != nullptr) {
            out.second(out.first);
        }
    };
    this->ec_output_stack.back()
        = output_desc{name, std::make_pair(file, closer)};
}

void
exec_context::clear_output()
{
    log_info("redirecting command output to screen");
    this->ec_output_stack.back().od_output | [](auto out) {
        if (out.second != nullptr) {
            out.second(out.first);
        }
    };
    this->ec_output_stack.back().od_name = "default";
    this->ec_output_stack.back().od_output = std::nullopt;
}

exec_context::exec_context(logline_value_vector* line_values,
                           sql_callback_t sql_callback,
                           pipe_callback_t pipe_callback)
    : ec_line_values(line_values),
      ec_accumulator(std::make_unique<attr_line_t>()),
      ec_sql_callback(sql_callback), ec_pipe_callback(pipe_callback)
{
    this->ec_local_vars.push(std::map<std::string, scoped_value_t>());
    this->ec_path_stack.emplace_back(".");
    this->ec_output_stack.emplace_back("screen", std::nullopt);
}

Result<std::string, lnav::console::user_message>
exec_context::execute(source_location loc, const std::string& cmdline)
{
    static auto& prompt = lnav::prompt::get();
    static const auto& dls = lnav_data.ld_db_row_source;

    lnav::textinput::history::op_guard hist_guard;
    auto sg = this->enter_source(loc, cmdline);

    auto before_dls_gen = dls.dls_generation;
    if (this->get_provenance<mouse_input>() && !prompt.p_editor.is_enabled()
        && !cmdline.empty())
    {
        auto& hist = prompt.get_history_for(cmdline[0]);
        auto cmdline_sf = string_fragment::from_str(cmdline);
        hist_guard = hist.start_operation(cmdline_sf.substr(1));
    }

    auto exec_res = execute_any(*this, cmdline);
    if (exec_res.isErr()) {
        hist_guard.og_status = log_level_t::LEVEL_ERROR;
        if (!this->ec_msg_callback_stack.empty()) {
            this->ec_msg_callback_stack.back()(exec_res.unwrapErr());
        }
    } else {
        if (before_dls_gen != dls.dls_generation
            && dls.dls_row_cursors.size() > 1)
        {
            ensure_view(LNV_DB);
        }
    }

    return exec_res;
}

void
exec_context::add_error_context(lnav::console::user_message& um) const
{
    switch (um.um_level) {
        case lnav::console::user_message::level::raw:
        case lnav::console::user_message::level::info:
        case lnav::console::user_message::level::ok:
            return;
        default:
            break;
    }

    if (!this->get_provenance<keyboard_input>()
        && !this->get_provenance<mouse_input>() && um.um_snippets.empty())
    {
        um.with_snippets(this->ec_source);
        um.remove_internal_snippets();
    }

    if (this->ec_current_help != nullptr && um.um_help.empty()) {
        attr_line_t help;

        format_help_text_for_term(*this->ec_current_help,
                                  70,
                                  help,
                                  help_text_content::synopsis_and_summary);
        um.with_help(help);
    }
}

void
exec_context::note_failure(lnav::console::user_message& um)
{
    if (um.um_failure_noted) {
        return;
    }
    um.um_failure_noted = true;

    // The error's own snippets can point at the problem in the command, but
    // they can also be about something else, like an argument.
    auto source = lnav::console::user_message{};
    if (!um.um_snippets.empty() && !this->ec_source.empty()
        && um.um_snippets.back().s_location.sl_source
            == this->ec_source.back().s_location.sl_source)
    {
        source.with_snippets(um.um_snippets);
    } else {
        source.with_snippets(this->ec_source);
    }
    source.remove_internal_snippets();
    this->ec_failed_source = std::move(source.um_snippets);
    lnav::foreground_progress::instance().note_failure();
}

bool
exec_context::allows_effect(help_effect_t effect) const
{
    if (!this->ec_allowed_effects) {
        return true;
    }
    // A command that doesn't say what it does could do anything.
    if (effect == help_effect_t::unknown) {
        effect = help_effect_t::external;
    }
    return this->ec_allowed_effects->is_set(effect);
}

const DIST_SLICE(error_types) lnav::error_type_t ERR_EFFECT_REFUSED(
    "effect-refused",
    403,
    "A command or SQL statement would have an effect that the "
    "X-Lnav-Allow-Effects header of the request does not allow");

Result<void, lnav::console::user_message>
exec_context::check_effect(help_effect_t effect,
                           const std::string& what,
                           const std::string& why) const
{
    if (this->allows_effect(effect)) {
        return Ok();
    }

    std::vector<std::string> allowed;
    for (auto lpc = help_effect_t::read; lpc <= help_effect_t::exit;
         lpc = static_cast<help_effect_t>(static_cast<unsigned>(lpc) + 1))
    {
        if (this->ec_allowed_effects->is_set(lpc)) {
            allowed.emplace_back(help_effect_name(lpc));
        }
    }
    log_info("refusing %s: effect %s is not allowed",
             what.c_str(),
             help_effect_name(effect));
    auto um = lnav::console::user_message::error(
                  attr_line_t()
                      .append(lnav::roles::symbol(what))
                      .append(" is not allowed here"))
                  .with_reason(
                      attr_line_t(why.empty() ? "" : why + ", so ")
                          .append("its effect is ")
                          .append_quoted(help_effect_name(effect))
                          .append(", and only these are allowed: ")
                          .append(allowed.empty()
                                      ? std::string("none")
                                      : fmt::format(FMT_STRING("{}"),
                                                    fmt::join(allowed, ", "))))
                  .with_help(
                      "the X-Lnav-Allow-Effects header of an external-access "
                      "request lists the effects its commands may have; see "
                      "the effect column of the lnav_help table")
                  .with_error_type(ERR_EFFECT_REFUSED)
                  .move();
    if (!this->ec_source.empty()) {
        um.with_snippets(this->ec_source);
        um.remove_internal_snippets();
    }
    return Err(um);
}

exec_context::allowed_effects_guard::allowed_effects_guard(
    exec_context& ec, help_effect_set_t effects)
    : aeg_context(ec), aeg_prev(ec.ec_allowed_effects),
      aeg_sql(effects.is_set<help_effect_t::external>())
{
    ec.ec_allowed_effects = effects;
}

exec_context::allowed_effects_guard::~allowed_effects_guard()
{
    this->aeg_context.ec_allowed_effects = this->aeg_prev;
}

lnav::console::user_message
exec_context::make_error_from_str(std::string&& str) const
{
    auto retval = lnav::console::user_message::error(std::move(str));
    this->add_error_context(retval);
    return retval;
}

Result<void, lnav::console::user_message>
exec_context::parse_cli(CLI::App& app, std::vector<std::string> args) const
{
    // CLI11 consumes the vector from the back
    std::reverse(args.begin(), args.end());
    try {
        app.parse(args);
    } catch (const CLI::ParseError& e) {
        return Err(this->make_error_from_str(e.what()));
    }

    return Ok();
}

exec_context::sql_callback_guard
exec_context::push_callback(sql_callback_t cb)
{
    return sql_callback_guard(*this, cb);
}

exec_context::source_guard
exec_context::enter_source(source_location loc, const std::string& content)
{
    attr_line_t content_al{content};
    content_al.with_attr_for_all(VC_ROLE.value(role_t::VCR_QUOTED_CODE));
    readline_lnav_highlighter(content_al, -1);
    this->ec_source.emplace_back(lnav::console::snippet::from(loc, content_al));
    return {this};
}

exec_context::output_guard::output_guard(exec_context& context,
                                         std::string name,
                                         const std::optional<output_t>& file,
                                         text_format_t tf)
    : sg_context(context), sg_active(!name.empty())
{
    if (name.empty()) {
        return;
    }
    if (file) {
        log_info("redirecting command output to: %s", name.c_str());
    } else if (!context.ec_output_stack.empty()) {
        tf = context.ec_output_stack.back().od_format;
    }
    context.ec_output_stack.emplace_back(std::move(name), file, tf);
}

exec_context::output_guard::~output_guard()
{
    if (this->sg_active) {
        this->sg_context.clear_output();
        this->sg_context.ec_output_stack.pop_back();
    }
}
exec_context::sql_callback_guard::sql_callback_guard(exec_context& context,
                                                     sql_callback_t cb)
    : scg_context(context), scg_old_callback(context.ec_sql_callback)
{
    context.ec_sql_callback = cb;
}
exec_context::sql_callback_guard::sql_callback_guard(sql_callback_guard&& other)
    : scg_context(other.scg_context),
      scg_old_callback(std::exchange(other.scg_old_callback, nullptr))
{
}
exec_context::sql_callback_guard::~sql_callback_guard()
{
    if (this->scg_old_callback != nullptr) {
        this->scg_context.ec_sql_callback = this->scg_old_callback;
    }
}
