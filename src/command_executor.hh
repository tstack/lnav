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

#ifndef LNAV_COMMAND_EXECUTOR_H
#define LNAV_COMMAND_EXECUTOR_H

#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <stack>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "base/auto_fd.hh"
#include "base/lnav.console.hh"
#include "base/lnav.resolver.hh"
#include "db_sub_source.hh"
#include "fmt/format.h"
#include "help_text.hh"
#include "lnav.script.parser.hh"
#include "sql_util.hh"
#include "vis_line.hh"

namespace CLI {
class App;
}

struct exec_context;
class attr_line_t;
class logline_value;
struct logline_value_vector;

using sql_callback_t = int (*)(exec_context&, sqlite3_stmt*);
int sql_callback(exec_context& ec, sqlite3_stmt* stmt);
int internal_sql_callback(exec_context& ec, sqlite3_stmt* stmt);

using pipe_callback_t
    = std::future<std::string> (*)(exec_context&, const std::string&, auto_fd&);

using msg_callback_t = std::function<void(const lnav::console::user_message&)>;

struct exec_context {
    enum class perm_t {
        READ_WRITE,
        READ_ONLY,
    };

    using output_t = std::pair<FILE*, int (*)(FILE*)>;

    exec_context(logline_value_vector* line_values = nullptr,
                 sql_callback_t sql_callback = ::sql_callback,
                 pipe_callback_t pipe_callback = nullptr);

    bool is_read_write() const { return this->ec_perms == perm_t::READ_WRITE; }

    bool is_read_only() const { return this->ec_perms == perm_t::READ_ONLY; }

    exec_context& with_perms(perm_t perms)
    {
        this->ec_perms = perms;
        return *this;
    }

    void add_error_context(lnav::console::user_message& um) const;

    /**
     * Remember the command that failed with the given error, and the steps
     * reported with :progress, for the response to an external request.  Does
     * nothing if the error is being passed on from a command that this one
     * ran.
     */
    void note_failure(lnav::console::user_message& um);

    /** Whether commands with the given effect may run now. */
    bool allows_effect(help_effect_t effect) const;

    /**
     * An error if the effects allowed now don't include [effect].  [what]
     * names what would have it, like ":sh", and [why], if given, says what
     * it does that has that effect, like "it runs a program".
     */
    Result<void, lnav::console::user_message> check_effect(
        help_effect_t effect,
        const std::string& what,
        const std::string& why = "") const;

    /**
     * Limits what the commands and SQL run while it's alive may change, as
     * for an external-access request with an X-Lnav-Allow-Effects header.
     */
    class allowed_effects_guard {
    public:
        allowed_effects_guard(exec_context& ec, help_effect_set_t effects);
        ~allowed_effects_guard();

        allowed_effects_guard(const allowed_effects_guard&) = delete;
        allowed_effects_guard& operator=(const allowed_effects_guard&)
            = delete;

    private:
        exec_context& aeg_context;
        std::optional<help_effect_set_t> aeg_prev;
        lnav::sql::external_effect_guard aeg_sql;
    };

    lnav::console::user_message make_error_from_str(std::string&& str) const;

    /**
     * Parse command arguments with a CLI11 app.
     *
     * @param app The app with the options and positionals to fill in.
     * @param args The arguments in command-line order, not including the
     *   command name.
     * @return An error if CLI11 rejected the arguments.
     */
    Result<void, lnav::console::user_message> parse_cli(
        CLI::App& app, std::vector<std::string> args) const;

    template<typename... Args>
    lnav::console::user_message make_error_msg(
        fmt::format_string<Args...> format_str, Args&&... args) const
    {
        auto str = fmt::format(format_str, std::forward<Args>(args)...);

        return this->make_error_from_str(std::move(str));
    }

    template<typename... Args>
    Result<std::string, lnav::console::user_message> make_error(
        fmt::format_string<Args...> format_str, Args&&... args) const
    {
        return Err(
            this->make_error_msg(format_str, std::forward<Args>(args)...));
    }

    std::optional<FILE*> get_output() const
    {
        for (auto iter = this->ec_output_stack.rbegin();
             iter != this->ec_output_stack.rend();
             ++iter)
        {
            if (iter->od_output && iter->od_output->first) {
                return iter->od_output->first;
            }
        }

        return std::nullopt;
    }

    text_format_t get_output_format() const
    {
        auto retval = text_format_t::TF_PLAINTEXT;

        if (!this->ec_output_stack.empty()) {
            retval = this->ec_output_stack.back().od_format;
        }
        return retval;
    }

    void set_output_format(text_format_t tf)
    {
        if (!this->ec_output_stack.empty()
            && this->ec_output_stack.back().od_format
                == text_format_t::TF_PLAINTEXT)
        {
            this->ec_output_stack.back().od_format = tf;
        }
    }

    void set_output(const std::string& name, FILE* file, int (*closer)(FILE*));

    void clear_output();

    struct mouse_input {};
    struct keyboard_input {};
    struct format_rewrite {};
    struct user {};
    struct file_open {
        std::string fo_name;
    };
    struct external_access {
        std::string ea_src;
    };

    using provenance_t = mapbox::util::variant<user,
                                               format_rewrite,
                                               keyboard_input,
                                               mouse_input,
                                               file_open,
                                               external_access>;

    struct provenance_guard {
        explicit provenance_guard(exec_context* context, provenance_t prov)
            : pg_context(context)
        {
            this->pg_context->ec_provenance.push_back(prov);
        }

        provenance_guard(const provenance_guard&) = delete;
        provenance_guard(provenance_guard&& other)
            : pg_context(other.pg_context)
        {
            other.pg_context = nullptr;
        }

        ~provenance_guard()
        {
            if (this->pg_context != nullptr) {
                this->pg_context->ec_provenance.pop_back();
            }
        }

        exec_context* operator->() { return this->pg_context; }

        exec_context* pg_context;
    };

    provenance_guard with_provenance(provenance_t prov)
    {
        return provenance_guard{this, prov};
    }

    struct source_guard {
        source_guard(exec_context* context) : sg_context(context) {}

        source_guard(const source_guard&) = delete;

        source_guard(source_guard&& other)
            : sg_context(std::exchange(other.sg_context, nullptr))
        {
        }

        ~source_guard()
        {
            if (this->sg_context != nullptr) {
                this->sg_context->ec_source.pop_back();
            }
        }

        exec_context* sg_context;
    };

    struct output_guard {
        explicit output_guard(exec_context& context,
                              std::string name = "default",
                              const std::optional<output_t>& file
                              = std::nullopt,
                              text_format_t tf = text_format_t::TF_PLAINTEXT);

        ~output_guard();

        exec_context& sg_context;
        bool sg_active;
    };

    struct sql_callback_guard {
        sql_callback_guard(exec_context& context, sql_callback_t cb);

        sql_callback_guard(const sql_callback_guard&) = delete;

        sql_callback_guard(sql_callback_guard&& other);

        ~sql_callback_guard();

        exec_context& scg_context;
        sql_callback_t scg_old_callback;
    };

    sql_callback_guard push_callback(sql_callback_t cb);

    source_guard enter_source(source_location, const std::string& content);

    source_guard enter_source(intern_string_t path,
                              int line_number,
                              const std::string& content)
    {
        return this->enter_source(source_location{path, line_number}, content);
    }

    struct db_source_guard {
        explicit db_source_guard(exec_context* context) : dsg_context(context)
        {
        }

        db_source_guard(const db_source_guard&) = delete;

        db_source_guard(db_source_guard&& other) noexcept
            : dsg_context(std::exchange(other.dsg_context, nullptr))
        {
        }

        ~db_source_guard()
        {
            if (this->dsg_context != nullptr) {
                this->dsg_context->ec_label_source_stack.pop_back();
            }
        }

        exec_context* dsg_context;
    };

    db_source_guard enter_db_source(db_label_source* dls)
    {
        this->ec_label_source_stack.push_back(dls);

        return db_source_guard{this};
    }

    struct msg_cb_guard {
        explicit msg_cb_guard(std::vector<msg_callback_t>* cb_stack)
            : sg_cb_stack(cb_stack)
        {
        }

        msg_cb_guard(const msg_cb_guard&) = delete;
        msg_cb_guard(msg_cb_guard&& other) noexcept
            : sg_cb_stack(other.sg_cb_stack)
        {
            other.sg_cb_stack = nullptr;
        }

        ~msg_cb_guard()
        {
            if (this->sg_cb_stack != nullptr) {
                this->sg_cb_stack->pop_back();
            }
        }

        std::vector<msg_callback_t>* sg_cb_stack;
    };

    msg_cb_guard add_msg_callback(msg_callback_t cb)
    {
        this->ec_msg_callback_stack.emplace_back(std::move(cb));
        return msg_cb_guard{&this->ec_msg_callback_stack};
    }

    scoped_resolver create_resolver()
    {
        return {
            &this->ec_local_vars.top(),
            &this->ec_global_vars,
        };
    }

    Result<std::string, lnav::console::user_message> execute(
        source_location loc, const std::string& cmdline);

    using kv_pair_t = std::pair<std::string, std::string>;

    Result<std::string, lnav::console::user_message> execute_with_int(
        source_location loc, const std::string& cmdline)
    {
        return this->execute(loc, cmdline);
    }

    template<typename... Args>
    Result<std::string, lnav::console::user_message> execute_with_int(
        source_location loc,
        const std::string& cmdline,
        kv_pair_t pair,
        Args... args)
    {
        this->ec_local_vars.top().emplace(pair);
        return this->execute_with_int(loc, cmdline, args...);
    }

    template<typename... Args>
    Result<std::string, lnav::console::user_message> execute_with(
        source_location loc, const std::string& cmdline, Args... args)
    {
        this->ec_local_vars.push({});
        auto retval = this->execute_with_int(loc, cmdline, args...);
        this->ec_local_vars.pop();

        return retval;
    }

    template<typename T>
    std::optional<T> get_provenance() const
    {
        for (const auto& elem : this->ec_provenance) {
            if (elem.is<T>()) {
                return elem.get<T>();
            }
        }

        return std::nullopt;
    }

    vis_line_t ec_top_line{0_vl};
    bool ec_dry_run{false};
    perm_t ec_perms{perm_t::READ_WRITE};
    /** The effects commands may have, or nullopt when they're not limited. */
    std::optional<help_effect_set_t> ec_allowed_effects;

    logline_value_vector* ec_line_values;
    std::stack<std::map<std::string, scoped_value_t>> ec_local_vars;
    std::vector<provenance_t> ec_provenance;
    std::map<std::string, scoped_value_t> ec_global_vars;
    std::vector<std::filesystem::path> ec_path_stack;
    std::vector<lnav::console::snippet> ec_source;
    /** Where the command in the last note_failure() was, outermost first. */
    std::vector<lnav::console::snippet> ec_failed_source;
    help_text* ec_current_help{nullptr};

    struct output_desc {
        output_desc(std::string name,
                    std::optional<output_t> out,
                    text_format_t tf = text_format_t::TF_PLAINTEXT)
            : od_name(std::move(name)), od_output(std::move(out)), od_format(tf)
        {
        }

        std::string od_name;
        std::optional<output_t> od_output;
        text_format_t od_format{text_format_t::TF_PLAINTEXT};
    };

    std::vector<output_desc> ec_output_stack;
    std::unique_ptr<attr_line_t> ec_accumulator;

    sql_callback_t ec_sql_callback;
    pipe_callback_t ec_pipe_callback;
    std::vector<msg_callback_t> ec_msg_callback_stack;
    std::vector<db_label_source*> ec_label_source_stack;

    struct ui_callbacks {
        std::function<void()> uc_pre_stdout_write;
        /**
         * Wait for a key press and go back to the TUI.  If line_open is
         * true, the output did not end with a newline, so one is written to
         * keep the next output from starting on the same line.
         */
        std::function<void(bool line_open)> uc_post_stdout_write;
        std::function<void()> uc_redraw;
    };
    ui_callbacks ec_ui_callbacks;
};

Result<std::string, lnav::console::user_message> execute_command(
    exec_context& ec, const std::string& cmdline);

Result<std::string, lnav::console::user_message> execute_sql(
    exec_context& ec, const std::string& sql, std::string& alt_msg);

class multiline_executor : public lnav::script::parser {
public:
    exec_context& me_exec_context;
    std::string me_last_result;

    multiline_executor(exec_context& ec, const std::string& src)
        : parser(src), me_exec_context(ec)
    {
    }

    Result<void, lnav::console::user_message> handle_command(
        const std::string& cmd) override;
};

Result<std::string, lnav::console::user_message> execute_file(
    exec_context& ec, const std::string& path_and_args);
Result<std::string, lnav::console::user_message> execute_any(
    exec_context& ec, const std::string& cmdline);
void execute_init_commands(
    exec_context& ec,
    std::vector<std::pair<Result<std::string, lnav::console::user_message>,
                          std::string>>& msgs);

std::future<std::string> pipe_callback(exec_context& ec,
                                       const std::string& cmdline,
                                       auto_fd& fd);

int sql_progress(const struct log_cursor_summary& lc);
lnav::progress_result_t sql_cache_progress(file_off_t off, file_off_t total);
void sql_progress_finished();

void add_global_vars(exec_context& ec);

#endif  // LNAV_COMMAND_EXECUTOR_H
