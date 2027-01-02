/**
 * Copyright (c) 2025, Timothy Stack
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
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "cmds.hh"

#include "apps.cfg.hh"
#include "apps.hh"
#include "attr_line.html.hh"
#include "base/error_type.hh"
#include "base/itertools.hh"
#include "base/itertools.similar.hh"
#include "base/lnav.console.hh"
#include "base/lnav.ryml.hh"
#include "base/progress.hh"
#include "base/result.h"
#include "bound_tags.hh"
#include "CLI/App.hpp"
#include "command_executor.hh"
#include "config.h"
#include "ext.access.hh"
#include "ext.longpoll.hh"
#include "external_opener.hh"
#include "libbase64.h"
#include "lnav.commands.hh"
#include "lnav.hh"
#include "lnav.indexing.hh"
#include "lnav.prompt.hh"
#include "log_vtab_impl.hh"
#include "md4c/md4c-html.h"
#include "md4cpp.hh"
#include "pcrepp/pcre2pp.hh"
#include "scn/scan.h"
#include "service_tags.hh"
#include "session.export.hh"
#include "shlex.hh"
#include "static-files.h"
#include "sysclip.hh"
#include "text_format.hh"
#include "top_status_source.hh"
#include "yajlpp/yajlpp.hh"
#include "yajlpp/yajlpp_def.hh"

extern char** environ;

#ifdef HAVE_RUST_DEPS
#    include "lnav_rs_ext.cxx.hh"
#endif

using namespace lnav::roles::literals;
using namespace md4cpp::literals;
using namespace std::string_view_literals;

static Result<std::string, lnav::console::user_message>
com_export_session_to(exec_context& ec,
                      std::string cmdline,
                      std::vector<std::string>& args)
{
    std::string retval;

    if (!ec.ec_dry_run) {
        auto_mem<FILE> outfile(fclose);
        auto fn = trim(remaining_args(cmdline, args));
        auto to_term = false;

        if (fn != "-" && fn != "/dev/stdout") {
            TRY(ec.check_effect(
                help_effect_t::external,
                fmt::format(FMT_STRING(":{} {}"), args[0], fn)));
        }

        if (fn == "-" || fn == "/dev/stdout") {
            auto ec_out = ec.get_output();

            if (!ec_out) {
                outfile = auto_mem<FILE>::leak(stdout);

                if (ec.ec_ui_callbacks.uc_pre_stdout_write) {
                    ec.ec_ui_callbacks.uc_pre_stdout_write();
                }
                setvbuf(stdout, nullptr, _IONBF, 0);
                to_term = true;
                fprintf(outfile,
                        "\n---------------- Press any key to exit "
                        "lo-fi "
                        "display "
                        "----------------\n\n");
            } else {
                outfile = auto_mem<FILE>::leak(ec_out.value());
            }
            if (outfile.in() == stdout) {
                lnav_data.ld_stdout_used = true;
            }
        } else if (fn == "/dev/clipboard") {
            auto open_res = sysclip::open(sysclip::type_t::GENERAL);
            if (open_res.isErr()) {
                alerter::singleton().chime("cannot open clipboard");
                return ec.make_error("Unable to copy to clipboard: {}",
                                     open_res.unwrapErr());
            }
            outfile = open_res.unwrap();
        } else if (lnav_data.ld_flags.is_set<lnav_flags::secure_mode>()) {
            return ec.make_error("{} -- unavailable in secure mode", args[0]);
        } else {
            if ((outfile = fopen(fn.c_str(), "we")) == nullptr) {
                return ec.make_error("unable to open file -- {}", fn);
            }
            fchmod(fileno(outfile.in()), S_IRWXU);
        }

        auto export_res = lnav::session::export_to(outfile.in());

        fflush(outfile.in());
        if (to_term) {
            if (ec.ec_ui_callbacks.uc_post_stdout_write) {
                ec.ec_ui_callbacks.uc_post_stdout_write(false);
            }
        }
        if (export_res.isErr()) {
            return Err(export_res.unwrapErr());
        }

        retval = fmt::format(
            FMT_STRING("info: wrote session commands to -- {}"), fn);
    }

    return Ok(retval);
}

static Result<std::string, lnav::console::user_message>
com_rebuild(exec_context& ec,
            std::string cmdline,
            std::vector<std::string>& args)
{
    if (!ec.ec_dry_run) {
        rescan_files(true);
        rebuild_indexes_repeatedly();
    }

    return Ok(std::string());
}

static Result<std::string, lnav::console::user_message>
com_echo(exec_context& ec, std::string cmdline, std::vector<std::string>& args)
{
    std::string retval = "error: expecting a message";

    if (args.size() >= 1) {
        bool lf = true;
        std::string src;

        if (args.size() > 2 && args[1] == "-n") {
            std::string::size_type index_in_cmdline = cmdline.find(args[1]);

            lf = false;
            src = cmdline.substr(index_in_cmdline + args[1].length() + 1);
        } else if (args.size() >= 2) {
            src = cmdline.substr(args[0].length() + 1);
        } else {
            src = "";
        }

        auto lexer = shlex(src);
        lexer.eval(retval, ec.create_resolver());

        auto ec_out = ec.get_output();
        if (ec.ec_dry_run) {
            lnav_data.ld_preview_status_source[0].get_description().set_value(
                "The text to output:"_frag);
            lnav_data.ld_status[LNS_PREVIEW0].set_needs_update();
            lnav_data.ld_preview_view[0].set_sub_source(
                &lnav_data.ld_preview_source[0]);
            lnav_data.ld_preview_source[0].replace_with(attr_line_t(retval));
            retval = "";
        } else if (ec_out) {
            FILE* outfile = *ec_out;

            if (outfile == stdout) {
                lnav_data.ld_stdout_used = true;
            }

            fprintf(outfile, "%s", retval.c_str());
            if (lf) {
                putc('\n', outfile);
            }
            fflush(outfile);

            retval = "";
        }
    }

    return Ok(retval);
}

static Result<std::string, lnav::console::user_message>
com_progress(exec_context& ec,
             std::string cmdline,
             std::vector<std::string>& args)
{
    static const intern_string_t SRC = intern_string::lookup("progress");

    auto& fp = lnav::foreground_progress::instance();
    // The variables are expanded, and the step is the rest of the line as
    // written: it is text, like :echo's, so quotes in it ("the threads'
    // messages") are kept, not taken as the start of a quoted word.
    auto remaining = trim(remaining_args(cmdline, args));
    std::string expanded;
    if (!shlex(remaining).with_ignore_quotes(true).eval(expanded,
                                                        ec.create_resolver()))
    {
        return Err(
            lnav::console::user_message::error("unable to parse progress")
                .with_reason("a variable reference is not terminated")
                .with_snippet(lnav::console::snippet::from(SRC, remaining))
                .move());
    }

    // The two numbers, then the step: whatever follows them.
    static const char* const SPACE = " \t\r\n";
    std::vector<std::string> numbers;
    auto pos = expanded.find_first_not_of(SPACE);
    while (numbers.size() < 2 && pos != std::string::npos) {
        auto word_end = expanded.find_first_of(SPACE, pos);
        numbers.emplace_back(expanded.substr(pos, word_end - pos));
        pos = word_end == std::string::npos
            ? std::string::npos
            : expanded.find_first_not_of(SPACE, word_end);
    }
    auto step = pos == std::string::npos ? std::string()
                                         : trim(expanded.substr(pos));

    if (numbers.size() < 2 || step.empty()) {
        return ec.make_error(
            "expecting the number of steps done, the number of steps, and "
            "what the script is doing");
    }

    auto completed_res = scn::scan_value<uint64_t>(numbers[0]);
    if (!completed_res || !completed_res->range().empty()) {
        return ec.make_error("expecting a non-negative integer, got: {}",
                             numbers[0]);
    }
    auto total_res = scn::scan_value<uint64_t>(numbers[1]);
    if (!total_res || !total_res->range().empty()) {
        return ec.make_error("expecting a non-negative integer, got: {}",
                             numbers[1]);
    }
    auto completed = completed_res->value();
    auto total = total_res->value();
    if (completed > total) {
        return ec.make_error(
            "the number of steps done, {}, is more than the number of "
            "steps, {}",
            completed,
            total);
    }

    if (ec.ec_dry_run) {
        return Ok(std::string());
    }
    if (!fp.report_script(std::move(step), completed, total)) {
        return ec.make_error("only a script can report its progress");
    }

    return Ok(std::string());
}

static Result<std::string, lnav::console::user_message>
com_clear_progress(exec_context& ec,
                   std::string cmdline,
                   std::vector<std::string>& args)
{
    if (ec.ec_dry_run) {
        return Ok(std::string());
    }
    if (!lnav::foreground_progress::instance().clear_script()) {
        return ec.make_error("only a script can clear its progress");
    }

    return Ok(std::string());
}

static Result<std::string, lnav::console::user_message>
com_alt_msg(exec_context& ec,
            std::string cmdline,
            std::vector<std::string>& args)
{
    static auto& prompt = lnav::prompt::get();

    std::string retval;

    if (ec.ec_dry_run) {
        retval = "";
    } else if (args.size() == 1) {
        prompt.p_editor.clear_alt_value();
        retval = "";
    } else {
        std::string msg = remaining_args(cmdline, args);

        prompt.p_editor.set_alt_value(msg);
        retval = "";
    }

    return Ok(retval);
}

static Result<std::string, lnav::console::user_message>
com_eval(exec_context& ec, std::string cmdline, std::vector<std::string>& args)
{
    std::string retval;

    if (args.size() > 1) {

        std::string all_args = remaining_args(cmdline, args);
        std::string expanded_cmd;
        shlex lexer(all_args.c_str(), all_args.size());

        log_debug("Evaluating: %s", all_args.c_str());
        if (!lexer.eval(expanded_cmd,
                        {
                            &ec.ec_local_vars.top(),
                            &ec.ec_global_vars,
                        }))
        {
            return ec.make_error("invalid arguments");
        }
        log_debug("Expanded command to evaluate: %s", expanded_cmd.c_str());

        if (expanded_cmd.empty()) {
            return Ok(retval);
        }

        if (ec.ec_dry_run) {
            attr_line_t al(expanded_cmd);

            lnav_data.ld_preview_status_source[0].get_description().set_value(
                "The command to be executed:"_frag);
            lnav_data.ld_status[LNS_PREVIEW0].set_needs_update();

            lnav_data.ld_preview_view[0].set_sub_source(
                &lnav_data.ld_preview_source[0]);
            lnav_data.ld_preview_source[0].replace_with(al);

            return Ok(std::string());
        }

        auto content = string_fragment::from_str(expanded_cmd);
        multiline_executor me(ec, ":eval");
        for (auto line : content.split_lines()) {
            TRY(me.push_back(line));
        }
        TRY(me.final());
        retval = std::move(me.me_last_result);
    } else {
        return ec.make_error("expecting a command or query to evaluate");
    }

    return Ok(retval);
}

static Result<std::string, lnav::console::user_message>
com_cd(exec_context& ec, std::string cmdline, std::vector<std::string>& args)
{
    static const intern_string_t SRC = intern_string::lookup("path");

    if (lnav_data.ld_flags.is_set<lnav_flags::secure_mode>()) {
        return ec.make_error("{} -- unavailable in secure mode", args[0]);
    }

    std::vector<std::string> word_exp;
    std::string pat;

    pat = trim(remaining_args(cmdline, args));

    shlex lexer(pat);
    auto split_args_res = lexer.split(ec.create_resolver());
    if (split_args_res.isErr()) {
        auto split_err = split_args_res.unwrapErr();
        auto um
            = lnav::console::user_message::error("unable to parse file name")
                  .with_reason(split_err.se_error.te_msg)
                  .with_snippet(lnav::console::snippet::from(
                      SRC, lexer.to_attr_line(split_err.se_error)))
                  .move();

        return Err(um);
    }

    auto split_args = split_args_res.unwrap()
        | lnav::itertools::map([](const auto& elem) { return elem.se_value; });

    if (split_args.size() != 1) {
        return ec.make_error("expecting a single argument");
    }

    struct stat st;

    if (stat(split_args[0].c_str(), &st) != 0) {
        return Err(ec.make_error_msg("cannot access -- {}", split_args[0])
                       .with_errno_reason());
    }

    if (!S_ISDIR(st.st_mode)) {
        return ec.make_error("{} is not a directory", split_args[0]);
    }

    if (!ec.ec_dry_run) {
        chdir(split_args[0].c_str());
        setenv("PWD", split_args[0].c_str(), 1);
        lnav::ext::refresh_instance();
    }

    return Ok(std::string());
}

using env_var_list = std::vector<std::pair<std::string, std::string>>;

/** The script's local variables, as the text a child process is given. */
static env_var_list
local_vars_for_env(exec_context& ec)
{
    env_var_list retval;

    for (const auto& pair : ec.ec_local_vars.top()) {
        const auto& name = pair.first;
        pair.second.match(
            [&](const std::string& val) { retval.emplace_back(name, val); },
            [&](const string_fragment& sf) {
                retval.emplace_back(name, sf.to_string());
            },
            [](null_value_t) {},
            [&](int64_t val) {
                retval.emplace_back(name, fmt::to_string(val));
            },
            [&](double val) { retval.emplace_back(name, fmt::to_string(val)); },
            [&](bool val) { retval.emplace_back(name, val ? "1" : "0"); });
    }

    return retval;
}

/**
 * Check that exec() will accept the variables along with the command and
 * lnav's own environment, since it fails if there is too much of them.
 */
static Result<void, lnav::console::user_message>
check_env_size(const env_var_list& vars, const std::string& cmd)
{
    // Room for the shell to add to the environment of what it runs.
    static constexpr size_t HEADROOM = 2048;

    const env_var_list::value_type* largest = nullptr;
    size_t vars_size = 0;
    for (const auto& var : vars) {
        // "name=value", its terminator, and the pointer to it
        vars_size
            += var.first.size() + var.second.size() + 2 + sizeof(char*);
        if (largest == nullptr || var.second.size() > largest->second.size()) {
            largest = &var;
        }
    }
    if (largest == nullptr) {
        return Ok();
    }

    auto too_long = false;
#ifdef __linux__
    // Linux also limits each string, to 32 pages.
    auto max_string = static_cast<size_t>(sysconf(_SC_PAGESIZE)) * 32;
    for (const auto& var : vars) {
        if (var.first.size() + var.second.size() + 2 > max_string) {
            too_long = true;
        }
    }
#endif
    auto arg_max = sysconf(_SC_ARG_MAX);
    if (arg_max > 0) {
        auto base_size = HEADROOM + cmd.size();
        for (auto** env = environ; env != nullptr && *env != nullptr; ++env) {
            base_size += strlen(*env) + 1 + sizeof(char*);
        }
        auto limit = static_cast<size_t>(arg_max);
        if (base_size <= limit && vars_size > limit - base_size) {
            too_long = true;
        }
    }
    if (too_long) {
        return Err(
            lnav::console::user_message::error(
                "the script's variables are too long to pass to a shell "
                "command")
                .with_reason(fmt::format(
                    FMT_STRING("they are passed in the environment, which the "
                               "system limits, and the longest, \"{}\", is {} "
                               "bytes"),
                    largest->first,
                    largest->second.size()))
                .with_help("pass long values to the command in a file")
                .move());
    }

    return Ok();
}

static Result<std::string, lnav::console::user_message>
com_sh(exec_context& ec, std::string cmdline, std::vector<std::string>& args)
{
    if (lnav_data.ld_flags.is_set<lnav_flags::secure_mode>()) {
        return ec.make_error("{} -- unavailable in secure mode", args[0]);
    }

    static size_t EXEC_COUNT = 0;

    if (!ec.ec_dry_run) {
        std::optional<std::string> name_flag;

        shlex lexer(cmdline);
        auto cmd_start = args[0].size();
        auto split_res = lexer.split(ec.create_resolver());
        if (split_res.isOk()) {
            auto flags = split_res.unwrap();
            if (flags.size() >= 2) {
                static const char* NAME_FLAG = "--name=";

                if (startswith(flags[1].se_value, NAME_FLAG)) {
                    name_flag = flags[1].se_value.substr(strlen(NAME_FLAG));
                    cmd_start = flags[1].se_origin.sf_end;
                }
            }
        }

        auto carg = trim(cmdline.substr(cmd_start));

        auto env_vars = local_vars_for_env(ec);
        auto env_check_res = check_env_size(env_vars, carg);
        if (env_check_res.isErr()) {
            auto um = env_check_res.unwrapErr();
            ec.add_error_context(um);
            return Err(um);
        }

        log_info("executing: %s", carg.c_str());

        auto child_fds_res
            = auto_pipe::for_child_fds(STDOUT_FILENO, STDERR_FILENO);
        if (child_fds_res.isErr()) {
            auto um = lnav::console::user_message::error(
                          "unable to create child pipes")
                          .with_reason(child_fds_res.unwrapErr())
                          .move();
            ec.add_error_context(um);
            return Err(um);
        }
        auto child_res = lnav::pid::from_fork();
        if (child_res.isErr()) {
            auto um
                = lnav::console::user_message::error("unable to fork() child")
                      .with_reason(child_res.unwrapErr())
                      .move();
            ec.add_error_context(um);
            return Err(um);
        }

        auto child_fds = child_fds_res.unwrap();
        auto child = child_res.unwrap();
        for (auto& child_fd : child_fds) {
            child_fd.after_fork(child.in());
        }
        if (child.in_child()) {
            auto dev_null = open("/dev/null", O_RDONLY | O_CLOEXEC);

            dup2(dev_null, STDIN_FILENO);
            const char* exec_args[] = {
                getenv_opt("SHELL").value_or("bash"),
                "-c",
                carg.c_str(),
                nullptr,
            };

            for (const auto& [name, value] : env_vars) {
                setenv(name.c_str(), value.c_str(), 1);
            }

            execvp(exec_args[0], (char**) exec_args);
            auto exec_errno = errno;
            dprintf(STDERR_FILENO,
                    "error: unable to execute %s -- %s\n",
                    exec_args[0],
                    strerror(exec_errno));
            _exit(EXIT_FAILURE);
        }

        std::string display_name;
        auto open_prov = ec.get_provenance<exec_context::file_open>();
        if (open_prov) {
            if (name_flag) {
                display_name = fmt::format(
                    FMT_STRING("{}/{}"), open_prov->fo_name, name_flag.value());
            } else {
                display_name = open_prov->fo_name;
            }
        } else if (name_flag) {
            display_name = name_flag.value();
        } else {
            display_name
                = fmt::format(FMT_STRING("sh-{} {}"), EXEC_COUNT++, carg);
        }

        auto name_base = display_name;
        size_t name_counter = 0;

        while (true) {
            auto fn_iter
                = lnav_data.ld_active_files.fc_file_names.find(display_name);
            if (fn_iter == lnav_data.ld_active_files.fc_file_names.end()) {
                break;
            }
            name_counter += 1;
            display_name
                = fmt::format(FMT_STRING("{} [{}]"), name_base, name_counter);
        }

        auto create_piper_res
            = lnav::piper::create_looper(display_name,
                                         std::move(child_fds[0].read_end()),
                                         std::move(child_fds[1].read_end()));

        if (create_piper_res.isErr()) {
            auto um
                = lnav::console::user_message::error("unable to create piper")
                      .with_reason(create_piper_res.unwrapErr())
                      .move();
            ec.add_error_context(um);
            return Err(um);
        }

        auto& loo = lnav_data.ld_active_files.fc_file_names[display_name];
        loo.with_piper(create_piper_res.unwrap());
        auto poller = std::make_shared<child_poller>(
            carg, display_name, std::move(child), [](auto& fc, auto& child) {});
        loo.with_child_poller(poller);
        lnav_data.ld_child_pollers.emplace_back(poller);
        lnav_data.ld_files_to_front.emplace_back(display_name);

        return Ok(fmt::format(FMT_STRING("info: executing -- {}"), carg));
    }

    return Ok(std::string());
}

#ifdef HAVE_RUST_DEPS

static lnav::task_progress
ext_prog_rep()
{
    auto ext = lnav_rs_ext::get_status();
    auto status = ext.status == lnav_rs_ext::Status::idle
        ? lnav::progress_status_t::idle
        : lnav::progress_status_t::working;
    std::vector<lnav::console::user_message> msgs_out;
    for (const auto& err : ext.messages) {
        auto um = lnav::console::user_message::error((std::string) err.error)
                      .with_reason((std::string) err.source)
                      .with_help((std::string) err.help);
        msgs_out.emplace_back(um);
    }
    auto retval = lnav::task_progress{
        (std::string) ext.id,
        status,
        std::chrono::steady_clock::time_point{
            std::chrono::microseconds{ext.status_change_time}},
        ext.version,
        (std::string) ext.current_step,
        ext.completed,
        ext.total,
        std::move(msgs_out),
    };

    return retval;
}

DIST_SLICE(prog_reps) lnav::progress_reporter_t EXT_PROG_REP = ext_prog_rep;

namespace lnav_rs_ext {

LnavLogLevel
get_lnav_log_level()
{
    switch (lnav_log_level) {
        case lnav_log_level_t::TRACE:
            return LnavLogLevel::trace;
        case lnav_log_level_t::DEBUG:
            return LnavLogLevel::debug;
        case lnav_log_level_t::INFO:
            return LnavLogLevel::info;
        case lnav_log_level_t::WARNING:
            return LnavLogLevel::warning;
        case lnav_log_level_t::ERROR:
            return LnavLogLevel::error;
    }

    return LnavLogLevel::info;
}

void
log_msg(LnavLogLevel level, ::rust::Str file, uint32_t line, ::rust::Str msg)
{
    auto ln_level = static_cast<lnav_log_level_t>(level);

    ::log_msg(ln_level,
              ((std::string) file).c_str(),
              line,
              "%.*s",
              (int) msg.size(),
              msg.data());
}

::rust::String
version_info()
{
    yajlpp_gen gen;
    {
        yajlpp_map root(gen);

        root.gen("product");
        root.gen(PACKAGE);
        root.gen("version");
        root.gen(PACKAGE_VERSION);
        root.gen("pid");
        root.gen(getpid());
        auto inst = lnav::ext::current_instance();
        if (inst) {
            root.gen("name");
            root.gen(inst->ii_name);
            root.gen("started");
            root.gen(inst->ii_started);
        }
        std::error_code cwd_ec;
        auto cwd = std::filesystem::current_path(cwd_ec);
        if (!cwd_ec) {
            root.gen("cwd");
            root.gen(cwd.string());
        }
    }

    return gen.to_string_fragment().to_string();
}

::rust::u64
steady_clock_now()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

static void
process_md_out(const MD_CHAR* data, MD_SIZE len, void* user_data)
{
    auto& buffer = *((::rust::Vec<uint8_t>*) user_data);
    auto sv = std::string_view(data, len);

    std::copy(sv.begin(), sv.end(), std::back_inserter(buffer));
}

struct static_file_not_found_t {};

struct static_app_file {
    std::filesystem::path saf_path;
};

using static_file_t = mapbox::util::
    variant<const bin_src_file*, static_app_file, static_file_not_found_t>;

static std::optional<const bin_src_file*>
find_static_src_file(const std::string& path)
{
    for (const auto& file : lnav_static_files) {
        if (file.get_name() == path) {
            return &file;
        }
    }

    return std::nullopt;
}

static static_file_t
find_static_file(const std::string& path)
{
    static const auto APP_PATH = lnav::pcre2pp::code::from_const(
        "apps/(?<pub>[^/]+)/(?<name>[^/]+)?(?<path>.*)");
    static const auto app_cfg = injector::get<lnav::apps::config&>();
    static const auto ROOT_PATH = std::filesystem::path("/");
    thread_local auto match_data = lnav::pcre2pp::match_data::unitialized();

    auto exact_match = find_static_src_file(path);
    if (exact_match) {
        return static_file_t{exact_match.value()};
    }

    auto matcher = APP_PATH.capture_from(path).into(match_data);
    if (matcher.found_p()) {
        auto pub = match_data["pub"]->to_string();
        auto name = match_data["name"]->to_string();
        auto path = std::filesystem::path(match_data["path"]->to_string())
                        .lexically_normal()
                        .lexically_relative(ROOT_PATH);

        log_info("static file request: %s/%s %s",
                 pub.c_str(),
                 name.c_str(),
                 path.c_str());
        auto pub_iter = app_cfg.c_publishers.find(pub);
        if (pub_iter != app_cfg.c_publishers.end()) {
            auto app_iter = pub_iter->second.pd_apps.find(name);
            if (app_iter != pub_iter->second.pd_apps.end()) {
                auto file_path = app_iter->second.get_root_path() / path;
                log_trace("  full path: %s", file_path.c_str());
                std::error_code ec;
                if (std::filesystem::is_regular_file(file_path, ec)) {
                    return static_app_file{file_path};
                }
            }
        }
    }

    return static_file_t{static_file_not_found_t{}};
}

static static_file_t
resolve_static_src_file(std::string path)
{
    static const auto HTML_EXT = lnav::pcre2pp::code::from_const("\\.html$");

    auto exact_match = find_static_file(path);
    if (!exact_match.is<static_file_not_found_t>()) {
        return exact_match;
    }

    if (!path.empty() && !endswith(path, "/")) {
        path += "/";
    }
    path += "index.html";
    auto index_match = find_static_file(path);
    if (!index_match.is<static_file_not_found_t>()) {
        return index_match;
    }

    path = HTML_EXT.replace(path, ".md");
    auto md_match = find_static_file(path);
    if (!md_match.is<static_file_not_found_t>()) {
        return md_match;
    }

    return static_file_t{static_file_not_found_t{}};
}

static void
render_markdown(const std::filesystem::path& src,
                const std::string& content,
                ::rust::Vec<uint8_t>& dst)
{
    static const auto HEADER = R"(
<html>
<head>
<title>{title}</title>
<link rel="stylesheet" href="/assets/css/main.css">
<link rel="stylesheet" href="/assets/css/theme.css">
<link rel="stylesheet" href="https://cdnjs.cloudflare.com/ajax/libs/prism/1.30.0/themes/prism.min.css">
<script src="/assets/js/lnav-client.js"></script>
</head>
<body>
<main class="page-content">
<div class="wrapper">
)";
    static const auto FOOTER = R"(
<script src="/assets/js/lnav-markdown-magic.js"></script>
<script src="https://cdnjs.cloudflare.com/ajax/libs/prism/1.30.0/prism.min.js"></script>
<script src="https://cdnjs.cloudflare.com/ajax/libs/prism/1.30.0/components/prism-sql.min.js"></script>
<script src="/assets/js/prism-lnav.js"></script>
<script src="https://cdnjs.cloudflare.com/ajax/libs/prism/1.30.0/plugins/autoloader/prism-autoloader.min.js"></script>
</div>
</main>
<footer class="site-footer">
</footer>
</body>
</html>
)"sv;

    auto md_file = md4cpp::parse_file(src, content);
    auto title = fmt::format(FMT_STRING("lnav: {}"), src);

    if (md_file.f_frontmatter_format == text_format_t::TF_YAML) {
        // The page is still worth rendering with the default title if the
        // front matter cannot be read.
        try {
            const auto src_str = src.string();
            ryml::Parser parser(lnav::ryml::throwing_callbacks());
            auto tree = parser.parse_in_arena(
                lnav::ryml::to_csubstr(src_str),
                lnav::ryml::to_csubstr(md_file.f_frontmatter));
            auto root = tree.rootref();

            if (root.is_map() && root.has_child("title")) {
                root["title"] >> title;
            }
        } catch (const std::runtime_error& e) {
            log_warning("%s: unable to read the front matter -- %s",
                        src.c_str(),
                        e.what());
        }
    }

    auto head = fmt::format(HEADER, fmt::arg("title", title));
    std::copy(head.begin(), head.end(), std::back_inserter(dst));
    md_html(md_file.f_body.data(),
            md_file.f_body.length(),
            process_md_out,
            &dst,
            MD_DIALECT_GITHUB | MD_FLAG_UNDERLINE | MD_FLAG_STRIKETHROUGH,
            0);
    std::copy(FOOTER.begin(), FOOTER.end(), std::back_inserter(dst));
}

void
get_static_file(::rust::Str path, ::rust::Vec<uint8_t>& dst)
{
    auto path_str = (std::string) path;

    if (startswith(path_str, "/")) {
        path_str.erase(0, 1);
    }
    log_info("static file request: %s", path_str.c_str());
    if (path_str == "assets/css/theme.css") {
        // The theme belongs to the main thread and this is called from the
        // server's.
        std::string css;
        isc::to<main_looper&, services::main_t>().send_and_wait(
            [&css](auto& mlooper) { css = lnav::html::theme_stylesheet(); });
        std::copy(css.begin(), css.end(), std::back_inserter(dst));
        return;
    }
    auto matched_file = resolve_static_src_file(path_str);
    matched_file.match(
        [&dst](const bin_src_file* file) {
            auto name = file->get_name();
            log_info("  matched static source file: %.*s",
                     name.length(),
                     name.data());
            if (name.endswith(".md")) {
                render_markdown(
                    file->get_name().to_string(),
                    file->to_string_fragment_producer()->to_string(),
                    dst);
            } else {
                auto prod = file->to_string_fragment_producer();
                prod->for_each([&dst](const auto& sf) {
                    std::copy(sf.begin(), sf.end(), std::back_inserter(dst));
                    return Ok();
                });
            }
        },
        [&dst](const static_app_file& file) {
            log_info("  matched app file: %s", file.saf_path.c_str());
            if (file.saf_path.extension() == ".md") {
                auto read_res = lnav::filesystem::read_file(file.saf_path);
                if (read_res.isOk()) {
                    render_markdown(file.saf_path, read_res.unwrap(), dst);
                } else {
                    log_error("failed to read app file: %s - %s",
                              file.saf_path.c_str(),
                              read_res.unwrapErr().c_str());
                }
                return;
            }
            auto open_res
                = lnav::filesystem::open_file(file.saf_path, O_RDONLY);
            if (open_res.isOk()) {
                auto fd = open_res.unwrap();
                char buffer[1024];

                while (true) {
                    auto read_res = read(fd, buffer, sizeof(buffer));
                    if (read_res < 0) {
                        log_error("read of app file failed: %s - %s",
                                  file.saf_path.c_str(),
                                  strerror(errno));
                        break;
                    }
                    if (read_res == 0) {
                        break;
                    }
                    std::copy(
                        buffer, buffer + read_res, std::back_inserter(dst));
                }
            } else {
                log_error("failed to open app file: %s - %s",
                          file.saf_path.c_str(),
                          open_res.unwrapErr().c_str());
            }
        },
        [](const static_file_not_found_t&) {
            log_info("  static file not found");
        });
}

namespace {

/**
 * The X-Lnav- headers of an external-access request that change how its
 * script runs.  The request's headers arrive as a JSON object with lowercase
 * names.
 */
struct external_request_headers {
    /** "shared" to send SQL results to the regular DB view. */
    std::optional<std::string> erh_db_view;
    /** A comma- or space-separated list of the effects the script may have. */
    std::optional<std::string> erh_allow_effects;
    /** "fail" to fail with ERR_BUSY instead of waiting for background work. */
    std::optional<std::string> erh_when_busy;
    /** The client's name for the request, for POST /api/cancel. */
    std::optional<std::string> erh_request_id;
    /**
     * The milliseconds the script may take, counted from when lnav received
     * it.  The server has checked that it is a positive integer.
     */
    std::optional<std::string> erh_timeout_ms;

    std::optional<std::chrono::milliseconds> timeout() const
    {
        if (!this->erh_timeout_ms) {
            return std::nullopt;
        }
        auto ms = strtoll(this->erh_timeout_ms->c_str(), nullptr, 10);
        if (ms <= 0) {
            return std::nullopt;
        }
        return std::chrono::milliseconds{ms};
    }

    static const typed_json_path_container<external_request_headers> handlers;

    bool wants_shared_db_view() const
    {
        return this->erh_db_view
            && strcasecmp(this->erh_db_view->c_str(), "shared") == 0;
    }

    bool wants_busy_failure() const
    {
        return this->erh_when_busy
            && strcasecmp(this->erh_when_busy->c_str(), "fail") == 0;
    }

    /**
     * The effects the X-Lnav-Allow-Effects header allows, or nullopt if the
     * request doesn't have one.  An error names an effect that doesn't exist.
     */
    Result<std::optional<help_effect_set_t>, std::string> allowed_effects()
        const
    {
        if (!this->erh_allow_effects) {
            return Ok(std::optional<help_effect_set_t>{});
        }

        help_effect_set_t retval;
        auto value = this->erh_allow_effects.value();
        std::replace(value.begin(), value.end(), ',', ' ');
        std::vector<std::string> names;
        split_ws(value, names);
        for (const auto& name : names) {
            auto effect
                = help_effect_from_name(string_fragment::from_str(name));
            if (!effect) {
                return Err(fmt::format(
                    FMT_STRING("unknown effect in X-Lnav-Allow-Effects: {}"),
                    name));
            }
            retval.set(effect.value());
        }
        return Ok(std::make_optional(retval));
    }
};

const typed_json_path_container<external_request_headers>
    external_request_headers::handlers = {
        yajlpp::property_handler("x-lnav-db-view")
            .for_field(&external_request_headers::erh_db_view),
        yajlpp::property_handler("x-lnav-allow-effects")
            .for_field(&external_request_headers::erh_allow_effects),
        yajlpp::property_handler("x-lnav-when-busy")
            .for_field(&external_request_headers::erh_when_busy),
        yajlpp::property_handler("x-lnav-request-id")
            .for_field(&external_request_headers::erh_request_id),
        yajlpp::property_handler("x-lnav-timeout-ms")
            .for_field(&external_request_headers::erh_timeout_ms),
};

/**
 * An external-access request that is queued for the main thread or running
 * there.  The server's other threads can cancel it.
 */
struct ext_request {
    std::atomic<bool> er_cancelled{false};
    std::atomic<bool> er_started{false};
};

/**
 * The requests with an X-Lnav-Request-Id that are queued or running, so
 * POST /api/cancel can find them, and the IDs that were cancelled before
 * their request arrived, which a client can't rule out since the two
 * requests travel separately.
 */
class ext_request_registry {
public:
    static constexpr auto EARLY_CANCEL_TTL = std::chrono::seconds(10);
    static constexpr size_t MAX_EARLY_CANCELS = 256;

    enum class add_result_t {
        added,
        in_use,
        cancelled,
    };

    add_result_t add(const std::string& id,
                     const std::shared_ptr<ext_request>& req)
    {
        std::lock_guard<std::mutex> lg(this->err_lock);

        this->prune_early_cancels();
        if (this->err_early_cancels.erase(id) > 0) {
            return add_result_t::cancelled;
        }
        if (!this->err_requests.emplace(id, req).second) {
            return add_result_t::in_use;
        }
        return add_result_t::added;
    }

    void remove(const std::string& id)
    {
        std::lock_guard<std::mutex> lg(this->err_lock);

        this->err_requests.erase(id);
    }

    /** "running", "queued", or "unknown" for an ID with no request yet. */
    const char* cancel(const std::string& id)
    {
        std::lock_guard<std::mutex> lg(this->err_lock);

        auto iter = this->err_requests.find(id);
        if (iter != this->err_requests.end()) {
            iter->second->er_cancelled.store(true);
            return iter->second->er_started.load() ? "running" : "queued";
        }
        this->prune_early_cancels();
        if (this->err_early_cancels.size() < MAX_EARLY_CANCELS) {
            this->err_early_cancels[id] = std::chrono::steady_clock::now();
        }
        return "unknown";
    }

private:
    void prune_early_cancels()
    {
        auto now = std::chrono::steady_clock::now();
        for (auto iter = this->err_early_cancels.begin();
             iter != this->err_early_cancels.end();)
        {
            if (now - iter->second >= EARLY_CANCEL_TTL) {
                iter = this->err_early_cancels.erase(iter);
            } else {
                ++iter;
            }
        }
    }

    std::mutex err_lock;
    std::map<std::string, std::shared_ptr<ext_request>> err_requests;
    std::map<std::string, std::chrono::steady_clock::time_point>
        err_early_cancels;
};

ext_request_registry&
ext_requests()
{
    static auto* retval = new ext_request_registry();

    return *retval;
}

}  // namespace

const DIST_SLICE(error_types) lnav::error_type_t ERR_BAD_REQUEST_HEADER(
    "bad-request-header",
    400,
    "A header of an external-access request could not be read or has a "
    "value that lnav cannot use, so nothing was run");

const DIST_SLICE(error_types) lnav::error_type_t ERR_SCRIPT_FAILED(
    "script-failed",
    422,
    "A script sent to the external-access server failed, like with an "
    "unknown command or an SQL error, and the error has no more specific "
    "type");

const DIST_SLICE(error_types) lnav::error_type_t ERR_SCRIPT_TIMED_OUT(
    "script-timed-out",
    504,
    "A script sent to the external-access server did not finish within the "
    "X-Lnav-Timeout-Ms of its request, so lnav stopped it");

const DIST_SLICE(error_types) lnav::error_type_t ERR_SCRIPT_CANCELLED(
    "script-cancelled",
    409,
    "A script sent to the external-access server was cancelled with "
    "POST /api/cancel before it finished");

static void
set_request_error(ExecResult& res,
                  const lnav::error_type_t& et,
                  const std::string& msg,
                  const std::string& reason,
                  const std::string& help)
{
    res.http_status = et.get_http_status();
    res.error.error_type = et.get_name().to_string();
    res.error.msg = msg;
    res.error.reason = reason;
    res.error.help = help;
}

/** Adds the steps the script had reported when it failed or was stopped. */
static void
set_request_error_steps(ExecResult& res)
{
    // Script files aren't necessarily UTF-8.
    for (const auto& sp :
         lnav::foreground_progress::instance().failed_steps())
    {
        res.error.steps.push_back(LoadingSubtask{
            ::rust::String::lossy(sp.sp_step),
            sp.sp_completed,
            sp.sp_total,
            ::rust::String::lossy(sp.sp_source),
            ::rust::String{},
        });
    }
}

/** Adds what the script was doing when it failed or was stopped with [um]. */
static void
set_request_error_context(ExecResult& res,
                          const exec_context& ec,
                          const lnav::console::user_message& um)
{
    if (!um.um_failure_noted) {
        return;
    }
    set_request_error_steps(res);
    for (const auto& snip : ec.ec_failed_source) {
        res.error.snippets.push_back(ExecSnippet{
            ::rust::String::lossy(snip.s_location.sl_source.to_string()),
            snip.s_location.sl_line_number,
            ::rust::String::lossy(snip.s_content.al_string),
        });
    }
}

ExecResult
execute_external_command(::rust::String rs_src,
                         ::rust::String rs_script,
                         ::rust::String hdrs,
                         ::rust::Vec<ScriptVar> vars)
{
    static const auto SRC = intern_string::lookup("headers");

    auto src = (std::string) rs_src;
    auto script = (std::string) rs_script;
    auto retval = std::make_shared<ExecResult>();
    auto hdrs_str = (std::string) hdrs;
    auto hdrs_res = external_request_headers::handlers.parser_for(SRC)
                        .with_ignore_unused(true)
                        .of(string_fragment::from_str(hdrs_str));
    if (hdrs_res.isErr()) {
        set_request_error(*retval,
                          ERR_BAD_REQUEST_HEADER,
                          "unable to read the request headers",
                          hdrs_res.unwrapErr()[0].to_attr_line().al_string,
                          "");
        return *retval;
    }
    auto req_hdrs = hdrs_res.unwrap();
    auto shared_db = req_hdrs.wants_shared_db_view();
    auto fail_when_busy = req_hdrs.wants_busy_failure();
    auto effects_res = req_hdrs.allowed_effects();
    if (effects_res.isErr()) {
        set_request_error(*retval,
                          ERR_BAD_REQUEST_HEADER,
                          effects_res.unwrapErr(),
                          "",
                          "the effects are listed in the effect column of the "
                          "lnav_help table");
        return *retval;
    }
    auto allowed_effects = effects_res.unwrap();

    // The time limit counts from here, so time spent waiting for the main
    // thread to finish other scripts counts too, as it does for the client.
    auto received = std::chrono::steady_clock::now();
    auto timeout = req_hdrs.timeout();
    auto deadline = timeout ? std::make_optional(received + timeout.value())
                            : std::nullopt;
    auto req = std::make_shared<ext_request>();
    auto request_id = req_hdrs.erh_request_id.value_or("");
    auto id_note = request_id.empty()
        ? std::string()
        : fmt::format(FMT_STRING(" (X-Lnav-Request-Id: {})"), request_id);
    auto ms_since = [](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - from)
            .count();
    };
    if (!request_id.empty()) {
        switch (ext_requests().add(request_id, req)) {
            case ext_request_registry::add_result_t::added:
                break;
            case ext_request_registry::add_result_t::in_use:
                set_request_error(
                    *retval,
                    ERR_BAD_REQUEST_HEADER,
                    fmt::format(FMT_STRING("X-Lnav-Request-Id is already in "
                                           "use: {}"),
                                request_id),
                    "another request with this ID is queued or running, so "
                    "a cancel could not tell them apart",
                    "give every request its own ID, like a UUID");
                return *retval;
            case ext_request_registry::add_result_t::cancelled:
                log_info("external request%s was cancelled before it arrived",
                         id_note.c_str());
                set_request_error(*retval,
                                  ERR_SCRIPT_CANCELLED,
                                  "the script was cancelled",
                                  "the cancel request came before the script "
                                  "did, so nothing was run",
                                  "");
                return *retval;
        }
    }
    auto unregister = lnav::finally([&request_id] {
        if (!request_id.empty()) {
            ext_requests().remove(request_id);
        }
    });
    // The work done while the script runs is tagged with an ID so that it
    // can be told apart from the user's.  A script sent without one gets
    // an ID that is too short to be a client's, so the two never clash.
    // It cannot be cancelled with it, so it is not registered.
    static std::atomic<uint64_t> NEXT_SCOPE_ID{1};
    auto scope_id = request_id.empty()
        ? fmt::format(FMT_STRING("lnav-{}"), NEXT_SCOPE_ID++)
        : request_id;

    log_debug("sending remote command to main looper");
    isc::to<main_looper&, services::main_t>().send_and_wait(
        [src,
         script,
         hdrs,
         vars,
         shared_db,
         fail_when_busy,
         allowed_effects,
         &retval,
         req,
         received,
         timeout,
         deadline,
         scope_id,
         &id_note,
         &ms_since](auto& mlooper) {
            // Everything the script logs is one operation, so its lines
            // (the commands, the SQL and their times, the output's size)
            // can be told from the user's and from other requests'.
            static auto op = lnav_operation{"external_request"};
            auto op_guard = lnav_opid_guard::internal(op);
            req->er_started.store(true);
            log_info("executing external request%s from: %s",
                     id_note.c_str(),
                     src.c_str());
            // What lnav reports to pollers while the script runs (the bottom
            // status bar's progress) names the request.
            auto rsg = lnav::foreground_progress::request_scope{scope_id};
            // The script itself is the outermost step it reports with
            // :progress.
            auto pss = lnav::foreground_progress::script_scope{""};
            auto waited_ms = ms_since(received);
            auto started = std::chrono::steady_clock::now();
            auto ssg = sql_stop_guard{&req->er_cancelled, deadline};
            // Reports a script that was cancelled or ran out of time.  Its
            // output, if any, isn't returned: SQL that was stopped can end
            // early without an error.
            auto set_stopped
                =
                    [&](bool ran) {
                        auto how = ran
                            ? fmt::format(
                                  FMT_STRING("it waited {} ms for other "
                                             "scripts and ran for {} ms"),
                                  waited_ms,
                                  ms_since(started))
                            : fmt::format(
                                  FMT_STRING("it waited {} ms for other "
                                             "scripts and did not start"),
                                  waited_ms);
                        auto already_ran = ran
                            ? std::string(
                                  "the commands before the one that was "
                                  "stopped have already run")
                            : std::string("nothing was run");
                        if (req->er_cancelled.load()) {
                            log_info("external request%s cancelled: %s",
                                     id_note.c_str(),
                                     how.c_str());
                            set_request_error(*retval,
                                              ERR_SCRIPT_CANCELLED,
                                              "the script was cancelled",
                                              how,
                                              already_ran);
                        } else {
                            log_info("external request%s timed out: %s",
                                     id_note.c_str(),
                                     how.c_str());
                            set_request_error(
                        *retval,
                        ERR_SCRIPT_TIMED_OUT,
                        fmt::format(
                            FMT_STRING("the script did not finish within its "
                                       "{} ms time limit"),
                            timeout.value_or(std::chrono::milliseconds::zero())
                                .count()),
                        how,
                        already_ran
                            + "; raise X-Lnav-Timeout-Ms or ask for less");
                        }
                    };
            if (log_vtab_stop_requested()) {
                set_stopped(false);
                return;
            }
            db_label_source ext_db_source;
            auto& ec = lnav_data.ld_exec_context;
            // The error's type says what kind of failure it was; one that
            // doesn't say is a script that failed.
            auto set_error = [&retval](const lnav::console::user_message& um) {
                set_request_error(*retval,
                                  um.um_error_type != nullptr
                                      ? *um.um_error_type
                                      : ERR_SCRIPT_FAILED,
                                  um.um_message.al_string,
                                  um.um_reason.al_string,
                                  um.um_help.al_string);
                set_request_error_context(*retval, ec, um);
            };
            // A client running commands on someone's behalf can limit what
            // they may change; commands and SQL that would do more fail.
            std::optional<exec_context::allowed_effects_guard> aeg;
            if (allowed_effects) {
                log_debug("  allowed effects: %llx",
                          (unsigned long long) allowed_effects->bs_data);
                aeg.emplace(ec, allowed_effects.value());
            }
            auto fwbg = lnav::fail_when_busy_guard{fail_when_busy};
            // A command's SQL results go to a DB source of its own, so a
            // client's queries don't replace what the user has in the DB
            // view.  A request can ask for the regular DB view instead, for
            // example to show the results in a :spectrogram.
            std::optional<exec_context::db_source_guard> dsg;
            if (shared_db) {
                log_debug("  results go to the regular DB view");
            } else {
                dsg.emplace(ec.enter_db_source(&ext_db_source));
            }
            auto* outfile = tmpfile();
            auto ec_out = exec_context::output_t{outfile, fclose};
            auto og = exec_context::output_guard{ec, "default", ec_out};
            auto me = multiline_executor{ec, src};
            auto pg = ec.with_provenance(exec_context::external_access{src});
            ec.ec_local_vars.push(std::map<std::string, scoped_value_t>{
                {"headers", scoped_value_t{(std::string) hdrs}}});
            log_trace("var count: %zu", vars.size());
            for (const auto& var : vars) {
                auto value = (std::string) var.value;
                if (var.base64) {
                    auto buf = auto_buffer::alloc(value.length());
                    auto outlen = buf.capacity();
                    base64_decode(
                        value.data(), value.length(), buf.in(), &outlen, 0);
                    buf.resize(outlen);
                    value = buf.to_string();
                }
                auto key_str = (std::string) var.name;
                log_trace("  %s=%s", key_str.c_str(), value.c_str());
                ec.ec_local_vars.top()[key_str]
                    = scoped_value_t{std::move(value)};
            }
            auto script_frag = string_fragment::from_str(script);
            for (const auto& line : script_frag.split_lines()) {
                auto res = me.push_back(line);
                if (res.isErr()) {
                    const auto um = res.unwrapErr();
                    if (log_vtab_stop_requested()) {
                        set_stopped(true);
                        set_request_error_context(*retval, ec, um);
                    } else {
                        set_error(um);
                    }
                    ec.ec_local_vars.pop();
                    return;
                }
            }
            auto res = me.final();
            if (res.isErr()) {
                const auto um = res.unwrapErr();
                if (log_vtab_stop_requested()) {
                    set_stopped(true);
                    set_request_error_context(*retval, ec, um);
                } else {
                    set_error(um);
                }
            } else if (log_vtab_stop_requested()) {
                // The stop came while the last command was finishing, so
                // there is no command to name.
                set_stopped(true);
                retval->error.help = "all of the script's commands have run";
                lnav::foreground_progress::instance().note_failure();
                set_request_error_steps(*retval);
            } else {
                fseek(ec_out.first, 0, SEEK_SET);
                retval->status = me.me_last_result;
                auto content_type = fmt::to_string(ec.get_output_format());
                retval->content_type = content_type;
                retval->content_fd = dup(fileno(ec_out.first));
                // The output's size, for telling which requests are large
                // and frequent: nothing else records it, the file is sent
                // as it is.
                struct stat st;
                fflush(ec_out.first);
                auto out_size = fstat(fileno(ec_out.first), &st) == 0
                    ? static_cast<long long>(st.st_size)
                    : -1LL;
                log_info("external request%s: %lld bytes of %s in %lld ms "
                         "(waited %lld ms)",
                         id_note.c_str(),
                         out_size,
                         content_type.c_str(),
                         static_cast<long long>(ms_since(started)),
                         static_cast<long long>(waited_ms));
            }
            ec.ec_local_vars.pop();
        });

    return *retval;
}

::rust::String
cancel_external_command(::rust::String rs_id)
{
    auto id = (std::string) rs_id;
    const auto* state = ext_requests().cancel(id);

    log_info("cancel of external request %s: %s", id.c_str(), state);
    return ::rust::String(state);
}

}  // namespace lnav_rs_ext
#endif

static Result<std::string, lnav::console::user_message>
com_external_access(exec_context& ec,
                    std::string cmdline,
                    std::vector<std::string>& args)
{
#ifdef HAVE_RUST_DEPS
    CLI::App app{"external-access"};
    std::string name_flag;
    uint16_t port = 0;
    std::string api_key_arg;

    auto* name_opt = app.add_option("--name", name_flag);
    auto* port_opt = app.add_option("port", port);
    auto* key_opt = app.add_option("api-key", api_key_arg);

    TRY(ec.parse_cli(app, {args.begin() + 1, args.end()}));
    if (name_opt->count() > 0 && name_flag.empty()) {
        return ec.make_error("--name requires a value");
    }

    if (lnav_data.ld_flags.is_set<lnav_flags::secure_mode>()) {
        return ec.make_error("External access is not available in secure mode");
    }

    std::string retval;
    if (ec.ec_dry_run) {
        return Ok(retval);
    }

    auto curr_inst = lnav::ext::current_instance();
    if (curr_inst && port_opt->count() == 0) {
        if (name_opt->count() > 0 && name_flag != curr_inst->ii_name) {
            auto old_name = curr_inst->ii_name;
            curr_inst->ii_name = name_flag;
            lnav::ext::register_instance(curr_inst.value());
            retval = fmt::format(
                FMT_STRING("info: renamed external access on port {} from "
                           "\"{}\" to \"{}\""),
                curr_inst->ii_port,
                old_name,
                curr_inst->ii_name);
            return Ok(retval);
        }
        retval = fmt::format(
            FMT_STRING("info: external access is already running on port {} "
                       "with name \"{}\""),
            curr_inst->ii_port,
            curr_inst->ii_name);
        return Ok(retval);
    }

    auto start_with_key = [](uint16_t port, const std::string& api_key) {
        auto buf = auto_buffer::alloc((api_key.size() * 5) / 3 + 4);
        auto outlen = buf.capacity();
        base64_encode(api_key.data(), api_key.size(), buf.in(), &outlen, 0);
        return lnav_rs_ext::start_ext_access(port,
                                             ::rust::String(buf.in(), outlen));
    };
    auto api_key = key_opt->count() > 0 ? api_key_arg
                                        : lnav::ext::generate_api_key();
    if (curr_inst) {
        lnav_rs_ext::stop_ext_access();
        lnav::ext::forget_clients();
    }
    auto start_res = start_with_key(port, api_key);
    if (start_res.port == 0) {
        auto error = (std::string) start_res.error;
        if (curr_inst) {
            auto restart_res
                = start_with_key(curr_inst->ii_port, curr_inst->ii_api_key);
            if (restart_res.port == curr_inst->ii_port) {
                return ec.make_error(
                    FMT_STRING("unable to start external access: {}; "
                               "kept the existing server on port {}"),
                    error,
                    curr_inst->ii_port);
            }
            if (restart_res.port != 0) {
                lnav_rs_ext::stop_ext_access();
                lnav::ext::forget_clients();
            }
            lnav::ext::unregister_instance();
            unsetenv("LNAV_EXTERNAL_PORT");
            unsetenv("LNAV_EXTERNAL_URL");

            auto top_source
                = injector::get<std::shared_ptr<top_status_source>>();
            auto& sf = top_source->statusview_value_for_field(
                top_status_source::TSF_EXT_ACCESS);
            sf.set_width(0);
            sf.clear();
            sf.on_click = status_field::no_op_action;
        }
        return ec.make_error(FMT_STRING("unable to start external access: {}"),
                             error);
    }

    auto url = fmt::format(FMT_STRING("http://127.0.0.1:{}"), start_res.port);
    std::string name;
    if (name_opt->count() > 0) {
        name = name_flag;
    } else if (curr_inst) {
        name = curr_inst->ii_name;
    } else {
        std::error_code cwd_ec;
        name = std::filesystem::current_path(cwd_ec).filename().string();
    }
    lnav::ext::register_instance(lnav::ext::instance_info{
        start_res.port,
        url,
        api_key,
        name,
    });

    retval = fmt::format(
        FMT_STRING("info: started external access on port {} with name \"{}\""),
        start_res.port,
        name);
    setenv("LNAV_EXTERNAL_PORT", fmt::to_string(start_res.port).c_str(), 1);
    setenv("LNAV_EXTERNAL_URL", url.c_str(), 1);

    {
        auto top_source = injector::get<std::shared_ptr<top_status_source>>();

        auto& sf = top_source->statusview_value_for_field(
            top_status_source::TSF_EXT_ACCESS);

        top_source->enable_ext_access(lnav::ext::active_client_count());
        sf.on_click = [](auto& top_source) {
            auto& ec = lnav_data.ld_exec_context;
            ec.execute(INTERNAL_SRC_LOC, ":external-access-login");
        };
    }

    return Ok(retval);
#else
    return ec.make_error("lnav was compiled without Rust extensions");
#endif
}

static Result<std::string, lnav::console::user_message>
com_external_access_login(exec_context& ec,
                          std::string cmdline,
                          std::vector<std::string>& args)
{
#ifdef HAVE_RUST_DEPS
    auto url = getenv("LNAV_EXTERNAL_URL");
    if (url == nullptr) {
        auto um = lnav::console::user_message::error(
                      "external-access is not enabled")
                      .with_help(attr_line_t("Use the ")
                                     .append(":external-access"_keyword)
                                     .append(" command to enable"));

        return Err(um);
    }

    std::string retval;
    std::string target;
    if (args.size() == 2) {
        auto app_sf = string_fragment::from_str(args[1]);
        auto split_res = app_sf.split_pair(string_fragment::tag1{'/'});
        if (!split_res) {
            auto um
                = lnav::console::user_message::error(
                      attr_line_t("invalid app name ").append_quoted(app_sf))
                      .with_reason(
                          attr_line_t("Expecting an argument of the form ")
                              .append("publisher"_variable)
                              .append("/")
                              .append("app"_variable));
            return Err(um);
        }

        auto poss_apps = lnav::apps::get_app_names();
        auto iter = std::find(poss_apps.begin(), poss_apps.end(), app_sf);
        if (iter == poss_apps.end()) {
            auto similar_apps
                = poss_apps | lnav::itertools::similar_to(app_sf.to_string());
            auto um = lnav::console::user_message::error(
                attr_line_t("unknown app ").append_quoted(app_sf));
            if (!similar_apps.empty()) {
                auto note = attr_line_t("Did you mean one of the following: ")
                                .join(similar_apps, ", ");
                um.with_note(note);
            }
            return Err(um);
        }

        target = fmt::format(FMT_STRING("&target=/apps/{}/"), app_sf);
    }

    if (ec.ec_dry_run) {
        return Ok(retval);
    }

    auto otp = (std::string) lnav_rs_ext::set_one_time_password();
    auto url_with_otp
        = fmt::format(FMT_STRING("{}/login?otp={}{}"), url, otp, target);
    auto open_res = lnav::external_opener::for_href(url_with_otp);
    if (open_res.isErr()) {
        auto err = open_res.unwrapErr();
        auto um = lnav::console::user_message::error(
                      "unable to open external access URL")
                      .with_reason(err);

        return Err(um);
    }

    return Ok(retval);
#else
    return ec.make_error("lnav was compiled without Rust extensions");
#endif
}

static lnav::commands::command_t SCRIPTING_COMMANDS[] = {
    {
        "export-session-to",
        com_export_session_to,

        help_text(":export-session-to")
            .with_effect(help_effect_t::output)
            .with_summary("Export the current lnav state to an executable lnav "
                          "script file that contains the commands needed to "
                          "restore the current session")
            .with_parameter(
                help_text("path", "The path to the file to write")
                    .with_format(help_parameter_format_t::HPF_LOCAL_FILENAME))
            .with_tags({"io", "scripting"}),
    },
    {
        "rebuild",
        com_rebuild,
        help_text(":rebuild")
            .with_effect(help_effect_t::view)
            .with_summary("Forcefully rebuild file indexes")
            .with_tags({"scripting"}),
    },
    {
        "echo",
        com_echo,

        help_text(":echo")
            .with_effect(help_effect_t::read)
            .with_summary(
                "Echo the given message to the screen or, if "
                ":redirect-to has "
                "been called, to output file specified in the "
                "redirect.  "
                "Variable substitution is performed on the message.  "
                "Use a "
                "backslash to escape any special characters, like '$'")
            .with_parameter(help_text("-n",
                                      "Do not print a line-feed at "
                                      "the end of the output")
                                .optional()
                                .with_format(help_parameter_format_t::HPF_TEXT))
            .with_parameter(help_text("msg", "The message to display"))
            .with_tags({"io", "scripting"})
            .with_example({"To output 'Hello, World!'", "Hello, World!"}),
    },
    {
        "progress",
        com_progress,

        help_text(":progress")
            .with_effect(help_effect_t::read)
            .with_summary(
                "Report how far the running script has got.  It is shown with "
                "what the scripts it runs report, and the progress of the "
                "queries it runs, inside it, and goes away when the script "
                "ends.  Clients of external access see it in the poll's "
                "loading.  Only a script can run it.")
            .with_script_only()
            .with_parameter(
                help_text("completed", "The number of steps that are done"))
            .with_parameter(help_text(
                "total",
                "The number of steps, or zero if there is no way to tell"))
            .with_parameter(help_text("step", "What the script is doing")
                                .with_format(help_parameter_format_t::HPF_TEXT))
            .with_tags({"scripting"})
            .with_example({"To report the second of four steps",
                           "1 4 Counting messages by thread"}),
    },
    {
        "clear-progress",
        com_clear_progress,

        help_text(":clear-progress")
            .with_effect(help_effect_t::read)
            .with_summary(
                "Take back what the running script reported with :progress, "
                "before it ends.  Only a script can run it.")
            .with_script_only()
            .with_tags({"scripting"}),
    },
    {
        "alt-msg",
        com_alt_msg,

        help_text(":alt-msg")
            .with_effect(help_effect_t::view)
            .with_summary("Display a message in the alternate command position")
            .with_parameter(help_text("msg", "The message to display")
                                .with_format(help_parameter_format_t::HPF_TEXT))
            .with_tags({"scripting"})
            .with_example({"To display 'Press t to switch to the text view' on "
                           "the bottom right",
                           "Press t to switch to the text view"}),
    },
    {
        "eval",
        com_eval,

        help_text(":eval")
            // Changes nothing itself; what it runs is checked on its own.
            .with_effect(help_effect_t::read)
            .with_summary("Evaluate the given command/query after doing "
                          "environment variable substitution")
            .with_parameter(help_text(
                "command", "The command or query to perform substitution on."))
            .with_tags({"scripting"})
            .with_examples({{"To substitute the table name from a variable",
                             ";SELECT * FROM ${table}"}}),
    },
    {
        "sh",
        com_sh,

        help_text(":sh")
            .with_effect(help_effect_t::external)
            .with_summary("Execute the given command-line and display the "
                          "captured output")
            .with_parameter(help_text(
                "--name=<name>", "The name to give to the captured output"))
            .with_parameter(
                help_text("cmdline", "The command-line to execute."))
            .with_tags({"scripting"}),
    },
    {
        "cd",
        com_cd,

        help_text(":cd")
            .with_effect(help_effect_t::view)
            .with_summary("Change the current directory")
            .with_parameter(
                help_text("dir", "The new current directory")
                    .with_format(help_parameter_format_t::HPF_DIRECTORY))
            .with_tags({"scripting"}),
    },
    {
        "external-access",
        com_external_access,
        help_text(":external-access")
            .with_effect(help_effect_t::external)
            .with_summary(
                "Open a port to give remote access to this lnav instance.  "
                "This is done automatically when lnav starts in the TUI.")
            .with_parameter(
                help_text("--name",
                          "The name clients can use to find this instance.  "
                          "Defaults to the name of the current directory.")
                    .optional())
            .with_parameter(
                help_text("port",
                          "The port number to listen on.  Defaults to a "
                          "port picked by the OS.")
                    .with_format(help_parameter_format_t::HPF_NUMBER)
                    .optional())
            .with_parameter(
                help_text("api-key",
                          "The API key.  Defaults to a random key that is "
                          "written to the discovery file.")
                    .with_format(help_parameter_format_t::HPF_STRING)
                    .optional())
            .with_tags({"scripting"})
            .with_example(
                {"To give this instance a name for clients to look up",
                 "--name=tectonic"}),
    },
    {
        "external-access-login",
        com_external_access_login,
        help_text(":external-access-login")
            .with_effect(help_effect_t::external)
            .with_summary("Use the external-opener to open a URL that refers "
                          "to lnav's external-access server")
            .with_parameter(
                help_text{"app", "The app to launch"}
                    .with_format(help_parameter_format_t::HPF_KNOWN_APP)
                    .optional())
            .with_tags({"scripting"}),
    },
};

void
init_lnav_scripting_commands(lnav::commands::command_map_t& cmd_map)
{
    for (auto& cmd : SCRIPTING_COMMANDS) {
        cmd.c_help.index_tags();
        cmd_map[cmd.c_name] = &cmd;
    }
}
