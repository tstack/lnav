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

#include <set>
#include <string>

#include "sparse_cursor_container.hh"

#include "doctest/doctest.h"

TEST_CASE("sparse_cursor_container-basic")
{
    constexpr size_t NCOLS = 3;
    constexpr size_t NROWS = 500;

    lnav::cell_container cells;
    lnav::sparse_cursor_container<16> idx;
    idx.set_columns(NCOLS);

    for (size_t r = 0; r < NROWS; ++r) {
        idx.push_row(cells.begin_row());
        cells.push_int_cell(static_cast<int64_t>(r * 100 + 0));
        cells.push_int_cell(static_cast<int64_t>(r * 100 + 1));
        cells.push_int_cell(static_cast<int64_t>(r * 100 + 2));
    }

    CHECK(idx.size() == NROWS);
    // One anchor per 16 rows, except the last row, which is still open.
    CHECK(idx.anchor_count() == (NROWS - 1 + 15) / 16);

    // Spot-check every 37th row to cover aligned/unaligned positions.
    for (size_t r = 0; r < NROWS; r += 37) {
        auto c = idx.at(r);
        CHECK(c.get_type() == lnav::cell_type::CT_INTEGER);
        CHECK(c.get_int() == static_cast<int64_t>(r * 100 + 0));

        auto c1 = c.next();
        REQUIRE(c1.has_value());
        CHECK(c1->get_int() == static_cast<int64_t>(r * 100 + 1));

        auto c2 = c1->next();
        REQUIRE(c2.has_value());
        CHECK(c2->get_int() == static_cast<int64_t>(r * 100 + 2));
    }

    // First and last.
    CHECK(idx.front().get_int() == 0);
    CHECK(idx.back().get_int()
          == static_cast<int64_t>((NROWS - 1) * 100 + 0));
}

TEST_CASE("sparse_cursor_container-empty")
{
    lnav::sparse_cursor_container<> idx;
    CHECK(idx.empty());
    CHECK(idx.size() == 0);
    CHECK(idx.anchor_count() == 0);
}

TEST_CASE("sparse_cursor_container-single-row")
{
    lnav::cell_container cells;
    lnav::sparse_cursor_container<16> idx;
    idx.set_columns(2);

    idx.push_row(cells.begin_row());
    cells.push_text_cell(string_fragment::from_const("hello"));
    cells.push_int_cell(42);

    CHECK(idx.size() == 1);
    CHECK(idx.anchor_count() == 0);

    auto c = idx.at(0);
    CHECK(c.get_type() == lnav::cell_type::CT_TEXT);
    CHECK(c.get_text() == "hello");
}

TEST_CASE("sparse_cursor_container-spans-chunk-boundaries")
{
    // A `cell_container` chunk is 32 KiB. Pushing 10000 rows with these
    // integer values crosses a chunk boundary, where a block-
    // start cursor captured by `end_cursor()` ends up pinned to a
    // chunk whose capacity was then exhausted — the cursor's
    // tag index equals the old chunk's tag count, and a subsequent
    // `next()` call reads past valid data unless `at()` syncs first.
    constexpr size_t NCOLS = 2;
    constexpr size_t NROWS = 10000;

    lnav::cell_container cells;
    lnav::sparse_cursor_container<64> idx;
    idx.set_columns(NCOLS);

    for (size_t r = 0; r < NROWS; ++r) {
        idx.push_row(cells.end_cursor());
        cells.push_int_cell(static_cast<int64_t>(r));
        cells.push_int_cell(static_cast<int64_t>(r + 1000000));
    }

    CHECK(idx.size() == NROWS);
    // Every row's first and second cell should read back its seeded
    // value, no matter where in the chunk chain it sits.
    for (size_t r = 0; r < NROWS; ++r) {
        auto c0 = idx.at(r);
        CHECK_MESSAGE(c0.get_type() == lnav::cell_type::CT_INTEGER,
                      "row ", r);
        CHECK_MESSAGE(c0.get_int() == static_cast<int64_t>(r),
                      "row ", r);

        auto c1 = c0.next();
        REQUIRE_MESSAGE(c1.has_value(), "row ", r);
        CHECK_MESSAGE(c1->get_int() == static_cast<int64_t>(r + 1000000),
                      "row ", r);
    }
}

TEST_CASE("sparse_cursor_container-clear")
{
    lnav::cell_container cells;
    lnav::sparse_cursor_container<16> idx;
    idx.set_columns(1);

    for (int i = 0; i < 50; ++i) {
        idx.push_row(cells.begin_row());
        cells.push_int_cell(i);
    }
    CHECK(idx.size() == 50);

    idx.clear();
    cells.reset();

    CHECK(idx.empty());
    CHECK(idx.anchor_count() == 0);

    // Still usable after clear.
    idx.push_row(cells.begin_row());
    cells.push_int_cell(999);
    CHECK(idx.size() == 1);
    CHECK(idx.at(0).get_int() == 999);
}

TEST_CASE("sparse_cursor_container-access-order")
{
    // Rows of varying size cross chunk boundaries.  Each access pattern
    // mixes lookups that can start from the previous row with ones that
    // have to start from a block.
    constexpr size_t NROWS = 5000;

    lnav::cell_container cells;
    lnav::sparse_cursor_container<16> idx;
    idx.set_columns(2);

    for (size_t r = 0; r < NROWS; ++r) {
        idx.push_row(cells.begin_row());
        cells.push_int_cell(static_cast<int64_t>(r));
        const std::string text(r % 80, 'x');
        cells.push_text_cell(string_fragment::from_str(text));
    }

    const auto check_row = [&idx](size_t r) {
        const auto c0 = idx.at(r);
        CHECK_MESSAGE(c0.get_int() == static_cast<int64_t>(r), "row ", r);
        const auto c1 = c0.next();
        REQUIRE_MESSAGE(c1.has_value(), "row ", r);
        CHECK_MESSAGE(c1->get_text().length() == static_cast<int>(r % 80),
                      "row ", r);
    };

    SUBCASE("forward with gaps")
    {
        for (size_t r = 0; r < NROWS; r += 1 + r % 20) {
            check_row(r);
        }
    }

    SUBCASE("backward")
    {
        for (size_t r = NROWS; r > 0; --r) {
            check_row(r - 1);
        }
    }

    SUBCASE("same row twice")
    {
        for (size_t r = 0; r < NROWS; r += 7) {
            check_row(r);
            check_row(r);
        }
    }

    SUBCASE("jumps")
    {
        for (size_t r = 0; r < NROWS; r += 31) {
            check_row(r);
            check_row(NROWS - 1 - r);
        }
    }

    SUBCASE("cleared")
    {
        check_row(100);
        idx.clear();
        cells.reset();
        for (size_t r = 0; r < 200; ++r) {
            idx.push_row(cells.begin_row());
            cells.push_int_cell(static_cast<int64_t>(r));
            const std::string text(r % 80, 'x');
            cells.push_text_cell(string_fragment::from_str(text));
        }
        for (size_t r = 101; r < 200; ++r) {
            check_row(r);
        }
    }
}

namespace {

/** The cells of row r: its number, then text whose length varies. */
void
push_test_row(lnav::cell_container& cells, size_t r, size_t text_len)
{
    cells.push_int_cell(static_cast<int64_t>(r));
    const std::string text(text_len, 'a' + r % 26);
    cells.push_text_cell(string_fragment::from_str(text));
    cells.push_null_cell();
}

void
check_test_row(const lnav::cell_container::cursor& c,
               size_t r,
               size_t text_len)
{
    CHECK_MESSAGE(c.get_int() == static_cast<int64_t>(r), "row ", r);
    const auto c1 = c.next();
    REQUIRE_MESSAGE(c1.has_value(), "row ", r);
    CHECK_MESSAGE(c1->get_text_length() == text_len, "row ", r);
    const auto c2 = c1->next();
    REQUIRE_MESSAGE(c2.has_value(), "row ", r);
    CHECK_MESSAGE(c2->get_type() == lnav::cell_type::CT_NULL, "row ", r);
}

}  // namespace

TEST_CASE("sparse_cursor_container-whole-rows")
{
    // Rows started with begin_row() never span chunks, and every chunk
    // with cells starts with an anchored row.
    constexpr size_t NROWS = 6000;
    const auto text_len = [](size_t r) { return (r * 7) % 120; };

    lnav::cell_container cells;
    lnav::sparse_cursor_container<64> idx;
    idx.set_columns(3);
    for (size_t r = 0; r < NROWS; ++r) {
        idx.push_row(cells.begin_row());
        push_test_row(cells, r, text_len(r));
    }
    REQUIRE(cells.cc_first->cc_next != nullptr);

    std::set<const lnav::cell_chunk*> anchored_chunks;
    for (const auto& anc : idx.scc_anchors) {
        if (anc.a_cursor.c_tag_index == 0) {
            anchored_chunks.insert(anc.a_cursor.c_chunk);
        }
    }
    for (const auto* cc = cells.cc_first.get(); cc != nullptr;
         cc = cc->cc_next.get())
    {
        if (cc->cc_tag_count > 0) {
            CHECK(cc->cc_tag_count % 3 == 0);
            if (cc != cells.cc_last) {
                CHECK(anchored_chunks.count(cc) == 1);
            }
        }
    }

    for (size_t r = 0; r < NROWS; ++r) {
        const auto c0 = idx.at(r);
        const auto c2 = c0.advance(2);
        REQUIRE(c2.has_value());
        CHECK_MESSAGE(c2->c_chunk == c0.c_chunk, "row ", r);
        check_test_row(c0, r, text_len(r));
    }
    for (size_t r = NROWS; r > 13; r -= 13) {
        check_test_row(idx.at(r - 1), r - 1, text_len(r - 1));
    }
}

TEST_CASE("sparse_cursor_container-open-row-moves")
{
    lnav::cell_container cells;
    lnav::sparse_cursor_container<16> idx;
    idx.set_columns(3);

    size_t r = 0;
    while (cells.cc_last->available() > 200) {
        idx.push_row(cells.begin_row());
        push_test_row(cells, r, 40);
        r += 1;
    }

    // Start a row whose text does not fit, and read it before and after
    // its first cell moves to the next chunk.
    const auto* first_chunk = cells.cc_last;
    idx.push_row(cells.begin_row());
    cells.push_int_cell(static_cast<int64_t>(r));
    CHECK(idx.at(r).c_chunk == first_chunk);
    CHECK(idx.at(r).get_int() == static_cast<int64_t>(r));
    const std::string text(1000, 'z');
    cells.push_text_cell(string_fragment::from_str(text));
    cells.push_null_cell();
    CHECK(cells.cc_last != first_chunk);
    CHECK(idx.at(r).c_chunk == cells.cc_last);
    CHECK(idx.at(r).c_tag_index == 0);
    check_test_row(idx.at(r), r, 1000);
    check_test_row(idx.at(r - 1), r - 1, 40);

    idx.push_row(cells.begin_row());
    push_test_row(cells, r + 1, 3);
    check_test_row(idx.at(r), r, 1000);
    check_test_row(idx.at(r + 1), r + 1, 3);
    for (size_t row = 0; row < r; ++row) {
        check_test_row(idx.at(row), row, 40);
    }
}

TEST_CASE("sparse_cursor_container-oversized-rows")
{
    // A row bigger than a chunk gets a chunk of its own, grown as needed.
    lnav::cell_container cells;
    lnav::sparse_cursor_container<16> idx;
    idx.set_columns(3);

    const auto text_len = [](size_t r) -> size_t {
        return r % 5 == 2 ? 50 * 1024 + r : r;
    };
    constexpr size_t NROWS = 40;
    for (size_t r = 0; r < NROWS; ++r) {
        idx.push_row(cells.begin_row());
        push_test_row(cells, r, text_len(r));
    }

    for (size_t r = 0; r < NROWS; ++r) {
        const auto c0 = idx.at(r);
        check_test_row(c0, r, text_len(r));
        CHECK_MESSAGE(c0.advance(2)->c_chunk == c0.c_chunk, "row ", r);
    }

    // A single row with several cells bigger than the default chunk.
    lnav::cell_container big;
    const auto start = big.begin_row();
    const std::string text(20 * 1024, 'q');
    for (int lpc = 0; lpc < 10; ++lpc) {
        big.push_text_cell(string_fragment::from_str(text));
    }
    auto cell = start.sync();
    for (int lpc = 0; lpc < 10; ++lpc) {
        REQUIRE(cell.has_value());
        CHECK(cell->c_chunk == big.cc_last);
        CHECK(cell->get_text_length() == text.size());
        cell = cell->next();
    }
    CHECK_FALSE(cell.has_value());
}

TEST_CASE("sparse_cursor_container-evicted-last-row")
{
    // The remembered cursor's chunk can leave the cache between lookups.
    lnav::cell_container cells;
    lnav::sparse_cursor_container<64> idx;
    idx.set_columns(3);
    constexpr size_t NROWS = 5000;
    for (size_t r = 0; r < NROWS; ++r) {
        idx.push_row(cells.begin_row());
        push_test_row(cells, r, 50);
    }

    std::vector<std::pair<size_t, lnav::cell_container::cursor>> far;
    for (size_t r = 1000; r < NROWS; r += 600) {
        far.emplace_back(r, idx.at(r));
    }

    check_test_row(idx.at(10), 10, 50);
    for (const auto& [r, c] : far) {
        check_test_row(c.sync().value(), r, 50);
    }
    REQUIRE(idx.scc_last_row == 10);
    REQUIRE(idx.scc_last_cursor.c_chunk->cc_data == nullptr);
    check_test_row(idx.at(11), 11, 50);
}
