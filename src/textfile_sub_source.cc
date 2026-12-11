/**
 * Copyright (c) 2020, Timothy Stack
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

#include <algorithm>
#include <chrono>
#include <iterator>
#include <memory>
#include <unordered_set>

#include "textfile_sub_source.hh"

#include <date/date.h>

#include "base/ansi_scrubber.hh"
#include "base/attr_line.builder.hh"
#include "base/fs_util.hh"
#include "base/injector.hh"
#include "base/itertools.hh"
#include "base/map_util.hh"
#include "base/math_util.hh"
#include "base/parallel_for.hh"
#include "base/string_util.hh"
#include "bound_tags.hh"
#include "config.h"
#include "data_scanner.hh"
#include "file_collection.hh"
#include "fmt/ranges.h"
#include "lnav.events.hh"
#include "lnav.exec-phase.hh"
#include "log.watch.hh"
#include "md2attr_line.hh"
#include "msg.text.hh"
#include "pretty_printer.hh"
#include "readline_highlighters.hh"
#include "scn/scan.h"
#include "sql_util.hh"
#include "sqlitepp.hh"
#include "textfile_sub_source.cfg.hh"
#include "yajlpp/yajlpp_def.hh"

using namespace std::chrono_literals;
using namespace lnav::roles::literals;

static bool
file_needs_reformatting(const std::shared_ptr<logfile>& lf)
{
    static const auto& cfg = injector::get<const lnav::textfile::config&>();

    const auto& opts = lf->get_open_options();
    if (opts.loo_piper && !opts.loo_piper->is_finished()) {
        return false;
    }

    switch (lf->get_text_format().value_or(text_format_t::TF_BINARY)) {
        case text_format_t::TF_BINARY:
        case text_format_t::TF_DIFF:
            return false;
        default:
            if (lf->get_content_size() < 16 * 1024
                && lf->get_longest_line_length()
                    > cfg.c_max_unformatted_line_length)
            {
                return true;
            }
            return false;
    }
}

size_t
textfile_sub_source::text_line_count()
{
    size_t retval = 0;

    if (!this->tss_files.empty()) {
        retval = (*this->current_file_state())
                     ->text_line_count(this->tss_view_mode);
    }

    return retval;
}

size_t
textfile_sub_source::text_line_width(textview_curses& tc)
{
    const auto iter = this->current_file_state();
    if (iter == this->tss_files.end()) {
        return 0;
    }

    return (*iter)->text_line_width(this->tss_view_mode, tc);
}

line_info
textfile_sub_source::text_value_for_line(textview_curses& tc,
                                         int line,
                                         std::string& value_out,
                                         text_sub_source::line_flags_t flags)
{
    if (this->tss_files.empty() || line < 0) {
        value_out.clear();
        return {};
    }

    const auto curr_iter = this->current_file_state();
    const auto& lf = (*curr_iter)->fvs_file;
    if (this->tss_view_mode == view_mode::rendered
        && (*curr_iter)->fvs_text_source)
    {
        (*curr_iter)
            ->fvs_text_source->text_value_for_line(tc, line, value_out, flags);
        return {};
    }

    if (lf->get_text_format() == text_format_t::TF_BINARY) {
        this->tss_hex_line.clear();
        auto fsize = lf->get_content_size();
        auto fr = file_range{line * 16};
        fr.fr_size = std::min((file_ssize_t) 16, fsize - fr.fr_offset);

        auto read_res = lf->read_range(fr);
        if (read_res.isErr()) {
            log_error("%s: failed to read range %lld:%lld -- %s",
                      lf->get_path_for_key().c_str(),
                      fr.fr_offset,
                      fr.fr_size,
                      read_res.unwrapErr().c_str());
            return {};
        }

        auto sbr = read_res.unwrap();
        auto sf = sbr.to_string_fragment();
        attr_line_builder alb(this->tss_hex_line);
        {
            auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_FILE_OFFSET));
            alb.appendf(FMT_STRING("{: >16x} "), fr.fr_offset);
        }
        alb.append_as_hexdump(sf);
        auto alt_row_index = line % 4;
        if (alt_row_index == 2 || alt_row_index == 3) {
            this->tss_hex_line.with_attr_for_all(
                VC_ROLE.value(role_t::VCR_ALT_ROW));
        }

        value_out = this->tss_hex_line.get_string();
        return {};
    }

    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    if (lfo == nullptr
        || line >= (ssize_t) lfo->lfo_filter_state.tfs_index.size())
    {
        value_out.clear();
        return {};
    }

    const auto ll = lf->begin() + lfo->lfo_filter_state.tfs_index[line];
    auto read_opts = subline_options{};
    read_opts.scrub_invalid_utf8 = false;
    auto read_result = lf->read_line(ll, read_opts);
    this->tss_line_indent_size = 0;
    this->tss_plain_line_attrs.clear();
    if (read_result.isOk()) {
        auto sbr = read_result.unwrap();
        value_out = to_string(sbr);
        const auto& meta = sbr.get_metadata();
        if (meta.m_valid_utf && meta.m_has_ansi) {
            scrub_ansi_string(value_out, &this->tss_plain_line_attrs);
        }
        this->tss_line_indent_size = compute_indent_size(value_out);
        if (this->tss_line_indent_size == 0 && value_out.empty()) {
            for (auto next = line + 1;
                 next < (ssize_t) lfo->lfo_filter_state.tfs_index.size();
                 ++next)
            {
                auto next_ll
                    = lf->begin() + lfo->lfo_filter_state.tfs_index[next];
                auto next_result = lf->read_line(next_ll, read_opts);
                if (next_result.isOk()) {
                    auto next_sbr = next_result.unwrap();
                    auto next_str = to_string(next_sbr);
                    this->tss_line_indent_size
                        = compute_indent_size(next_str) + 1;
                    if (!next_str.empty()) {
                        break;
                    }
                }
            }
        }
        if (lf->has_line_metadata() && this->tas_display_time_offset) {
            auto relstr = this->get_time_offset_for_line(tc, vis_line_t(line));
            value_out
                = fmt::format(FMT_STRING("{: >12}|{}"), relstr, value_out);
        }
    }

    return {};
}

static bool
is_user_marked(const textfile_sub_source::file_view_state& fvs, uint32_t cl)
{
    const auto& marks = fvs.fvs_content_marks[&textview_curses::BM_USER];
    return marks.bv_tree.find(cl) != marks.bv_tree.end();
}

void
textfile_sub_source::text_attrs_for_line(textview_curses& tc,
                                         int row,
                                         string_attrs_t& value_out)
{
    const auto curr_iter = this->current_file_state();
    if (curr_iter == this->tss_files.end()) {
        return;
    }
    const auto& lf = (*curr_iter)->fvs_file;

    auto lr = line_range{0, -1};
    if (this->tss_view_mode == view_mode::rendered
        && (*curr_iter)->fvs_text_source)
    {
        (*curr_iter)->fvs_text_source->text_attrs_for_line(tc, row, value_out);
    } else if (lf->get_text_format() == text_format_t::TF_BINARY) {
        value_out = this->tss_hex_line.get_attrs();
    } else {
        value_out = this->tss_plain_line_attrs;
        auto* lfo
            = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
        if (lfo != nullptr && row >= 0
            && row < (ssize_t) lfo->lfo_filter_state.tfs_index.size())
        {
            auto ll = lf->begin() + lfo->lfo_filter_state.tfs_index[row];

            value_out.emplace_back(lr, SA_LEVEL.value(ll->get_msg_level()));
            if (lf->has_line_metadata() && this->tas_display_time_offset) {
                auto time_offset_end = 13;
                lr.lr_start = 0;
                lr.lr_end = time_offset_end;

                shift_string_attrs(value_out, 0, time_offset_end);

                value_out.emplace_back(lr,
                                       VC_ROLE.value(role_t::VCR_OFFSET_TIME));
                value_out.emplace_back(line_range(12, 13),
                                       VC_GRAPHIC.value(NCACS_VLINE));

                auto bar_role = role_t::VCR_NONE;

                switch (this->get_line_accel_direction(vis_line_t(row))) {
                    case log_accel::direction_t::A_STEADY:
                        break;
                    case log_accel::direction_t::A_DECEL:
                        bar_role = role_t::VCR_DIFF_DELETE;
                        break;
                    case log_accel::direction_t::A_ACCEL:
                        bar_role = role_t::VCR_DIFF_ADD;
                        break;
                }
                if (bar_role != role_t::VCR_NONE) {
                    value_out.emplace_back(line_range(12, 13),
                                           VC_ROLE.value(bar_role));
                }
            }

            if ((*curr_iter)->fvs_metadata.m_sections_root) {
                auto ll_next_iter = ll + 1;
                auto end_offset = (ll_next_iter == lf->end())
                    ? lf->get_index_size() - 1
                    : ll_next_iter->get_offset() - 1;
                const auto& meta = (*curr_iter)->fvs_metadata;
                meta.m_section_types_tree.visit_overlapping(
                    lf->get_line_content_offset(ll),
                    end_offset,
                    [&value_out, &ll, &lf, end_offset](const auto& iv) {
                        auto ll_offset = lf->get_line_content_offset(ll);
                        auto lr = line_range{0, -1};
                        if (iv.start > ll_offset) {
                            lr.lr_start = iv.start - ll_offset;
                        }
                        if (iv.stop < end_offset) {
                            lr.lr_end = iv.stop - ll_offset;
                        } else {
                            lr.lr_end = end_offset - ll_offset;
                        }
                        auto role = role_t::VCR_NONE;
                        switch (iv.value) {
                            case lnav::document::section_types_t::comment:
                                role = role_t::VCR_COMMENT;
                                break;
                            case lnav::document::section_types_t::
                                multiline_string:
                                role = role_t::VCR_STRING;
                                break;
                        }
                        value_out.emplace_back(lr, VC_ROLE.value(role));
                    });
                for (const auto& indent : meta.m_indents) {
                    if (indent < this->tss_line_indent_size) {
                        auto guide_lr = line_range{
                            (int) indent,
                            (int) (indent + 1),
                            line_range::unit::codepoint,
                        };
                        if (this->tas_display_time_offset) {
                            guide_lr.shift(0, 13);
                        }
                        value_out.emplace_back(
                            guide_lr,
                            VC_BLOCK_ELEM.value(block_elem_t{
                                L'\u258f', role_t::VCR_INDENT_GUIDE}));
                    }
                }
            }
        }
    }

    if ((this->tss_context_before > 0 || this->tss_context_after > 0)
        && this->tss_apply_filters
        && lf->get_text_format() != text_format_t::TF_BINARY)
    {
        auto* ctx_lfo
            = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
        if (ctx_lfo != nullptr && row >= 0
            && row < (ssize_t) ctx_lfo->lfo_filter_state.tfs_index.size())
        {
            uint32_t ctx_filter_in_mask, ctx_filter_out_mask;
            this->get_filters().get_enabled_mask(ctx_filter_in_mask,
                                                 ctx_filter_out_mask);
            auto content_line = ctx_lfo->lfo_filter_state.tfs_index[row];
            if (!is_user_marked(**curr_iter, content_line)
                && ctx_lfo->excluded(
                    ctx_filter_in_mask, ctx_filter_out_mask, content_line))
            {
                value_out.emplace_back(line_range{0, -1},
                                       VC_ROLE.value(role_t::VCR_CONTEXT_LINE));
            }
        }
    }

    value_out.emplace_back(lr, L_FILE.value(this->current_file()));
}

size_t
textfile_sub_source::text_size_for_line(textview_curses& tc,
                                        int line,
                                        text_sub_source::line_flags_t flags)
{
    size_t retval = 0;

    if (!this->tss_files.empty()) {
        const auto curr_iter = this->current_file_state();
        const auto& lf = (*curr_iter)->fvs_file;
        if (this->tss_view_mode == view_mode::raw
            || !(*curr_iter)->fvs_text_source)
        {
            auto* lfo = dynamic_cast<line_filter_observer*>(
                lf->get_logline_observer());
            if (lfo == nullptr || line < 0
                || line >= (ssize_t) lfo->lfo_filter_state.tfs_index.size())
            {
            } else {
                auto read_res = lf->read_line(
                    lf->begin() + lfo->lfo_filter_state.tfs_index[line]);
                if (read_res.isOk()) {
                    auto sbr = read_res.unwrap();
                    auto str = to_string(sbr);
                    scrub_ansi_string(str, nullptr);
                    retval = string_fragment::from_str(str).column_width();
                }
            }
        } else {
            retval = (*curr_iter)
                         ->fvs_text_source->text_size_for_line(tc, line, flags);
        }
    }

    return retval;
}

void
textfile_sub_source::to_front(const std::shared_ptr<logfile>& lf)
{
    const auto iter = std::find_if(
        this->tss_files.begin(), this->tss_files.end(), [&lf](const auto& fvs) {
            return fvs->fvs_file == lf;
        });
    if (iter == this->tss_files.end()) {
        return;
    }
    this->tss_files.front()->save_from(*this->tss_view);
    std::swap(*this->tss_files.begin(), *iter);
    this->set_time_offset(false);
    this->tss_files.front()->load_into(*this->tss_view);
    this->tss_view->reload_data();
}

void
textfile_sub_source::rotate_left()
{
    if (this->tss_files.size() > 1) {
        this->tss_files.emplace_back(std::move(this->tss_files.front()));
        this->tss_files.pop_front();
        this->tss_files.back()->save_from(*this->tss_view);
        this->tss_files.front()->load_into(*this->tss_view);
        this->set_time_offset(false);
        this->tss_view->reload_data();
        this->tss_view->redo_search();
        this->tss_view->set_needs_update();
    }
}

void
textfile_sub_source::rotate_right()
{
    if (this->tss_files.size() > 1) {
        this->tss_files.front()->save_from(*this->tss_view);
        auto fvs = std::move(this->tss_files.back());
        this->tss_files.emplace_front(std::move(fvs));
        this->tss_files.pop_back();
        this->tss_files.front()->load_into(*this->tss_view);
        this->set_time_offset(false);
        this->tss_view->reload_data();
        this->tss_view->redo_search();
        this->tss_view->set_needs_update();
    }
}

void
textfile_sub_source::remove(const std::shared_ptr<logfile>& lf)
{
    auto iter = std::find_if(
        this->tss_files.begin(), this->tss_files.end(), [&lf](const auto& fvs) {
            return fvs->fvs_file == lf;
        });
    if (iter != this->tss_files.end()) {
        this->tss_files.erase(iter);
        this->detach_observer(lf);
    }
    this->set_time_offset(false);
    if (!this->tss_files.empty()) {
        this->tss_files.front()->load_into(*this->tss_view);
    }
    this->tss_view->reload_data();
}

void
textfile_sub_source::push_back(const std::shared_ptr<logfile>& lf)
{
    auto* lfo = new line_filter_observer(this->get_filters(), lf);
    lf->set_logline_observer(lfo);
    this->tss_files.emplace_back(std::make_shared<file_view_state>(lf));
}

void
textfile_sub_source::text_mark(const bookmark_type_t* bm,
                               vis_line_t line,
                               bool added)
{
    if (this->tss_files.empty()) {
        return;
    }

    auto& front = this->tss_files.front();
    auto lf = front->fvs_file;
    if (lf == nullptr) {
        return;
    }

    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    if (lfo == nullptr || line < 0_vl
        || line >= (ssize_t) lfo->lfo_filter_state.tfs_index.size())
    {
        return;
    }

    auto cl = lfo->lfo_filter_state.tfs_index[static_cast<int>(line)];
    front->fvs_content_marks[bm].apply(cl, added);
    if (bm == &textview_curses::BM_USER && !added
        && this->has_content_filters())
    {
        this->tss_mark_refilter_pending = true;
    }
}

void
textfile_sub_source::text_clear_marks(const bookmark_type_t* bm)
{
    if (this->tss_files.empty()) {
        return;
    }

    auto& front = this->tss_files.front();
    if (bm == &textview_curses::BM_USER
        && !front->fvs_content_marks[bm].empty()
        && this->has_content_filters())
    {
        this->tss_mark_refilter_pending = true;
    }
    front->fvs_content_marks[bm].clear();
}

void
textfile_sub_source::text_update_marks(vis_bookmarks& bm)
{
    if (this->tss_files.empty()) {
        return;
    }

    auto& front = this->tss_files.front();
    auto lf = front->fvs_file;
    if (lf == nullptr) {
        return;
    }

    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    if (lfo == nullptr) {
        return;
    }

    static const bookmark_type_t* MARK_TYPES[] = {
        &textview_curses::BM_USER,
        &textview_curses::BM_STICKY,
    };

    for (const auto* bmt : MARK_TYPES) {
        bm[bmt].clear();
        if (front->fvs_content_marks[bmt].empty()) {
            continue;
        }

        auto& tfs = lfo->lfo_filter_state.tfs_index;
        for (uint32_t vl = 0; vl < tfs.size(); ++vl) {
            auto cl = tfs[vl];
            if (front->fvs_content_marks[bmt].bv_tree.count(cl) > 0) {
                bm[bmt].insert_once(vis_line_t(vl));
            }
        }
    }

    if (lf->has_line_metadata()) {
        auto& bm_errors = bm[&textview_curses::BM_ERRORS];
        auto& bm_warnings = bm[&textview_curses::BM_WARNINGS];

        bm_errors.clear();
        bm_warnings.clear();

        auto& tfs = lfo->lfo_filter_state.tfs_index;
        for (uint32_t vl = 0; vl < tfs.size(); ++vl) {
            auto ll = lf->begin() + tfs[vl];
            switch (ll->get_msg_level()) {
                case log_level_t::LEVEL_FATAL:
                case log_level_t::LEVEL_CRITICAL:
                case log_level_t::LEVEL_ERROR:
                    bm_errors.insert_once(vis_line_t(vl));
                    break;
                case log_level_t::LEVEL_WARNING:
                    bm_warnings.insert_once(vis_line_t(vl));
                    break;
                default:
                    break;
            }
        }
    }
}

void
textfile_sub_source::text_filters_changed()
{
    auto lf = this->current_file();
    if (lf == nullptr || lf->get_text_format() == text_format_t::TF_BINARY) {
        return;
    }

    auto* lfo = (line_filter_observer*) lf->get_logline_observer();
    const auto& fvs = **this->current_file_state();
    uint32_t filter_in_mask, filter_out_mask;

    this->tss_mark_refilter_pending = false;
    lfo->clear_deleted_filter_state();
    lf->reobserve_from(lf->begin() + lfo->get_min_count(lf->size()));

    this->get_filters().get_enabled_mask(filter_in_mask, filter_out_mask);
    lfo->lfo_filter_state.tfs_index.clear();

    auto context_before = this->tss_context_before;
    auto context_after = this->tss_context_after;
    std::vector<uint32_t> before_buf;
    before_buf.reserve(context_before);
    size_t after_remaining = 0;

    auto flush_before_buf = [&]() {
        for (auto ctx_lpc : before_buf) {
            lfo->lfo_filter_state.tfs_index.push_back(ctx_lpc);
        }
        before_buf.clear();
    };

    for (uint32_t lpc = 0; lpc < lf->size(); lpc++) {
        if (this->tss_apply_filters) {
            auto dominated = !is_user_marked(fvs, lpc)
                && lfo->excluded(filter_in_mask, filter_out_mask, lpc);
            if (!dominated && lf->has_line_metadata()) {
                auto ll = lf->begin() + lpc;
                if (ll->get_time() < this->ttt_min_row_time) {
                    dominated = true;
                }
                if (this->ttt_max_row_time < ll->get_time()) {
                    dominated = true;
                }
            }
            if (dominated) {
                if (after_remaining > 0) {
                    lfo->lfo_filter_state.tfs_index.push_back(lpc);
                    after_remaining -= 1;
                } else if (context_before > 0) {
                    if (before_buf.size() >= context_before) {
                        before_buf.erase(before_buf.begin());
                    }
                    before_buf.push_back(lpc);
                }
                continue;
            }
        }
        flush_before_buf();
        lfo->lfo_filter_state.tfs_index.push_back(lpc);
        after_remaining = context_after;
    }
    // Every line has just been folded in, so that is the resume point --
    // not zero, which would push them all a second time.
    (*this->current_file_state())->fvs_lines_indexed = lf->size();

    this->tss_view->reload_data();
    this->tss_view->redo_search();

    auto iter = std::lower_bound(lfo->lfo_filter_state.tfs_index.begin(),
                                 lfo->lfo_filter_state.tfs_index.end(),
                                 this->tss_content_line);
    auto vl = vis_line_t(
        std::distance(lfo->lfo_filter_state.tfs_index.begin(), iter));
    this->tss_view->set_selection(vl);
}

void
textfile_sub_source::scroll_invoked(textview_curses* tc)
{
    const auto curr_iter = this->current_file_state();
    if (curr_iter == this->tss_files.end()
        || (*curr_iter)->fvs_file->get_text_format()
            == text_format_t::TF_BINARY)
    {
        return;
    }

    const auto& lf = (*curr_iter)->fvs_file;
    if (this->tss_view_mode == view_mode::rendered
        && (*curr_iter)->fvs_text_source)
    {
        return;
    }

    auto line = tc->get_selection();
    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    if (!line || lfo == nullptr || line < 0_vl
        || line >= (ssize_t) lfo->lfo_filter_state.tfs_index.size())
    {
        return;
    }

    this->tss_content_line = lfo->lfo_filter_state.tfs_index[line.value()];
}

int
textfile_sub_source::get_filtered_count() const
{
    const auto curr_iter = this->current_file_state();
    int retval = 0;

    if (curr_iter != this->tss_files.end()) {
        if (this->tss_view_mode == view_mode::raw
            || !(*curr_iter)->fvs_text_source)
        {
            const auto& lf = (*curr_iter)->fvs_file;
            auto* lfo = (line_filter_observer*) lf->get_logline_observer();
            retval = lf->size() - lfo->lfo_filter_state.tfs_index.size();
        }
    }
    return retval;
}

int
textfile_sub_source::get_filtered_count_for(size_t filter_index) const
{
    std::shared_ptr<logfile> lf = this->current_file();

    if (lf == nullptr) {
        return 0;
    }

    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    return lfo->lfo_filter_state.tfs_filter_hits[filter_index];
}

std::optional<text_format_t>
textfile_sub_source::get_text_format() const
{
    if (this->tss_files.empty()) {
        return text_format_t::TF_PLAINTEXT;
    }

    return this->tss_files.front()->fvs_file->get_text_format();
}

static attr_line_t
to_display(const std::shared_ptr<logfile>& lf)
{
    const auto& loo = lf->get_open_options();
    attr_line_t retval;

    if (loo.loo_piper) {
        if (!lf->get_open_options().loo_piper->is_finished()) {
            retval.append("\u21bb "_list_glyph);
        }
    } else if (loo.loo_child_poller && loo.loo_child_poller->is_alive()) {
        retval.append("\u21bb "_list_glyph);
    }
    retval.append(lf->get_unique_path());

    return retval;
}

void
textfile_sub_source::text_crumbs_for_line(
    int line, std::vector<breadcrumb::crumb>& crumbs)
{
    text_sub_source::text_crumbs_for_line(line, crumbs);

    if (this->empty()) {
        return;
    }

    const auto curr_iter = this->current_file_state();
    const auto& lf = (*curr_iter)->fvs_file;
    crumbs.emplace_back(
        lf->get_unique_path(),
        to_display(lf),
        [this](string_fragment) {
            return this->tss_files | lnav::itertools::map([](const auto& lf) {
                       return breadcrumb::possibility{
                           lf->fvs_file->get_path_for_key(),
                           to_display(lf->fvs_file),
                       };
                   });
        },
        [this](const auto& key) {
            auto lf_opt = this->tss_files
                | lnav::itertools::map(
                              [](const auto& x) { return x->fvs_file; })
                | lnav::itertools::find_if([&key](const auto& elem) {
                              return key.template get<std::string>()
                                  == elem->get_path_for_key();
                          })
                | lnav::itertools::deref();

            if (!lf_opt) {
                return;
            }

            this->to_front(lf_opt.value());
            this->tss_view->reload_data();
        });
    if (lf->size() == 0) {
        return;
    }

    if (lf->has_line_metadata()) {
        auto* lfo
            = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
        if (line < 0
            || line >= (ssize_t) lfo->lfo_filter_state.tfs_index.size())
        {
            return;
        }
        auto ll_iter = lf->begin() + lfo->lfo_filter_state.tfs_index[line];
        char ts[64];

        sql_strftime(ts, sizeof(ts), ll_iter->get_timeval(), 'T');

        crumbs.emplace_back(
            std::string(ts),
            [](string_fragment) -> std::vector<breadcrumb::possibility> {
                return {};
            },
            [](const auto& key) {});
    }

    if (this->tss_view_mode == view_mode::rendered
        && (*curr_iter)->fvs_text_source)
    {
        (*curr_iter)->fvs_text_source->text_crumbs_for_line(line, crumbs);
    } else if ((*curr_iter)->fvs_metadata.m_sections_tree.empty()) {
    } else {
        auto* lfo
            = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
        if (line < 0
            || line >= (ssize_t) lfo->lfo_filter_state.tfs_index.size())
        {
            return;
        }
        auto ll_iter = lf->begin() + lfo->lfo_filter_state.tfs_index[line];
        auto ll_next_iter = ll_iter + 1;
        auto end_offset = (ll_next_iter == lf->end())
            ? lf->get_index_size() - 1
            : ll_next_iter->get_offset() - 1;
        const auto initial_size = crumbs.size();

        (*curr_iter)
            ->fvs_metadata.m_sections_tree.visit_overlapping(
                lf->get_line_content_offset(ll_iter),
                end_offset,
                [&crumbs,
                 initial_size,
                 meta = &(*curr_iter)->fvs_metadata,
                 this,
                 lf](const auto& iv) {
                    auto path = crumbs | lnav::itertools::skip(initial_size)
                        | lnav::itertools::map(&breadcrumb::crumb::c_key)
                        | lnav::itertools::append(iv.value);
                    auto curr_node = lnav::document::hier_node::lookup_path(
                        meta->m_sections_root.get(), path);
                    crumbs.emplace_back(
                        iv.value,
                        [meta, path](string_fragment) {
                            return meta->possibility_provider(path);
                        },
                        [this, curr_node, path, lf](const auto& key) {
                            if (!curr_node) {
                                return;
                            }
                            auto* parent_node = curr_node.value()->hn_parent;
                            if (parent_node == nullptr) {
                                return;
                            }
                            key.match(
                                [this, parent_node](const std::string& str) {
                                    auto sib_iter
                                        = parent_node->hn_named_children.find(
                                            str);
                                    if (sib_iter
                                        == parent_node->hn_named_children
                                               .end()) {
                                        return;
                                    }
                                    this->set_top_from_off(
                                        sib_iter->second->hn_start);
                                },
                                [this, parent_node](size_t index) {
                                    if (index
                                        >= parent_node->hn_children.size()) {
                                        return;
                                    }
                                    auto sib
                                        = parent_node->hn_children[index].get();
                                    this->set_top_from_off(sib->hn_start);
                                });
                        });
                    if (curr_node
                        && curr_node.value()->hn_parent->hn_children.size()
                            != curr_node.value()
                                   ->hn_parent->hn_named_children.size())
                    {
                        auto node = lnav::document::hier_node::lookup_path(
                            meta->m_sections_root.get(), path);

                        crumbs.back().c_expected_input
                            = curr_node.value()
                                  ->hn_parent->hn_named_children.empty()
                            ? breadcrumb::crumb::expected_input_t::index
                            : breadcrumb::crumb::expected_input_t::
                                  index_or_exact;
                        crumbs.back().with_possible_range(
                            node | lnav::itertools::map([](const auto hn) {
                                return hn->hn_parent->hn_children.size();
                            })
                            | lnav::itertools::unwrap_or(size_t{0}));
                    }
                });

        auto path = crumbs | lnav::itertools::skip(initial_size)
            | lnav::itertools::map(&breadcrumb::crumb::c_key);
        auto node = lnav::document::hier_node::lookup_path(
            (*curr_iter)->fvs_metadata.m_sections_root.get(), path);

        if (node && !node.value()->hn_children.empty()) {
            auto poss_provider = [curr_node = node.value()](string_fragment) {
                std::vector<breadcrumb::possibility> retval;
                for (const auto& child : curr_node->hn_named_children) {
                    retval.emplace_back(child.first);
                }
                return retval;
            };
            auto path_performer = [this, curr_node = node.value()](
                                      const breadcrumb::crumb::key_t& value) {
                value.match(
                    [this, curr_node](const std::string& str) {
                        auto child_iter
                            = curr_node->hn_named_children.find(str);
                        if (child_iter != curr_node->hn_named_children.end()) {
                            this->set_top_from_off(
                                child_iter->second->hn_start);
                        }
                    },
                    [this, curr_node](size_t index) {
                        if (index >= curr_node->hn_children.size()) {
                            return;
                        }
                        auto* child = curr_node->hn_children[index].get();
                        this->set_top_from_off(child->hn_start);
                    });
            };
            crumbs.emplace_back("", "\u22ef", poss_provider, path_performer);
            crumbs.back().c_expected_input
                = node.value()->hn_named_children.empty()
                ? breadcrumb::crumb::expected_input_t::index
                : breadcrumb::crumb::expected_input_t::index_or_exact;
        }
    }
}

textfile_sub_source::prescan_map
textfile_sub_source::prescan_files(textfile_sub_source::scan_callback& callback,
                                   std::optional<ui_clock::time_point> deadline)
{
    prescan_map retval;

    static auto& exec_phase = injector::get<lnav::exec_phase&>();

    // Until the scan is done, a file that has been read to the end is left
    // out of the fan-out entirely.  A pass costs as long as its slowest
    // file, so carrying the finished files along makes every pass pay the
    // straggler tail again for work that is already done.  It does mean a
    // file that grows during startup is not picked up until the scan
    // completes -- rebuild_index() is what re-stats a file, so skipping it
    // leaves lf_stat behind -- which is the trade startup is willing to
    // make.
    const auto skip_indexed = !exec_phase.scan_completed();
    std::vector<std::shared_ptr<file_view_state>> work;
    for (const auto& fvs : this->tss_files) {
        if (fvs->fvs_file->is_closed()) {
            log_debug("closed");
            continue;
        }
        if (skip_indexed && fvs->fvs_file->is_fully_indexed()) {
            log_debug("skipper %lld %lld %x",
                      fvs->fvs_file->get_index_size(),
                      fvs->fvs_file->get_stat().st_size,
                      fvs->fvs_file->get_stat().st_mode);
            // Still an entry, because the rescan loop require()s one for
            // every file it walks, and an unchanged, valid result is what an
            // inline scan of a finished file would have returned anyway.
            retval[fvs->fvs_file.get()] = prescan_result{};
            continue;
        }
        work.emplace_back(fvs);
    }

    if (work.empty()) {
        return retval;
    }

    // Not gated on the width: one file goes through the same fan-out as
    // eight, so progress is reported the same way either way.  A width of 1
    // still means a worker, because the tick has to run somewhere.
    const auto width = lnav::logfile_indexing_width(work.size());

    // Reused across ticks so the UI poll allocates nothing.
    std::vector<index_progress_report> in_flight;
    std::vector<prescan_result> results(work.size());

    for (const auto& fvs : work) {
        fvs->fvs_file->begin_indexing_progress();
    }

    auto curr_opid = lnav_current_opid();

    bool ticked = false;
    lnav::parallel_for_each(
        work.size(),
        width,
        [&](size_t index) {
            auto op = lnav_opid_guard::resume(curr_opid);
            auto& lf = work[index]->fvs_file;
            auto& res = results[index];

            try {
                res.psr_result = lf->rebuild_index(deadline);
            } catch (const line_buffer::error&) {
                res.psr_failed = true;
            }
            lf->finish_indexing_progress();
        },
        [&]() {
            file_off_t off = 0;
            file_ssize_t total = 0;

            ticked = true;
            in_flight.clear();
            for (const auto& fvs : work) {
                auto* lf = fvs->fvs_file.get();
                const auto& prog = lf->indexing_progress();
                // Read each field once.  The scan publishes the offset and
                // the total as two separate stores, so the pair seen here can
                // be a fresh offset next to a stale total; the sum is clamped
                // because running past the denominator would trip the
                // require() in update_loading().
                const auto file_total
                    = prog.ip_total.load(std::memory_order_relaxed);
                const auto file_off
                    = prog.ip_offset.load(std::memory_order_relaxed);

                // What was indexed before the pass counts as done, so a pass
                // over files that have not grown adds up to nothing left to
                // load.
                off += std::min(
                    std::max(file_off,
                             prog.ip_start.load(std::memory_order_relaxed)),
                    file_total);
                total += file_total;
                if (!prog.ip_done.load(std::memory_order_relaxed)) {
                    // A total of zero is a file that cannot say how big it
                    // is.  The row still gets the offset, so it can show the
                    // bytes read so far beside a "working" icon instead of a
                    // bar drawn against a denominator that does not exist.
                    in_flight.emplace_back(
                        index_progress_report{lf->get_serial(),
                                              file_off,
                                              file_total,
                                              file_total > 0});
                }
            }
            if (callback.scan_progress(off, total, in_flight)
                == lnav::progress_result_t::interrupt)
            {
                for (const auto& fvs : work) {
                    fvs->fvs_file->abort_indexing();
                }
            }
        },
        // Match the cadence the UI refreshes at everywhere else
        // (ui_periodic_timer::INTERVAL); a full redraw every 30ms would just
        // take CPU away from the workers.
        100ms);

    if (ticked) {
        // parallel_for_each stops ticking the moment the last worker
        // finishes, so the bar is left showing whatever the final tick gave
        // it -- and both of update_loading()'s non-empty branches turn the
        // cylon on.  The serial observer clears the field when a file is
        // done; this is the equivalent for a pass.
        callback.scan_progress(0, 0, {});
    }

    for (size_t lpc = 0; lpc < work.size(); lpc++) {
        retval[work[lpc]->fvs_file.get()] = results[lpc];
    }

    return retval;
}

textfile_sub_source::md_prescan_map
textfile_sub_source::prescan_markdown()
{
    md_prescan_map retval;

    std::vector<std::shared_ptr<file_view_state>> work;
    for (const auto& fvs : this->tss_files) {
        const auto& lf = fvs->fvs_file;

        if (lf->is_closed() || fvs->fvs_text_source != nullptr
            || lf->get_text_format() != text_format_t::TF_MARKDOWN)
        {
            continue;
        }
        work.emplace_back(fvs);
    }

    const auto width = lnav::logfile_indexing_width(work.size());
    if (width <= 1) {
        return retval;
    }

    log_info("pre-rendering %zu markdown files over %zu threads",
             work.size(),
             width);

    std::vector<md_prescan_result> results(work.size());
    // Read once here rather than from each worker; the view belongs to the
    // calling thread.
    const auto interactive = this->tss_view->tc_interactive;

    lnav::parallel_for_each(work.size(), width, [&](size_t index) {
        auto& lf = work[index]->fvs_file;
        auto& res = results[index];

        auto read_res = lf->read_file(logfile::read_format_t::plain);
        if (read_res.isErr()) {
            res.mpr_read_error = read_res.unwrapErr();
            return;
        }

        res.mpr_content = read_res.unwrap().rfr_content;

        auto md_file = md4cpp::parse_file(lf->get_filename(), res.mpr_content);
        // Copied out because the fragments point into mpr_content, and the
        // caller has no reason to care where they came from.
        res.mpr_frontmatter = md_file.f_frontmatter.to_string();
        res.mpr_frontmatter_format = md_file.f_frontmatter_format;

        md2attr_line mdal;

        mdal.with_source_path(lf->get_actual_path());
        if (interactive) {
            mdal.add_lnav_script_icons();
        }

        auto parse_res = md4cpp::parse(md_file.f_body, mdal);
        if (parse_res.isOk()) {
            res.mpr_rendered = parse_res.unwrap();
        } else {
            res.mpr_parse_error = parse_res.unwrapErr();
        }
    });

    for (size_t lpc = 0; lpc < work.size(); lpc++) {
        retval[work[lpc]->fvs_file.get()] = std::move(results[lpc]);
    }

    return retval;
}

textfile_sub_source::meta_prescan_map
textfile_sub_source::prescan_metadata(
    const std::vector<std::shared_ptr<file_view_state>>& work)
{
    meta_prescan_map retval;

    if (work.empty()) {
        return retval;
    }

    const auto width = lnav::logfile_indexing_width(work.size());

    log_info("discovering metadata for %zu text files over %zu threads",
             work.size(),
             width);

    std::vector<meta_prescan_result> results(work.size());

    lnav::parallel_for_each(work.size(), width, [&](size_t index) {
        const auto& lf = work[index]->fvs_file;
        auto& res = results[index];

        try {
            auto read_res = lf->read_file(logfile::read_format_t::with_framing);
            if (read_res.isErr()) {
                res.mps_read_error = read_res.unwrapErr();
                return;
            }

            auto read_file_res = read_res.unwrap();
            const auto tf_opt = lf->get_text_format();
            if (!read_file_res.rfr_range.fr_metadata.m_valid_utf || !tf_opt) {
                return;
            }

            auto content = attr_line_t(read_file_res.rfr_content);

            log_info("generating metadata for: %s (size=%zu)",
                     lf->get_path_for_key().c_str(),
                     content.length());
            scrub_ansi_string(content.get_string(), &content.get_attrs());

            res.mps_text_meta
                = extract_text_meta(content.get_string(), tf_opt.value());
            res.mps_metadata = lnav::document::discover(content)
                                   .with_text_format(tf_opt.value())
                                   .perform();
        } catch (const line_buffer::error&) {
            res.mps_failed = true;
        }
    });

    for (size_t lpc = 0; lpc < work.size(); lpc++) {
        retval[work[lpc]->fvs_file.get()] = std::move(results[lpc]);
    }

    return retval;
}

textfile_sub_source::rescan_result_t
textfile_sub_source::rescan_files(textfile_sub_source::scan_callback& callback,
                                  std::optional<ui_clock::time_point> deadline)
{
    static auto& lnav_db = injector::get<auto_sqlite3&>();

    rescan_result_t retval;

    if (this->tss_view == nullptr || this->tss_view->is_paused()) {
        return retval;
    }

    const auto prescan = this->prescan_files(callback, deadline);
    // After the scan, since it needs the files indexed and their text format
    // worked out.
    auto md_prescan = this->prescan_markdown();

    // The scan is what can run long, so the check goes here.  A file that is
    // still short of its end after the clock ran out is what makes the pass
    // incomplete; finishing everything with time to spare, or running long
    // with nothing left to read, is a complete pass.
    const auto out_of_time
        = deadline.has_value() && ui_clock::now() > deadline.value();

    const auto stamp = [](file_view_state& fvs) {
        const auto& lf = fvs.fvs_file;
        const auto& st = lf->get_stat();

        fvs.fvs_mtime = st.st_mtime;
        fvs.fvs_file_size = st.st_size;
        fvs.fvs_file_indexed_size = lf->get_index_size();
    };

    struct pending_file {
        std::shared_ptr<file_view_state> pf_fvs;
        decltype(file_view_state::fvs_lines_indexed) pf_old_size;
        bool pf_new_data;
    };

    std::vector<std::shared_ptr<logfile>> closed_files;
    const auto drop_file
        = [this, &closed_files](const std::shared_ptr<file_view_state>& fvs) {
              auto fvs_iter = std::find(
                  this->tss_files.begin(), this->tss_files.end(), fvs);
              if (fvs_iter != this->tss_files.end()) {
                  this->tss_files.erase(fvs_iter);
              }
              fvs->fvs_file->close();
              this->detach_observer(fvs->fvs_file);
              closed_files.emplace_back(fvs->fvs_file);
          };
    std::vector<pending_file> pending;
    std::vector<std::shared_ptr<file_view_state>> meta_work;
    for (auto iter = this->tss_files.begin(); iter != this->tss_files.end();) {
        const auto lf = (*iter)->fvs_file;

        if (lf->is_closed()) {
            iter = this->tss_files.erase(iter);
            this->detach_observer(lf);
            closed_files.emplace_back(lf);
            retval.rr_rescan_needed = true;
            continue;
        }

        const auto pre_iter = prescan.find(lf.get());
        require(pre_iter != prescan.end());
        if (pre_iter->second.psr_failed) {
            iter = this->tss_files.erase(iter);
            lf->close();
            this->detach_observer(lf);
            closed_files.emplace_back(lf);
            continue;
        }

        const auto& rebuild = pre_iter->second.psr_result;
        retval.rr_formats_changed
            = retval.rr_formats_changed || rebuild.rr_format_changed;
        if (lf->get_format() != nullptr) {
            iter = this->tss_files.erase(iter);
            this->detach_observer(lf);
            callback.promote_file(lf);
            continue;
        }

        const auto new_data = rebuild.rr_valid
            && rebuild.rr_change != logfile::index_change::none;
        if (new_data) {
            retval.rr_new_data += 1;
        } else if (rebuild.rr_valid) {
            this->move_to_init_location(iter);
        }
        callback.scanned_file(lf);

        if (lf->is_indexing()
            && lf->get_text_format() != text_format_t::TF_BINARY)
        {
            const auto& st = lf->get_stat();

            if (!new_data) {
                // Only invalidate the meta if the file is small, or we
                // found some meta previously.
                if ((st.st_mtime != (*iter)->fvs_mtime
                     || st.st_size != (*iter)->fvs_file_size
                     || lf->get_index_size() != (*iter)->fvs_file_indexed_size)
                    && (st.st_size < 10 * 1024 || (*iter)->fvs_file_size == 0
                        || !(*iter)->fvs_metadata.m_sections_tree.empty()))
                {
                    log_debug(
                        "text file has changed, invalidating metadata.  "
                        "old: {mtime: %ld size: %lld isize: %lld}, new: "
                        "{mtime: %ld size: %lld isize: %lld}",
                        (*iter)->fvs_mtime,
                        (*iter)->fvs_file_size,
                        (*iter)->fvs_file_indexed_size,
                        st.st_mtime,
                        st.st_size,
                        lf->get_index_size());
                    (*iter)->fvs_metadata = {};
                    (*iter)->fvs_error.clear();
                }
            }

            if (!(*iter)->fvs_metadata.m_sections_root
                && (*iter)->fvs_error.empty())
            {
                meta_work.emplace_back(*iter);
            }
        }

        if (out_of_time && !lf->is_fully_indexed()) {
            retval.rr_scan_completed = false;
        }

        pending.emplace_back(
            pending_file{*iter, (*iter)->fvs_lines_indexed, new_data});
        ++iter;
    }

    // lnav::document::discover() cannot be interrupted part way, so a pass
    // that is already out of time leaves the metadata to the next one rather
    // than running further past the deadline.  meta_work is rebuilt from
    // fvs_metadata on every pass, so the files come back around.
    meta_prescan_map meta_prescan;
    if (out_of_time && !meta_work.empty()) {
        log_info(
            "rescan_files() deadline reached, deferring metadata for "
            "%zu files",
            meta_work.size());
        retval.rr_scan_completed = false;
    } else {
        meta_prescan = this->prescan_metadata(meta_work);
    }

    for (const auto& pf : pending) {
        const auto& fvs = pf.pf_fvs;
        const auto& lf = fvs->fvs_file;

        try {
            const auto& st = lf->get_stat();
            const auto meta_iter = meta_prescan.find(lf.get());

            if (meta_iter != meta_prescan.end()) {
                auto& mps = meta_iter->second;

                if (mps.mps_failed) {
                    drop_file(fvs);
                    continue;
                }
                if (!mps.mps_read_error.empty()) {
                    log_error("%s: unable to read file for meta discover -- %s",
                              lf->get_path_for_key().c_str(),
                              mps.mps_read_error.c_str());
                    stamp(*fvs);
                    fvs->fvs_error = mps.mps_read_error;
                } else if (!mps.mps_metadata) {
                    log_error(
                        "%s: file has no text format, skipping meta discovery",
                        lf->get_path_for_key().c_str());
                    stamp(*fvs);
                    fvs->fvs_error = "skipping meta discovery";
                } else {
                    if (mps.mps_text_meta) {
                        lf->set_filename(mps.mps_text_meta->tfm_filename);
                        lf->set_include_in_session(true);
                        callback.renamed_file(lf);
                    }
                    stamp(*fvs);
                    fvs->fvs_metadata = std::move(mps.mps_metadata.value());
                    log_info("  metadata indents size: %zu",
                             fvs->fvs_metadata.m_indents.size());
                }
            }

            uint32_t filter_in_mask, filter_out_mask;

            this->get_filters().get_enabled_mask(filter_in_mask,
                                                 filter_out_mask);
            auto* lfo = (line_filter_observer*) lf->get_logline_observer();
            for (uint32_t lpc = pf.pf_old_size; lpc < lf->size(); lpc++) {
                if (this->tss_apply_filters && !is_user_marked(*fvs, lpc)
                    && lfo->excluded(filter_in_mask, filter_out_mask, lpc))
                {
                    continue;
                }
                lfo->lfo_filter_state.tfs_index.push_back(lpc);
            }
            fvs->fvs_lines_indexed = lf->size();

            if (lf->get_text_format() == text_format_t::TF_MARKDOWN) {
                if (fvs->fvs_text_source) {
                    if (fvs->fvs_file_size == st.st_size
                        && fvs->fvs_file_indexed_size == lf->get_index_size()
                        && fvs->fvs_mtime == st.st_mtime)
                    {
                        continue;
                    }
                    log_info("markdown file has been updated, re-rendering: %s",
                             lf->get_path_for_key().c_str());
                    fvs->fvs_text_source = nullptr;
                }

                // Either rendered up front alongside the other markdown
                // files, or right here when there was no pre-pass.
                md_prescan_result md_res;
                auto md_iter = md_prescan.find(lf.get());

                if (md_iter != md_prescan.end()) {
                    md_res = std::move(md_iter->second);
                    md_prescan.erase(md_iter);
                } else {
                    auto read_res
                        = lf->read_file(logfile::read_format_t::plain);
                    if (read_res.isErr()) {
                        md_res.mpr_read_error = read_res.unwrapErr();
                    } else {
                        md_res.mpr_content = read_res.unwrap().rfr_content;

                        auto md_file = md4cpp::parse_file(lf->get_filename(),
                                                          md_res.mpr_content);
                        md_res.mpr_frontmatter
                            = md_file.f_frontmatter.to_string();
                        md_res.mpr_frontmatter_format
                            = md_file.f_frontmatter_format;

                        md2attr_line mdal;

                        mdal.with_source_path(lf->get_actual_path());
                        if (this->tss_view->tc_interactive) {
                            mdal.add_lnav_script_icons();
                        }
                        auto parse_res = md4cpp::parse(md_file.f_body, mdal);
                        if (parse_res.isOk()) {
                            md_res.mpr_rendered = parse_res.unwrap();
                        } else {
                            md_res.mpr_parse_error = parse_res.unwrapErr();
                        }
                    }
                }

                if (md_res.mpr_read_error.empty()) {
                    log_info("%s: rendering markdown content of size %zu",
                             lf->get_basename().c_str(),
                             md_res.mpr_content.size());

                    stamp(*fvs);
                    fvs->fvs_text_source
                        = std::make_unique<plain_text_source>();
                    fvs->fvs_text_source->set_text_format(
                        lf->get_text_format());
                    if (md_res.mpr_rendered) {
                        auto& lf_meta = lf->get_embedded_metadata();

                        fvs->fvs_text_source->replace_with(
                            md_res.mpr_rendered.value());
                        if (!md_res.mpr_frontmatter.empty()) {
                            lf_meta["net.daringfireball.markdown.frontmatter"]
                                = {
                                    md_res.mpr_frontmatter_format,
                                    md_res.mpr_frontmatter,
                                };
                        }

                        lnav::events::publish(
                            lnav_db,
                            lnav::events::file::format_detected{
                                lf->get_filename(),
                                fmt::to_string(lf->get_text_format().value_or(
                                    text_format_t::TF_BINARY)),
                            });
                    } else {
                        auto view_content
                            = lnav::console::user_message::error(
                                  "unable to parse markdown file")
                                  .with_reason(md_res.mpr_parse_error)
                                  .to_attr_line();
                        view_content.append("\n").append(
                            attr_line_t::from_ansi_str(
                                md_res.mpr_content.c_str()));

                        fvs->fvs_text_source->replace_with(view_content);
                    }
                    fvs->fvs_text_source->register_view(this->tss_view);
                } else {
                    log_error("unable to read markdown file: %s -- %s",
                              lf->get_path_for_key().c_str(),
                              md_res.mpr_read_error.c_str());
                }
            } else if (file_needs_reformatting(lf) && !pf.pf_new_data) {
                if (fvs->fvs_file_size == st.st_size
                    && fvs->fvs_file_indexed_size == lf->get_index_size()
                    && fvs->fvs_mtime == st.st_mtime
                    && (!fvs->fvs_error.empty()
                        || fvs->fvs_text_source != nullptr))
                {
                    continue;
                }
                log_info("pretty file has been updated, re-rendering: %s",
                         lf->get_path_for_key().c_str());
                fvs->fvs_text_source = nullptr;
                fvs->fvs_error.clear();

                auto read_res = lf->read_file(logfile::read_format_t::plain);
                if (read_res.isOk()) {
                    auto read_file_res = read_res.unwrap();
                    if (read_file_res.rfr_range.fr_metadata.m_valid_utf) {
                        auto orig_al = attr_line_t(read_file_res.rfr_content);
                        scrub_ansi_string(orig_al.al_string, &orig_al.al_attrs);
                        data_scanner ds(orig_al.al_string);
                        pretty_printer pp(&ds, orig_al.al_attrs);
                        attr_line_t pretty_al;

                        pp.append_to(pretty_al);
                        stamp(*fvs);
                        fvs->fvs_text_source
                            = std::make_unique<plain_text_source>();
                        fvs->fvs_text_source->set_text_format(
                            lf->get_text_format());
                        fvs->fvs_text_source->register_view(this->tss_view);
                        fvs->fvs_text_source->replace_with_mutable(
                            pretty_al, lf->get_text_format());
                    } else {
                        log_error(
                            "unable to read file to pretty-print: %s -- file "
                            "is not valid UTF-8",
                            lf->get_path_for_key().c_str());
                        stamp(*fvs);
                        fvs->fvs_error = "file is not valid UTF-8";
                    }
                } else {
                    auto errmsg = read_res.unwrapErr();
                    log_error("unable to read file to pretty-print: %s -- %s",
                              lf->get_path_for_key().c_str(),
                              errmsg.c_str());
                    stamp(*fvs);
                    fvs->fvs_error = errmsg;
                }
            }
        } catch (const line_buffer::error& e) {
            drop_file(fvs);
        }
    }
    if (!closed_files.empty()) {
        callback.closed_files(closed_files);
        if (!this->tss_files.empty()) {
            this->tss_files.front()->load_into(*this->tss_view);
        }
        this->tss_view->set_needs_update();
    }

    if (retval.rr_new_data) {
        this->tss_view->search_new_data();
    }

    return retval;
}

void
textfile_sub_source::set_top_from_off(file_off_t off)
{
    auto lf = this->current_file();

    lf->line_for_offset(off) | [this, lf](auto new_top_iter) {
        auto* lfo = (line_filter_observer*) lf->get_logline_observer();
        auto new_top_opt = lfo->lfo_filter_state.content_line_to_vis_line(
            std::distance(lf->cbegin(), new_top_iter));

        if (new_top_opt) {
            this->tss_view->set_selection(vis_line_t(new_top_opt.value()));
            if (this->tss_view->is_selectable()) {
                this->tss_view->set_top(
                    this->tss_view->get_selection().value() - 2_vl, false);
            }
        }
    };
}

void
textfile_sub_source::quiesce()
{
    for (auto& lf : this->tss_files) {
        lf->fvs_file->quiesce();
    }
}

size_t
textfile_sub_source::file_view_state::text_line_count(view_mode mode) const
{
    size_t retval = 0;

    if (mode == view_mode::raw || !this->fvs_text_source) {
        const auto& lf = this->fvs_file;
        if (lf->get_text_format() == text_format_t::TF_BINARY) {
            const auto fsize = lf->get_content_size();
            retval = fsize / 16;
            if (fsize % 16) {
                retval += 1;
            }
        } else {
            auto* lfo = (line_filter_observer*) lf->get_logline_observer();
            if (lfo != nullptr) {
                retval = lfo->lfo_filter_state.tfs_index.size();
            }
        }
    } else {
        retval = this->fvs_text_source->text_line_count();
    }

    return retval;
}

size_t
textfile_sub_source::file_view_state::text_line_width(view_mode mode,
                                                      textview_curses& tc) const
{
    size_t retval = 0;
    if (mode == view_mode::raw || !this->fvs_text_source) {
        const auto& lf = this->fvs_file;
        if (lf->get_text_format() == text_format_t::TF_BINARY) {
            retval = 88;
        } else {
            retval = lf->get_longest_line_length();
        }
    } else {
        retval = this->fvs_text_source->text_line_width(tc);
    }
    return retval;
}

std::optional<vis_line_t>
textfile_sub_source::file_view_state::row_for_anchor(view_mode mode,
                                                     const std::string& id)
{
    if (mode == view_mode::rendered && this->fvs_text_source) {
        return this->fvs_text_source->row_for_anchor(id);
    }

    if (!this->fvs_metadata.m_sections_root) {
        return std::nullopt;
    }

    const auto& lf = this->fvs_file;
    const auto& meta = this->fvs_metadata;
    std::optional<vis_line_t> retval;

    auto is_ptr = startswith(id, "#/");
    if (is_ptr) {
        auto hier_sf = string_fragment::from_str(id).consume_n(2).value();
        std::vector<lnav::document::section_key_t> path;

        while (!hier_sf.empty()) {
            auto comp_pair = hier_sf.split_when(string_fragment::tag1{'/'});
            auto scan_res
                = scn::scan_value<int64_t>(comp_pair.first.to_string_view());
            if (scan_res && scan_res->range().empty()) {
                path.emplace_back(scan_res->value());
            } else {
                stack_buf allocator;
                path.emplace_back(
                    json_ptr::decode(comp_pair.first, allocator).to_string());
            }
            hier_sf = comp_pair.second;
        }

        auto lookup_res = lnav::document::hier_node::lookup_path(
            meta.m_sections_root.get(), path);
        if (lookup_res) {
            auto ll_opt = lf->line_for_offset(lookup_res.value()->hn_start);
            if (ll_opt != lf->end()) {
                retval
                    = vis_line_t(std::distance(lf->cbegin(), ll_opt.value()));
            }
        }

        return retval;
    }

    lnav::document::hier_node::depth_first(
        meta.m_sections_root.get(),
        [lf, &id, &retval](const lnav::document::hier_node* node) {
            for (const auto& child_pair : node->hn_named_children) {
                const auto& child_anchor = to_anchor_string(child_pair.first);

                if (child_anchor != id) {
                    continue;
                }

                auto ll_opt = lf->line_for_offset(child_pair.second->hn_start);
                if (ll_opt != lf->end()) {
                    retval = vis_line_t(
                        std::distance(lf->cbegin(), ll_opt.value()));
                }
                break;
            }
        });

    return retval;
}

std::optional<vis_line_t>
textfile_sub_source::row_for_anchor(const std::string& id)
{
    const auto curr_iter = this->current_file_state();
    if (curr_iter == this->tss_files.end() || id.empty()) {
        return std::nullopt;
    }

    return (*curr_iter)->row_for_anchor(this->tss_view_mode, id);
}

static void
anchor_generator(std::unordered_set<std::string>& retval,
                 std::vector<std::string>& comps,
                 size_t& max_depth,
                 lnav::document::hier_node* hn)
{
    if (hn->hn_named_children.empty()) {
        if (hn->hn_children.empty()) {
            if (retval.size() >= 250 || comps.empty()) {
            } else if (comps.size() == 1) {
                retval.emplace(text_anchors::to_anchor_string(comps.front()));
            } else {
                retval.emplace(
                    fmt::format(FMT_STRING("#/{}"),
                                fmt::join(comps.begin(), comps.end(), "/")));
            }
            max_depth = std::max(max_depth, comps.size());
        } else {
            int index = 0;
            for (const auto& child : hn->hn_children) {
                comps.emplace_back(fmt::to_string(index));
                anchor_generator(retval, comps, max_depth, child.get());
                comps.pop_back();
            }
        }
    } else {
        for (const auto& [child_name, child_node] : hn->hn_named_children) {
            comps.emplace_back(child_name);
            anchor_generator(retval, comps, max_depth, child_node);
            comps.pop_back();
        }
        if (max_depth > 1) {
            retval.emplace(
                fmt::format(FMT_STRING("#/{}"),
                            fmt::join(comps.begin(), comps.end(), "/")));
        }
    }
}

std::unordered_set<std::string>
textfile_sub_source::get_anchors()
{
    std::unordered_set<std::string> retval;

    const auto curr_iter = this->current_file_state();
    if (curr_iter == this->tss_files.end()) {
        return retval;
    }

    if (this->tss_view_mode == view_mode::rendered
        && (*curr_iter)->fvs_text_source)
    {
        return (*curr_iter)->fvs_text_source->get_anchors();
    }

    const auto& meta = (*curr_iter)->fvs_metadata;
    if (meta.m_sections_root == nullptr) {
        return retval;
    }

    std::vector<std::string> comps;
    size_t max_depth = 0;
    anchor_generator(retval, comps, max_depth, meta.m_sections_root.get());

    return retval;
}

struct tfs_time_cmp {
    bool operator()(int32_t lhs, const timeval& rhs) const
    {
        auto ll = this->ttc_logfile->begin() + this->ttc_index[lhs];
        return ll->get_timeval() < rhs;
    }

    logfile* ttc_logfile;
    std::vector<uint32_t>& ttc_index;
};

std::optional<vis_line_t>
textfile_sub_source::row_for_time(timeval time_bucket)
{
    auto lf = this->current_file();
    if (!lf || !lf->has_line_metadata()) {
        return std::nullopt;
    }

    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    auto& tfs = lfo->lfo_filter_state.tfs_index;
    auto lb = std::lower_bound(
        tfs.begin(), tfs.end(), time_bucket, tfs_time_cmp{lf.get(), tfs});
    if (lb != tfs.end()) {
        return vis_line_t{(int) std::distance(tfs.begin(), lb)};
    }

    return std::nullopt;
}

std::optional<text_time_translator::row_info>
textfile_sub_source::time_for_row(vis_line_t row)
{
    auto lf = this->current_file();
    if (!lf || !lf->has_line_metadata()) {
        return std::nullopt;
    }

    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    if (row < 0_vl || row >= (ssize_t) lfo->lfo_filter_state.tfs_index.size()) {
        return std::nullopt;
    }
    auto row_id = lfo->lfo_filter_state.tfs_index[row];
    auto ll_iter = lf->begin() + row_id;
    return row_info{
        ll_iter->get_timeval(),
        row_id,
    };
}

static std::optional<vis_line_t>
to_vis_line(const std::shared_ptr<logfile>& lf, file_off_t off)
{
    auto ll_opt = lf->line_for_offset(off);
    if (ll_opt != lf->end()) {
        return vis_line_t(std::distance(lf->cbegin(), ll_opt.value()));
    }

    return std::nullopt;
}

std::optional<vis_line_t>
textfile_sub_source::adjacent_anchor(vis_line_t vl, direction dir)
{
    const auto curr_iter = this->current_file_state();
    if (curr_iter == this->tss_files.end()) {
        return std::nullopt;
    }

    const auto& lf = (*curr_iter)->fvs_file;
    log_debug("adjacent_anchor: %s:L%d:%s",
              lf->get_path_for_key().c_str(),
              (int) vl,
              dir == text_anchors::direction::prev ? "prev" : "next");
    if (this->tss_view_mode == view_mode::rendered
        && (*curr_iter)->fvs_text_source)
    {
        return (*curr_iter)->fvs_text_source->adjacent_anchor(vl, dir);
    }

    if (!(*curr_iter)->fvs_metadata.m_sections_root) {
        log_debug("  no metadata available");
        return std::nullopt;
    }

    auto& md = (*curr_iter)->fvs_metadata;
    const auto* lfo
        = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    if (vl >= (ssize_t) lfo->lfo_filter_state.tfs_index.size()
        || md.m_sections_root == nullptr)
    {
        return std::nullopt;
    }
    const auto ll_iter = lf->begin() + lfo->lfo_filter_state.tfs_index[vl];
    const auto line_offsets = lf->get_file_range(ll_iter, false);
    log_debug(
        "  range %lld:%zu", line_offsets.fr_offset, line_offsets.next_offset());
    auto path_for_line
        = md.path_for_range(line_offsets.fr_offset, line_offsets.next_offset());

    if (path_for_line.empty()) {
        log_debug("  no path found");
        const auto neighbors_res = md.m_sections_root->line_neighbors(vl);
        if (!neighbors_res) {
            return std::nullopt;
        }

        switch (dir) {
            case direction::prev: {
                if (neighbors_res->cnr_previous) {
                    return to_vis_line(
                        lf, neighbors_res->cnr_previous.value()->hn_start);
                }
                break;
            }
            case direction::next: {
                if (neighbors_res->cnr_next) {
                    return to_vis_line(
                        lf, neighbors_res->cnr_next.value()->hn_start);
                }
                if (!md.m_sections_root->hn_children.empty()) {
                    return to_vis_line(
                        lf, md.m_sections_root->hn_children[0]->hn_start);
                }
                break;
            }
        }
        return std::nullopt;
    }

    log_debug("  path for line: %s", fmt::to_string(path_for_line).c_str());
    const auto last_key = std::move(path_for_line.back());
    path_for_line.pop_back();

    const auto parent_opt = lnav::document::hier_node::lookup_path(
        md.m_sections_root.get(), path_for_line);
    if (!parent_opt) {
        log_debug("  no parent for path: %s",
                  fmt::to_string(path_for_line).c_str());
        return std::nullopt;
    }
    const auto parent = parent_opt.value();

    const auto child_hn = parent->lookup_child(last_key);
    if (!child_hn) {
        // XXX "should not happen"
        log_debug("  child not found");
        return std::nullopt;
    }

    auto neighbors_res = parent->child_neighbors(
        child_hn.value(), line_offsets.next_offset() + 1);
    if (!neighbors_res) {
        log_debug("  no neighbors found");
        return std::nullopt;
    }

    log_debug("  neighbors p:%d n:%d",
              neighbors_res->cnr_previous.has_value(),
              neighbors_res->cnr_next.has_value());
    if (neighbors_res->cnr_previous && last_key.is<std::string>()) {
        auto neighbor_sub
            = neighbors_res->cnr_previous.value()->lookup_child(last_key);
        if (neighbor_sub) {
            neighbors_res->cnr_previous = neighbor_sub;
        }
    }

    if (neighbors_res->cnr_next && last_key.is<std::string>()) {
        auto neighbor_sub
            = neighbors_res->cnr_next.value()->lookup_child(last_key);
        if (neighbor_sub) {
            neighbors_res->cnr_next = neighbor_sub;
        }
    }

    switch (dir) {
        case direction::prev: {
            if (neighbors_res->cnr_previous) {
                return to_vis_line(
                    lf, neighbors_res->cnr_previous.value()->hn_start);
            }
            break;
        }
        case direction::next: {
            if (neighbors_res->cnr_next) {
                return to_vis_line(lf,
                                   neighbors_res->cnr_next.value()->hn_start);
            }
            break;
        }
    }

    return std::nullopt;
}

std::optional<std::string>
textfile_sub_source::file_view_state::anchor_for_row(view_mode mode,
                                                     vis_line_t vl)
{
    if (mode == view_mode::rendered && this->fvs_text_source) {
        return this->fvs_text_source->anchor_for_row(vl);
    }

    if (!this->fvs_metadata.m_sections_root) {
        return std::nullopt;
    }

    const auto& lf = this->fvs_file;
    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    if (lfo == nullptr
        || vl >= (ssize_t) lfo->lfo_filter_state.tfs_index.size())
    {
        return std::nullopt;
    }
    auto& md = this->fvs_metadata;
    auto ll_iter = lf->begin() + lfo->lfo_filter_state.tfs_index[vl];
    auto line_offsets = lf->get_file_range(ll_iter, false);
    auto path_for_line
        = md.path_for_range(line_offsets.fr_offset, line_offsets.next_offset());

    if (path_for_line.empty()) {
        return std::nullopt;
    }

    if ((path_for_line.size() == 1
         || md.m_text_format == text_format_t::TF_MARKDOWN)
        && path_for_line.back().is<std::string>())
    {
        return text_anchors::to_anchor_string(
            path_for_line.back().get<std::string>());
    }

    auto comps
        = path_for_line | lnav::itertools::map([](const auto& elem) {
              return elem.match(
                  [](const std::string& str) {
                      stack_buf allocator;
                      return json_ptr::encode(str, allocator).to_string();
                  },
                  [](size_t index) { return fmt::to_string(index); });
          });

    return fmt::format(FMT_STRING("#/{}"),
                       fmt::join(comps.begin(), comps.end(), "/"));
}

std::optional<std::string>
textfile_sub_source::anchor_for_row(vis_line_t vl)
{
    const auto curr_iter = this->current_file_state();
    if (curr_iter == this->tss_files.end()) {
        return std::nullopt;
    }
    return (*curr_iter)->anchor_for_row(this->tss_view_mode, vl);
}

bool
textfile_sub_source::to_front(const std::string& filename)
{
    auto lf_opt = this->tss_files
        | lnav::itertools::find_if([&filename](const auto& elem) {
                      return elem->fvs_file->get_filename() == filename;
                  });
    if (!lf_opt) {
        return false;
    }

    this->to_front((*lf_opt.value())->fvs_file);

    return true;
}

logline*
textfile_sub_source::text_accel_get_line(vis_line_t vl)
{
    auto lf = this->current_file();
    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    return (lf->begin() + lfo->lfo_filter_state.tfs_index[vl]).base();
}

void
textfile_sub_source::set_view_mode(view_mode vm)
{
    this->tss_view_mode = vm;
    this->tss_view->set_needs_update();
}

textfile_sub_source::view_mode
textfile_sub_source::get_effective_view_mode() const
{
    auto retval = view_mode::raw;

    const auto curr_iter = this->current_file_state();
    if (curr_iter != this->tss_files.end()) {
        if (this->tss_view_mode == view_mode::rendered
            && (*curr_iter)->fvs_text_source)
        {
            retval = view_mode::rendered;
        }
    }

    return retval;
}

void
textfile_sub_source::move_to_init_location(file_iterator& iter)
{
    auto& lf = (*iter)->fvs_file;
    const auto& requested_loc = lf->get_open_options().loo_init_location;
    if ((*iter)->fvs_applied_init_location == requested_loc) {
        return;
    }

    std::optional<vis_line_t> new_sel_opt;
    require(requested_loc.valid());
    lf->get_open_options().loo_init_location.match(
        [this, &new_sel_opt, &lf](default_for_text_format def) {
            if (!this->tss_apply_default_init_location) {
                return;
            }
            auto tf = lf->get_text_format().value_or(text_format_t::TF_BINARY);
            switch (tf) {
                case text_format_t::TF_PLAINTEXT:
                case text_format_t::TF_LOG: {
                    log_info("file open request to tail");
                    auto inner_height = lf->size();
                    if (inner_height > 0) {
                        new_sel_opt = vis_line_t(inner_height) - 1_vl;
                    }
                    break;
                }
                default:
                    log_info("file open is %s, moving to top",
                             fmt::to_string(tf).c_str());
                    new_sel_opt = 0_vl;
                    break;
            }
        },
        [&new_sel_opt, &lf](file_location_tail tail) {
            log_info("file open request to tail");
            auto inner_height = lf->size();
            if (inner_height > 0) {
                new_sel_opt = vis_line_t(inner_height) - 1_vl;
            }
        },
        [this, &new_sel_opt, &iter](int vl) {
            log_info("file open request to jump to line: %d", vl);
            auto height = (*iter)->text_line_count(this->tss_view_mode);
            if (vl < 0) {
                vl += height;
                if (vl < 0) {
                    vl = 0;
                }
            }
            if (vl < height) {
                new_sel_opt = vis_line_t(vl);
            }
        },
        [this, &new_sel_opt, &iter](const std::string& loc) {
            log_info("file open request to jump to anchor: %s", loc.c_str());
            new_sel_opt = (*iter)->row_for_anchor(this->tss_view_mode, loc);
        });

    if (new_sel_opt) {
        log_info("%s", fmt::to_string(lf->get_filename()).c_str());
        log_info("  setting requested selection: %d",
                 (int) new_sel_opt.value());
        (*iter)->fvs_selection = new_sel_opt;
        log_info("  actual top is now: %d", (int) (*iter)->fvs_top);
        log_info("  actual selection is now: %d",
                 (int) (*iter)->fvs_selection.value());

        if (this->current_file() == lf) {
            this->tss_view->set_selection((*iter)->fvs_selection.value());
        }
    }
    (*iter)->fvs_applied_init_location = requested_loc;
}

textfile_header_overlay::textfile_header_overlay(textfile_sub_source* src,
                                                 text_sub_source* log_src)
    : tho_src(src), tho_log_src(log_src)
{
}

bool
textfile_header_overlay::list_static_overlay(const listview_curses& lv,
                                             media_t media,
                                             int y,
                                             int bottom,
                                             attr_line_t& value_out)
{
    if (media == media_t::display) {
        const std::vector<attr_line_t>* lines = nullptr;
        auto curr_file = this->tho_src->current_file();
        if (curr_file == nullptr) {
            if (this->tho_log_src->text_line_count() == 0) {
                lines = lnav::messages::view::no_files();
            } else {
                lines = lnav::messages::view::only_log_files();
            }
        } else if (!curr_file->get_notes().empty()) {
            this->tho_static_lines = curr_file->get_notes()
                                         .entries()
                                         .front()
                                         .second.to_attr_line()
                                         .split_lines();
            lines = &this->tho_static_lines;
        } else if (curr_file->size() == 0) {
            lines = lnav::messages::view::empty_file();
        } else if (this->tho_src->text_line_count() == 0) {
            hasher h;
            this->tho_src->update_filter_hash_state(h);
            auto curr_state = h.to_array();
            if (this->tho_static_lines.empty()
                || curr_state != this->tho_filter_state)
            {
                auto msg = lnav::console::user_message::info(
                    "All text lines are currently hidden");
                auto min_time = this->tho_src->get_min_row_time();
                if (min_time) {
                    msg.with_note(attr_line_t("Lines before ")
                                      .append_quoted(lnav::to_rfc3339_string(
                                          min_time.value()))
                                      .append(" are not being shown"));
                }
                auto max_time = this->tho_src->get_max_row_time();
                if (max_time) {
                    msg.with_note(attr_line_t("Lines after ")
                                      .append_quoted(lnav::to_rfc3339_string(
                                          max_time.value()))
                                      .append(" are not being shown"));
                }
                auto& fs = this->tho_src->get_filters();
                for (const auto& filt : fs) {
                    auto hits = this->tho_src->get_filtered_count_for(
                        filt->get_index());
                    if (filt->get_type() == text_filter::EXCLUDE && hits == 0) {
                        continue;
                    }
                    auto cmd = attr_line_t(":" + filt->to_command());
                    readline_command_highlighter(cmd, std::nullopt);
                    msg.with_note(
                        attr_line_t("Filter ")
                            .append_quoted(cmd)
                            .append(" matched ")
                            .append(lnav::roles::number(fmt::to_string(hits)))
                            .append(" line(s) "));
                }
                this->tho_static_lines = msg.to_attr_line().split_lines();
                this->tho_filter_state = curr_state;
            }

            lines = &this->tho_static_lines;
        }

        if (lines != nullptr && y < (ssize_t) lines->size()) {
            value_out = lines->at(y);
            value_out.with_attr_for_all(VC_ROLE.value(role_t::VCR_STATUS));
            if (y == (ssize_t) lines->size() - 1) {
                value_out.with_attr_for_all(
                    VC_STYLE.value(text_attrs::with_underline()));
            }
            return true;
        }
    }

    if (this->tho_src->text_line_count() > 0) {
        auto& tc
            = dynamic_cast<textview_curses&>(const_cast<listview_curses&>(lv));
        const auto& sticky_bv = tc.get_bookmarks()[&textview_curses::BM_STICKY];
        if (!sticky_bv.empty()) {
            auto top = lv.get_top();
            int sticky_index = 0;
            for (auto iter = sticky_bv.bv_tree.begin();
                 iter != sticky_bv.bv_tree.end();
                 ++iter)
            {
                if (*iter >= top) {
                    break;
                }
                if (y == sticky_index) {
                    tc.textview_value_for_row(*iter, value_out);
                    value_out.with_attr_for_all(
                        VC_ROLE.value(role_t::VCR_STATUS));
                    auto next_iter = std::next(iter);
                    if (next_iter == sticky_bv.bv_tree.end()
                        || *next_iter >= top)
                    {
                        value_out.with_attr_for_all(
                            VC_STYLE.value(text_attrs::with_underline()));
                    }
                    return true;
                }
                sticky_index++;
            }
        }
    }

    if (y != 0) {
        return false;
    }

    const auto lf = this->tho_src->current_file();
    if (lf == nullptr) {
        return false;
    }

    if (media == media_t::display
        && lf->get_text_format() != text_format_t::TF_MARKDOWN
        && this->tho_src->get_effective_view_mode()
            == textfile_sub_source::view_mode::rendered)
    {
        auto ta = text_attrs::with_underline();
        value_out.append("\u24d8"_info)
            .append(" The following is a rendered view of the content.  Use ")
            .append(lnav::roles::quoted_code(":set-text-view-mode raw"))
            .append(" to view the raw version of this text")
            .with_attr_for_all(VC_ROLE.value(role_t::VCR_STATUS_INFO))
            .with_attr_for_all(VC_STYLE.value(ta));
        return true;
    }

    if (lf->get_text_format() != text_format_t::TF_BINARY) {
        return false;
    }

    {
        attr_line_builder alb(value_out);
        {
            auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_TABLE_HEADER));
            alb.appendf(FMT_STRING("{:>16} "), "File Offset");
        }
        size_t byte_off = 0;
        for (size_t lpc = 0; lpc < 16; lpc++) {
            auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_FILE_OFFSET));
            if (byte_off == 8) {
                alb.append(" ");
            }
            alb.appendf(FMT_STRING(" {:0>2x}"), lpc);
            byte_off += 1;
        }
        {
            auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_TABLE_HEADER));
            alb.appendf(FMT_STRING("  {:^17}"), "ASCII");
        }
    }
    value_out.with_attr_for_all(VC_STYLE.value(text_attrs::with_underline()));
    return true;
}

std::optional<attr_line_t>
textfile_header_overlay::list_header_for_overlay(const listview_curses& lv,
                                                 media_t media,
                                                 vis_line_t line)
{
    return this->tho_hex_line_header;
}

void
textfile_header_overlay::list_value_for_overlay(
    const listview_curses& lv,
    vis_line_t line,
    std::vector<attr_line_t>& value_out)
{
    if (line != lv.get_selection()) {
        return;
    }

    if (this->tho_src->empty() || line < 0) {
        value_out.clear();
        return;
    }

    const auto curr_iter = this->tho_src->current_file_state();
    if (this->tho_src->tss_view_mode == textfile_sub_source::view_mode::rendered
        && (*curr_iter)->fvs_text_source)
    {
        return;
    }
    const auto& lf = (*curr_iter)->fvs_file;
    if (lf->get_text_format() == text_format_t::TF_BINARY) {
        return;
    }

    auto* lfo = dynamic_cast<line_filter_observer*>(lf->get_logline_observer());
    if (lfo == nullptr
        || line >= (ssize_t) lfo->lfo_filter_state.tfs_index.size())
    {
        value_out.clear();
        return;
    }

    const auto ll = lf->begin() + lfo->lfo_filter_state.tfs_index[line];
    if (ll->is_valid_utf()) {
        return;
    }

    auto read_opts = subline_options{};
    read_opts.scrub_invalid_utf8 = false;
    auto read_result = lf->read_line(ll, read_opts);
    if (read_result.isErr()) {
        return;
    }

    auto sbr = read_result.unwrap();
    attr_line_t al;
    attr_line_builder alb(al);
    alb.append_as_hexdump(sbr.to_string_fragment());
    this->tho_hex_line_header
        = attr_line_t(" Line ")
              .append(lnav::roles::number(fmt::to_string(line + 1)))
              .append(" at file offset ")
              .append(lnav::roles::number(fmt::to_string(ll->get_offset())))
              .append(
                  " contains invalid UTF-8 content, the following is a hex "
                  "dump of the line");
    al.split_lines(value_out);
}
