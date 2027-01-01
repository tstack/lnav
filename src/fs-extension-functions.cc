/**
 * Copyright (c) 2013, Timothy Stack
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
 * @file fs-extension-functions.cc
 */

#include <algorithm>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <unistd.h>

#include "base/auto_fd.hh"
#include "base/auto_mem.hh"
#include "base/auto_pid.hh"
#include "base/fs_util.hh"
#include "base/injector.hh"
#include "base/intern_string.hh"
#include "base/lnav.console.hh"
#include "base/opt_util.hh"
#include "bound_tags.hh"
#include "config.h"
#include "mapbox/variant.hpp"
#include "sqlite-extension-func.hh"
#include "sqlite3.h"
#include "vtab_module.hh"
#include "vtab_module_json.hh"
#include "yajlpp/yajlpp_def.hh"

#ifdef HAVE_RUST_DEPS
#    include "lnav_rs_ext.cxx.hh"
#endif

extern char** environ;

static std::optional<bool>
sql_path_match(const char* pattern, const char* path)
{
    if (pattern == nullptr || path == nullptr) {
        return std::nullopt;
    }

    return lnav::filesystem::glob_match(pattern, path);
}

static mapbox::util::variant<const char*, string_fragment>
sql_basename(const char* path_in)
{
    int text_end = -1;

    if (path_in[0] == '\0') {
        return ".";
    }

    for (ssize_t lpc = strlen(path_in) - 1; lpc >= 0; lpc--) {
        if (path_in[lpc] == '/' || path_in[lpc] == '\\') {
            if (text_end != -1) {
                return string_fragment(path_in, lpc + 1, text_end);
            }
        } else if (text_end == -1) {
            text_end = (int) (lpc + 1);
        }
    }

    if (text_end == -1) {
        return "/";
    } else {
        return string_fragment(path_in, 0, text_end);
    }
}

static mapbox::util::variant<const char*, string_fragment>
sql_dirname(const char* path_in)
{
    ssize_t text_end = strlen(path_in) - 1;
    while (text_end >= 0
           && (path_in[text_end] == '/' || path_in[text_end] == '\\'))
    {
        text_end -= 1;
    }

    while (text_end >= 0) {
        if (path_in[text_end] == '/' || path_in[text_end] == '\\') {
            // Drop any other separators before this one, like "foo//bar".
            while (text_end > 0
                   && (path_in[text_end - 1] == '/'
                       || path_in[text_end - 1] == '\\'))
            {
                text_end -= 1;
            }
            return string_fragment(path_in, 0, text_end == 0 ? 1 : text_end);
        }

        text_end -= 1;
    }

    return path_in[0] == '/' ? "/" : ".";
}

static std::optional<std::string>
sql_joinpath(const std::vector<const char*>& paths)
{
    std::string full_path;

    if (paths.empty()) {
        return std::nullopt;
    }

    for (auto& path_in : paths) {
        if (path_in == nullptr) {
            return std::nullopt;
        }

        if (path_in[0] == '/' || path_in[0] == '\\') {
            full_path.clear();
        }
        if (!full_path.empty() && full_path[full_path.length() - 1] != '/'
            && full_path[full_path.length() - 1] != '\\')
        {
            full_path += "/";
        }
        full_path += path_in;
    }

    return full_path;
}

static text_auto_buffer
sql_readlink(const char* path)
{
    struct stat st;

    if (lstat(path, &st) == -1) {
        throw lnav::console::user_message::error(
            attr_line_t("readlink() cannot lstat path: ")
                .append(lnav::roles::file(path)))
            .with_errno_reason();
    }

    auto path_len = strlen(path);
    if (!S_ISLNK(st.st_mode)) {
        auto buf = auto_buffer::from(path, path_len);
        return text_auto_buffer{std::move(buf)};
    }

    // st_size is not reliable: it is zero for some links, like the ones in
    // /proc on Linux, and the link can change after the lstat().  So, grow
    // the buffer until the target fits with room to spare, since readlink()
    // truncates without saying so.
    auto buf_size = std::max<size_t>(st.st_size, PATH_MAX) + 1;
    while (true) {
        auto buf = auto_buffer::alloc(buf_size);
        auto rc = readlink(path, buf.in(), buf.capacity());
        if (rc < 0) {
            throw lnav::console::user_message::error(
                attr_line_t("readlink() failed for path: ")
                    .append(lnav::roles::file(path)))
                .with_errno_reason();
        }
        if ((size_t) rc < buf.capacity()) {
            buf.resize(rc);
            return text_auto_buffer{std::move(buf)};
        }
        buf_size *= 2;
    }
}

static text_auto_buffer
sql_realpath(const char* path)
{
    auto resolved_path = auto_buffer::alloc(PATH_MAX);
    if (realpath(path, resolved_path.in()) == nullptr) {
        throw lnav::console::user_message::error(
            attr_line_t("Could not get real path for ")
                .append_quoted(lnav::roles::file(path)))
            .with_errno_reason();
    }
    resolved_path.resize(strlen(resolved_path.in()));

    return text_auto_buffer{std::move(resolved_path)};
}

static std::optional<std::string>
sql_source_find_file(const char* path)
{
    if (path == nullptr || path[0] == '\0') {
        return std::nullopt;
    }

    auto fs_path = std::filesystem::path(path);
    std::error_code ec;
    if (fs_path.is_absolute() && std::filesystem::is_regular_file(fs_path, ec))
    {
        return fs_path.string();
    }

#ifdef HAVE_RUST_DEPS
    // While log2src scans the source, it holds the lock on its source tree, so
    // waiting for the lookup would block lnav's main loop until the scan is
    // done (a click on a stack frame right after a save, when an editor
    // re-sends :add-source-path).  Say so instead, like source_log_stmt().
    auto busy = false;
    auto found
        = static_cast<std::string>(lnav_rs_ext::try_find_src_file(path, busy));
    if (busy) {
        throw lnav::console::user_message::error("lnav is busy")
            .with_reason("the source is being scanned (:add-source-path); "
                         "files can be found once that's done")
            .with_error_type(lnav::ERR_BUSY);
    }
    if (!found.empty()) {
        return found;
    }
#endif

    return std::nullopt;
}

static json_string
sql_source_languages()
{
    yajlpp_gen gen;

    yajl_gen_config(gen, yajl_gen_beautify, false);
    {
        yajlpp_map root(gen);

#ifdef HAVE_RUST_DEPS
        // Grouped by language, in log2src's order (each language's
        // extensions are together).
        auto exts = lnav_rs_ext::source_language_extensions();
        for (size_t lpc = 0; lpc < exts.size();) {
            auto lang = static_cast<std::string>(exts[lpc].language);
            root.gen(lang);
            yajlpp_array arr(gen);
            for (; lpc < exts.size()
                 && static_cast<std::string>(exts[lpc].language) == lang;
                 lpc++)
            {
                arr.gen(static_cast<std::string>(exts[lpc].extension));
            }
        }
#endif
    }

    return json_string(gen);
}

struct shell_exec_options {
    std::map<std::string, std::optional<std::string>> po_env;
};

static const typed_json_path_container<shell_exec_options>&
get_shell_exec_options_handlers()
{
    static const json_path_container shell_exec_env_handlers = {
        yajlpp::pattern_property_handler(R"((?<name>[^=]+))")
            .for_field(&shell_exec_options::po_env),
    };

    static const typed_json_path_container<shell_exec_options> retval = {
        yajlpp::property_handler("env").with_children(shell_exec_env_handlers),
    };

    return retval;
}

static blob_auto_buffer
sql_shell_exec(const char* cmd,
               std::optional<string_fragment> input,
               std::optional<string_fragment> opts_json)
{
    static const intern_string_t SRC = intern_string::lookup("options");
    static auto& lnflags = injector::get<lnav_flags_storage&>();

    if (lnflags.is_set<lnav_flags::secure_mode>()) {
        throw sqlite_func_error("not available in secure mode");
    }

    shell_exec_options options;

    if (opts_json) {
        auto parse_res = get_shell_exec_options_handlers().parser_for(SRC).of(
            opts_json.value());

        if (parse_res.isErr()) {
            throw lnav::console::user_message::error(
                "invalid options parameter")
                .with_reason(parse_res.unwrapErr()[0]);
        }

        options = parse_res.unwrap();
    }

    // The child can only call async-signal-safe functions between fork() and
    // exec, so everything that allocates is done here.
    const auto shell = getenv_opt("SHELL").value_or("bash");
    const char* const args[] = {
        shell,
        "-c",
        cmd,
        nullptr,
    };
    std::vector<std::string> env_strs;
    for (size_t lpc = 0; environ[lpc] != nullptr; lpc++) {
        auto name = string_fragment::from_c_str(environ[lpc])
                        .split_when(string_fragment::tag1{'='})
                        .first;

        if (options.po_env.count(name.to_string()) == 0) {
            env_strs.emplace_back(environ[lpc]);
        }
    }
    for (const auto& epair : options.po_env) {
        if (epair.second.has_value()) {
            env_strs.emplace_back(
                fmt::format(FMT_STRING("{}={}"), epair.first, *epair.second));
        }
    }
    std::vector<char*> child_env;
    for (auto& env_str : env_strs) {
        child_env.emplace_back(env_str.data());
    }
    child_env.emplace_back(nullptr);

    auto child_fds_res
        = auto_pipe::for_child_fds(STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO);
    if (child_fds_res.isErr()) {
        throw lnav::console::user_message::error("cannot open child pipes")
            .with_reason(child_fds_res.unwrapErr());
    }
    auto child_pid_res = lnav::pid::from_fork();
    if (child_pid_res.isErr()) {
        throw lnav::console::user_message::error("cannot fork()")
            .with_reason(child_pid_res.unwrapErr());
    }

    auto child_fds = child_fds_res.unwrap();
    auto child_pid = child_pid_res.unwrap();

    for (auto& child_fd : child_fds) {
        child_fd.after_fork(child_pid.in());
    }

    if (child_pid.in_child()) {
        environ = child_env.data();
        execvp(args[0], (char**) args);
        _exit(EXIT_FAILURE);
    }

    auto out_reader = std::async(
        std::launch::async, [out_fd = std::move(child_fds[1].read_end())]() {
            auto buffer = auto_buffer::alloc(4096);

            while (true) {
                if (buffer.available() < 4096) {
                    buffer.expand_by(4096);
                }

                auto rc
                    = read(out_fd, buffer.next_available(), buffer.available());
                if (rc < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    break;
                }
                if (rc == 0) {
                    break;
                }
                buffer.resize_by(rc);
            }

            return buffer;
        });

    auto err_reader = std::async(
        std::launch::async, [err_fd = std::move(child_fds[2].read_end())]() {
            auto buffer = auto_buffer::alloc(4096);

            while (true) {
                if (buffer.available() < 4096) {
                    buffer.expand_by(4096);
                }

                auto rc
                    = read(err_fd, buffer.next_available(), buffer.available());
                if (rc < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    break;
                }
                if (rc == 0) {
                    break;
                }
                buffer.resize_by(rc);
            }

            return buffer;
        });

    if (input) {
        // A child that exits without reading all of its input is not an
        // error, and SIGPIPE is ignored, so a failed write is ignored too.
        (void) child_fds[0].write_end().write_fully(input.value());
    }
    child_fds[0].close();

    auto retval = blob_auto_buffer{out_reader.get()};

    auto finished_child = std::move(child_pid).wait_for_child();

    if (!finished_child.was_normal_exit()) {
        throw lnav::console::user_message::error(
            attr_line_t("child failed with signal ")
                .append(lnav::roles::number(
                    fmt::to_string(finished_child.term_signal()))))
            .with_reason(err_reader.get().to_string());
    }

    if (finished_child.exit_status() != EXIT_SUCCESS) {
        throw lnav::console::user_message::error(
            attr_line_t("child failed with exit code ")
                .append(lnav::roles::number(
                    fmt::to_string(finished_child.exit_status()))))
            .with_reason(err_reader.get().to_string());
    }

    return retval;
}

int
fs_extension_functions(struct FuncDef** basic_funcs,
                       struct FuncDefAgg** agg_funcs)
{
    static struct FuncDef fs_funcs[] = {

        sqlite_func_adapter<decltype(&sql_basename), sql_basename>::builder(
            help_text("basename", "Extract the base portion of a pathname.")
                .sql_function()
                .with_prql_path({"fs", "basename"})
                .with_parameter({"path", "The path"})
                .with_tags({"filename"})
                .with_example({"To get the base of a plain file name",
                               "SELECT basename('foobar')"})
                .with_example(
                    {"To get the base of a path", "SELECT basename('foo/bar')"})
                .with_example({"To get the base of a directory",
                               "SELECT basename('foo/bar/')"})
                .with_example({"To get the base of an empty string",
                               "SELECT basename('')"})
                .with_example({"To get the base of a Windows path",
                               "SELECT basename('foo\\bar')"})
                .with_example({"To get the base of the root directory",
                               "SELECT basename('/')"})
                .with_example({
                    "To get the base of a path",
                    "from [{p='foo/bar'}] | select { fs.basename p }",
                    help_example::language::prql,
                })),

        sqlite_func_adapter<decltype(&sql_dirname), sql_dirname>::builder(
            help_text("dirname", "Extract the directory portion of a pathname.")
                .sql_function()
                .with_parameter({"path", "The path"})
                .with_prql_path({"fs", "dirname"})
                .with_tags({"filename"})
                .with_example({"To get the directory of a relative file path",
                               "SELECT dirname('foo/bar')"})
                .with_example({"To get the directory of an absolute file path",
                               "SELECT dirname('/foo/bar')"})
                .with_example(
                    {"To get the directory of a file in the root directory",
                     "SELECT dirname('/bar')"})
                .with_example({"To get the directory of a Windows path",
                               "SELECT dirname('foo\\bar')"})
                .with_example({"To get the directory of an empty path",
                               "SELECT dirname('')"})),

        sqlite_func_adapter<decltype(&sql_path_match), sql_path_match>::
            builder(
                help_text("path_match",
                          "Match a path against a glob pattern where a '**' "
                          "component matches zero or more directories.  "
                          "Unlike glob(), a '*', '?', or bracket expression "
                          "never matches a '/', so only a '**' can match "
                          "more than one component of the path.  Names "
                          "that start with a period are matched like any "
                          "other.")
                    .sql_function()
                    .with_prql_path({"fs", "path_match"})
                    .with_parameter({"pattern", "The glob pattern"})
                    .with_parameter({"path", "The path to match"})
                    .with_tags({"filename"})
                    .with_example({
                        "To test if a path is anywhere under /var/log",
                        "SELECT path_match('/var/log/**/*.log', "
                        "'/var/log/nginx/access.log')",
                    })
                    .with_example({
                        "To test if a path is directly in /var/log",
                        "SELECT path_match('/var/log/*.log', "
                        "'/var/log/nginx/access.log')",
                    })
                    .with_example({
                        "To show that a '?' does not match a '/'",
                        "SELECT path_match('/var/log/nginx?access.log', "
                        "'/var/log/nginx/access.log')",
                    })
                    .with_example({
                        "To test if a path is anywhere under /var/log",
                        "from [{p='/var/log/nginx/access.log'}] | "
                        "select { fs.path_match '/var/log/**/*.log' p }",
                        help_example::language::prql,
                    })),

        sqlite_func_adapter<decltype(&sql_joinpath), sql_joinpath>::builder(
            help_text("joinpath", "Join components of a path together.")
                .sql_function()
                .with_prql_path({"fs", "join"})
                .with_parameter(
                    help_text(
                        "path",
                        "One or more path components to join together.  "
                        "If an argument starts with a forward or backward "
                        "slash, it will be considered "
                        "an absolute path and any preceding elements will "
                        "be ignored.")
                        .one_or_more())
                .with_tags({"filename"})
                .with_example(
                    {"To join a directory and file name into a relative path",
                     "SELECT joinpath('foo', 'bar')"})
                .with_example(
                    {"To join an empty component with other names into "
                     "a relative path",
                     "SELECT joinpath('', 'foo', 'bar')"})
                .with_example(
                    {"To create an absolute path with two path components",
                     "SELECT joinpath('/', 'foo', 'bar')"})
                .with_example(
                    {"To create an absolute path from a path component "
                     "that starts with a forward slash",
                     "SELECT joinpath('/', 'foo', '/bar')"})),

        sqlite_func_adapter<decltype(&sql_readlink), sql_readlink>::builder(
            help_text("readlink",
                      "Read the target of a symbolic link.  If the path is "
                      "not a symbolic link, it is returned unchanged.")
                .sql_function()
                .with_prql_path({"fs", "readlink"})
                .with_parameter({"path", "The path to the symbolic link."})
                .with_tags({"filename"})),

        sqlite_func_adapter<decltype(&sql_realpath), sql_realpath>::builder(
            help_text(
                "realpath",
                "Returns the resolved version of the given path, expanding "
                "symbolic links and "
                "resolving '.' and '..' references.")
                .sql_function()
                .with_prql_path({"fs", "realpath"})
                .with_parameter({"path", "The path to resolve."})
                .with_tags({"filename"})),

        sqlite_func_adapter<decltype(&sql_source_find_file),
                            sql_source_find_file>::
            builder(
                help_text("source_find_file",
                          "Finds a source file, like one named in a stack "
                          "trace.  An absolute path to an existing file is "
                          "returned as-is.  Otherwise, the file with the same "
                          "name in the source paths given to :add-source-path "
                          "that shares the most trailing directories with the "
                          "path is returned.  A relative path, like a Java "
                          "package's, has to match at least the file and its "
                          "directory, and a Windows path is read with '\\' as "
                          "the separator.  Returns NULL if the file could not "
                          "be found or the match is ambiguous, and an error "
                          "while the source paths are being scanned.")
                    .sql_function()
                    .with_prql_path({"fs", "source_find_file"})
                    .with_parameter({"path", "The path to find."})
                    .with_tags({"filename"})),

        sqlite_func_adapter<decltype(&sql_source_languages),
                            sql_source_languages>::
            builder(
                help_text("source_languages",
                          "Returns a JSON object of the programming languages "
                          "whose source files :add-source-path can map log "
                          "messages to, each an LSP language identifier, like "
                          "'java' or 'cpp', and the extensions of its files "
                          "(without the dot, matched case-sensitively).  The "
                          "languages are the ones that can be parsed, whether "
                          "or not the source paths have files in them.")
                    .sql_function()
                    .with_prql_path({"fs", "source_languages"})
                    .with_tags({"filename"})
                    .with_example({
                        "To get the extensions of Kotlin source files",
                        "SELECT source_languages() -> '$.kotlin'",
                    })),

        sqlite_func_adapter<decltype(&sql_shell_exec), sql_shell_exec>::builder(
            help_text("shell_exec",
                      "Executes a shell command and returns its output.")
                .sql_function()
                .with_prql_path({"shell", "exec"})
                .with_parameter({"cmd", "The command to execute."})
                .with_parameter(help_text{
                    "input",
                    "A blob of data to write to the command's standard input."}
                                    .optional())
                .with_parameter(
                    help_text{"options",
                              "A JSON object containing options for the "
                              "execution with the following properties:"}
                        .optional()
                        .with_parameter(help_text{
                            "env",
                            "An object containing the environment variables "
                            "to set or, if NULL, to unset."}
                                            .optional()))
                .with_tags({"shell"}))
            .with_flags(
#ifdef SQLITE_DIRECTONLY
                SQLITE_DIRECTONLY |
#endif
                SQLITE_UTF8),

        /*
         * TODO: add other functions like normpath, ...
         */

        {nullptr},
    };

    *basic_funcs = fs_funcs;
    *agg_funcs = nullptr;

    return SQLITE_OK;
}
