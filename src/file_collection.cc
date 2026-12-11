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
 * @file file_collection.cc
 */

#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "file_collection.hh"

#include <glob.h>

#include "base/fs_util.hh"
#include "base/humanize.network.hh"
#include "base/isc.hh"
#include "base/itertools.hh"
#include "base/opt_util.hh"
#include "base/string_util.hh"
#include "config.h"
#include "file_converter_manager.hh"
#include "fmt/ranges.h"
#include "logfile.hh"
#include "service_tags.hh"
#include "tailer/tailer.looper.hh"

static std::mutex REALPATH_CACHE_MUTEX;
static std::unordered_map<std::string, std::string> REALPATH_CACHE;

void
child_poller::send_sigint()
{
    if (this->cp_child) {
        kill(this->cp_child->in(), SIGINT);
    }
}

child_poll_result_t
child_poller::poll(file_collection& fc)
{
    if (!this->cp_child) {
        return child_poll_result_t::FINISHED;
    }

    auto poll_res = std::move(this->cp_child.value()).poll();
    this->cp_child = std::nullopt;
    return poll_res.match(
        [this](auto_pid<process_state::running>& alive) {
            this->cp_child = std::move(alive);
            return child_poll_result_t::ALIVE;
        },
        [this, &fc](auto_pid<process_state::finished>& finished) {
            require(this->cp_finalizer);

            this->cp_finalizer(fc, finished);
            this->cp_exit_status = finished.exit_status();
            return child_poll_result_t::FINISHED;
        });
}

file_collection::limits_t::limits_t()
{
    static constexpr rlim_t RESERVED_FDS = 32;
    static constexpr rlim_t HIGH_FD = 24;

    struct rlimit rl;

    if (getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        this->l_fds = rl.rlim_cur;
    } else {
        log_error("getrlimit() failed -- %s", strerror(errno));

        this->l_fds = 8192;
    }

    if (this->l_fds < RESERVED_FDS) {
        this->l_high_fd = this->l_fds;
        this->l_open_files = this->l_fds;
    } else {
        this->l_high_fd = this->l_fds - HIGH_FD;
        this->l_open_files = this->l_fds - RESERVED_FDS;
    }

    log_info("fd limit: %zu; open file limit: %zu",
             (size_t) this->l_fds,
             (size_t) this->l_open_files);
}

const file_collection::limits_t&
file_collection::get_limits()
{
    static const limits_t INSTANCE;

    return INSTANCE;
}

void
file_collection::close_files(const std::vector<std::shared_ptr<logfile>>& files)
{
    for (const auto& lf : files) {
        auto actual_path_opt = lf->get_actual_path();

        if (actual_path_opt) {
            std::lock_guard<std::mutex> lg(REALPATH_CACHE_MUTEX);
            auto path_str = actual_path_opt.value().string();

            for (auto iter = REALPATH_CACHE.begin();
                 iter != REALPATH_CACHE.end();)
            {
                if (iter->first == path_str || iter->second == path_str) {
                    iter = REALPATH_CACHE.erase(iter);
                } else {
                    ++iter;
                }
            }
        } else {
            this->fc_file_names.erase(lf->get_filename());
        }
        auto file_iter
            = std::find(this->fc_files.begin(), this->fc_files.end(), lf);
        if (file_iter != this->fc_files.end()) {
            this->fc_files.erase(file_iter);
        }
    }
    this->fc_files_generation += 1;

    this->regenerate_unique_file_names();
}

size_t
file_collection::error_count() const
{
    size_t retval = 0;
    auto stub_map = this->fc_name_to_stubs->readAccess();

    for (const auto& stub : *stub_map) {
        switch (stub.second.fsi_description.um_level) {
            case lnav::console::user_message::level::raw:
            case lnav::console::user_message::level::ok:
            case lnav::console::user_message::level::info:
            case lnav::console::user_message::level::warning:
                break;
            case lnav::console::user_message::level::error:
            case lnav::console::user_message::level::fatal:
                retval += 1;
                break;
        }
    }

    return retval;
}

void
file_collection::regenerate_unique_file_names()
{
    unique_path_generator upg;

    for (const auto& lf : this->fc_files) {
        upg.add_source(lf);
    }

    upg.generate();

    this->fc_largest_path_length = 0;
    {
        safe::ReadAccess<safe_name_to_stubs> errs(*this->fc_name_to_stubs);

        for (const auto& pair : *errs) {
            auto path = std::filesystem::path(pair.first).filename().string();

            if (path.length() > this->fc_largest_path_length) {
                this->fc_largest_path_length = path.length();
            }
        }
    }
    for (const auto& lf : this->fc_files) {
        const auto& path = lf->get_unique_path();

        if (path.native().length() > this->fc_largest_path_length) {
            this->fc_largest_path_length = path.native().length();
        }
    }
    for (const auto& pair : this->fc_other_files) {
        switch (pair.second.ofd_format) {
            case file_format_t::UNKNOWN:
            case file_format_t::UNSUPPORTED:
            case file_format_t::ARCHIVE:
            case file_format_t::MULTIPLEXED:
            case file_format_t::SQLITE_DB: {
                auto bn = std::filesystem::path(pair.first).filename().string();
                if (bn.length() > this->fc_largest_path_length) {
                    this->fc_largest_path_length = bn.length();
                }
                break;
            }
            case file_format_t::REMOTE: {
                if (pair.first.length() > this->fc_largest_path_length) {
                    this->fc_largest_path_length = pair.first.length();
                }
                break;
            }
        }
    }
}

void
file_collection::merge(file_collection& other)
{
    // A read lock is taken on the other collection's stubs below, followed by
    // a write lock on this one's, so the two must not share a map.
    require(this->fc_name_to_stubs != other.fc_name_to_stubs);

    bool do_regen = !other.fc_files.empty() || !other.fc_other_files.empty()
        || !other.fc_name_to_stubs->readAccess()->empty();

    this->fc_recursive = this->fc_recursive || other.fc_recursive;
    this->fc_rotated = this->fc_rotated || other.fc_rotated;
    if (other.fc_files_high_mark) {
        if (this->fc_files_high_mark) {
            this->fc_files_high_mark
                = std::min(this->fc_files_high_mark.value(),
                           other.fc_files_high_mark.value());
        } else {
            this->fc_files_high_mark = other.fc_files_high_mark;
        }
    }

    this->fc_synced_files.insert(other.fc_synced_files.begin(),
                                 other.fc_synced_files.end());
    std::map<std::string, file_stub_info> new_stubs;
    {
        safe::ReadAccess<safe_name_to_stubs> errs(*other.fc_name_to_stubs);

        new_stubs.insert(errs->cbegin(), errs->cend());
    }
    if (!new_stubs.empty()) {
        safe::WriteAccess<safe_name_to_stubs> errs(*this->fc_name_to_stubs);

        errs->insert(new_stubs.begin(), new_stubs.end());
        this->fc_files_generation += 1;
    }
    if (!other.fc_file_names.empty()) {
        this->fc_files_generation += 1;
    }
    if (this->fc_file_names.empty()) {
        this->fc_file_names = other.fc_file_names;
    } else {
        for (const auto& fn_pair : other.fc_file_names) {
            this->fc_file_names[fn_pair.first] = fn_pair.second;
        }
    }
    if (!other.fc_files.empty()) {
        auto errs = this->fc_name_to_stubs->writeAccess();

        for (const auto& lf : other.fc_files) {
            // The stub could have been recorded by the scan, under the path
            // that was scanned, or by something working with the name the
            // file is displayed under, like the tailer.
            errs->erase(lf->get_stub_key());
            errs->erase(lf->get_filename_as_string());
            if (auto actual_path_opt = lf->get_actual_path()) {
                errs->erase(actual_path_opt.value().string());
            }
        }
        this->fc_files.insert(
            this->fc_files.end(), other.fc_files.begin(), other.fc_files.end());
        this->fc_files_generation += 1;
    }
    for (auto& pair : other.fc_renamed_files) {
        pair.first->set_filename(pair.second);
    }
    this->fc_closed_files.insert(other.fc_closed_files.begin(),
                                 other.fc_closed_files.end());
    this->fc_other_files.insert(other.fc_other_files.begin(),
                                other.fc_other_files.end());
    if (!other.fc_child_pollers.empty()) {
        this->fc_child_pollers.insert(
            this->fc_child_pollers.begin(),
            std::make_move_iterator(other.fc_child_pollers.begin()),
            std::make_move_iterator(other.fc_child_pollers.end()));
        other.fc_child_pollers.clear();
    }

    if (do_regen) {
        this->regenerate_unique_file_names();
    }
}

/**
 * Functor used to compare files based on their device and inode number.
 */
struct same_file {
    explicit same_file(const std::filesystem::path& filename,
                       const struct stat& stat)
        : sf_filename(filename), sf_stat(stat)
    {
    }

    /**
     * Compare the given log file against the 'stat' given in the constructor.
     * @param  lf The log file to compare.
     * @return    True if the dev/inode values in the stat given in the
     *   constructor matches the stat in the logfile object.
     */
    bool operator()(const std::shared_ptr<logfile>& lf) const
    {
        if (lf->is_closed()) {
            return false;
        }

        if (lf->get_actual_path()
            && lf->get_actual_path().value() == this->sf_filename)
        {
            return true;
        }

        const auto& lf_loo = lf->get_open_options();

        if (lf_loo.loo_temp_dev != 0
            && this->sf_stat.st_dev == lf_loo.loo_temp_dev
            && this->sf_stat.st_ino == lf_loo.loo_temp_ino)
        {
            return true;
        }

        return this->sf_stat.st_dev == lf->get_stat().st_dev
            && this->sf_stat.st_ino == lf->get_stat().st_ino;
    }

    const std::filesystem::path& sf_filename;
    const struct stat& sf_stat;
};

/**
 * Try to load the given file as a log file.  If the file has not already been
 * loaded, it will be loaded.  If the file has already been loaded, the file
 * name will be updated.
 *
 * @param filename The file name to check.
 * @param fd       An already-opened descriptor for 'filename'.
 * @param required Specifies whether or not the file must exist and be valid.
 */
std::optional<std::future<file_collection>>
file_collection::watch_logfile(lnav::futures::future_queue<file_collection>& fq,
                               const std::string& user_req,
                               const std::string& filename,
                               logfile_open_options& loo,
                               bool required)
{
    static auto op = lnav_operation{__FUNCTION__};

    struct stat st;
    int rc;
    auto op_guard = lnav_opid_guard::internal(op);
    auto filename_key = loo.loo_filename.empty() ? filename : loo.loo_filename;
    if (this->fc_closed_files.count(filename)
        || this->fc_closed_files.count(filename_key))
    {
        log_trace("%s: file is closed, ignore", filename.c_str());
        return std::nullopt;
    }

    rc = stat(filename.c_str(), &st);

    if (rc == 0) {
        if (S_ISDIR(st.st_mode) && this->fc_recursive) {
            std::string wilddir = filename + "/*";

            if (this->fc_file_names.find(wilddir) == this->fc_file_names.end())
            {
                file_collection retval;

                retval.fc_file_names.insert2(
                    wilddir,
                    logfile_open_options()
                        .with_non_utf_visibility(false)
                        .with_visible_size_limit(256 * 1024)
                        .with_time_range(loo.loo_time_range));
                return lnav::futures::make_ready_future(std::move(retval));
            }
            return std::nullopt;
        }
        if (!S_ISREG(st.st_mode)) {
            if (required) {
                rc = -1;
                errno = EINVAL;
            } else {
                return std::nullopt;
            }
        }
        {
            safe::WriteAccess<safe_name_to_stubs> errs(*this->fc_name_to_stubs);

            // The stub could have been recorded under the path being scanned
            // or under the name the user asked for, which is the glob pattern
            // when the file was turned up by an expansion.
            for (const auto& key : {std::cref(filename),
                                    std::cref(user_req),
                                    std::cref(filename_key)})
            {
                auto err_iter = errs->find(key.get());
                if (err_iter != errs->end()
                    && is_stub_stale(err_iter->second, st))
                {
                    log_debug("clearing error info for file: %s",
                              key.get().c_str());
                    errs->erase(err_iter);
                }
            }
        }
    }
    if (rc == -1) {
        if (required) {
            auto ec = lnav::from_errno();
            log_error("failed to open required file: %s -- %s",
                      filename.c_str(),
                      ec.message().c_str());
            file_collection retval;
            auto um = lnav::console::user_message::error(
                          attr_line_t("failed to open required file ")
                              .append_quoted(lnav::roles::file(filename)))
                          .with_reason(ec.message());
            retval.fc_name_to_stubs->writeAccess()->emplace(filename,
                                                            file_stub_info{
                                                                filename,
                                                                std::nullopt,
                                                                std::nullopt,
                                                                um.move(),
                                                            });
            return lnav::futures::make_ready_future(std::move(retval));
        }
        return std::nullopt;
    }

    if (this->fc_new_stats | lnav::itertools::find_if([&st](const auto& elem) {
            return st.st_ino == elem.st_ino && st.st_dev == elem.st_dev;
        }))
    {
        log_trace("same stat: %s", filename.c_str());
        // this file is probably a link that we have already scanned in this
        // pass.
        return std::nullopt;
    }

    this->fc_new_stats.emplace_back(st);

    const auto fn_path = std::filesystem::path(filename);
    const auto file_iter = std::find_if(
        this->fc_files.begin(), this->fc_files.end(), same_file(fn_path, st));

    if (file_iter == this->fc_files.end()) {
        if (this->fc_other_files.find(filename) != this->fc_other_files.end()) {
            return std::nullopt;
        }

        if (this->fc_files_high_mark
            && this->fc_files.size() >= this->fc_files_high_mark.value())
        {
            log_trace("too many open files, cannot open %s", filename.c_str());
            return std::nullopt;
        }

        require(this->fc_progress.get() != nullptr);

        auto curr_opid = lnav_current_opid();

        auto func = [filename,
                     st,
                     loo,
                     curr_opid,
                     prog = this->fc_progress,
                     errs = this->fc_name_to_stubs]() mutable {
            static auto inner_op = lnav_operation{"watch_new_file"};

            file_collection retval;

            {
                safe::ReadAccess<safe_name_to_stubs> errs_inner(*errs);

                if (errs_inner->find(filename) != errs_inner->end()) {
                    // The file is broken, no reason to try and reopen
                    return retval;
                }
            }

            auto outer_op = lnav_opid_guard::resume(curr_opid);

            auto op_guard = lnav_opid_guard::internal(inner_op);

            log_debug("watching new file: %s", filename.c_str());

            auto fd_res
                = lnav::filesystem::open_file(filename, O_RDONLY | O_CLOEXEC);
            if (fd_res.isErr()) {
                auto um = lnav::console::user_message::error(
                              attr_line_t("failed to open file ")
                                  .append_quoted(lnav::roles::file(filename)))
                              .with_reason(fd_res.unwrapErr());
                retval.fc_name_to_stubs->writeAccess()->emplace(filename,
                                                                file_stub_info{
                                                                    filename,
                                                                    st.st_mtime,
                                                                    st.st_ctime,
                                                                    um.move(),
                                                                });
                return retval;
            }
            auto fd = fd_res.unwrap();
            auto ff_res = detect_file_format(filename, fd.get());

            loo.loo_file_format = ff_res.dffr_file_format;
            loo.loo_scan_key = filename;
            switch (ff_res.dffr_file_format) {
                case file_format_t::SQLITE_DB:
                case file_format_t::UNSUPPORTED:
                    retval.fc_other_files[filename].ofd_format
                        = ff_res.dffr_file_format;
                    retval.fc_other_files[filename].ofd_details
                        = ff_res.dffr_details;
                    break;

                case file_format_t::MULTIPLEXED: {
                    log_info("%s: file is multiplexed, creating piper",
                             filename.c_str());

                    if (lseek(fd.get(), 0, SEEK_SET) == -1) {
                        log_error("%s: unable to seek to start -- %s",
                                  filename.c_str(),
                                  strerror(errno));
                    } else {
                        auto looper_options = lnav::piper::options{};
                        looper_options.with_follow(loo.loo_follow);
                        auto create_res
                            = lnav::piper::create_looper(filename,
                                                         std::move(fd),
                                                         auto_fd{-1},
                                                         looper_options);

                        if (create_res.isOk()) {
                            auto& ofd = retval.fc_other_files[filename];

                            ofd.ofd_format = ff_res.dffr_file_format;
                            ofd.ofd_details = ff_res.dffr_details;
                            retval.fc_file_names[filename] = loo;
                            retval.fc_file_names[filename].with_piper(
                                create_res.unwrap());
                        }
                    }
                    break;
                }

                case file_format_t::ARCHIVE: {
                    std::optional<
                        std::list<archive_manager::extract_progress>::iterator>
                        prog_iter_opt;

                    if (loo.loo_source == logfile_name_source::ARCHIVE) {
                        // Don't try to open nested archives
                        return retval;
                    }

                    auto res = archive_manager::walk_archive_files(
                        filename,
                        [prog, &prog_iter_opt](const auto& path,
                                               const auto total) {
                            safe::WriteAccess<safe_scan_progress> sp(*prog);

                            prog_iter_opt | [&sp](auto prog_iter) {
                                sp->sp_extractions.erase(prog_iter);
                            };
                            auto prog_iter = sp->sp_extractions.emplace(
                                sp->sp_extractions.begin(), path, total);
                            prog_iter_opt = prog_iter;

                            return &(*prog_iter);
                        },
                        [&filename, &retval, &loo](const auto& tmp_path,
                                                   const auto& entry) {
                            auto arc_path = std::filesystem::relative(
                                entry.path(), tmp_path);
                            auto custom_name = filename / arc_path;
                            bool is_visible = true;

                            if (entry.file_size() == 0) {
                                log_info("hiding empty archive file: %s",
                                         entry.path().c_str());
                                is_visible = false;
                            }

                            log_info("adding file from archive: %s/%s",
                                     filename.c_str(),
                                     entry.path().c_str());
                            retval.fc_file_names[entry.path().string()]
                                .with_filename(custom_name.string())
                                .with_source(logfile_name_source::ARCHIVE)
                                .with_archive(filename, arc_path)
                                .with_visibility(is_visible)
                                .with_non_utf_visibility(false)
                                .with_visible_size_limit(256 * 1024)
                                .with_time_range(loo.loo_time_range);
                        });
                    if (res.isErr()) {
                        log_error("archive extraction failed: %s",
                                  res.unwrapErr().c_str());
                        auto um = lnav::console::user_message::error(
                                      attr_line_t("failed to extract archive ")
                                          .append_quoted(
                                              lnav::roles::file(filename)))
                                      .with_reason(res.unwrapErr());
                        retval.clear();
                        retval.fc_name_to_stubs->writeAccess()->emplace(
                            filename,
                            file_stub_info{
                                filename,
                                st.st_mtime,
                                st.st_ctime,
                                um.move(),
                            });
                    } else {
                        auto& ofd = retval.fc_other_files[filename];
                        ofd.ofd_format = ff_res.dffr_file_format;
                        ofd.ofd_details = ff_res.dffr_details;
                    }
                    {
                        prog_iter_opt | [&prog](auto prog_iter) {
                            prog->writeAccess()->sp_extractions.erase(
                                prog_iter);
                        };
                    }
                    break;
                }

                default: {
                    auto filename_to_open = filename;

                    loo.loo_match_details = ff_res.dffr_details;
                    auto eff = detect_mime_type(
                        filename,
                        string_fragment::from_bytes(ff_res.dffr_header.data(),
                                                    ff_res.dffr_header.size()));

                    if (eff) {
                        auto cr = file_converter_manager::convert(eff.value(),
                                                                  filename);

                        if (cr.isErr()) {
                            auto um = lnav::console::user_message::error(
                                          attr_line_t("failed to convert file ")
                                              .append_quoted(
                                                  lnav::roles::file(filename)))
                                          .with_reason(cr.unwrapErr());
                            retval.fc_name_to_stubs->writeAccess()->emplace(
                                filename,
                                file_stub_info{
                                    filename,
                                    st.st_mtime,
                                    st.st_ctime,
                                    um.move(),
                                });
                            break;
                        }

                        auto convert_res = cr.unwrap();
                        auto poller = std::make_shared<child_poller>(
                            eff->eff_converter,
                            filename,
                            std::move(convert_res.cr_child),
                            [filename,
                             st,
                             error_queue = convert_res.cr_error_queue](
                                auto& fc, auto& child) {
                                if (child.was_normal_exit()
                                    && child.exit_status() == EXIT_SUCCESS)
                                {
                                    log_info("converter[%d] exited normally",
                                             child.in());
                                    return;
                                }
                                log_error("converter[%d] exited with %d",
                                          child.in(),
                                          child.status());
                                auto reason = fmt::format(
                                    FMT_STRING("{}"),
                                    fmt::join(*error_queue, "\n"));
                                auto um
                                    = lnav::console::user_message::error(
                                          attr_line_t("failed to convert file ")
                                              .append_quoted(
                                                  lnav::roles::file(filename)))
                                          .with_reason(reason);
                                fc.fc_name_to_stubs->writeAccess()->emplace(
                                    filename,
                                    file_stub_info{
                                        filename,
                                        st.st_mtime,
                                        st.st_ctime,
                                        um.move(),
                                    });
                            });
                        retval.fc_child_pollers.emplace_back(poller);
                        loo.with_filename(filename);
                        loo.with_stat_for_temp(st);
                        loo.with_child_poller(poller);
                        loo.loo_format_name = eff->eff_format_name;
                        filename_to_open = convert_res.cr_destination;
                    }

                    log_info("loading new file: filename=%s", filename.c_str());

                    auto open_res = eff
                        ? logfile::open(filename_to_open, loo)
                        : logfile::open(filename_to_open,
                                        loo,
                                        std::move(fd),
                                        logfile::fd_source::of_path);
                    if (open_res.isOk()) {
                        retval.fc_files.push_back(open_res.unwrap());
                    } else {
                        auto um = lnav::console::user_message::error(
                                      attr_line_t("failed to open file ")
                                          .append_quoted(lnav::roles::file(
                                              filename_to_open)))
                                      .with_reason(open_res.unwrapErr());
                        retval.fc_name_to_stubs->writeAccess()->emplace(
                            filename,
                            file_stub_info{
                                filename,
                                st.st_mtime,
                                st.st_ctime,
                                um.move(),
                            });
                    }
                    break;
                }
            }

            return retval;
        };

        return fq.submit(std::move(func));
    }

    auto lf = *file_iter;

    if (lf->is_valid_filename() && lf->get_filename() != filename) {
        /* The file is already loaded, but has been found under a different
         * name.  We just need to update the stored file name.
         */
        file_collection retval;

        log_info("renamed file: %s -> %s",
                 lf->get_filename().c_str(),
                 filename.c_str());
        retval.fc_renamed_files.emplace_back(lf, filename);
        return lnav::futures::make_ready_future(std::move(retval));
    }

    return std::nullopt;
}

/**
 * Expand a glob pattern and call watch_logfile with the file names that match
 * the pattern.
 * @param path     The glob pattern to expand.
 * @param required Passed to watch_logfile.
 */
void
file_collection::expand_filename(
    lnav::futures::future_queue<file_collection>& fq,
    const std::string& path,
    logfile_open_options& loo,
    bool required)
{
    {
        std::lock_guard lg(REALPATH_CACHE_MUTEX);

        if (REALPATH_CACHE.find(path) != REALPATH_CACHE.end()) {
            return;
        }
    }

    if (lnav::filesystem::is_url(path)) {
        return;
    }

    auto filename_key = loo.loo_filename.empty() ? path : loo.loo_filename;
    std::vector<std::string> paths;
    auto glob_rc = 0;

    if (lnav::filesystem::is_recursive_glob(path)) {
        static constexpr size_t MAX_DIRS_PER_RESCAN = 1000;
        static constexpr size_t MAX_MATCHES_PER_RESCAN = 100;

        auto rglobs = this->fc_recursive_globs->writeAccess();
        auto& rgs = rglobs->try_emplace(path, path).first->second;
        if (!rgs.rgs_iter || rgs.rgs_iter->finished()) {
            rgs.rgs_iter = rgs.rgs_glob.begin(MAX_DIRS_PER_RESCAN);
        } else {
            rgs.rgs_iter->resume(MAX_DIRS_PER_RESCAN);
        }

        auto& it = rgs.rgs_iter.value();
        for (;
             it != rgs.rgs_glob.end() && paths.size() < MAX_MATCHES_PER_RESCAN;
             ++it)
        {
            paths.emplace_back(*it);
        }
        if (it.finished() && it.match_count() == 0) {
            // Act like GLOB_NOCHECK so a pattern that does not match
            // anything yet is handled the same as with glob().
            paths.emplace_back(path);
        } else if (paths.empty()) {
            return;
        }
    } else {
        static_root_mem<glob_t, globfree> gl;

#if defined(__MSYS__)
        auto win_path = lnav::filesystem::escape_glob_for_win(path);
        glob_rc = glob(win_path.c_str(), GLOB_NOCHECK, nullptr, gl.inout());
#else
        glob_rc = glob(path.c_str(), GLOB_NOCHECK, nullptr, gl.inout());
#endif
        if (glob_rc == 0) {
            paths.assign(gl->gl_pathv, gl->gl_pathv + gl->gl_pathc);
        }
    }
    auto glob_matched_nothing = false;

    if (glob_rc == 0) {
        if (paths.size() == 1) {
            /* It's a pattern that doesn't match any files
             * yet, allow it through since we'll load it in
             * dynamically.
             */
            if (access(paths[0].c_str(), F_OK) == -1) {
                auto rp_opt = humanize::network::path::from_str(path);
                if (rp_opt) {
                    auto iter = this->fc_other_files.find(path);
                    auto rp = *rp_opt;

                    if (iter != this->fc_other_files.end()) {
                        return;
                    }

                    file_collection retval;
                    logfile_open_options_base loo_base{loo};

                    isc::to<tailer::looper&, services::remote_tailer_t>().send(
                        [rp, loo_base](auto& tlooper) {
                            tlooper.add_remote(rp, loo_base);
                        });
                    retval.fc_other_files[path] = file_format_t::REMOTE;
                    {
                        auto netloc = fmt::to_string(rp.home());
                        auto sp = this->fc_progress->writeAccess();

                        sp->sp_tailers[netloc].tp_message = "Initializing...";
                        sp->sp_remotes[netloc].add_log(
                            lnav::console::user_message::raw(
                                attr_line_t("queued: ")
                                    .append(lnav::roles::file(rp.p_path))));
                    }

                    fq.push_back(
                        lnav::futures::make_ready_future(std::move(retval)));
                    return;
                }

                glob_matched_nothing = lnav::filesystem::is_glob(path);
                required = false;
            }
        }
        if (paths.size() > 1 || path != paths[0]) {
            required = false;
        }

        std::optional<logfile_open_options> glob_loo;
        if (lnav::filesystem::is_glob(path)) {
            glob_loo = loo;
            glob_loo->loo_glob_pattern = path;
        }

        std::lock_guard lg(REALPATH_CACHE_MUTEX);
        for (const auto& path_str : paths) {
            // watch_logfile() makes this same check, but a path that only
            // ever produced a stub never gets that far.
            if (this->fc_closed_files.count(path_str)
                || this->fc_closed_files.count(filename_key))
            {
                continue;
            }

            auto iter = REALPATH_CACHE.find(path_str);

            if (iter == REALPATH_CACHE.end()) {
                auto_mem<char> abspath;

                if ((abspath = realpath(path_str.c_str(), nullptr)) == nullptr)
                {
                    auto* errmsg = strerror(errno);

                    if (required) {
                        fprintf(stderr,
                                "Cannot find file: %s -- %s",
                                path_str.c_str(),
                                errmsg);
                    } else if (loo.loo_filename.empty()
                               && !glob_matched_nothing)
                    {
                        auto in_map
                            = this->fc_name_to_stubs->readAccess()->count(
                                  path_str)
                            > 0;

                        if (!in_map) {
                            file_collection retval;
                            if (paths.size() == 1 && path == path_str) {
                                log_error("failed to find path: %s (%s) -- %s",
                                          filename_key.c_str(),
                                          path.c_str(),
                                          errmsg);
                                auto um
                                    = lnav::console::user_message::error(
                                          attr_line_t("failed to find path of ")
                                              .append_quoted(lnav::roles::file(
                                                  filename_key)))
                                          .with_reason(errmsg);
                                retval.fc_name_to_stubs->writeAccess()->emplace(
                                    filename_key,
                                    file_stub_info{
                                        filename_key,
                                        std::nullopt,
                                        std::nullopt,
                                        um.move(),
                                    });
                            } else {
                                log_error("failed to find path: %s -- %s",
                                          path_str.c_str(),
                                          errmsg);
                                auto um
                                    = lnav::console::user_message::error(
                                          attr_line_t("failed to find path of ")
                                              .append_quoted(
                                                  lnav::roles::file(path_str)))
                                          .with_reason(errmsg);
                                retval.fc_name_to_stubs->writeAccess()->emplace(
                                    path_str,
                                    file_stub_info{
                                        path_str,
                                        std::nullopt,
                                        std::nullopt,
                                        um.move(),
                                    });
                            }
                            fq.push_back(lnav::futures::make_ready_future(
                                std::move(retval)));
                        }
                    }
                    continue;
                }

                auto p = REALPATH_CACHE.emplace(path_str, abspath.in());

                iter = p.first;

                // A stub recorded before the path could be resolved is keyed
                // by the unresolved spelling, which nothing downstream will
                // look for again, so drop it now that there is a resolved
                // path to key off of.  The stub for the resolved path itself
                // belongs to watch_logfile(), which only drops it when the
                // file has actually changed.  Note that the realpath lock is
                // held here, and it must always be taken before the stub
                // lock.
                if (iter->second != path_str) {
                    auto errs = this->fc_name_to_stubs->writeAccess();

                    errs->erase(path_str);
                    if (filename_key != path_str) {
                        errs->erase(filename_key);
                    }
                }
            }

            if (required || access(iter->second.c_str(), R_OK) == 0) {
                auto& file_loo = glob_loo && path_str != path ? glob_loo.value()
                                                              : loo;
                auto future_opt = watch_logfile(
                    fq, filename_key, iter->second, file_loo, required);
                if (future_opt) {
                    auto fut = std::move(future_opt.value());
                    if (fq.push_back(std::move(fut))
                        == lnav::progress_result_t::interrupt)
                    {
                        break;
                    }
                }
            }
        }
    } else if (glob_rc != GLOB_NOMATCH) {
        log_error("glob(%s) failed -- %s", path.c_str(), strerror(errno));
    }
}

file_collection
file_collection::rescan_files(bool required)
{
    static auto rescan_op = lnav_operation{"rescan_files"};

    auto op_guard = lnav_opid_guard::internal(rescan_op);

    file_collection retval;
    lnav::futures::future_queue<file_collection> fq(
        [this, &retval](std::future<file_collection>& fc) {
            const auto& lim = get_limits();
            try {
                auto v = fc.get();

                if (!v.fc_files.empty()
                    && v.fc_files.back()->get_fd() > lim.l_high_fd)
                {
                    log_warning(
                        "open file FD is too high (%d > %llu), dropping...",
                        v.fc_files.back()->get_fd(),
                        lim.l_high_fd);
                    v.fc_files.clear();
                    retval.fc_files_high_mark
                        = this->fc_files.size() + retval.fc_files.size();
                    log_debug("setting high mark to %zu",
                              retval.fc_files_high_mark.value());
                }
                retval.merge(v);
            } catch (const std::exception& e) {
                log_error("rescan future exception: %s", e.what());
            } catch (...) {
                log_error("unknown exception thrown by rescan future");
            }

            if (retval.fc_files.size() < 100
                && this->fc_files.size() + retval.fc_files.size()
                    < lim.l_open_files)
            {
                return lnav::progress_result_t::ok;
            }
            return lnav::progress_result_t::interrupt;
        });

    this->fc_new_stats.clear();
    {
        auto rglobs = this->fc_recursive_globs->writeAccess();

        for (auto iter = rglobs->begin(); iter != rglobs->end();) {
            const auto& pat = iter->first;
            auto in_use = this->fc_file_names.count(pat) > 0;
            if (!in_use && this->fc_rotated && endswith(pat, ".*")) {
                in_use
                    = this->fc_file_names.count(pat.substr(0, pat.size() - 2))
                    > 0;
            }
            if (in_use) {
                ++iter;
            } else {
                iter = rglobs->erase(iter);
            }
        }
    }
    for (auto& pair : this->fc_file_names) {
        if (this->fc_files.size() + retval.fc_files.size()
            >= get_limits().l_open_files)
        {
            log_warning("too many files open, breaking...");
            break;
        }

        if (pair.second.loo_piper) {
            this->expand_filename(
                fq,
                pair.second.loo_piper->get_out_pattern().string(),
                pair.second,
                required);
            if (!pair.second.loo_piper.value().get_demux_id().empty()
                && this->fc_other_files.count(pair.first) == 0)
            {
                auto& ofd = retval.fc_other_files[pair.first];
                ofd.ofd_format = file_format_t::MULTIPLEXED;
                ofd.ofd_details
                    = pair.second.loo_piper.value().get_demux_details();
            }
        } else {
            this->expand_filename(fq, pair.first, pair.second, required);
            if (this->fc_rotated) {
                std::string path = pair.first + ".*";

                this->expand_filename(fq, path, pair.second, false);
            }
        }

        if (retval.fc_files.size() >= 100) {
            log_debug("too many new files, breaking...");
            break;
        }
    }

    fq.pop_to();

    // A paused walk can only be resumed when there is room for more files,
    // otherwise the loop above stops before expand_filename() gets to it.
    if (this->fc_files.size() + retval.fc_files.size()
        < get_limits().l_open_files)
    {
        auto rglobs = this->fc_recursive_globs->readAccess();

        for (const auto& pair : *rglobs) {
            if (pair.second.rgs_iter && !pair.second.rgs_iter->finished()) {
                retval.fc_rescan_pending = true;
                break;
            }
        }
    }

    return retval;
}

void
file_collection::request_close(const std::shared_ptr<logfile>& lf)
{
    lf->close();
    this->fc_files_generation += 1;
}

size_t
file_collection::initial_indexing_pipers() const
{
    size_t retval = 0;

    for (const auto& pair : this->fc_file_names) {
        if (pair.second.loo_piper
            && pair.second.loo_piper->get_loop_count() == 0)
        {
            retval += 1;
        }
    }

    return retval;
}

size_t
file_collection::active_pipers() const
{
    size_t retval = 0;
    for (const auto& pair : this->fc_file_names) {
        if (pair.second.loo_piper && !pair.second.loo_piper->is_finished()) {
            retval += 1;
        }
    }

    return retval;
}

size_t
file_collection::finished_pipers()
{
    size_t retval = 0;

    for (auto& pair : this->fc_file_names) {
        if (pair.second.loo_piper) {
            retval += pair.second.loo_piper->consume_finished();
        }
    }

    return retval;
}

file_collection
file_collection::copy()
{
    file_collection retval;

    retval.merge(*this);
    retval.fc_name_to_stubs = this->fc_name_to_stubs;
    retval.fc_recursive_globs = this->fc_recursive_globs;
    retval.fc_progress = this->fc_progress;
    return retval;
}

void
file_collection::clear()
{
    this->fc_name_to_stubs->writeAccess()->clear();
    this->fc_recursive_globs->writeAccess()->clear();
    this->fc_file_names.clear();
    this->fc_files.clear();
    this->fc_renamed_files.clear();
    this->fc_closed_files.clear();
    this->fc_other_files.clear();
    this->fc_new_stats.clear();
}

bool
file_collection::is_below_open_file_limit() const
{
    return !this->fc_files_high_mark
        || this->fc_files.size() < this->fc_files_high_mark.value();
}

size_t
file_collection::other_file_format_count(file_format_t ff) const
{
    size_t retval = 0;

    for (const auto& pair : this->fc_other_files) {
        if (pair.second.ofd_format == ff) {
            retval += 1;
        }
    }

    return retval;
}
