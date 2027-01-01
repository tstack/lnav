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

#ifndef lnav_progress_hh
#define lnav_progress_hh

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "distributed_slice.hh"
#include "func_util.hh"
#include "lnav.console.hh"
#include "portion.hh"
#include "safe/safe.h"

namespace lnav {

enum class progress_result_t : uint8_t {
    ok,
    interrupt,
};

enum class progress_status_t : uint8_t {
    idle,
    working,
};

/** How a task came to run, which decides who waits for it. */
enum class task_origin_t : uint8_t {
    /**
     * Asked for by the user, like :add-source-path or ;.save.
     * progress_tracker::wait_for_completion() waits for these.
     */
    requested,
    /**
     * Started as a side effect of other work, like the statement map, which
     * whoever needs its results waits for themselves.
     */
    incidental,
};

namespace func {

enum class op_type {
    blocking,
    interactive,
};

class scoped_cb {
public:
    using callback_type = std::function<progress_result_t(op_type)>;

    class guard {
    public:
        explicit guard(scoped_cb* owner) : g_owner(owner) {}

        guard(const guard&) = delete;
        guard& operator=(const guard&) = delete;

        guard(guard&& gu) noexcept : g_owner(std::exchange(gu.g_owner, nullptr))
        {
        }

        guard& operator=(guard&& gu) noexcept
        {
            this->g_owner = std::exchange(gu.g_owner, nullptr);
            return *this;
        }

        ~guard()
        {
            if (this->g_owner != nullptr) {
                this->g_owner->s_callback = {};
            }
        }

    private:
        scoped_cb* g_owner;
    };

    guard install(callback_type cb)
    {
        this->s_callback = std::move(cb);

        return guard{this};
    }

    progress_result_t operator()(op_type ot) const
    {
        if (s_callback) {
            return s_callback(ot);
        }

        return progress_result_t::ok;
    }

private:
    callback_type s_callback;
};

}  // namespace func

struct task_progress {
    std::string tp_id;
    progress_status_t tp_status{progress_status_t::idle};
    std::chrono::steady_clock::time_point tp_status_change_time;
    size_t tp_version{0};
    std::string tp_step;
    uint64_t tp_completed{0};
    uint64_t tp_total{0};
    std::vector<console::user_message> tp_messages;
    task_origin_t tp_origin{task_origin_t::requested};
    /**
     * The X-Lnav-Request-Id of the external-access script that was running
     * when this started, or one lnav assigned if the script was sent without
     * one.  Empty if it did not come from external access.
     */
    std::string tp_request_id;

    /**
     * How long work done for an external-access script goes on before it is
     * shown in a way that draws attention to itself.  The scripts that
     * clients send while polling show up unbidden and are usually over in a
     * moment, so they should not make the screen flash.
     */
    static constexpr std::chrono::milliseconds QUIET_PERIOD{800};

    /**
     * @return True if this is work for an external-access script that has
     *   not gone on for QUIET_PERIOD yet.
     */
    bool is_quiet(std::chrono::steady_clock::time_point now) const;

    /**
     * @return How much of this is done, if there is a way to tell and it is
     *   not done yet, so it is always less than 100_pct.
     */
    std::optional<portion_t> portion() const;
};

/**
 * A step that a script reported with the :progress command, which is shown
 * with the steps of the scripts it runs, and of lnav's own work, inside it.
 */
struct script_progress {
    /** The script's file, or empty for an /api/exec script. */
    std::string sp_source;
    /** What the script says it is doing. */
    std::string sp_step;
    /** How many of its steps are done; both are zero without a count. */
    uint64_t sp_completed{0};
    uint64_t sp_total{0};
};

/**
 * The scripts that reported their progress, outermost first, and how much of
 * the whole is done.
 */
struct script_progress_state {
    std::vector<script_progress> sps_steps;
    /**
     * The X-Lnav-Request-Id of the external-access script that the steps are
     * for, or empty.
     */
    std::string sps_request_id;
    /**
     * How much of the outermost step is done, counting the steps inside it
     * and lnav's own work inside those, and always less than 100_pct, as
     * task_progress::portion() is.  It does not go back while a step is
     * unchanged, even when what runs inside it starts over, like a query
     * that reads the log more than once.
     */
    std::optional<portion_t> sps_portion;
    /** Changes when a step is added, removed, or relabeled. */
    size_t sps_version{0};
};

using progress_reporter_t = task_progress (*)();

struct progress_tracker {
    using task_container = dist_slice_container<progress_reporter_t>;

    using safe_task_container = safe::Safe<task_container*>;

    static progress_tracker& instance();

    static safe_task_container& get_tasks();

    /** Waits until no requested task is working. */
    void wait_for_completion(func::scoped_cb* scoped_cb);

    void notify_completion();

    void abort();

private:
    safe_task_container pt_tasks;
    std::mutex pt_mutex;
    std::condition_variable pt_cv;
    bool pt_abort{false};

    progress_tracker();

    bool requested_tasks_working();
};

/**
 * The progress of what the main thread is doing while the user waits, like
 * loading files, running SQL, caching, or writing.  The status bars and the
 * external-access server read it.  It is not one of progress_tracker's tasks,
 * so progress_tracker::wait_for_completion() does not wait for it, which
 * would never return, since that is called on the main thread in the middle
 * of this work.  Updated on the main thread and read from any thread.
 */
class foreground_progress {
public:
    /** The tp_id of the indexing of files. */
    static constexpr auto FILES_ID = "files";

    static foreground_progress& instance();

    /**
     * Record how far the current work is, starting a run if nothing was
     * going on.  A completed equal to the total means there is no way to
     * tell.  A total of zero is the same as finish().
     *
     * @param id What is being worked on, like FILES_ID or "sql".
     * @param step What the status bar says it is doing, like "Loading".
     */
    void update(const char* id,
                const char* step,
                uint64_t completed,
                uint64_t total);

    /** Record that the current work is done. */
    void finish();

    /** @return True if something is going on. */
    bool is_working() const;

    /** @return The current state, which is idle if nothing is going on. */
    task_progress get() const;

    /**
     * @return The steps that the running scripts reported and how far the
     *   whole is.  Without any steps, use the portion of get() instead.
     */
    script_progress_state get_scripts() const;

    /**
     * Record what the innermost running script is doing, replacing what it
     * said before.  Main thread only.
     *
     * @param step What it is doing.
     * @param completed How many of its steps are done, at most the total.
     * @param total How many steps it has, or zero for no count.
     * @return False if no script is running.
     */
    bool report_script(std::string step, uint64_t completed, uint64_t total);

    /**
     * Forget what the innermost running script reported.  Main thread only.
     *
     * @return False if no script is running.
     */
    bool clear_script();

    /**
     * Remember the steps that were reported when a command failed or was
     * stopped, since they go away as the scripts end.  Replaces the ones from
     * an earlier failure, which the script must have carried on from.  Main
     * thread only.
     */
    void note_failure();

    /**
     * @return The steps the scripts had reported at the last failure noted in
     *   the current request, outermost first.
     */
    std::vector<script_progress> failed_steps() const;

    /**
     * Marks a script as running for as long as it lives, so the progress it
     * reports is shown inside that of the script that runs it, and goes away
     * when it ends.  Main thread only.
     */
    class script_scope {
    public:
        /** @param source The script's file, or empty for /api/exec. */
        explicit script_scope(std::string source);
        ~script_scope();

        script_scope(const script_scope&) = delete;
        script_scope& operator=(const script_scope&) = delete;
    };

    /**
     * Called on the main thread when a run starts, finishes, or changes what
     * it is doing.  The progress in between is not reported through this.
     */
    std::function<void()> fp_on_change;

    /**
     * Marks the external-access script with the given request ID as the one
     * running, for as long as it lives, so the work done in the meantime is
     * tagged with it.  Main thread only.
     */
    class request_scope {
    public:
        explicit request_scope(std::string request_id);
        ~request_scope();

        request_scope(const request_scope&) = delete;
        request_scope& operator=(const request_scope&) = delete;

    private:
        std::string rs_prev;
    };

private:
    foreground_progress() = default;

    /** A running script, and how much of its current step was seen done. */
    struct script_frame {
        script_progress sf_progress;
        bool sf_reported{false};
        /**
         * The most of the current step seen done, from 0 to 1, by what runs
         * inside it, so that starting over in there doesn't go back.  Kept
         * exact, since rounding each step to a portion would add up: 1% of
         * the first of three steps would be nothing.
         */
        double sf_inner_max{0.0};
    };

    /**
     * Recompute fp_scripts from fp_frames and the current state, and notify
     * if a step was added, removed, or relabeled.  Main thread only.
     */
    void refresh_scripts(bool steps_changed);

    safe::Safe<task_progress> fp_state;
    /** The request_scope that is active, main thread only. */
    std::string fp_request_id;
    /** The steps for failed_steps(), main thread only. */
    std::vector<script_progress> fp_failed_steps;
    /** The running scripts, outermost first, main thread only. */
    std::vector<script_frame> fp_frames;
    safe::Safe<script_progress_state> fp_scripts;
};

}  // namespace lnav

#endif
