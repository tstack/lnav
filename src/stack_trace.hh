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

#ifndef lnav_stack_trace_hh
#define lnav_stack_trace_hh

#include <functional>
#include <optional>
#include <string>

#include "base/enum_util.hh"
#include "base/intern_string.hh"

namespace lnav::stack_trace {

enum class format_t {
    cxx,
    dotnet,
    go,
    java,
    node,
    php,
    python,
    ruby,
    rust,
};

using format_set = lnav::enums::bitset<format_t>;

std::optional<format_t> format_for_language(string_fragment id);

/** The fragments borrow their storage from the scanned text. */
struct frame_view {
    string_fragment fv_file;
    string_fragment fv_line;
    std::optional<string_fragment> fv_column;
    std::optional<string_fragment> fv_package;
    /** The function the frame is in, as the trace names it. */
    std::optional<string_fragment> fv_function;

    /** The frame's file, with its package prepended as directories. */
    std::string path() const;

    /** Appends path() to [out]. */
    void append_path(std::string& out) const;
};

/**
 * Scan a message or decoded JSON value for one frame per line.
 * An empty set enables all formats.
 */
void for_each_frame(format_set formats,
                    string_fragment text,
                    const std::function<void(const frame_view&)>& callback);

}  // namespace lnav::stack_trace

#endif
