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

#ifndef lnav_metric_cache_hh
#define lnav_metric_cache_hh

#include <algorithm>
#include <memory>
#include <unordered_map>
#include <vector>

#include "base/cell_container.hh"
#include "base/intern_string.hh"
#include "base/sparse_cursor_container.hh"
#include "log_format_fwd.hh"

/**
 * The metric samples of a file's lines, kept in memory so that they can be
 * read without reading and parsing the lines again.  There is one row for
 * each line of the file's index.  Rows cannot be dropped from the front, so
 * the file disables its cache when it drops lines from its index.
 *
 * A format whose metrics are columns gets a cell per column in each row.
 * Otherwise, a row has the metric's number in mc_names and its value, or
 * two nulls for a line without a sample.
 */
class metric_cache {
public:
    enum class layout_t : uint8_t {
        /** Waiting for the file's format to be known. */
        none,
        columns,
        name_value,
        /** Not kept, until the next reset(). */
        disabled,
    };

    /** Drops every row and goes back to waiting for a layout. */
    void reset();

    void disable();

    void set_columns(size_t column_count);

    void set_name_value();

    layout_t get_layout() const { return this->mc_layout; }

    bool is_active() const
    {
        return this->mc_layout == layout_t::columns
            || this->mc_layout == layout_t::name_value;
    }

    size_t row_count() const { return this->mc_rows.size(); }

    /** The approximate number of bytes the cache holds. */
    size_t memory_bytes() const;

    /**
     * False for a row whose samples the scan could not work out, which has
     * to be read instead.
     */
    bool is_known(size_t row) const
    {
        return !std::binary_search(
            this->mc_unknown_rows.begin(), this->mc_unknown_rows.end(), row);
    }

    /**
     * Appends the row for a line, from the samples the scan found on it,
     * which are all for that line.
     */
    void push_row(const scanned_metric_sample* begin,
                  const scanned_metric_sample* end);

    /**
     * Calls `func(column, name, value)` with each sample of a row, where
     * `value` is the cursor of the sample's cell.  When the metrics are
     * columns, it is called for every column of the row and `name` is
     * empty.  Otherwise, it is called for the row's sample, if it has one,
     * with its metric's name and a `column` of zero.
     */
    template<typename F>
    void for_each_sample(size_t row, F func) const
    {
        auto cursor = this->mc_rows.at(row);
        if (this->mc_layout == layout_t::name_value) {
            if (cursor.get_type() == lnav::cell_type::CT_NULL) {
                return;
            }
            const auto name = this->mc_names[cursor.get_int()];
            auto value = cursor.next();
            require(value.has_value());
            func(size_t{0}, name, value.value());
            return;
        }

        for (size_t col = 0; col < this->mc_column_count; ++col) {
            if (col > 0) {
                auto next = cursor.next();
                require(next.has_value());
                cursor = next.value();
            }
            func(col, intern_string_t{}, cursor);
        }
    }

private:
    void push_value(const scanned_metric_sample& sms);

    layout_t mc_layout{layout_t::none};
    size_t mc_column_count{0};
    std::unique_ptr<lnav::cell_container> mc_cells;
    lnav::sparse_cursor_container<> mc_rows;
    std::vector<intern_string_t> mc_names;
    std::unordered_map<intern_string_t, int64_t, intern_hasher> mc_slots;
    /** The rows that is_known() is false for, in order. */
    std::vector<size_t> mc_unknown_rows;
};

#endif
