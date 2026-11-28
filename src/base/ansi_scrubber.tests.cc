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


#include <string>

#include "ansi_scrubber.hh"

#include "doctest/doctest.h"

namespace {

std::string
erase(std::string str, ansi_erasures* erasures = nullptr)
{
    str.resize(erase_ansi_escapes(
        string_fragment::from_bytes(str.data(), str.size()), erasures));
    return str;
}

}  // namespace

TEST_CASE("erase_ansi_escapes")
{
    CHECK(erase("plain") == "plain");
    CHECK(erase("a\x1b[1mb\x1b[0mc") == "abc");
    CHECK(erase("\x1b]8;;http://x\x1b\\link\x1b]8;;\x1b\\") == "link");
    CHECK(erase("x_\bab\bby") == "xaby");
    CHECK(erase("a\x16\x16z") == "az");
}

TEST_CASE("erase_ansi_escapes NULs")
{
    // The text before a NUL is kept, with or without an escape before it.
    CHECK(erase(std::string("abc\0def", 7)) == "abc def");
    CHECK(erase(std::string("\x1b[1mab\0cd", 9)) == "ab cd");
    CHECK(erase(std::string("ab\0\0cd\x1b[0me", 11)) == "ab  cde");
}

TEST_CASE("ansi_erasures map")
{
    ansi_erasures erasures;
    // "ab" ESC[1m "cd" ESC[0m "é"
    const auto out = erase("ab\x1b[1mcd\x1b[0m\xc3\xa9", &erasures);
    CHECK(out == "abcd\xc3\xa9");

    CHECK(erasures.map(0) == 0);
    CHECK(erasures.map(2) == 2);
    // Inside the first escape.
    CHECK(erasures.map(4) == 2);
    CHECK(erasures.map(6) == 2);
    CHECK(erasures.map(8) == 4);
    CHECK(erasures.map(12) == 4);
    CHECK(erasures.map(14) == 6);

    string_attrs_t sa;
    sa.emplace_back(line_range{6, 8}, SA_BODY.value());
    sa.emplace_back(line_range{12, -1}, SA_BODY.value());
    erasures.map(sa);
    CHECK(sa[0].sa_range == line_range{2, 4});
    CHECK(sa[1].sa_range == line_range{4, -1});
}

TEST_CASE("ansi_erasures map replacements")
{
    ansi_erasures erasures;
    const auto out = erase(std::string("a\0b_\bcd", 7), &erasures);
    CHECK(out == "a bcd");

    // The NUL is replaced by one byte, so it doesn't move anything.
    CHECK(erasures.map(1) == 1);
    CHECK(erasures.map(2) == 2);
    // The overstrike at [3, 6) became "c" at 3.
    CHECK(erasures.map(3) == 3);
    CHECK(erasures.map(5) == 4);
    CHECK(erasures.map(6) == 4);
    CHECK(erasures.map(7) == 5);
}
