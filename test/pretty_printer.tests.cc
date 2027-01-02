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

#include <string>

#include "config.h"

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "data_scanner.hh"
#include "doctest/doctest.h"
#include "pretty_printer.hh"

TEST_CASE("plain text parentheses")
{
    const std::string INPUT = "this is a test (' ',' ') and another test";

    data_scanner ds(INPUT);
    string_attrs_t sa;
    attr_line_t al;

    auto pp = pretty_printer(&ds, sa);
    pp.append_to(al);

    CHECK(al.get_string() == INPUT);
}

TEST_CASE("grep input")
{
    const std::string INPUT
        = R"(docs/schemas/config-v1.schema.json:                background-color: {
docs/schemas/config-v1.schema.json:                    title: /background-color,)";

    data_scanner ds(INPUT);
    string_attrs_t sa;
    attr_line_t al;

    auto pp = pretty_printer(&ds, sa);
    pp.append_to(al);

    printf("'%s'\n", al.get_string().c_str());
    printf("'%s'\n", INPUT.c_str());
    CHECK(al.get_string() == INPUT);
}
