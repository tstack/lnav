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

#include "progress.hh"

#include <algorithm>

#include "lnav_log.hh"

using namespace std::chrono_literals;

namespace lnav {

progress_tracker&
progress_tracker::instance()
{
    static auto pt = progress_tracker();

    return pt;
}

progress_tracker::safe_task_container&
progress_tracker::get_tasks()
{
    return instance().pt_tasks;
}

bool
progress_tracker::requested_tasks_working()
{
    for (const auto& task : **this->pt_tasks.readAccess()) {
        auto tp = task();
        if (tp.tp_origin == task_origin_t::requested
            && tp.tp_status == progress_status_t::working)
        {
            return true;
        }
    }

    return false;
}

void
progress_tracker::wait_for_completion(func::scoped_cb* scoped_cb)
{
    std::unique_lock<std::mutex> lock(this->pt_mutex);

    // Check every task each time, since one finishing doesn't mean the others
    // have, and a task that doesn't notify is still seen within the timeout.
    while (!this->pt_abort && this->requested_tasks_working()) {
        this->pt_cv.wait_for(lock, 100ms);
        if (scoped_cb != nullptr) {
            (*scoped_cb)(func::op_type::blocking);
        }
    }
}

void
progress_tracker::notify_completion()
{
    std::lock_guard<std::mutex> lock(this->pt_mutex);

    this->pt_cv.notify_all();
}

void
progress_tracker::abort()
{
    std::lock_guard lg{this->pt_mutex};

    this->pt_abort = true;
    this->pt_cv.notify_all();
}

progress_tracker::progress_tracker()
{
    static auto inner = DIST_SLICE_CONTAINER(progress_reporter_t, prog_reps);

    *this->pt_tasks.writeAccess() = &inner;
}

bool
task_progress::is_quiet(std::chrono::steady_clock::time_point now) const
{
    return this->tp_status == progress_status_t::working
        && !this->tp_request_id.empty()
        && now - this->tp_status_change_time < QUIET_PERIOD;
}

std::optional<portion_t>
task_progress::portion() const
{
    if (this->tp_total == 0 || this->tp_completed >= this->tp_total) {
        return std::nullopt;
    }

    return portion_of(this->tp_completed, this->tp_total);
}

foreground_progress&
foreground_progress::instance()
{
    static foreground_progress retval;

    return retval;
}

void
foreground_progress::update(const char* id,
                            const char* step,
                            uint64_t completed,
                            uint64_t total)
{
    require_ge(total, completed);

    if (total == 0) {
        this->finish();
        return;
    }

    auto changed = false;
    {
        auto st = this->fp_state.writeAccess();

        if (st->tp_status == progress_status_t::idle) {
            st->tp_status = progress_status_t::working;
            st->tp_status_change_time = std::chrono::steady_clock::now();
            changed = true;
        } else if (st->tp_id != id || st->tp_step != step
                   || st->tp_request_id != this->fp_request_id)
        {
            changed = true;
        }
        if (changed) {
            st->tp_id = id;
            st->tp_step = step;
            st->tp_request_id = this->fp_request_id;
            st->tp_version += 1;
        }
        st->tp_completed = completed;
        st->tp_total = total;
    }
    if (changed && this->fp_on_change) {
        this->fp_on_change();
    }
    if (!this->fp_frames.empty()) {
        this->refresh_scripts(false);
    }
}

void
foreground_progress::finish()
{
    {
        auto st = this->fp_state.writeAccess();

        if (st->tp_status == progress_status_t::idle) {
            return;
        }
        // The id and step are kept, so a reader that missed the whole run
        // can still tell what it was.
        st->tp_status = progress_status_t::idle;
        st->tp_status_change_time = std::chrono::steady_clock::now();
        st->tp_completed = 0;
        st->tp_total = 0;
        st->tp_version += 1;
    }
    if (this->fp_on_change) {
        this->fp_on_change();
    }
    if (!this->fp_frames.empty()) {
        this->refresh_scripts(false);
    }
}

bool
foreground_progress::is_working() const
{
    return this->fp_state.readAccess()->tp_status
        == progress_status_t::working;
}

task_progress
foreground_progress::get() const
{
    return *this->fp_state.readAccess();
}

script_progress_state
foreground_progress::get_scripts() const
{
    return *this->fp_scripts.readAccess();
}

bool
foreground_progress::report_script(std::string step,
                                   uint64_t completed,
                                   uint64_t total)
{
    if (this->fp_frames.empty()) {
        return false;
    }

    auto& frame = this->fp_frames.back();
    auto& sp = frame.sf_progress;
    if (frame.sf_reported && sp.sp_step == step && sp.sp_completed == completed
        && sp.sp_total == total)
    {
        return true;
    }
    // A new step starts with nothing inside it done.
    frame.sf_inner_max = 0.0;
    frame.sf_reported = true;
    sp.sp_step = std::move(step);
    sp.sp_completed = completed;
    sp.sp_total = total;
    this->refresh_scripts(true);

    return true;
}

bool
foreground_progress::clear_script()
{
    if (this->fp_frames.empty()) {
        return false;
    }
    if (!this->fp_frames.back().sf_reported) {
        return true;
    }

    auto& frame = this->fp_frames.back();
    frame.sf_reported = false;
    frame.sf_inner_max = 0.0;
    frame.sf_progress.sp_step.clear();
    frame.sf_progress.sp_completed = 0;
    frame.sf_progress.sp_total = 0;
    this->refresh_scripts(true);

    return true;
}

void
foreground_progress::refresh_scripts(bool steps_changed)
{
    const auto tp = this->get();
    // How much of the innermost reported step is done, from what runs inside
    // it: lnav's own work, if it can tell.
    auto inner = 0.0;
    auto has_portion = false;
    if (tp.tp_status == progress_status_t::working && tp.tp_total > 0
        && tp.tp_completed < tp.tp_total)
    {
        inner = static_cast<double>(tp.tp_completed)
            / static_cast<double>(tp.tp_total);
        has_portion = true;
    }

    auto steps = std::vector<script_progress>{};
    for (auto iter = this->fp_frames.rbegin(); iter != this->fp_frames.rend();
         ++iter)
    {
        if (!iter->sf_reported) {
            continue;
        }
        const auto& sp = iter->sf_progress;
        if (sp.sp_total > 0) {
            iter->sf_inner_max = std::max(iter->sf_inner_max, inner);
            inner = std::min(
                1.0,
                (static_cast<double>(sp.sp_completed) + iter->sf_inner_max)
                    / static_cast<double>(sp.sp_total));
            has_portion = true;
        }
        steps.emplace_back(sp);
    }
    std::reverse(steps.begin(), steps.end());

    {
        auto st = this->fp_scripts.writeAccess();

        st->sps_steps = std::move(steps);
        st->sps_request_id
            = st->sps_steps.empty() ? std::string() : this->fp_request_id;
        // Rounded down, and less than all of it while it's going on.
        st->sps_portion = has_portion
            ? std::make_optional(portion_t{static_cast<uint8_t>(
                  std::min(99.0, inner * 100.0))})
            : std::nullopt;
        if (steps_changed) {
            st->sps_version += 1;
        }
    }
    // A script's steps are published at once, unlike lnav's own work: only a
    // script that wants its progress seen reports any, and how a client shows
    // a step that is soon over is up to it.
    if (steps_changed && this->fp_on_change) {
        this->fp_on_change();
    }
}

void
foreground_progress::note_failure()
{
    this->fp_failed_steps = this->get_scripts().sps_steps;
}

std::vector<script_progress>
foreground_progress::failed_steps() const
{
    return this->fp_failed_steps;
}

foreground_progress::script_scope::script_scope(std::string source)
{
    auto& fp = instance();

    fp.fp_frames.emplace_back();
    fp.fp_frames.back().sf_progress.sp_source = std::move(source);
}

foreground_progress::script_scope::~script_scope()
{
    auto& fp = instance();

    const auto reported = fp.fp_frames.back().sf_reported;
    fp.fp_frames.pop_back();
    fp.refresh_scripts(reported);
}

foreground_progress::request_scope::request_scope(std::string request_id)
    : rs_prev(std::exchange(instance().fp_request_id, std::move(request_id)))
{
    instance().fp_failed_steps.clear();
}

foreground_progress::request_scope::~request_scope()
{
    instance().fp_request_id = std::move(this->rs_prev);
}

}  // namespace lnav
