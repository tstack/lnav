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

#ifndef lnav_sparse_cursor_container_hh
#define lnav_sparse_cursor_container_hh

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

#include "cell_container.hh"
#include "lnav_log.hh"

namespace lnav {

/**
 * Index over fixed-width rows in a `cell_container` that stores a cursor
 * for only some rows, called anchors.  A row is anchored when it is the
 * first one in its chunk or when `BlockRows` rows have passed since the
 * last anchor.  Random access starts from the nearest anchor at or
 * before `row` and advances by `columns` cells per row.
 *
 * Rows that are started with `cell_container::begin_row()` stay in one
 * chunk, so a lookup reads only that chunk's data: the walk from the
 * anchor skips at most `columns * (BlockRows - 1)` cells.  A lookup also
 * starts from the row it returned last when that is closer, so reading
 * consecutive rows walks one row of cells each.
 *
 * Memory: one anchor (24 bytes) per chunk and per `BlockRows` rows.
 *
 * Preconditions:
 *   - all rows have the same cell count (`columns`), set with
 *     `set_columns()` before the first `at()`.
 *   - rows are appended in order and never removed or edited in
 *     place; the backing `cell_container` is append-only.
 */
template<size_t BlockRows = 256>
struct sparse_cursor_container {
    static_assert(BlockRows > 0, "BlockRows must be positive");
    static constexpr size_t BLOCK_ROWS = BlockRows;

    using cursor = cell_container::cursor;

    struct anchor {
        size_t a_row;
        cursor a_cursor;
    };

    sparse_cursor_container() = default;

    /**
     * Record the start of a new row.  Must be called once per row
     * *before* pushing its cells into the `cell_container`, with the
     * cursor from its `begin_row()` (or `end_cursor()`, if rows may
     * span chunks).
     */
    void push_row(cursor row_start)
    {
        if (this->scc_size > 0) {
            this->anchor_open_row();
        }
        this->scc_open_row = row_start;
        this->scc_size += 1;
    }

    void set_columns(size_t columns)
    {
        this->scc_columns = columns;
        this->scc_last_row = std::nullopt;
    }

    size_t size() const { return this->scc_size; }
    bool empty() const { return this->scc_size == 0; }

    cursor at(size_t row) const
    {
        require(row < this->scc_size);
        require(this->scc_columns > 0);

        if (row == this->scc_size - 1) {
            // The open row can still move to another chunk, so it is
            // located on every lookup and not remembered.
            auto synced = this->scc_open_row.sync();
            require(synced.has_value());
            return synced.value();
        }

        auto iter = std::upper_bound(
            this->scc_anchors.begin(),
            this->scc_anchors.end(),
            row,
            [](size_t lhs, const anchor& rhs) { return lhs < rhs.a_row; });
        require(iter != this->scc_anchors.begin());
        --iter;
        const auto rows_from_anchor = row - iter->a_row;

        // Rendering asks for consecutive rows, so start from the last
        // row returned when that is no farther than the anchor.
        auto start = iter->a_cursor;
        auto rows = rows_from_anchor;
        if (this->scc_last_row && *this->scc_last_row <= row
            && row - *this->scc_last_row <= rows_from_anchor)
        {
            start = this->scc_last_cursor;
            rows = row - *this->scc_last_row;
        }

        auto synced = start.sync();
        require(synced.has_value());
        auto result = synced->advance(rows * this->scc_columns);
        require(result.has_value());
        this->scc_last_row = row;
        this->scc_last_cursor = result.value();
        return result.value();
    }

    cursor operator[](size_t row) const { return this->at(row); }

    cursor front() const { return this->at(0); }
    cursor back() const { return this->at(this->scc_size - 1); }

    void clear()
    {
        this->scc_anchors.clear();
        this->scc_size = 0;
        this->scc_last_row = std::nullopt;
    }

    // For telemetry / tests only: how many anchors are stored.
    size_t anchor_count() const { return this->scc_anchors.size(); }

    std::vector<anchor> scc_anchors;
    size_t scc_size{0};
    size_t scc_columns{0};

    /** The start of the last row, which has no anchor yet. */
    cursor scc_open_row{nullptr, 0, 0};

    /** The row that `at()` returned last and its cursor. */
    mutable std::optional<size_t> scc_last_row;
    mutable cursor scc_last_cursor{nullptr, 0, 0};

private:
    /**
     * Anchors the open row if needed.  Its cells are complete, so it
     * won't move again, and locate() finds where it ended up.
     */
    void anchor_open_row()
    {
        const auto row = this->scc_size - 1;
        const auto start
            = this->scc_open_row.locate().value_or(this->scc_open_row);
        if (this->scc_anchors.empty()
            || start.c_chunk != this->scc_anchors.back().a_cursor.c_chunk
            || row - this->scc_anchors.back().a_row >= BlockRows)
        {
            this->scc_anchors.emplace_back(anchor{row, start});
        }
    }
};

}  // namespace lnav

#endif
