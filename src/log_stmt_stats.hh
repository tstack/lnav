/**
 * Copyright (c) 2026, Timothy Stack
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

#ifndef lnav_log_stmt_stats_hh
#define lnav_log_stmt_stats_hh

#include <chrono>
#include <memory>

#include "base/intern_string.hh"

struct sqlite3;
struct sqlite3_context;

namespace lnav::stmt_stats {

/**
 * Maps more of the loaded messages to the log statements that produced them,
 * and finds the stack frames in their traces, until the deadline.  Nothing is
 * done until something needs the map: a query of log_stmt_stats,
 * log_stack_frames, log_stack_frame_rows(), a statement fingerprint, or a
 * logline table.  Users who don't ask for any of those don't pay for
 * the matching.
 *
 * @return True if there is more mapping to do.
 */
bool step(std::chrono::steady_clock::time_point deadline);

/**
 * For headless mode, which has no main loop to call step(): when a file has
 * messages without levels of their own, waits for log2src's scan and maps
 * them now, so they get the levels of their statements.
 *
 * @return True if the levels of lines in the log view changed, so the view
 *   has to be refiltered.
 */
bool map_levels_headless();

/**
 * Creates the log_stack_frame_rows() table-valued function: the LOG view rows
 * of the messages with a stack frame in a source file, from the same map.
 */
int register_frame_rows(sqlite3* db);

/**
 * Creates the log_stmt_schema_rows() table-valued function: the LOG view rows
 * of a log statement's messages, numbered, from the same map.
 */
int register_schema_rows(sqlite3* db);

struct fingerprints;

/**
 * Each ID table cursor pins the map generation on first use of its
 * stmt_fingerprint column.  Only the requested grouping is computed.
 * An invalid fragment means the group has no mapped statements.
 */
class fingerprint_lookup {
public:
    /**
     * Whether the column can't be read without leaving messages out and the
     * request would rather fail (lnav::fail_when_busy()), which is then the
     * column's result.
     */
    bool is_busy(sqlite3_context* ctx) const;

    string_fragment for_opid(const string_key& opid);
    string_fragment for_thread(const string_key& thread);
    string_fragment for_thread_opid(const string_key& thread,
                                    const string_key& opid);

private:
    std::shared_ptr<const fingerprints> fl_snapshot;
};

}  // namespace lnav::stmt_stats

#endif
