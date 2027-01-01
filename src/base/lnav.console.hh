/**
 * Copyright (c) 2022, Timothy Stack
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

#ifndef lnav_console_hh
#define lnav_console_hh

#include <set>
#include <vector>

#include "base/attr_line.hh"
#include "base/error_type.hh"
#include "base/file_range.hh"

namespace lnav::console {

bool only_process_attached_to_win32_console();

void get_command_line_args(int* argc, char*** argv);

void println(FILE* file, const attr_line_t& al);

namespace detail {

/**
 * Resolve an attribute range to byte offsets into str.  Rendering to a
 * terminal works in bytes, so a range that was measured in code points has to
 * be converted first.  An open-ended (-1) end is passed through.
 */
line_range to_byte_range(const std::string& str, const line_range& lr);

}  // namespace detail

struct snippet {
    static snippet from_content_with_offset(intern_string_t src,
                                            const attr_line_t& content,
                                            size_t offset,
                                            const std::string& errmsg);

    static snippet from(intern_string_t src, const attr_line_t& content)
    {
        snippet retval;

        retval.s_location.sl_source = src;
        retval.s_content = content;
        return retval;
    }

    static snippet from(source_location loc, const attr_line_t& content)
    {
        snippet retval;

        retval.s_location = loc;
        retval.s_content = content;
        return retval;
    }

    snippet& with_line(int32_t line)
    {
        this->s_location.sl_line_number = line;
        return *this;
    }

    source_location s_location;
    attr_line_t s_content;
};

struct user_message {
    enum class level {
        raw,
        ok,
        info,
        warning,
        error,
        fatal,
    };

    /** The name of a level, as used in JSON. */
    static string_fragment level_name(level lvl);

    static user_message raw(const attr_line_t& al);

    static user_message fatal(const attr_line_t& al);

    static user_message error(const attr_line_t& al);

    static user_message warning(const attr_line_t& al);

    static user_message info(const attr_line_t& al);

    static user_message ok(const attr_line_t& al);

    user_message() = default;
    user_message(user_message&&) = default;
    user_message(const user_message&) = default;

    user_message& operator=(user_message&&) = default;
    user_message& operator=(const user_message&) = default;

    user_message& with_reason(const attr_line_t& al)
    {
        this->um_reason = al;
        this->um_reason.rtrim();
        return *this;
    }

    user_message& with_reason(const user_message& um)
    {
        // A message that wraps another is the same kind of error, unless it
        // says otherwise.
        if (this->um_error_type == nullptr) {
            this->um_error_type = um.um_error_type;
        }
        return this->with_reason(um.to_attr_line(render_flags::none));
    }

    /** Marks the message as being of the given kind of error. */
    user_message& with_error_type(const error_type_t& et)
    {
        this->um_error_type = &et;
        return *this;
    }

    user_message& with_errno_reason()
    {
        this->um_reason = lnav::from_errno().message();
        return *this;
    }

    user_message& with_snippet(const snippet& sn)
    {
        this->um_snippets.emplace_back(sn);
        return *this;
    }

    template<typename C>
    user_message& with_context_snippets(C snippets)
    {
        this->um_snippets.insert(this->um_snippets.begin(),
                                 std::make_move_iterator(std::begin(snippets)),
                                 std::make_move_iterator(std::end(snippets)));
        return *this;
    }

    user_message& remove_internal_snippets();

    template<typename C>
    user_message& with_snippets(C snippets)
    {
        this->um_snippets.insert(this->um_snippets.end(),
                                 std::make_move_iterator(std::begin(snippets)),
                                 std::make_move_iterator(std::end(snippets)));
        return *this;
    }

    user_message& with_note(const attr_line_t& al)
    {
        if (!al.blank()) {
            this->um_notes.emplace_back(al);
        }

        return *this;
    }

    user_message& with_help(const attr_line_t& al)
    {
        if (al.blank()) {
            this->um_help.clear();
        } else {
            this->um_help = al;
            this->um_help.rtrim();
        }

        return *this;
    }

    enum class render_flags {
        none,
        prefix,
    };

    attr_line_t to_attr_line(render_flags flags = render_flags::prefix) const;

    user_message move() & { return std::move(*this); }
    user_message move() && { return std::move(*this); }

    level um_level{level::ok};
    attr_line_t um_message;
    std::vector<snippet> um_snippets;
    attr_line_t um_reason;
    std::vector<attr_line_t> um_notes;
    attr_line_t um_help;
    /** The kind of error, or nullptr if it was not marked with one. */
    const error_type_t* um_error_type{nullptr};
    /**
     * Whether what the script was doing was already noted for this error (see
     * exec_context::note_failure()), so the commands that ran the one that
     * failed leave it alone as they pass the error on.
     */
    bool um_failure_noted{false};
};

void print(FILE* file, const user_message& um);

}  // namespace lnav::console

#endif
