/**
 * Copyright (c) 2007-2012, Timothy Stack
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
 * @file grep_proc.hh
 */

#ifndef grep_proc_hh
#define grep_proc_hh

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>
#include <stdio.h>
#include <sys/types.h>
#include <unistd.h>

#include "base/auto_fd.hh"
#include "base/auto_pid.hh"
#include "base/lnav_log.hh"
#include "line_buffer.hh"
#include "mapbox/variant.hpp"
#include "pcrepp/pcre2pp.hh"
#include "pollable.hh"

template<typename LineType>
class grep_proc;

/**
 * The maximum number of patterns a single grep_proc can search for at once.
 * Each pattern occupies a slot and is identified by its bit in a
 * grep_pattern_mask_t.
 */
constexpr size_t GREP_MAX_PATTERNS = 32;

/**
 * A bitmask over the pattern slots of a grep_proc.  Requests carry a mask of
 * the patterns they should be matched against and matches report the mask of
 * the patterns that hit, so that a single pass over the source can service
 * several searches at once.
 */
using grep_pattern_mask_t = uint32_t;

static_assert(GREP_MAX_PATTERNS
              <= sizeof(grep_pattern_mask_t) * 8);

/** @return The mask bit for the pattern in the given slot. */
constexpr grep_pattern_mask_t
grep_pattern_bit(size_t slot)
{
    return static_cast<grep_pattern_mask_t>(1) << slot;
}

/**
 * Data source for lines to be searched using a grep_proc.
 */
template<typename LineType>
class grep_proc_source {
public:
    virtual ~grep_proc_source() = default;

    virtual void register_proc(grep_proc<LineType>* proc)
    {
        this->gps_proc = proc;
    }

    /**
     * Get the value for a particular line in the source.
     *
     * @param line The line to retrieve.
     * @param value_out The destination for the line value.
     */
    virtual std::optional<line_info> grep_value_for_line(LineType line,
                                                         std::string& value_out)
        = 0;

    /**
     * @return The first line to search for the request that is starting.  A
     * source that does not step through the lines one at a time uses this to
     * begin its own walk.
     */
    virtual LineType grep_initial_line(LineType start) { return start; }

    virtual void grep_next_line(LineType& line) { line = line + LineType(1); }

    grep_proc<LineType>* gps_proc;
};

/**
 * Delegate interface for control messages from the grep_proc.
 */
class grep_proc_control {
public:
    virtual ~grep_proc_control() = default;

    /** @param msg The error encountered while attempting the grep. */
    virtual void grep_error(const std::string& msg) {}
};

/**
 * Sink for matches produced by a grep_proc instance.
 */
template<typename LineType>
class grep_proc_sink {
public:
    virtual ~grep_proc_sink() = default;

    virtual void grep_quiesce() {}

    /**
     * Called when results previously recorded for these patterns in
     * [start, stop) are about to be replaced.  This is separate from
     * grep_begin() because a pattern can be folded into a request that is
     * already queued, which adds no run of its own to wait on.
     */
    virtual void grep_reset(grep_proc<LineType>& gp,
                            LineType start,
                            LineType stop,
                            grep_pattern_mask_t patterns)
    {
    }

    /**
     * Called at the start of a new grep run.  Balanced by a grep_end().
     *
     * @param patterns The patterns that this run will match against.  Any
     * results previously recorded for these patterns in [start, stop) are
     * about to be replaced.
     */
    virtual void grep_begin(grep_proc<LineType>& gp,
                            LineType start,
                            LineType stop,
                            grep_pattern_mask_t patterns)
    {
    }

    /** Called periodically between grep_begin and grep_end. */
    virtual void grep_end_batch(grep_proc<LineType>& gp) {}

    /** Called at the end of a grep run. */
    virtual void grep_end(grep_proc<LineType>& gp) {}

    /**
     * Called when a match is found on 'line'.
     *
     * @param line The line number that matched.
     * @param patterns The patterns that matched the line.
     */
    virtual void grep_match(grep_proc<LineType>& gp,
                            LineType line,
                            grep_pattern_mask_t patterns)
        = 0;
};

/**
 * "Grep" that runs in a separate process so it doesn't stall user-interaction.
 * This class manages the child process and any interactions between the parent
 * and child.  The source data to be matched comes from the grep_proc_source
 * delegate and the results are sent to the grep_proc_sink delegate in the
 * parent process.
 *
 * Note: The "grep" executable is not actually used, instead we use the pcre(3)
 * library directly.
 */
template<typename LineType>
class grep_proc : public pollable {
public:
    class error : public std::exception {
    public:
        error(int err) : e_err(err) {};

        int e_err;
    };

    /**
     * Construct a grep_proc object.  You must call the start() method
     * to fork off the child process and begin processing.
     *
     * @param code The pcre code to run over the lines of input.  It is
     * installed in slot zero; use set_pattern() to add more.
     * @param gps The source of the data to match.
     */
    grep_proc(std::shared_ptr<lnav::pcre2pp::code> code,
              grep_proc_source<LineType>& gps,
              std::shared_ptr<pollable_supervisor> ps);

    grep_proc(std::shared_ptr<pollable_supervisor>);

    grep_proc(const grep_proc&) = delete;
    grep_proc& operator=(const grep_proc&) = delete;

    using injectable = grep_proc(std::shared_ptr<pollable_supervisor>);

    ~grep_proc() override;

    /** @param gpd The sink to send results to. */
    void set_sink(grep_proc_sink<LineType>* gpd) { this->gp_sink = gpd; }

    /**
     * Install a pattern in the given slot.  Slots are allocated by the owner
     * of this object.  The pattern set is captured by the child processes when
     * start() is called, so a change only takes effect on the next run.
     *
     * @return The mask bit for the slot.
     */
    grep_pattern_mask_t set_pattern(size_t slot,
                                    std::shared_ptr<lnav::pcre2pp::code> code)
    {
        require(slot < GREP_MAX_PATTERNS);

        this->gp_patterns[slot] = std::move(code);
        return grep_pattern_bit(slot);
    }

    /** Remove the pattern in the given slot, if any. */
    void clear_pattern(size_t slot)
    {
        require(slot < GREP_MAX_PATTERNS);

        this->gp_patterns[slot] = nullptr;
    }

    /** @return The pattern in the given slot, or nullptr. */
    const std::shared_ptr<lnav::pcre2pp::code>& get_pattern(size_t slot) const
    {
        require(slot < GREP_MAX_PATTERNS);

        return this->gp_patterns[slot];
    }

    /** @return The mask of every slot that currently holds a pattern. */
    grep_pattern_mask_t all_patterns_mask() const
    {
        grep_pattern_mask_t retval = 0;

        for (size_t slot = 0; slot < GREP_MAX_PATTERNS; slot++) {
            if (this->gp_patterns[slot] != nullptr) {
                retval |= grep_pattern_bit(slot);
            }
        }

        return retval;
    }

    /**
     * Drop any pending work for the given patterns.  Requests that cover other
     * patterns are re-queued with the remaining bits.
     *
     * Note that the children are killed outright, so work that has already been
     * dispatched for the surviving patterns is lost and must be queued again by
     * the caller.
     */
    grep_proc& invalidate(grep_pattern_mask_t patterns);

    grep_proc& invalidate() { return this->invalidate(~0U); }

    /** @param gpc The control to send results to. */
    void set_control(grep_proc_control* gpc) { this->gp_control = gpc; }

    /** @return The sink to send results to. */
    grep_proc_sink<LineType>* get_sink() { return this->gp_sink; }

    struct request_t {
        /**
         * Identifies the request for as long as any of its work is left, even
         * if a child is killed and the work is queued again.  The IDs only go
         * up and come from one counter for every grep_proc, so everything
         * queued up to some point has an ID at or below the highest one seen
         * then.
         */
        uint64_t r_id;
        LineType r_start;
        LineType r_stop;
        grep_pattern_mask_t r_patterns;
        /**
         * How many of the lines from r_start on have been searched, with the
         * sink having been told of every match in them.
         */
        LineType r_searched{0};
        /** The child has reported everything there was to find. */
        bool r_finished{false};
    };

    /**
     * @return The requests for any of the given patterns that are waiting for
     * a child or being worked on by one.
     */
    std::vector<request_t> unfinished_requests(
        grep_pattern_mask_t patterns) const;

    /**
     * @return How many requests for the pattern in the given slot have been
     * searched to their end.  This only goes up.
     */
    uint64_t finished_request_count(size_t slot) const
    {
        require(slot < GREP_MAX_PATTERNS);

        return this->gp_finished_counts[slot];
    }

    /**
     * Queue a request to search the input between the given line numbers.
     *
     * @param start The line number to start the search at, or -1 to carry on
     * from wherever the search got to.
     * @param stop The line number to stop before.  The scan also stops early
     * if the source runs out of lines, so a caller that does not know how much
     * there is to search can pass a line number beyond the end.
     * @param patterns The patterns to match against in this range.  Defaults
     * to every pattern that is currently installed.
     */
    grep_proc& queue_request(LineType start,
                             LineType stop,
                             std::optional<grep_pattern_mask_t> patterns
                             = std::nullopt);

    /**
     * Start the search requests that have been queued up with queue_request.
     */
    void start();

    void update_poll_set(std::vector<struct pollfd>& pollfds) override;

    /**
     * Check the fd_set to see if there is any new data to be processed.
     *
     * @param ready_rfds The set of ready-to-read file descriptors.
     */
    void check_poll_set(const std::vector<struct pollfd>& pollfds) override;

    bool children_active() const { return !this->gp_children.empty(); }

    /** Check the invariants for this object. */
    bool invariant()
    {
        for (const auto& req : this->gp_queue) {
            // A request with nothing to search for is dropped rather than
            // queued, so that the sink is not left waiting on a run that has
            // no work to do.
            require(req.r_patterns != 0);
        }

        return true;
    }

    struct child_state {
        auto_pid<process_state::running> cs_child;
        auto_fd cs_err_pipe;
        line_buffer cs_line_buffer;
        file_range cs_pipe_range;
        std::chrono::steady_clock::time_point cs_start_time;
        /**
         * The requests in gp_dispatched that this child works through, in
         * order, and which of them it is on.
         */
        std::vector<size_t> cs_requests;
        size_t cs_current_request{0};

        explicit child_state(auto_pid<process_state::running> child)
            : cs_child(std::move(child)),
              cs_start_time(std::chrono::steady_clock::now())
        {
        }

        /** @return The time since this child was forked. */
        std::chrono::milliseconds runtime() const
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - this->cs_start_time);
        }
    };

protected:
    /**
     * Find a queued request that already covers [start, stop), so that
     * patterns can be added to it instead of queueing a run of its own.
     */
    request_t* find_queued_cover(LineType start, LineType stop);

    /**
     * Dispatch a line received from the child, which is either a batch of
     * matches or a marker saying how far it got.
     */
    void dispatch_line(child_state& cs, const string_fragment& line);

    /** Handle a marker for the request that the child is working on. */
    void dispatch_progress(child_state& cs, const string_fragment& line);

    /**
     * Free any resources used by the object and make sure the child has been
     * terminated.
     */
    void cleanup();

    void child_loop();

    virtual void child_init() {};

    virtual void child_batch() { fflush(stdout); }

    virtual void child_term() { fflush(stdout); }

    /** The patterns to match, indexed by slot. */
    std::array<std::shared_ptr<lnav::pcre2pp::code>, GREP_MAX_PATTERNS>
        gp_patterns;
    std::array<uint64_t, GREP_MAX_PATTERNS> gp_finished_counts{};
    grep_proc_source<LineType>& gp_source; /*< The data source delegate. */

    std::vector<std::unique_ptr<child_state>> gp_children;
    size_t gp_child_queue_size{0};

    /** The queue of search requests. */
    std::deque<request_t> gp_queue;
    /**
     * The requests handed to the current set of children.  Retained so that
     * invalidate() can re-queue the work for any patterns that it is not
     * cancelling.
     */
    std::deque<request_t> gp_dispatched;
    grep_proc_sink<LineType>* gp_sink{nullptr}; /*< The sink delegate. */
    grep_proc_control* gp_control{nullptr}; /*< The control delegate. */
};

#endif
