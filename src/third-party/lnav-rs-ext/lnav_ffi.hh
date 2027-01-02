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

#include <cstddef>
#include <optional>

#include "ArenaAlloc/arenaalloc.h"
#include "base/intern_string.hh"
#include "rust/cxx.h"

// The Rust side mirrors string_fragment as arena::StringFragment.
static_assert(sizeof(string_fragment)
              == sizeof(const char*) + 2 * sizeof(int32_t));
static_assert(offsetof(string_fragment, sf_string) == 0);
static_assert(offsetof(string_fragment, sf_begin) == sizeof(const char*));
static_assert(offsetof(string_fragment, sf_end)
              == sizeof(const char*) + sizeof(int32_t));

namespace lnav_rs_ext {

using char_arena = ArenaAlloc::Alloc<char>;

inline string_fragment
arena_copy(char_arena& arena, ::rust::Str s)
{
    return string_fragment::from_bytes(s.data(), s.size()).to_owned(arena);
}

/** A view of [sf]; an invalid fragment is empty.  Throws if not UTF-8. */
inline ::rust::Str
to_rust_str(const string_fragment& sf)
{
    if (!sf.is_valid()) {
        return {};
    }
    return {sf.data(), (size_t) sf.length()};
}

/** A view of [sf]; nullopt is empty. */
inline ::rust::Str
to_rust_str(const std::optional<string_fragment>& sf)
{
    return sf ? to_rust_str(*sf) : ::rust::Str{};
}

struct ExecResult;
struct PollInput;
struct ViewStates;
struct ScriptVar;
struct PollResult;
enum class LnavLogLevel : std::uint8_t;

::rust::String version_info();

::rust::u64 steady_clock_now();

ExecResult execute_external_command(::rust::String,
                                    ::rust::String,
                                    ::rust::String hdrs,
                                    ::rust::Vec<ScriptVar> vars);

/**
 * Cancels the external-access request with the given X-Lnav-Request-Id, and
 * says what it was doing: "running", "queued", or "unknown".
 */
::rust::String cancel_external_command(::rust::String id);

void get_static_file(::rust::Str path, ::rust::Vec<::std::uint8_t>& dst);

PollResult longpoll(const PollInput& vs);

void notify_pollers();

void notify_completion();

LnavLogLevel get_lnav_log_level();

void
log_msg(LnavLogLevel level, ::rust::Str file, uint32_t line, ::rust::Str msg);

}  // namespace lnav_rs_ext
