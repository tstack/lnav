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
 * @file file_collection.hh
 */

#ifndef lnav_file_collection_hh
#define lnav_file_collection_hh

#include <chrono>
#include <deque>
#include <forward_list>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <sys/resource.h>
#include <time.h>

#include "archive_manager.hh"
#include "base/auto_pid.hh"
#include "base/fs_util.hh"
#include "base/future_util.hh"
#include "base/lnav.console.hh"
#include "base/string_util.hh"
#include "file_format.hh"
#include "logfile_fwd.hh"
#include "safe/safe.h"
#include "tlx/container/btree_map.hpp"

struct tailer_progress {
    std::string tp_message;
};

/**
 * The state of the connection to a remote host or container, kept for the
 * details panel in the "Files" view.
 */
struct remote_status {
    struct log_entry {
        std::chrono::system_clock::time_point le_time;
        lnav::console::user_message le_message;
    };

    static constexpr size_t MAX_LOG_ENTRIES = 50;

    std::string rs_state{"Initializing"};
    lnav::console::user_message::level rs_state_level{
        lnav::console::user_message::level::info};
    /** True once the tailer has announced itself. */
    bool rs_connected{false};
    std::string rs_uname;
    std::deque<log_entry> rs_log;

    void add_log(lnav::console::user_message um)
    {
        if (this->rs_log.size() >= MAX_LOG_ENTRIES) {
            this->rs_log.pop_front();
        }
        this->rs_log.emplace_back(log_entry{
            std::chrono::system_clock::now(),
            std::move(um),
        });
    }
};

struct scan_progress {
    std::list<archive_manager::extract_progress> sp_extractions;
    std::map<std::string, tailer_progress> sp_tailers;
    /**
     * The status of each remote, by netloc.  Entries outlive the connection
     * so the details are still available after a failure or once a remote
     * has been synced.  Not counted by empty() since it is not progress.
     */
    std::map<std::string, remote_status> sp_remotes;

    bool empty() const
    {
        return this->sp_extractions.empty() && this->sp_tailers.empty();
    }
};

using safe_scan_progress = safe::Safe<scan_progress>;

struct other_file_descriptor {
    file_format_t ofd_format;
    std::string ofd_description;
    std::vector<lnav::console::user_message> ofd_details;

    other_file_descriptor(file_format_t format = file_format_t::UNKNOWN,
                          std::string description = "")
        : ofd_format(format), ofd_description(std::move(description))
    {
    }
};

struct file_stub_info {
    const std::string fsi_display_name;
    /**
     * The timestamps of the file when the stub was recorded, if it could be
     * stat()'d at all.  An unset value means "unknown", which is treated as
     * stale so that the file is retried.
     */
    const std::optional<time_t> fsi_mtime;
    const std::optional<time_t> fsi_ctime;
    const lnav::console::user_message fsi_description;
};

/**
 * @return True if the file has changed since the stub was recorded, meaning
 *   it is worth trying to open it again.  A permission change moves ctime
 *   and not mtime, so both are checked.
 */
inline bool
is_stub_stale(const file_stub_info& fsi, const struct stat& st)
{
    if (!fsi.fsi_mtime && !fsi.fsi_ctime) {
        return true;
    }
    if (fsi.fsi_mtime && fsi.fsi_mtime.value() != st.st_mtime) {
        return true;
    }
    if (fsi.fsi_ctime && fsi.fsi_ctime.value() != st.st_ctime) {
        return true;
    }
    return false;
}

using safe_name_to_stubs = safe::Safe<std::map<std::string, file_stub_info>>;

/**
 * The directory walk for a pattern with a "**" component.  A rescan only
 * visits a limited number of directories, so the walk in progress is kept
 * to be continued by the next rescan.
 */
struct recursive_glob_state {
    explicit recursive_glob_state(std::string pattern)
        : rgs_glob(std::move(pattern))
    {
    }

    lnav::filesystem::recursive_glob rgs_glob;
    std::optional<lnav::filesystem::recursive_glob::iterator> rgs_iter;
};

/**
 * The walks for the patterns with a "**" component, keyed by the pattern.
 * The map's nodes do not move, so an iterator stays attached to its glob.
 */
using safe_recursive_globs
    = safe::Safe<std::map<std::string, recursive_glob_state>>;

struct file_collection;

enum class child_poll_result_t : uint8_t {
    ALIVE,
    FINISHED,
};

class child_poller {
public:
    explicit child_poller(
        std::string description,
        std::optional<std::string> filename,
        auto_pid<process_state::running> child,
        std::function<void(file_collection&,
                           auto_pid<process_state::finished>&)> finalizer)
        : cp_description(std::move(description)), cp_filename(filename),
          cp_child(std::move(child)), cp_finalizer(std::move(finalizer))
    {
        ensure(this->cp_finalizer);
    }

    child_poller(child_poller&& other) noexcept
        : cp_filename(other.cp_filename), cp_child(std::move(other.cp_child)),
          cp_finalizer(std::move(other.cp_finalizer))
    {
        ensure(this->cp_finalizer);
    }

    child_poller& operator=(child_poller&& other) noexcept
    {
        require(other.cp_finalizer);

        this->cp_filename = other.cp_filename;
        this->cp_child = std::move(other.cp_child);
        this->cp_finalizer = std::move(other.cp_finalizer);

        return *this;
    }

    ~child_poller() noexcept = default;

    child_poller(const child_poller&) = delete;

    child_poller& operator=(const child_poller&) = delete;

    const std::string& get_description() const { return this->cp_description; }

    const std::optional<std::string>& get_filename() const
    {
        return this->cp_filename;
    }

    void send_sigint();

    child_poll_result_t poll(file_collection& fc);

    bool is_alive() const { return this->cp_child.has_value(); }

    std::optional<int> get_exit_status() const { return this->cp_exit_status; }

private:
    std::string cp_description;
    std::optional<std::string> cp_filename;
    std::optional<auto_pid<process_state::running>> cp_child;
    std::function<void(file_collection&, auto_pid<process_state::finished>&)>
        cp_finalizer;
    std::optional<int> cp_exit_status;
};

struct file_collection {
    bool fc_recursive{false};
    bool fc_rotated{false};
    /**
     * Set on the result of rescan_files() when a walk for a "**" pattern
     * paused before visiting every directory.  It is not part of
     * found_anything() since the caller decides whether to wait for the
     * walk to finish or let a later rescan continue it.
     */
    bool fc_rescan_pending{false};

    std::shared_ptr<safe_name_to_stubs> fc_name_to_stubs{
        std::make_shared<safe_name_to_stubs>()};
    std::shared_ptr<safe_recursive_globs> fc_recursive_globs{
        std::make_shared<safe_recursive_globs>()};
    tlx::btree_map<std::string, logfile_open_options, strnatless> fc_file_names;
    std::vector<std::shared_ptr<logfile>> fc_files;
    int fc_files_generation{0};
    std::optional<size_t> fc_files_high_mark;
    std::vector<std::pair<std::shared_ptr<logfile>, std::string>>
        fc_renamed_files;
    std::set<std::string> fc_closed_files;
    std::map<std::string, other_file_descriptor> fc_other_files;
    std::set<std::string> fc_synced_files;
    std::shared_ptr<safe_scan_progress> fc_progress{
        std::make_shared<safe_scan_progress>()};
    std::vector<struct stat> fc_new_stats;
    std::list<std::shared_ptr<child_poller>> fc_child_pollers;
    size_t fc_largest_path_length{0};

    struct limits_t {
        limits_t();

        rlim_t l_fds;
        rlim_t l_high_fd;
        rlim_t l_open_files;
    };

    static const limits_t& get_limits();

    file_collection() = default;
    file_collection(const file_collection&) = delete;
    file_collection& operator=(const file_collection&) = delete;
    file_collection(file_collection&&) = default;

    file_collection copy();

    /**
     * @return Whether the rescan that returned this collection turned
     *         anything up -- a name to expand, or a file it opened.
     *
     * This is the drain signal for a caller looping over rescan_files().
     * Having opened files is not proof that there is nothing left, because
     * that stops after 100 new ones and a name it had no room for leaves no
     * trace: fc_file_names only carries names the pass discovered, which a
     * file named directly never does.  watch_logfile() skips a file that is
     * already open, so a pass that turns up nothing had nothing left to find.
     */
    bool found_anything() const
    {
        return !this->fc_file_names.empty() || !this->fc_files.empty();
    }

    bool empty() const
    {
        return this->fc_name_to_stubs->readAccess()->empty()
            && this->fc_file_names.empty() && this->fc_files.empty()
            && this->fc_progress->readAccess()->empty()
            && this->fc_other_files.empty();
    }

    /** The number of files that could not be opened because of an error. */
    size_t error_count() const;

    void clear();

    bool is_below_open_file_limit() const;

    size_t other_file_format_count(file_format_t ff) const;

    file_collection rescan_files(bool required = false);

    void expand_filename(lnav::futures::future_queue<file_collection>& fq,
                         const std::string& path,
                         logfile_open_options& loo,
                         bool required);

    std::optional<std::future<file_collection>> watch_logfile(
        lnav::futures::future_queue<file_collection>& fq,
        const std::string& user_req,
        const std::string& filename,
        logfile_open_options& loo,
        bool required);

    void merge(file_collection& other);

    void request_close(const std::shared_ptr<logfile>& lf);

    void close_files(const std::vector<std::shared_ptr<logfile>>& files);

    void regenerate_unique_file_names();

    size_t initial_indexing_pipers() const;

    size_t active_pipers() const;

    size_t finished_pipers();
};

#endif
