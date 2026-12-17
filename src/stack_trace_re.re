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

#include "config.h"

#include <array>
#include <cstring>

#include "stack_trace.hh"

namespace lnav::stack_trace {

std::string
frame_view::path() const
{
    std::string retval;
    this->append_path(retval);
    return retval;
}

void
frame_view::append_path(std::string& out) const
{
    if (this->fv_package) {
        for (auto ch : this->fv_package.value()) {
            out.push_back(ch == '.' ? '/' : ch);
        }
    }
    out.append(this->fv_file.data(), this->fv_file.length());
}

std::optional<format_t>
format_for_language(string_fragment id)
{
    static constexpr std::pair<string_fragment, format_t> formats[] = {
        {"c"_frag, format_t::cxx},
        {"cpp"_frag, format_t::cxx},
        {"csharp"_frag, format_t::dotnet},
        {"fsharp"_frag, format_t::dotnet},
        {"go"_frag, format_t::go},
        {"java"_frag, format_t::java},
        {"javascript"_frag, format_t::node},
        {"kotlin"_frag, format_t::java},
        {"php"_frag, format_t::php},
        {"python"_frag, format_t::python},
        {"ruby"_frag, format_t::ruby},
        {"rust"_frag, format_t::rust},
        {"typescript"_frag, format_t::node},
        {"vb"_frag, format_t::dotnet},
    };
    for (const auto& [name, format] : formats) {
        if (name == id) {
            return format;
        }
    }
    return std::nullopt;
}

// memchr() would miss a frame after an embedded NUL. Check for both
// delimiters a word at a time, starting where the anchored match failed.
static const char*
skip_line(const char* cursor, const char* limit)
{
    constexpr uint64_t ones = 0x0101010101010101ULL;
    constexpr uint64_t highs = 0x8080808080808080ULL;
    // As in string_fragment::column_width(). Subtraction can borrow into
    // the next byte, but the first set high bit always identifies a zero.
    auto zero_bytes = [](uint64_t word) {
        return (word - ones) & ~word & highs;
    };
    while (limit - cursor >= 8) {
        uint64_t word;
        std::memcpy(&word, cursor, sizeof(word));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        word = __builtin_bswap64(word);
#endif
        const auto ends = zero_bytes(word) | zero_bytes(word ^ (ones * '\n'));
        if (ends != 0) {
            return cursor + __builtin_ctzll(ends) / 8 + 1;
        }
        cursor += sizeof(word);
    }
    while (cursor < limit) {
        const auto ch = *cursor++;
        if (ch == '\n' || ch == '\0') {
            break;
        }
    }
    return cursor;
}

static constexpr bool
is_letter(char ch)
{
    return ('a' <= ch && ch <= 'z') || ('A' <= ch && ch <= 'Z');
}

// The bytes find_marker stops on: the least common byte in each marker and
// the line delimiters.
static constexpr auto MARKER_BYTES = [] {
    std::array<bool, 256> retval{};
    for (const unsigned char ch : {'\0', '\n', 'k', '/', ':', '#'}) {
        retval[ch] = true;
    }
    return retval;
}();

void
for_each_frame(format_set formats,
               string_fragment text,
               const std::function<void(const frame_view&)>& callback)
{
    if (text.empty()) {
        return;
    }
    const char* cursor = text.data();
    const char* limit = cursor + text.length();
    const char *file, *file_end, *line, *line_end, *col, *col_end;
    const char *pkg, *name, *name_end;
/*!stags:re2c format = '    const char *@@;\n'; */

    // Retain the offsets in the original string for links in the LOG view.
    auto slice = [&](const char* first, const char* last) {
        return text.sub_range(first - text.data(), last - text.data());
    };
    auto emit = [&](format_t format) {
        if (!formats.empty() && !formats.is_set(format)) {
            return;
        }
        frame_view frame{slice(file, file_end), slice(line, line_end)};
        if (col != nullptr) {
            frame.fv_column = slice(col, col_end);
        }
        if (pkg != nullptr) {
            frame.fv_package = slice(pkg, name);
        }
        if (name != nullptr) {
            frame.fv_function = slice(name, name_end);
        }
        callback(frame);
    };

    // Only these formats can begin after a message prefix. When none
    // are enabled, a failed match rules out the rest of the line.
    const auto inline_formats = format_set{
        format_t::php, format_t::ruby, format_t::rust};
    const auto find_inline
        = formats.empty() || formats.intersects(inline_formats);
    const auto enabled = [&formats](format_t format) {
        return formats.empty() || formats.is_set(format);
    };
    enum class marker_t { rust, ruby, php_frame, php_error };
    const char* line_start;
    const char* backup;
    const char* resume;
    marker_t marker;
    while (cursor < limit) {
        col = pkg = name = nullptr;
        line_start = cursor;
/*!re2c
            // Tokens use ASCII delimiters. Preserve arbitrary path bytes,
            // including invalid or incomplete UTF-8 in the input buffer.
            re2c:encoding:utf8 = 0;
            re2c:tags = 1;
            // Only the fallback can require backtracking. It skips to the
            // next line or restarts this one, so there's no need to rewind.
            re2c:define:YYBACKUP = "// No backup needed.";
            re2c:define:YYRESTORE = "// No rewind on rejection.";
            re2c:yyfill:enable = 0;
            re2c:api = custom;
            re2c:api:style = free-form;
            re2c:define:YYCTYPE = "unsigned char";
            re2c:define:YYPEEK = "cursor < limit ? static_cast<unsigned char>(*cursor) : 0";
            re2c:define:YYSKIP = "++cursor;";
            re2c:define:YYSTAGP = "@@ = cursor;";
            re2c:define:YYSTAGN = "@@ = nullptr;";
            re2c:define:YYSHIFTSTAG = "@@{tag} += @@{shift};";

            h = [ \t];
            word = [^\x00 \t\r\n];
            rest = [^\x00\r\n];
            path = [^\x00 \t\r\n:()];
            drive = [a-zA-Z] ":";
            number = [0-9]+;
            lineno = @line number @line_end;
            column = ":" @col number @col_end;
            at = h+ "at ";
            ident = [a-zA-Z0-9_$];

            body = [^\x00\n];
            tail = body* "\n"?;

            at h* ([^\x00 \t\r\n/(]* "/")*
                @pkg ([a-z_] [a-zA-Z0-9_]* ".")*
                @name ident+ "." (ident | [<>])+ @name_end
                "(" @file [^\x00\r\n:()]+ @file_end ":" lineno ")" tail {
                emit(format_t::java);
                continue;
            }
            h* "File \"" @file [^\x00\r\n"]+ @file_end
                "\", line " lineno (", in " @name word+ @name_end)? tail {
                emit(format_t::python);
                continue;
            }
            h+ @file drive? "/" word+ ".go" @file_end
                ":" lineno tail {
                emit(format_t::go);
                continue;
            }
            at @file drive? path+ ".rs" @file_end
                ":" lineno column? tail {
                emit(format_t::rust);
                continue;
            }
            at (rest+ " (")? "file://"?
                @file drive? path+ "." [cm]? [jt] "s" "x"? @file_end
                ":" lineno column ")"? tail {
                emit(format_t::node);
                continue;
            }
            // The slash before a drive letter in a URL isn't in the path.
            at (rest+ " (")? "file:///"
                @file drive path+ "." [cm]? [jt] "s" "x"? @file_end
                ":" lineno column ")"? tail {
                emit(format_t::node);
                continue;
            }
            at rest+ " in " @file rest+ "."
                ("cs" | "fs" | "vb") @file_end ":line " lineno tail {
                emit(format_t::dotnet);
                continue;
            }
            h* "#" number h rest* h @file drive? path+ "."
                ("c" | "cc" | "cpp" | "cxx" | "h" | "hh" | "hpp" | "hxx"
                 | "m" | "mm")
                @file_end ":" lineno column? tail {
                emit(format_t::cxx);
                continue;
            }

            [\x00\n] { continue; }
            * {
                if (!find_inline) {
                    cursor = skip_line(cursor, limit);
                    continue;
                }
                cursor = line_start;
                goto find_marker;
            }
        */

    find_marker:
        // Stop on the least common byte of each marker, then check around it.
        while (cursor < limit
               && !MARKER_BYTES[static_cast<unsigned char>(*cursor)])
        {
            ++cursor;
        }
        if (cursor >= limit) {
            break;
        }
        switch (*cursor++) {
            case '\0':
            case '\n':
                continue;
            case 'k':
                if (cursor - line_start >= 6 && limit - cursor >= 6
                    && std::memcmp(cursor - 6, "panick", 6) == 0
                    && std::memcmp(cursor, "ed at ", 6) == 0)
                {
                    cursor += 6;
                    marker = marker_t::rust;
                    goto found;
                }
                goto find_marker;
            case '/':
                if (cursor - line_start >= 5
                    && std::memcmp(cursor - 5, " in ", 4) == 0)
                {
                    marker = marker_t::php_error;
                    goto found;
                }
                goto find_marker;
            case ':':
                if (cursor - line_start >= 4
                    && std::memcmp(cursor - 4, ".rb", 3) == 0)
                {
                    marker = marker_t::ruby;
                    goto found;
                }
                // A drive letter, the only other way a path can start.
                if (cursor - line_start >= 6
                    && std::memcmp(cursor - 6, " in ", 4) == 0
                    && is_letter(cursor[-2]))
                {
                    marker = marker_t::php_error;
                    goto found;
                }
                goto find_marker;
            default: {
                const char* p = cursor;
                while (p < limit && *p >= '0' && *p <= '9') {
                    ++p;
                }
                if (p > cursor && p < limit && *p == ' ') {
                    cursor = p + 1;
                    marker = marker_t::php_frame;
                    goto found;
                }
                goto find_marker;
            }
        }

    found:
        resume = cursor;
        switch (marker) {
            case marker_t::rust:
                if (!enabled(format_t::rust)) {
                    goto find_marker;
                }
/*!re2c
                // These can stop partway through an optional column.
                re2c:define:YYBACKUP = "backup = cursor;";
                re2c:define:YYRESTORE = "cursor = backup;";

                ("'" rest* "', ")? @file drive? path+ ".rs" @file_end
                    ":" lineno column? {
                    emit(format_t::rust);
                    cursor = skip_line(line_end, limit);
                    continue;
                }
                * { cursor = resume; goto find_marker; }
            */
            case marker_t::php_error:
                if (!enabled(format_t::php)) {
                    goto find_marker;
                }
                // Back up over the slash or drive letter.
                cursor -= cursor[-1] == ':' ? 2 : 1;
/*!re2c
                @file (drive [/\\] | "/") word+ ".php" @file_end
                    (" on line " | ":") lineno {
                    emit(format_t::php);
                    cursor = skip_line(line_end, limit);
                    continue;
                }
                * { cursor = resume; goto find_marker; }
            */
            case marker_t::php_frame:
                if (!enabled(format_t::php)) {
                    goto find_marker;
                }
/*!re2c
                @file [^\x00 \t\r\n()]+ ".php" @file_end "(" lineno ")" {
                    emit(format_t::php);
                    cursor = skip_line(line_end, limit);
                    continue;
                }
                * { cursor = resume; goto find_marker; }
            */
            case marker_t::ruby: {
                if (!enabled(format_t::ruby)) {
                    goto find_marker;
                }
                file_end = cursor - 1;
                file = file_end - 3;
                while (file > line_start && file[-1] != ' ' && file[-1] != '\t'
                       && file[-1] != '\r' && file[-1] != ':')
                {
                    file -= 1;
                }
                if (file == file_end - 3) {
                    goto find_marker;
                }
                if (file - line_start >= 2 && file[-1] == ':'
                    && is_letter(file[-2]) && (*file == '/' || *file == '\\')
                    && (file - line_start == 2 || !is_letter(file[-3])))
                {
                    file -= 2;
                }
/*!re2c
                lineno ":in" [a-zA-Z0-9_] { cursor = resume; goto find_marker; }
                lineno ":in" {
                    emit(format_t::ruby);
                    cursor = skip_line(line_end, limit);
                    continue;
                }
                * { cursor = resume; goto find_marker; }
            */
            }
        }
    }
}

}  // namespace lnav::stack_trace
