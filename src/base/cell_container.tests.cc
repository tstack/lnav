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

#include <cmath>
#include <iostream>
#include <limits>

#include "cell_container.hh"

#include "ArenaAlloc/arenaalloc.h"
#include "doctest/doctest.h"
#include "injector.hh"
#include "isc.hh"

namespace {

/** The bytes between two cursors in the same chunk, tags included. */
size_t
cell_bytes(const lnav::cell_container::cursor& from,
           const lnav::cell_container::cursor& to)
{
    REQUIRE(from.c_chunk == to.c_chunk);
    return (to.c_tag_index - from.c_tag_index)
        + (to.c_payload_offset - from.c_payload_offset);
}

}  // namespace

TEST_CASE("cell_container-basic")
{
    {
        auto cont = lnav::cell_container();
        auto cell1 = cont.end_cursor();
        printf(" %p: %u\n", cell1.c_chunk, cell1.c_payload_offset);
        cont.push_null_cell();

        CHECK(cell1.get_type() == lnav::cell_type::CT_NULL);

        auto cell2 = cell1.next();
        CHECK(!cell2.has_value());
    }

    {
        auto cont = lnav::cell_container();
        auto cell1 = cont.end_cursor();
        printf(" %p: %u\n", cell1.c_chunk, cell1.c_payload_offset);
        cont.push_null_cell();
        cont.push_null_cell();

        CHECK(cell1.get_type() == lnav::cell_type::CT_NULL);

        auto cell2 = cell1.next();
        CHECK(cell2.has_value());
        CHECK(cell2->get_type() == lnav::cell_type::CT_NULL);

        auto cell3 = cell2->next();
        CHECK(!cell3.has_value());

        cont.reset();
        CHECK(cont.cc_first->cc_tag_count == 0);
        CHECK(cont.cc_first->cc_payload_size == 0);
    }

    {
        auto str1 = string_fragment::from_const("test");
        auto long_str1 = std::string();
        long_str1.append(200, 'a');
        auto str2 = string_fragment::from_str(long_str1);
        auto str3 = string_fragment::from_const("bye");

        auto cont = lnav::cell_container();
        auto start_cursor = cont.end_cursor();
        cont.push_text_cell(str1);
        cont.push_text_cell(str2);
        cont.push_text_cell(str3);

        auto cell1 = start_cursor.sync().value();
        CHECK(cell1.get_type() == lnav::cell_type::CT_TEXT);
        auto t = cell1.get_text();
        printf("1 wow %.*s\n", t.length(), t.data());
        CHECK(t == str1);

        auto cell2 = cell1.next();
        CHECK(cell2.has_value());
        CHECK(cell2->get_type() == lnav::cell_type::CT_TEXT);
        auto t2 = cell2->get_text();
        printf("2 wow %.*s\n", t2.length(), t2.data());
        CHECK(cell2->get_text() == str2);

        auto cell3 = cell2->next();
        CHECK(cell3.has_value());
        CHECK(cell3->get_type() == lnav::cell_type::CT_TEXT);
        auto t3 = cell3->get_text();
        printf("3 wow %.*s\n", t3.length(), t3.data());
        CHECK(cell3->get_text() == str3);
    }

    {
        auto cont = lnav::cell_container();
        auto cell1 = cont.end_cursor();
        printf(" %p: %u\n", cell1.c_chunk, cell1.c_payload_offset);
        cont.push_int_cell(123);

        CHECK(cell1.get_type() == lnav::cell_type::CT_INTEGER);
        CHECK(cell1.get_int() == 123);
        cont.push_int_cell(-123);
        auto cell2 = cell1.next();
        CHECK(cell2.has_value());
        CHECK(cell2->get_type() == lnav::cell_type::CT_INTEGER);
        CHECK(cell2->get_int() == -123);
    }

    {
        auto cont = lnav::cell_container();
        auto cell1 = cont.end_cursor();
        printf(" %p: %u\n", cell1.c_chunk, cell1.c_payload_offset);
        cont.push_float_cell(123.456);

        CHECK(cell1.get_type() == lnav::cell_type::CT_FLOAT);
        CHECK(cell1.get_float() == 123.456);
        cont.push_float_cell(-123.456);
        auto cell2 = cell1.next();
        CHECK(cell2.has_value());
        CHECK(cell2->get_type() == lnav::cell_type::CT_FLOAT);
        CHECK(cell2->get_float() == -123.456);
    }

    {
        const size_t actual = 12 * 1024 * 1024 * 1024UL;
        auto gb = string_fragment::from_const("12GB");
        auto cont = lnav::cell_container();
        auto cell1 = cont.end_cursor();
        printf(" %p: %u\n", cell1.c_chunk, cell1.c_payload_offset);
        cont.push_float_with_units_cell(actual, gb);

        CHECK(cell1.get_type() == lnav::cell_type::CT_FLOAT);
        CHECK(cell1.get_float() == actual);
        CHECK(cell1.get_float_as_text() == "12GB");

        ArenaAlloc::Alloc<char> arena;
        auto full = cell1.to_string_fragment(arena);
        CHECK(full == "12GB");
    }
    {
        auto short_str1 = std::string();
        short_str1.append(62, 'a');
        auto str1 = string_fragment::from_str(short_str1);

        auto cont = lnav::cell_container();
        auto start_cursor = cont.end_cursor();
        cont.push_text_cell(str1);

        auto cell1 = start_cursor.sync().value();
        CHECK(cell1.get_type() == lnav::cell_type::CT_TEXT);
        auto t = cell1.get_text();
        printf("1 wow %.*s\n", t.length(), t.data());
        CHECK(t == str1);

        const unsigned char tl = (62 << 2) | lnav::cell_type::CT_TEXT;
        CHECK(cont.cc_last->cc_data[cont.cc_last->cc_capacity - 1] == tl);
        CHECK(cont.cc_last->cc_data[0] == 'a');
    }
}

TEST_CASE("cell_container-reset-compressed-size")
{
    lnav::cell_container cells;
    const auto first_capacity = cells.cc_first->cc_capacity;
    for (size_t index = 0; index <= first_capacity; ++index) {
        cells.push_null_cell();
    }
    REQUIRE(cells.cc_first->cc_compressed_size > 0);

    cells.reset();

    CHECK(cells.cc_first->cc_compressed == nullptr);
    CHECK(cells.cc_first->cc_compressed_size == 0);
}

TEST_CASE("cell_container-int-widths")
{
    // Mix inline values and payload widths so the cursor walks both encodings.
    const struct {
        int64_t value;
        size_t expected_size;
    } cases[] = {
        {-9, 2},
        {-8, 1},
        {INT8_MIN, 2},
        {0, 1},
        {INT8_MAX, 2},
        {49, 1},
        {50, 2},
        {305, 2},
        {306, 2},
        {561, 2},
        {562, 3},
        {static_cast<int64_t>(INT8_MIN) - 1, 3},
        {static_cast<int64_t>(INT8_MAX) + 1, 2},
        {INT16_MIN, 3},
        {INT16_MAX, 3},
        {static_cast<int64_t>(INT16_MIN) - 1, 5},
        {static_cast<int64_t>(INT16_MAX) + 1, 5},
        {INT32_MIN, 5},
        {INT32_MAX, 5},
        {static_cast<int64_t>(INT32_MIN) - 1, 9},
        {static_cast<int64_t>(INT32_MAX) + 1, 9},
        {INT64_MIN, 9},
        {INT64_MAX, 9},
    };

    auto cont = lnav::cell_container();
    auto start = cont.end_cursor();
    for (const auto& tc : cases) {
        auto before = cont.end_cursor();
        cont.push_int_cell(tc.value);
        CHECK_MESSAGE(cell_bytes(before, cont.end_cursor())
                          == tc.expected_size,
                      tc.value);
    }
    cont.push_null_cell();

    auto cell = start.sync().value();
    for (const auto& tc : cases) {
        REQUIRE_MESSAGE(cell.get_type() == lnav::cell_type::CT_INTEGER, tc.value);
        CHECK_MESSAGE(cell.get_int() == tc.value, tc.value);
        auto next = cell.next();
        REQUIRE(next.has_value());
        CHECK(cell_bytes(cell, *next) == tc.expected_size);
        cell = *next;
    }
    CHECK(cell.get_type() == lnav::cell_type::CT_NULL);
    CHECK_FALSE(cell.next().has_value());
}

TEST_CASE("cell_container-float-widths")
{
    const struct {
        double value;
        size_t expected_size;
    } cases[] = {
        {-9.0, 5},
        {-8.0, 1},
        {0.0, 1},
        {-0.0, 5},
        {0.5, 5},
        {0.1, 9},
        {23.0, 1},
        {24.0, 5},
        {std::numeric_limits<float>::denorm_min(), 5},
        {std::numeric_limits<float>::max(), 5},
        {std::numeric_limits<double>::denorm_min(), 9},
        {std::numeric_limits<double>::max(), 9},
        {std::numeric_limits<double>::infinity(), 9},
        {-std::numeric_limits<double>::infinity(), 9},
        {std::nan("123"), 9},
    };

    auto cont = lnav::cell_container();
    auto start = cont.end_cursor();
    for (const auto& tc : cases) {
        cont.push_float_cell(tc.value);
    }
    cont.push_null_cell();

    auto cell = start.sync().value();
    for (const auto& tc : cases) {
        REQUIRE_MESSAGE(cell.get_type() == lnav::cell_type::CT_FLOAT, tc.value);
        CHECK_FALSE(cell.has_float_text());
        const auto value = cell.get_float();
        CHECK_MESSAGE(memcmp(&value, &tc.value, sizeof(value)) == 0, tc.value);
        auto next = cell.next();
        REQUIRE(next.has_value());
        CHECK_MESSAGE(cell_bytes(cell, *next) == tc.expected_size,
                      tc.value);
        cell = *next;
    }
    CHECK(cell.get_type() == lnav::cell_type::CT_NULL);
    CHECK_FALSE(cell.next().has_value());
}

TEST_CASE("cell_container-float-text-lengths")
{
    const size_t lengths[] = {0, 29, 30, 62};
    auto cont = lnav::cell_container();
    auto start = cont.end_cursor();
    for (auto len : lengths) {
        const auto text = std::string(len, 'a');
        cont.push_float_with_units_cell(1.0, string_fragment::from_str(text));
    }
    cont.push_null_cell();

    auto cell = start.sync().value();
    for (auto len : lengths) {
        REQUIRE(cell.get_type() == lnav::cell_type::CT_FLOAT);
        CHECK(cell.get_float() == 1.0);
        CHECK(cell.has_float_text() == (len != 0));
        if (len != 0) {
            const auto text = std::string(len, 'a');
            CHECK(cell.get_float_as_text() == string_fragment::from_str(text));
        }
        auto next = cell.next();
        REQUIRE(next.has_value());
        const auto expected_size = len == 0 ? 1 : 9 + len + (len >= 30);
        CHECK(cell_bytes(cell, *next) == expected_size);
        cell = *next;
    }
    CHECK(cell.get_type() == lnav::cell_type::CT_NULL);
    CHECK_FALSE(cell.next().has_value());
}

TEST_CASE("cell_container-advance")
{
    lnav::cell_container cells;
    for (size_t i = 0; i < cells.cc_first->cc_capacity - 8; ++i) {
        cells.push_null_cell();
    }
    const auto start = cells.end_cursor();

    const auto push_compact_cells = [&cells]() {
        for (int i = 0; i < 2; ++i) {
            cells.push_null_cell();
            cells.push_int_cell(49);
            cells.push_float_cell(-8.0);
            cells.push_text_cell(string_fragment::from_const(""));
        }
    };
    push_compact_cells();  // Fills the first chunk exactly.

    cells.push_int_cell(50);
    push_compact_cells();
    cells.push_float_cell(0.5);
    push_compact_cells();
    cells.push_text_cell(string_fragment::from_const("x"));
    push_compact_cells();
    cells.push_float_with_units_cell(
        1.0, string_fragment::from_const("123456789012345678901234567890"));
    push_compact_cells();
    const std::string long_text(63, 'A');
    cells.push_text_cell(string_fragment::from_str(long_text));
    push_compact_cells();

    const auto synced = start.sync();
    REQUIRE(synced.has_value());
    auto expected = synced;
    size_t count = 0;
    for (; expected.has_value(); expected = expected->next(), ++count) {
        const auto actual = synced->advance(count);
        REQUIRE_MESSAGE(actual.has_value(), "count ", count);
        CHECK_MESSAGE(actual->c_chunk == expected->c_chunk, "count ", count);
        CHECK_MESSAGE(actual->c_tag_index == expected->c_tag_index,
                      "count ",
                      count);
        CHECK_MESSAGE(actual->c_payload_offset == expected->c_payload_offset,
                      "count ",
                      count);
    }
    CHECK_FALSE(synced->advance(count).has_value());
    CHECK_FALSE(synced->advance(count + 1).has_value());
}

TEST_CASE("cell_container-advance-pending")
{
    // With the compression looper running, a chunk that just filled up is
    // usually still waiting for it, so advance() has to pin it first.
    isc::supervisor root_superv(injector::get<isc::service_list>());

    lnav::cell_container cells;
    const auto push_row = [&cells](int64_t i) {
        cells.push_int_cell(i);
        cells.push_float_cell(static_cast<double>(i) + 0.5);
        const std::string text(i % 70, 'x');
        cells.push_text_cell(string_fragment::from_str(text));
    };

    int64_t i = 0;
    while (cells.cc_first->cc_next == nullptr) {
        push_row(i++);
    }
    const auto start = cells.end_cursor();
    const auto start_row = i;
    while (cells.cc_last == start.c_chunk) {
        push_row(i++);
    }
    for (int extra = 0; extra < 100; ++extra) {
        push_row(i++);
    }
    // Advance first: walking with next() would collect the chunk.
    const auto synced = start.sync();
    REQUIRE(synced.has_value());
    if (!synced->c_chunk->cc_pending) {
        MESSAGE("the looper finished before advance()");
    }
    std::vector<size_t> counts;
    for (size_t count = 0; count < 3 * static_cast<size_t>(i - start_row); count += 1 + count % 13) {
        counts.emplace_back(count);
    }
    std::vector<std::optional<lnav::cell_container::cursor>> actuals;
    for (const auto count : counts) {
        actuals.emplace_back(synced->advance(count));
    }

    auto expected = synced;
    size_t count = 0;
    for (size_t index = 0; index < counts.size(); ++index) {
        while (count < counts[index]) {
            REQUIRE(expected.has_value());
            expected = expected->next();
            ++count;
        }
        REQUIRE_MESSAGE(actuals[index].has_value(), "count ", count);
        REQUIRE_MESSAGE(expected.has_value(), "count ", count);
        CHECK_MESSAGE(actuals[index]->c_chunk == expected->c_chunk,
                      "count ", count);
        CHECK_MESSAGE(actuals[index]->c_tag_index == expected->c_tag_index,
                      "count ",
                      count);
        CHECK_MESSAGE(actuals[index]->c_payload_offset
                          == expected->c_payload_offset,
                      "count ",
                      count);
    }
}

TEST_CASE("cell_container-large-cells")
{
    // A cell bigger than a chunk gets its own chunk.  The first one
    // leaves the initial chunk empty, and cursors skip empty chunks.
    const std::string big(40 * 1024, 'b');
    const std::string bigger(70 * 1024, 'c');

    lnav::cell_container cells;
    const auto start = cells.end_cursor();
    cells.push_text_cell(string_fragment::from_str(big));
    cells.push_int_cell(1);
    cells.push_text_cell(string_fragment::from_str(bigger));
    cells.push_int_cell(2);

    CHECK(cells.cc_first->cc_tag_count == 0);

    const auto synced = start.sync();
    REQUIRE(synced.has_value());
    CHECK(synced->get_text() == string_fragment::from_str(big));

    auto cell = synced->next();
    REQUIRE(cell.has_value());
    CHECK(cell->get_int() == 1);
    cell = cell->next();
    REQUIRE(cell.has_value());
    CHECK(cell->get_text() == string_fragment::from_str(bigger));
    cell = cell->next();
    REQUIRE(cell.has_value());
    CHECK(cell->get_int() == 2);
    CHECK_FALSE(cell->next().has_value());

    for (size_t count = 0; count < 4; ++count) {
        auto expected = synced;
        for (size_t step = 0; step < count; ++step) {
            expected = expected->next();
        }
        const auto actual = synced->advance(count);
        REQUIRE(actual.has_value());
        CHECK(actual->c_chunk == expected->c_chunk);
        CHECK(actual->c_tag_index == expected->c_tag_index);
        CHECK(actual->c_payload_offset == expected->c_payload_offset);
    }
    CHECK_FALSE(synced->advance(4).has_value());

    // Read the first cell again after its chunk was compressed.
    const auto again = start.sync();
    REQUIRE(again.has_value());
    CHECK(again->get_text() == string_fragment::from_str(big));
}

TEST_CASE("cell_container-advance-mixed")
{
    // Every encoding, with variable-length cells at varying positions in
    // the 16-tag blocks that advance() sums at once.
    lnav::cell_container cells;
    const auto start = cells.end_cursor();
    const std::string long_text(100, 'L');
    const std::string units(40, 'u');

    uint32_t state = 12345;
    const auto rand = [&state]() {
        state = state * 1103515245 + 12345;
        return (state >> 16) & 0x7fff;
    };
    size_t pushed = 0;
    for (; pushed < 40000; ++pushed) {
        const auto r = rand();
        switch (r % 12) {
            case 0:
                cells.push_null_cell();
                break;
            case 1:
                cells.push_int_cell(static_cast<int64_t>(r % 600) - 20);
                break;
            case 2:
                cells.push_int_cell(static_cast<int64_t>(r) * 100003);
                break;
            case 3:
                cells.push_int_cell(-static_cast<int64_t>(r) * r * r * r);
                break;
            case 4:
                cells.push_float_cell(static_cast<double>(r % 40) - 10);
                break;
            case 5:
                cells.push_float_cell(r + 0.5);
                break;
            case 6:
                cells.push_float_cell(r + 0.1);
                break;
            case 7:
                cells.push_float_with_units_cell(
                    1.0,
                    string_fragment::from_str(units).sub_range(0, 1 + r % 29));
                break;
            case 8:
                // Rarely, so most blocks stay on the fast path.
                if (r % 64 == 0) {
                    cells.push_float_with_units_cell(
                        2.0, string_fragment::from_str(units));
                } else {
                    cells.push_null_cell();
                }
                break;
            case 9:
                if (r % 32 == 0) {
                    cells.push_text_cell(string_fragment::from_str(long_text));
                } else {
                    cells.push_int_cell(7);
                }
                break;
            default:
                cells.push_text_cell(
                    string_fragment::from_str(long_text).sub_range(0, r % 63));
                break;
        }
    }
    REQUIRE(cells.cc_first->cc_next != nullptr);

    std::vector<lnav::cell_container::cursor> all;
    for (auto cell = start.sync(); cell.has_value(); cell = cell->next()) {
        all.emplace_back(*cell);
    }
    REQUIRE(all.size() == pushed);

    const size_t counts[] = {0, 1, 15, 16, 17, 31, 32, 33, 100, 1000, 5000};
    for (size_t from = 0; from < all.size(); from += 997) {
        const auto synced = all[from].sync();
        REQUIRE(synced.has_value());
        for (const auto count : counts) {
            const auto actual = synced->advance(count);
            if (from + count >= all.size()) {
                CHECK_FALSE_MESSAGE(actual.has_value(), from, " ", count);
                continue;
            }
            const auto& expected = all[from + count];
            REQUIRE_MESSAGE(actual.has_value(), from, " ", count);
            CHECK_MESSAGE(actual->c_chunk == expected.c_chunk, from, " ", count);
            CHECK_MESSAGE(actual->c_tag_index == expected.c_tag_index,
                          from,
                          " ",
                          count);
            CHECK_MESSAGE(actual->c_payload_offset == expected.c_payload_offset,
                          from,
                          " ",
                          count);
        }
    }
}
