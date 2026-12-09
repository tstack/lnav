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

#include "metric_cache.hh"

#include "config.h"

void
metric_cache::reset()
{
    this->mc_layout = layout_t::none;
    this->mc_column_count = 0;
    this->mc_cells.reset();
    this->mc_rows.clear();
    this->mc_names.clear();
    this->mc_slots.clear();
    this->mc_unknown_rows.clear();
}

void
metric_cache::disable()
{
    *this = metric_cache{};
    this->mc_layout = layout_t::disabled;
}

void
metric_cache::set_columns(size_t column_count)
{
    require(this->mc_layout == layout_t::none);

    if (column_count == 0) {
        this->disable();
        return;
    }
    this->mc_layout = layout_t::columns;
    this->mc_column_count = column_count;
    this->mc_cells = std::make_unique<lnav::cell_container>();
    this->mc_rows.set_columns(column_count);
}

void
metric_cache::set_name_value()
{
    require(this->mc_layout == layout_t::none);

    this->mc_layout = layout_t::name_value;
    this->mc_cells = std::make_unique<lnav::cell_container>();
    this->mc_rows.set_columns(2);
}

void
metric_cache::push_value(const scanned_metric_sample& sms)
{
    auto& cells = *this->mc_cells;
    sms.sms_value.match(
        [&cells](const scanned_metric_sample::null_value&) {
            cells.push_null_cell();
        },
        [&cells](const scanned_metric_sample::unknown_value&) {
            cells.push_null_cell();
        },
        [&cells](int64_t i) { cells.push_int_cell(i); },
        [&cells](const scanned_metric_sample::float_value& fv) {
            const auto suffix = fv.fv_unit_suffix.to_string_fragment();
            if (suffix.empty()
                || suffix.length() >= lnav::cell_container::SHORT_TEXT_LENGTH)
            {
                cells.push_float_cell(fv.fv_value);
            } else {
                cells.push_float_with_units_cell(fv.fv_value, suffix);
            }
        },
        [&cells](const std::string& str) {
            cells.push_text_cell(string_fragment::from_str(str));
        });
}

void
metric_cache::push_row(const scanned_metric_sample* begin,
                       const scanned_metric_sample* end)
{
    require(this->is_active());

    auto& cells = *this->mc_cells;
    const auto unknown
        = std::any_of(begin, end, [](const scanned_metric_sample& sms) {
              return sms.is_unknown();
          });
    if (unknown) {
        this->mc_unknown_rows.emplace_back(this->mc_rows.size());
        begin = end;
    }
    this->mc_rows.push_row(cells.begin_row());
    if (this->mc_layout == layout_t::name_value) {
        if (begin == end) {
            cells.push_null_cell();
            cells.push_null_cell();
            return;
        }
        const auto [iter, inserted] = this->mc_slots.try_emplace(
            begin->sms_name, static_cast<int64_t>(this->mc_names.size()));
        if (inserted) {
            this->mc_names.emplace_back(begin->sms_name);
        }
        cells.push_int_cell(iter->second);
        this->push_value(*begin);
        return;
    }

    // The samples are in column order, though a row can be short of some.
    const auto* sms = begin;
    for (size_t col = 0; col < this->mc_column_count; ++col) {
        if (sms != end && sms->sms_column == col) {
            this->push_value(*sms);
            ++sms;
        } else {
            cells.push_null_cell();
        }
    }
}

size_t
metric_cache::memory_bytes() const
{
    using anchor = decltype(this->mc_rows)::anchor;
    // A node of the map holds the pair and the link to the next node.
    static constexpr auto SLOT_NODE_SIZE
        = sizeof(decltype(this->mc_slots)::value_type) + sizeof(void*);

    auto retval = this->mc_rows.scc_anchors.capacity() * sizeof(anchor)
        + this->mc_names.capacity() * sizeof(intern_string_t)
        + this->mc_slots.size() * SLOT_NODE_SIZE
        + this->mc_slots.bucket_count() * sizeof(void*)
        + this->mc_unknown_rows.capacity() * sizeof(size_t);
    if (this->mc_cells != nullptr) {
        retval += this->mc_cells->memory_bytes();
    }

    return retval;
}
