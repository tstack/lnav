/**
 * Copyright (c) 2023, Timothy Stack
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
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include "timeline_source.hh"

#include <time.h>

#include "base/auto_mem.hh"
#include "base/date_time_scanner.hh"
#include "base/humanize.hh"
#include "base/humanize.time.hh"
#include "base/itertools.enumerate.hh"
#include "base/itertools.hh"
#include "base/keycodes.hh"
#include "base/math_util.hh"
#include "command_executor.hh"
#include "lnav.hh"
#include "lnav_util.hh"
#include "logline_window.hh"
#include "md4cpp.hh"
#include "pcrepp/pcre2pp.hh"
#include "readline_highlighters.hh"
#include "session_data.hh"
#include "sql_util.hh"
#include "sysclip.hh"
#include "tlx/container/btree_map.hpp"
#include "vtab_module.hh"

using namespace std::chrono_literals;
using namespace lnav::roles::literals;
using namespace md4cpp::literals;

static const std::vector<std::chrono::microseconds> TIME_SPANS = {
    500us, 1ms,   100ms, 500ms, 1s, 5s, 10s, 15s,     30s,      1min,
    5min,  15min, 1h,    2h,    4h, 8h, 24h, 7 * 24h, 30 * 24h, 365 * 24h,
};

static constexpr size_t MAX_OPID_WIDTH = 80;
static constexpr size_t MAX_DESC_WIDTH = 256;
static constexpr int CHART_INDENT = 24;

enum class msg_id_type {
    opid,
    thread_id,
};

/**
 * The message's opid or thread id, taken from the ids recorded while the
 * file was indexed so that the message doesn't have to be read and
 * annotated, unless they weren't recorded for it.  The key points into the
 * file or the message, so it's only good while they are.
 */
static std::optional<string_key>
msg_id(const logline_window::logmsg_info& msg_line, msg_id_type type)
{
    auto* lf = msg_line.get_file_ptr();
    const auto& line_ids = lf->get_line_ids();
    const auto& runs = type == msg_id_type::opid ? line_ids.li_opids
                                                 : line_ids.li_tids;
    const auto* key = runs.get(msg_line.get_file_line_number());

    if (key != nullptr) {
        if (key->is_valid()) {
            return *key;
        }
        if (type == msg_id_type::opid && lf->may_have_user_opids()) {
            // The format's opid wins over the user's, as in get_values().
            auto bm_opt = msg_line.get_metadata();
            if (bm_opt && !bm_opt.value()->bm_opid.empty()) {
                return string_key::from(
                    string_fragment::from_str(bm_opt.value()->bm_opid));
            }
        }
        return std::nullopt;
    }

    const auto& lvv = msg_line.get_values();
    if (type == msg_id_type::opid) {
        if (lvv.lvv_opid_value) {
            return string_key::from(lvv.lvv_opid_value.value());
        }
    } else if (lvv.lvv_thread_id_value) {
        return string_key::from(lvv.lvv_thread_id_value.value());
    }
    return std::nullopt;
}

size_t
abbrev_ftime(char* datebuf, size_t db_size, const tm& lb_tm, const tm& dt)
{
    char lb_fmt[32] = " ";
    bool same = true;

    if (lb_tm.tm_year == dt.tm_year) {
        strcat(lb_fmt, "    ");
    } else {
        same = false;
        strcat(lb_fmt, "%Y");
    }
    if (same && lb_tm.tm_mon == dt.tm_mon) {
        strcat(lb_fmt, "   ");
    } else {
        if (!same) {
            strcat(lb_fmt, "-");
        }
        same = false;
        strcat(lb_fmt, "%m");
    }
    if (same && lb_tm.tm_mday == dt.tm_mday) {
        strcat(lb_fmt, "   ");
    } else {
        if (!same) {
            strcat(lb_fmt, "-");
        }
        same = false;
        strcat(lb_fmt, "%d");
    }
    if (same && lb_tm.tm_hour == dt.tm_hour) {
        strcat(lb_fmt, "   ");
    } else {
        if (!same) {
            strcat(lb_fmt, "T");
        }
        same = false;
        strcat(lb_fmt, "%H");
    }
    if (same && lb_tm.tm_min == dt.tm_min) {
        strcat(lb_fmt, "   ");
    } else {
        if (!same) {
            strcat(lb_fmt, ":");
        }
        same = false;
        strcat(lb_fmt, "%M");
    }
    return strftime(datebuf, db_size, lb_fmt, &dt);
}

std::vector<attr_line_t>
timeline_preview_overlay::list_overlay_menu(const listview_curses& lv,
                                            vis_line_t line)
{
    static constexpr auto MENU_WIDTH = 25;

    const auto* tc = dynamic_cast<const textview_curses*>(&lv);
    std::vector<attr_line_t> retval;

    if (tc->tc_text_selection_active || !tc->tc_selected_text) {
        return retval;
    }

    const auto& sti = tc->tc_selected_text.value();

    if (sti.sti_line != line) {
        return retval;
    }
    auto title = " Actions "_status_title;
    auto left = std::max(0, sti.sti_x - 2);
    auto dim = lv.get_dimensions();
    auto menu_line = vis_line_t{1};

    if (left + MENU_WIDTH >= dim.second) {
        left = dim.second - MENU_WIDTH;
    }

    this->los_menu_items.clear();

    retval.emplace_back(attr_line_t().pad_to(left).append(title));
    {
        auto start = left;
        attr_line_t al;

        al.append(":clipboard:"_emoji)
            .append(" Copy  ")
            .with_attr_for_all(VC_ROLE.value(role_t::VCR_STATUS));
        this->los_menu_items.emplace_back(
            menu_line,
            line_range{start, start + (int) al.length()},
            [](const std::string& value) {
                auto clip_res = sysclip::open(sysclip::type_t::GENERAL);
                if (clip_res.isErr()) {
                    log_error("unable to open clipboard: %s",
                              clip_res.unwrapErr().c_str());
                    return;
                }

                auto clip_pipe = clip_res.unwrap();
                fwrite(value.c_str(), 1, value.length(), clip_pipe.in());
            });
        retval.emplace_back(attr_line_t().pad_to(left).append(al));
    }

    return retval;
}

timeline_header_overlay::timeline_header_overlay(
    const std::shared_ptr<timeline_source>& src)
    : gho_src(src)
{
}

bool
timeline_header_overlay::list_static_overlay(const listview_curses& lv,
                                             media_t media,
                                             int y,
                                             int bottom,
                                             attr_line_t& value_out)
{
    if (this->gho_src->ts_rebuild_in_progress) {
        return false;
    }

    if (this->gho_src->ts_time_order.empty()) {
        if (y == 0) {
            this->gho_static_lines.clear();

            if (this->gho_src->ts_rebuild_interrupted) {
                auto um = lnav::console::user_message::warning(
                              "The timeline is empty because loading was "
                              "interrupted")
                              .with_help(attr_line_t("Use ")
                                             .append(":reload-view"_keyword)
                                             .append(" to load it again"));
                this->gho_static_lines = um.to_attr_line().split_lines();
            } else if (this->gho_src->ts_filtered_count > 0) {
                auto um = lnav::console::user_message::warning(
                    attr_line_t()
                        .append(lnav::roles::number(
                            fmt::to_string(this->gho_src->ts_filtered_count)))
                        .append(" operations have been filtered out"));
                auto min_time = this->gho_src->get_min_row_time();
                if (min_time) {
                    um.with_note(attr_line_t("Operations before ")
                                     .append_quoted(lnav::to_rfc3339_string(
                                         min_time.value()))
                                     .append(" are not being shown"));
                }
                auto max_time = this->gho_src->get_max_row_time();
                if (max_time) {
                    um.with_note(attr_line_t("Operations after ")
                                     .append_quoted(lnav::to_rfc3339_string(
                                         max_time.value()))
                                     .append(" are not being shown"));
                }

                auto& fs = this->gho_src->ts_lss.get_filters();
                for (const auto& filt : fs) {
                    auto hits = this->gho_src->ts_lss.get_filtered_count_for(
                        filt->get_index());
                    if (filt->get_type() == text_filter::EXCLUDE && hits == 0) {
                        continue;
                    }
                    auto cmd = attr_line_t(":" + filt->to_command());
                    readline_command_highlighter(cmd, std::nullopt);
                    um.with_note(
                        attr_line_t("Filter ")
                            .append_quoted(cmd)
                            .append(" matched ")
                            .append(lnav::roles::number(fmt::to_string(hits)))
                            .append(" message(s) "));
                }
                this->gho_static_lines = um.to_attr_line().split_lines();
            } else {
                auto um
                    = lnav::console::user_message::error("No operations found");
                if (this->gho_src->ts_lss.size() > 0) {
                    um.with_note("The loaded logs do not define any OP IDs")
                        .with_help(attr_line_t("An OP ID can manually be set "
                                               "by performing an ")
                                       .append("UPDATE"_keyword)
                                       .append(" on a log vtable, such as ")
                                       .append("all_logs"_symbol));
                } else {
                    um.with_note(
                        "Operations are found in log files and none are loaded "
                        "right now");
                }

                this->gho_static_lines = um.to_attr_line().split_lines();
            }
        }

        if (y < this->gho_static_lines.size()) {
            value_out = this->gho_static_lines[y];
            return true;
        }

        return false;
    }

    auto [height, width] = lv.get_dimensions();
    if (width <= CHART_INDENT) {
        return false;
    }

    if (y == 0) {
        auto sel = lv.get_selection().value_or(0_vl);
        if (sel < this->gho_src->tss_view->get_top()) {
            return true;
        }
        const auto& row = *this->gho_src->ts_time_order[sel];
        auto tr = row.or_value.otr_range;
        auto [lb, ub] = this->gho_src->get_time_bounds_for(sel);
        auto sel_begin_us = tr.tr_begin - lb;
        auto sel_end_us = tr.tr_end - lb;

        require(sel_begin_us >= 0us);
        require(sel_end_us >= 0us);

        value_out.append("   Duration   "_h1)
            .append("|", VC_GRAPHIC.value(NCACS_VLINE))
            .append(" ")
            .append("\u2718"_error)
            .append("\u25b2"_warning)
            .append(" ")
            .append("|", VC_GRAPHIC.value(NCACS_VLINE))
            .append(" ")
            .append("Item"_h1);
        auto line_width = CHART_INDENT;
        auto mark_width = (double) (width - line_width);
        double span = (ub - lb).count();
        if (span < 1.0) {
            span = 1.0;
        }
        auto us_per_ch
            = std::chrono::microseconds{(int64_t) ceil(span / mark_width)};
        require(us_per_ch > 0us);
        auto us_per_inc = us_per_ch * 10;
        auto lr = line_range{
            static_cast<int>(CHART_INDENT + floor(sel_begin_us / us_per_ch)),
            static_cast<int>(CHART_INDENT + ceil(sel_end_us / us_per_ch)),
            line_range::unit::codepoint,
        };
        if (lr.lr_start == lr.lr_end) {
            lr.lr_end += 1;
        }
        if (lr.lr_end > width) {
            lr.lr_end = -1;
        }
        require(lr.lr_start >= 0);
        value_out.get_attrs().emplace_back(
            lr, VC_ROLE.value(role_t::VCR_CURSOR_LINE));
        auto total_us = std::chrono::microseconds{0};
        std::vector<std::string> durations;
        auto remaining_width = mark_width - 10;
        auto max_width = size_t{0};
        while (remaining_width > 0) {
            total_us += us_per_inc;
            auto dur = humanize::time::duration::from(total_us);
            if (us_per_inc > 24 * 1h) {
                dur.with_resolution(24 * 1h);
            } else if (us_per_inc > 1h) {
                dur.with_resolution(1h);
            } else if (us_per_inc > 1min) {
                dur.with_resolution(1min);
            } else if (us_per_inc > 2s) {
                dur.with_resolution(1s);
            }
            durations.emplace_back(dur.to_string());
            max_width = std::max(durations.back().size(), max_width);
            remaining_width -= 10;
        }
        for (auto& label : durations) {
            line_width += 10;
            value_out.pad_to(line_width)
                .append("|", VC_GRAPHIC.value(NCACS_VLINE))
                .append(max_width - label.size(), ' ')
                .append(label);
        }

        auto hdr_attrs = text_attrs::with_underline();
        value_out.with_attr_for_all(VC_STYLE.value(hdr_attrs))
            .with_attr_for_all(VC_ROLE.value(role_t::VCR_STATUS_INFO));

        return true;
    }

    const auto metric_count
        = static_cast<int>(this->gho_src->ts_metrics.size());
    if (y >= 1 && y <= metric_count) {
        const auto& ms = this->gho_src->ts_metrics[y - 1];
        auto sel = lv.get_selection().value_or(0_vl);
        auto [lb, ub] = this->gho_src->get_time_bounds_for(sel);
        auto mark_width = static_cast<int>(width) - CHART_INDENT;
        double span = (ub - lb).count();
        if (span < 1.0) {
            span = 1.0;
        }
        auto us_per_ch
            = std::chrono::microseconds{(int64_t) ceil(span / mark_width)};
        if (us_per_ch <= 0us) {
            us_per_ch = 1us;
        }

        attr_line_t row_line;
        row_line.append(" ").append(attr_line_t::from_table_cell_content(
            string_fragment::from_str(ms.ms_def.md_label), CHART_INDENT - 1));
        row_line.pad_to(CHART_INDENT);

        if (!ms.ms_matched) {
            // The requested shorthand name doesn't match any column
            // in any currently-loaded metric file.  Render an inline
            // error on the row rather than complaining at command
            // time — the expected file may not have been opened or
            // indexed yet.
            row_line.append(" no metric named ")
                .append(lnav::roles::identifier(ms.ms_def.md_label))
                .append(" in any loaded file")
                .with_attr_for_all(VC_ROLE.value(role_t::VCR_ERROR));
            value_out = std::move(row_line);
            return true;
        }
        if (!ms.ms_error.empty()) {
            // SQL metric failed at collect time — query prepared at
            // command time but something in the tables it touches has
            // since changed.  Put the sqlite error on the row so it's
            // visible without the user having to go look for it.
            row_line.append(" SQL error: ")
                .append(ms.ms_error)
                .with_attr_for_all(VC_ROLE.value(role_t::VCR_ERROR));
            value_out = std::move(row_line);
            return true;
        }

        // Bucket samples in [lb, ub] by us_per_ch, using max
        // aggregation.  Scale against the metric's global min/max
        // (populated from logfile_value_stats at collect time) so the
        // bar heights stay stable as the user scrolls — a sample
        // doesn't shift height just because other samples are in view.
        std::vector<double> buckets(mark_width,
                                    std::numeric_limits<double>::quiet_NaN());
        // Track the most recent sample before the window and whether
        // any sample exists after it, to bridge a zoom that falls
        // entirely between two sample points.  Samples arrive in
        // ORDER BY log_time, so the last pre-window value seen is the
        // most recent one.
        double pre_val = std::numeric_limits<double>::quiet_NaN();
        bool has_post = false;
        bool any_in_window = false;
        for (const auto& [ts, v] : ms.ms_samples) {
            if (ts < lb) {
                pre_val = v;
                continue;
            }
            if (ts >= ub) {
                has_post = true;
                break;
            }
            any_in_window = true;
            auto idx = static_cast<int>((ts - lb).count() / us_per_ch.count());
            if (idx < 0 || idx >= mark_width) {
                continue;
            }
            if (std::isnan(buckets[idx]) || v > buckets[idx]) {
                buckets[idx] = v;
            }
        }
        // If we have a pre-window sample and there's evidence the
        // signal continues through the window (in-window or post-window
        // sample), seed bucket 0 with the pre-window value so LOCF
        // fills from the start.
        if (!std::isnan(pre_val) && (any_in_window || has_post)
            && std::isnan(buckets[0]))
        {
            buckets[0] = pre_val;
        }
        // Last-value-carried-forward between adjacent samples, so
        // gauge-style metrics appear continuous.
        int last_idx = -1;
        double last_val = std::numeric_limits<double>::quiet_NaN();
        for (int i = 0; i < mark_width; i++) {
            if (!std::isnan(buckets[i])) {
                if (last_idx >= 0) {
                    for (int j = last_idx + 1; j < i; j++) {
                        buckets[j] = last_val;
                    }
                }
                last_idx = i;
                last_val = buckets[i];
            }
        }
        // If data continues past the window, fill trailing NaNs with
        // the last in-window value.
        if (has_post && last_idx >= 0) {
            for (int j = last_idx + 1; j < mark_width; j++) {
                buckets[j] = last_val;
            }
        }

        // Derive a stable color from the metric label so the sparkline
        // and the matching status-bar value share the same hue without
        // depending on insertion order.
        const auto metric_attrs
            = view_colors::singleton().attrs_for_ident(ms.ms_def.md_label);

        const bool have_range
            = !std::isnan(ms.ms_min) && !std::isnan(ms.ms_max);

        for (int x = 0; x < mark_width; x++) {
            const double v = buckets[x];
            if (std::isnan(v) || !have_range) {
                row_line.append(" ");
                continue;
            }
            // humanize::sparkline scales between the metric's global
            // min/max and preserves the 0=absent / at-min=▁ / at-max=█
            // convention.
            row_line.append(humanize::sparkline(v, ms.ms_max, ms.ms_min));
        }

        row_line.with_attr_for_all(VC_STYLE.value(metric_attrs));
        value_out = std::move(row_line);
        return true;
    }

    auto& tc = dynamic_cast<textview_curses&>(const_cast<listview_curses&>(lv));
    const auto& sticky_bv = tc.get_bookmarks()[&textview_curses::BM_STICKY];
    auto top = lv.get_top();
    auto sticky_range = sticky_bv.equal_range(0_vl, top);
    auto sticky_index = y - 1 - metric_count;
    if (sticky_index < static_cast<int>(
            std::distance(sticky_range.first, sticky_range.second)))
    {
        auto iter = std::next(sticky_range.first, sticky_index);
        tc.textview_value_for_row(*iter, value_out);
        value_out.with_attr_for_all(VC_ROLE.value(role_t::VCR_STATUS));
        auto next_iter = std::next(iter);
        if (next_iter == sticky_range.second) {
            value_out.with_attr_for_all(
                VC_STYLE.value(text_attrs::with_underline()));
        }
        return true;
    }

    return false;
}
void
timeline_header_overlay::list_value_for_overlay(
    const listview_curses& lv,
    vis_line_t line,
    std::vector<attr_line_t>& value_out)
{
    if (!this->gho_show_details) {
        return;
    }

    if (lv.get_selection() != line) {
        return;
    }

    if (this->gho_src->ts_rebuild_in_progress
        || line >= this->gho_src->ts_time_order.size())
    {
        return;
    }

    const auto& row = *this->gho_src->ts_time_order[line];

    if (row.or_value.otr_sub_ops.size() <= 1) {
        return;
    }

    auto width = lv.get_dimensions().second;

    if (width < 37) {
        return;
    }

    width -= 37;
    double span = row.or_value.otr_range.duration().count();
    double per_ch = span / (double) width;

    for (const auto& sub : row.or_value.otr_sub_ops) {
        value_out.resize(value_out.size() + 1);

        auto& al = value_out.back();
        auto& attrs = al.get_attrs();
        auto total_msgs = sub.ostr_level_stats.lls_total_count;
        auto duration = sub.ostr_range.tr_end - sub.ostr_range.tr_begin;
        auto duration_str
            = fmt::format(FMT_STRING(" {: >13}"),
                          humanize::time::duration::from(duration).to_string());
        al.pad_to(14)
            .append(duration_str, VC_ROLE.value(role_t::VCR_OFFSET_TIME))
            .append(" ")
            .append(lnav::roles::error(humanize::sparkline(
                sub.ostr_level_stats.lls_error_count, total_msgs)))
            .append(lnav::roles::warning(humanize::sparkline(
                sub.ostr_level_stats.lls_warning_count, total_msgs)))
            .append(" ")
            .append(lnav::roles::identifier(sub.ostr_subid.to_string()))
            .append(row.or_max_subid_width
                        - sub.ostr_subid.utf8_length().unwrapOr(
                            row.or_max_subid_width),
                    ' ')
            .append(sub.ostr_description);
        al.with_attr_for_all(VC_ROLE.value(role_t::VCR_COMMENT));

        auto start_diff = (double) (sub.ostr_range.tr_begin
                                    - row.or_value.otr_range.tr_begin)
                              .count();
        auto end_diff
            = (double) (sub.ostr_range.tr_end - row.or_value.otr_range.tr_begin)
                  .count();

        auto lr = line_range{
            (int) (32 + (start_diff / per_ch)),
            (int) (32 + (end_diff / per_ch)),
            line_range::unit::codepoint,
        };

        if (lr.lr_start == lr.lr_end) {
            lr.lr_end += 1;
        }

        attrs.emplace_back(lr, VC_ROLE.value(role_t::VCR_TIMELINE_BAR));
    }
    if (!value_out.empty()) {
        value_out.back().get_attrs().emplace_back(
            line_range{0, -1}, VC_STYLE.value(text_attrs::with_underline()));
    }
}

std::optional<attr_line_t>
timeline_header_overlay::list_header_for_overlay(const listview_curses& lv,
                                                 media_t media,
                                                 vis_line_t line)
{
    if (lv.get_overlay_selection()) {
        return attr_line_t("\u258C Sub-operations: Press ")
            .append("Esc"_hotkey)
            .append(" to exit this panel");
    }
    return attr_line_t("\u258C Sub-operations: Press ")
        .append("CTRL-]"_hotkey)
        .append(" to focus on this panel");
}

timeline_source::timeline_source(textview_curses& log_view,
                                 logfile_sub_source& lss,
                                 textview_curses& preview_view,
                                 plain_text_source& preview_source,
                                 statusview_curses& preview_status_view,
                                 timeline_status_source& preview_status_source)
    : ts_log_view(log_view), ts_lss(lss), ts_preview_view(preview_view),
      ts_preview_source(preview_source),
      ts_preview_status_view(preview_status_view),
      ts_preview_status_source(preview_status_source)
{
    this->tss_supports_filtering = true;
    this->ts_preview_view.set_overlay_source(&this->ts_preview_overlay);
}

std::optional<timeline_source::row_type>
timeline_source::row_type_from_string(const std::string& str)
{
    if (str == "logfile") {
        return row_type::logfile;
    }
    if (str == "thread") {
        return row_type::thread;
    }
    if (str == "opid") {
        return row_type::opid;
    }
    if (str == "tag") {
        return row_type::tag;
    }
    if (str == "partition") {
        return row_type::partition;
    }
    if (str == "search") {
        return row_type::search;
    }
    return std::nullopt;
}

const char*
timeline_source::row_type_to_string(row_type rt)
{
    switch (rt) {
        case row_type::logfile:
            return "logfile";
        case row_type::thread:
            return "thread";
        case row_type::opid:
            return "opid";
        case row_type::tag:
            return "tag";
        case row_type::partition:
            return "partition";
        case row_type::search:
            return "search";
    }
    return "unknown";
}

void
timeline_source::set_row_type_visibility(row_type rt, bool visible)
{
    if (visible) {
        this->ts_hidden_row_types.erase(rt);
    } else {
        this->ts_hidden_row_types.insert(rt);
    }
}

bool
timeline_source::is_row_type_visible(row_type rt) const
{
    return this->ts_hidden_row_types.find(rt)
        == this->ts_hidden_row_types.end();
}

bool
timeline_source::list_input_handle_key(listview_curses& lv, const ncinput& ch)
{
    switch (ch.eff_text[0]) {
        case 'q':
        case KEY_ESCAPE: {
            if (this->ts_preview_focused) {
                this->ts_preview_focused = false;
                this->ts_preview_view.set_height(5_vl);
                this->ts_preview_status_view.set_enabled(
                    this->ts_preview_focused);
                this->tss_view->set_enabled(!this->ts_preview_focused);
                return true;
            }
            break;
        }
        case '\n':
        case '\r':
        case NCKEY_ENTER: {
            this->ts_preview_focused = !this->ts_preview_focused;
            this->ts_preview_status_view.set_enabled(this->ts_preview_focused);
            this->tss_view->set_enabled(!this->ts_preview_focused);
            if (this->ts_preview_focused) {
                auto height = this->tss_view->get_dimensions().first;

                if (height > 5) {
                    this->ts_preview_view.set_height(height / 2_vl);
                }
            } else {
                this->ts_preview_view.set_height(5_vl);
            }
            return true;
        }
    }
    if (this->ts_preview_focused) {
        return this->ts_preview_view.handle_key(ch);
    }

    return false;
}

bool
timeline_source::text_handle_mouse(
    textview_curses& tc,
    const listview_curses::display_line_content_t&,
    mouse_event& me)
{
    auto nci = ncinput{};
    if (me.is_double_click_in(mouse_button_t::BUTTON_LEFT, line_range{0, -1})) {
        nci.id = '\r';
        nci.eff_text[0] = '\r';
        this->list_input_handle_key(tc, nci);
    }

    return false;
}

std::pair<std::chrono::microseconds, std::chrono::microseconds>
timeline_source::get_time_bounds_for(int line)
{
    const auto low_index = this->tss_view->get_top();
    auto high_index
        = std::min(this->tss_view->get_bottom(),
                   vis_line_t((int) this->ts_time_order.size() - 1));
    if (high_index == low_index) {
        high_index = vis_line_t(this->ts_time_order.size() - 1);
    }
    const auto& low_row = *this->ts_time_order[low_index];
    const auto& high_row = *this->ts_time_order[high_index];
    auto low_us = low_row.or_value.otr_range.tr_begin;
    auto high_us = high_row.or_value.otr_range.tr_begin;

    // The window goes from the first to the last start of the rows on the
    // screen, so a long row does not squeeze the others.  But when the rows
    // start at about the same time, like the rows for files, that window is
    // too narrow to show any of them, so it is made at least as wide as the
    // shortest of them.
    std::optional<std::chrono::microseconds> shortest;
    for (auto index = low_index; index <= high_index; ++index) {
        const auto row_duration
            = this->ts_time_order[index]->or_value.otr_range.duration();
        if (row_duration > 0us && (!shortest || row_duration < shortest)) {
            shortest = row_duration;
        }
    }
    if (shortest && high_us - low_us < shortest.value()) {
        high_us = low_us + shortest.value();
    }

    auto duration = high_us - low_us;
    auto span_iter
        = std::upper_bound(TIME_SPANS.begin(), TIME_SPANS.end(), duration);
    if (span_iter == TIME_SPANS.end()) {
        --span_iter;
    }
    auto span_portion = *span_iter / 8;
    auto lb = low_us;
    lb = rounddown(lb, span_portion);
    auto ub = high_us;
    ub = roundup(ub, span_portion);

    ensure(lb <= ub);
    return {lb, ub};
}

std::optional<std::string>
timeline_source::nickname_for(const opid_row& row)
{
    switch (row.or_type) {
        case row_type::opid:
            return lnav::session::get_id_field(session_data.sd_opid_states,
                                               row.or_name.to_frag(),
                                               &id_state::is_nickname);
        case row_type::thread:
            return lnav::session::get_id_field(session_data.sd_thread_states,
                                               row.or_name.to_frag(),
                                               &id_state::is_nickname);
        case row_type::logfile:
        case row_type::tag:
        case row_type::partition:
        case row_type::search:
            break;
    }
    return std::nullopt;
}

size_t
timeline_source::text_line_count()
{
    return this->ts_time_order.size();
}

line_info
timeline_source::text_value_for_line(textview_curses& tc,
                                     int line,
                                     std::string& value_out,
                                     line_flags_t flags)
{
    if (!this->ts_rebuild_in_progress
        && line < (ssize_t) this->ts_time_order.size())
    {
        const auto& row = *this->ts_time_order[line];
        auto duration
            = row.or_value.otr_range.tr_end - row.or_value.otr_range.tr_begin;
        auto duration_str
            = fmt::format(FMT_STRING("{: >13}"),
                          humanize::time::duration::from(duration).to_string());

        this->ts_rendered_line.clear();

        auto total_msgs = row.or_value.otr_level_stats.lls_total_count;
        auto truncated_name = attr_line_t::from_table_cell_content(
            row.or_name.to_frag(), MAX_OPID_WIDTH);
        auto truncated_desc = attr_line_t::from_table_cell_content(
            row.or_description, MAX_DESC_WIDTH);
        std::optional<ui_icon_t> icon;
        auto padding = 1;
        switch (row.or_type) {
            case row_type::logfile:
                icon = ui_icon_t::file;
                break;
            case row_type::thread:
                icon = ui_icon_t::thread;
                break;
            case row_type::opid:
                padding = 3;
                break;
            case row_type::tag:
                icon = ui_icon_t::tag;
                break;
            case row_type::partition:
                icon = ui_icon_t::partition;
                break;
            case row_type::search:
                icon = ui_icon_t::search;
                break;
        }
        if (this->ts_preview_hidden_row_types.count(row.or_type) > 0) {
            this->ts_rendered_line.append(
                "-",
                VC_STYLE.value(text_attrs{
                    lnav::enums::to_underlying(text_attrs::style::blink),
                    styling::color_unit::from_palette(
                        lnav::enums::to_underlying(ansi_color::red)),
                }));
        } else {
            this->ts_rendered_line.append(" ");
        }

        this->ts_rendered_line
            .append(duration_str, VC_ROLE.value(role_t::VCR_OFFSET_TIME))
            .append("  ")
            .append(lnav::roles::error(humanize::sparkline(
                row.or_value.otr_level_stats.lls_error_count, total_msgs)))
            .append(lnav::roles::warning(humanize::sparkline(
                row.or_value.otr_level_stats.lls_warning_count, total_msgs)))
            .append("  ")
            .append(icon)
            .append(padding, ' ')
            .append(lnav::roles::identifier(truncated_name))
            .append(
                this->ts_opid_width - truncated_name.utf8_length_or_length(),
                ' ')
            .append(" ");
        // Looked up for each line drawn, and not when the rows are built, so
        // that one the user sets shows up without a rebuild.
        auto nickname = nickname_for(row);
        if (nickname) {
            this->ts_rendered_line.append(
                attr_line_t::from_table_cell_content(
                    string_fragment::from_str(nickname.value()),
                    MAX_OPID_WIDTH)
                    .with_attr_for_all(VC_STYLE.value(text_attrs::with_bold())));
            if (!truncated_desc.empty()) {
                this->ts_rendered_line.append(" - ");
            }
        }
        this->ts_rendered_line.append(truncated_desc);
        this->ts_rendered_line.with_attr_for_all(
            VC_ROLE.value(role_t::VCR_COMMENT));

        value_out = this->ts_rendered_line.get_string();
    }

    return {};
}

void
timeline_source::text_attrs_for_line(textview_curses& tc,
                                     int line,
                                     string_attrs_t& value_out)
{
    if (!this->ts_rebuild_in_progress
        && line < (ssize_t) this->ts_time_order.size())
    {
        const auto& row = *this->ts_time_order[line];

        value_out = this->ts_rendered_line.get_attrs();

        auto lr = line_range{-1, -1, line_range::unit::codepoint};
        auto [sel_lb, sel_ub]
            = this->get_time_bounds_for(tc.get_selection().value_or(0_vl));

        if (row.or_value.otr_range.tr_begin <= sel_ub
            && sel_lb <= row.or_value.otr_range.tr_end)
        {
            auto width = tc.get_dimensions().second;

            if (width > CHART_INDENT) {
                width -= CHART_INDENT;
                const double span = (sel_ub - sel_lb).count();
                auto us_per_ch = std::chrono::microseconds{
                    static_cast<int64_t>(ceil(span / (double) width))};

                if (row.or_value.otr_range.tr_begin <= sel_lb) {
                    lr.lr_start = CHART_INDENT;
                } else {
                    auto start_diff
                        = (row.or_value.otr_range.tr_begin - sel_lb);

                    lr.lr_start = CHART_INDENT + floor(start_diff / us_per_ch);
                }

                if (sel_ub < row.or_value.otr_range.tr_end) {
                    lr.lr_end = -1;
                } else {
                    auto end_diff = (row.or_value.otr_range.tr_end - sel_lb);

                    lr.lr_end = CHART_INDENT + ceil(end_diff / us_per_ch);
                    if (lr.lr_start == lr.lr_end) {
                        lr.lr_end += 1;
                    }
                }

                require(lr.lr_start >= 0);
                value_out.emplace_back(lr,
                                       VC_ROLE.value(role_t::VCR_TIMELINE_BAR));
            }
        }
        if (row.or_is_context) {
            value_out.emplace_back(line_range{0, -1},
                                   VC_ROLE.value(role_t::VCR_CONTEXT_LINE));
        }
        auto alt_row_index = line % 4;
        if (alt_row_index == 2 || alt_row_index == 3) {
            value_out.emplace_back(line_range{0, -1},
                                   VC_ROLE.value(role_t::VCR_ALT_ROW));
        }
    }
}

size_t
timeline_source::text_size_for_line(textview_curses& tc,
                                    int line,
                                    text_sub_source::line_flags_t raw)
{
    return this->ts_total_width;
}

Result<std::string, lnav::console::user_message>
timeline_source::text_reload_data(exec_context& ec)
{
    if (!this->rebuild_indexes()) {
        return ec.make_error("timeline rebuild was interrupted");
    }
    this->apply_pending_bookmarks();
    if (this->tss_view != nullptr) {
        this->tss_view->reload_data();
        this->tss_view->redo_search();
    }
    return Ok(std::string());
}

bool
timeline_source::rebuild_indexes()
{
    static auto op = lnav_operation{"timeline_rebuild"};

    auto op_guard = lnav_opid_guard::internal(op);
    auto& bm = this->tss_view->get_bookmarks();
    auto& bm_files = bm[&logfile_sub_source::BM_FILES];
    auto& bm_errs = bm[&textview_curses::BM_ERRORS];
    auto& bm_warns = bm[&textview_curses::BM_WARNINGS];
    auto& bm_meta = bm[&textview_curses::BM_META];
    auto& bm_parts = bm[&textview_curses::BM_PARTITION];

    // The rows are freed below, so a rebuild that is cut short can't leave
    // pointers to them behind.
    const auto interrupted = [this]() {
        this->ts_time_order.clear();
        this->ts_index_progress(std::nullopt);
        this->ts_rebuild_in_progress = false;
        this->ts_rebuild_interrupted = true;
        return false;
    };

    this->ts_rebuild_in_progress = true;
    this->ts_rebuild_interrupted = false;
    this->ts_id_states_seq = lnav::session::id_states_seq;

    static const bookmark_type_t* PRESERVE_TYPES[] = {
        &textview_curses::BM_USER,
        &textview_curses::BM_STICKY,
    };
    for (const auto* bm_type : PRESERVE_TYPES) {
        auto& bv = bm[bm_type];
        for (const auto& vl : bv.bv_tree) {
            auto line = static_cast<size_t>(vl);
            if (line < this->ts_time_order.size()) {
                const auto& row = *this->ts_time_order[line];
                this->ts_pending_bookmarks.emplace_back(pending_bookmark{
                    row.or_type,
                    row.or_name.to_string(),
                    bm_type,
                });
            }
        }
        bv.clear();
    }

    // Marked rows are shown even when the text filters would hide them.
    // The names point into ts_pending_bookmarks, which is not changed
    // until apply_pending_bookmarks() runs after the rebuild.
    std::set<std::pair<row_type, string_fragment>> marked_rows;
    for (const auto& pb : this->ts_pending_bookmarks) {
        if (pb.pb_mark_type == &textview_curses::BM_USER) {
            marked_rows.emplace(pb.pb_row_type,
                                string_fragment::from_str(pb.pb_row_name));
        }
    }

    bm.clear();

    this->ts_lower_bound = {};
    this->ts_upper_bound = {};
    this->ts_opid_width = 0;
    this->ts_total_width = 0;
    this->ts_filtered_count = 0;
    this->ts_active_opids.clear();
    this->ts_descriptions.clear();
    this->ts_subid_map.clear();
    this->ts_allocator.reset();
    this->ts_preview_source.clear();
    this->ts_preview_rows.clear();
    this->ts_preview_status_source.get_description().clear();

    auto min_log_time_opt = this->get_min_row_time();
    auto max_log_time_opt = this->get_max_row_time();
    auto max_desc_width = size_t{0};

    log_info("building opid table");
    auto last_log_time = std::chrono::microseconds{};
    tlx::btree_map<std::chrono::microseconds, std::string> part_map;
    {
        std::vector<logfile*> files;
        for (const auto& ld : this->ts_lss) {
            if (ld->is_visible()) {
                files.emplace_back(ld->get_file_ptr());
            }
        }
        auto on_progress
            = std::function<lnav::progress_result_t(file_off_t, file_off_t)>{};
        if (this->ts_index_progress) {
            on_progress = [this](file_off_t off, file_off_t total) {
                auto prog = progress_t{1, 1, true};
                if (total > 0) {
                    prog.p_curr = off;
                    prog.p_total = total;
                }
                return this->ts_index_progress(prog);
            };
        }
        if (!lnav::logfile_enable_caches(files, on_progress)) {
            log_debug("timeline rebuild interrupted while caching");
            return interrupted();
        }
    }
    for (const auto& [index, ld] : lnav::itertools::enumerate(this->ts_lss)) {
        if (ld->get_file_ptr() == nullptr) {
            continue;
        }
        if (!ld->is_visible()) {
            continue;
        }

        auto* lf = ld->get_file_ptr();

        const auto& mark_meta = lf->get_bookmark_metadata();
        {
            for (const auto& [line_num, line_meta] : mark_meta) {
                const auto ll = std::next(lf->begin(), line_num);
                if (!line_meta.bm_name.empty()) {
                    part_map.insert2(ll->get_time<>(), line_meta.bm_name);
                }
                for (const auto& entry : line_meta.bm_tags) {
                    auto line_time = ll->get_time<>();
                    auto tag_key = fmt::format(FMT_STRING("{}@{}:{}"),
                                               entry.te_tag,
                                               lf->get_unique_path(),
                                               line_time.count());
                    auto tag_key_sf = string_key::from(tag_key).to_owned(
                        this->ts_allocator);
                    auto tag_name_sf = string_key::from(entry.te_tag)
                                           .to_owned(this->ts_allocator);
                    auto tag_otr = opid_time_range{};
                    tag_otr.otr_range.tr_begin = line_time;
                    tag_otr.otr_range.tr_end = line_time;
                    tag_otr.otr_level_stats.update_msg_count(
                        ll->get_msg_level());
                    this->ts_active_opids.emplace(
                        tag_key_sf,
                        opid_row{
                            row_type::tag,
                            tag_name_sf,
                            tag_otr,
                            string_fragment::invalid(),
                        });
                }
            }
        }

        auto path = string_key::from(lf->get_unique_path().string())
                        .to_owned(this->ts_allocator);
        auto lf_otr = opid_time_range{};
        lf_otr.otr_range = lf->get_content_time_range();
        lf_otr.otr_level_stats = lf->get_level_stats();
        if (lf_otr.otr_range.tr_end > last_log_time) {
            last_log_time = lf_otr.otr_range.tr_end;
        }
        auto lf_row = opid_row{
            row_type::logfile,
            path,
            lf_otr,
            string_fragment::invalid(),
        };
        lf_row.or_logfile = lf;
        this->ts_active_opids.emplace(path, lf_row);

        {
            auto r_tid_map = lf->get_thread_ids().readAccess();

            for (const auto& [tid_sf, tid_meta] : r_tid_map->ltis_tid_ranges) {
                auto active_iter = this->ts_active_opids.find(tid_sf);
                if (active_iter == this->ts_active_opids.end()) {
                    auto tid = tid_sf.to_owned(this->ts_allocator);
                    auto tid_otr = opid_time_range{};
                    tid_otr.otr_range = tid_meta.titr_range;
                    tid_otr.otr_level_stats = tid_meta.titr_level_stats;
                    this->ts_active_opids.emplace(
                        tid,
                        opid_row{
                            row_type::thread,
                            tid,
                            tid_otr,
                            string_fragment::invalid(),
                        });
                } else {
                    active_iter->second.or_value.otr_range
                        |= tid_meta.titr_range;
                }
            }
        }

        auto format = lf->get_format();
        safe::ReadAccess<logfile::safe_opid_state> r_opid_map(
            ld->get_file_ptr()->get_opids());
        for (const auto& pair : r_opid_map->los_opid_ranges) {
            const opid_time_range& otr = pair.second;
            auto active_iter = this->ts_active_opids.find(pair.first);
            if (active_iter == this->ts_active_opids.end()) {
                auto opid = pair.first.to_owned(this->ts_allocator);
                auto active_emp_res = this->ts_active_opids.emplace(
                    opid,
                    opid_row{
                        row_type::opid,
                        opid,
                        otr,
                        string_fragment::invalid(),
                    });
                active_iter = active_emp_res.first;
            } else {
                active_iter->second.or_value |= otr;
            }

            opid_row& row = active_iter->second;
            for (auto& sub : row.or_value.otr_sub_ops) {
                auto subid_iter = this->ts_subid_map.find(sub.ostr_subid);

                if (subid_iter == this->ts_subid_map.end()) {
                    subid_iter = this->ts_subid_map
                                     .emplace(sub.ostr_subid.to_owned(
                                                  this->ts_allocator),
                                              true)
                                     .first;
                }
                sub.ostr_subid = subid_iter->first;
                if (sub.ostr_subid.length() > row.or_max_subid_width) {
                    row.or_max_subid_width = sub.ostr_subid.length();
                }
            }

            if (otr.otr_description.lod_index) {
                auto desc_id = otr.otr_description.lod_index.value();
                auto desc_def_iter
                    = format->lf_opid_description_def_vec->at(desc_id);

                auto desc_key
                    = opid_description_def_key{format->get_name(), desc_id};
                auto desc_defs_opt
                    = row.or_description_defs.odd_defs.value_for(desc_key);
                if (!desc_defs_opt) {
                    row.or_description_defs.odd_defs.insert(desc_key,
                                                            *desc_def_iter);
                }

                if (!row.or_description_begin
                    || otr.otr_range.tr_begin
                        < row.or_description_begin.value())
                {
                    row.or_description_begin = otr.otr_range.tr_begin;
                    row.or_description_def_key = desc_key;
                    row.or_description_value = otr.otr_description.lod_elements;
                }
            } else if (!otr.otr_description.lod_elements.empty()) {
                auto desc_sf = string_fragment::from_str(
                    otr.otr_description.lod_elements.entries().front().second);
                row.or_description = desc_sf.to_owned(this->ts_allocator);
            }
            row.or_value.otr_description.lod_elements.clear();
        }

        if (this->ts_index_progress) {
            switch (this->ts_index_progress(
                progress_t{index, this->ts_lss.file_count()}))
            {
                case lnav::progress_result_t::ok:
                    break;
                case lnav::progress_result_t::interrupt:
                    log_debug("timeline rebuild interrupted");
                    return interrupted();
            }
        }
    }
    if (this->ts_index_progress) {
        this->ts_index_progress(std::nullopt);
    }

    // Each search on the log view becomes a single row spanning its first to
    // its last match.  The matches are keyed by the log view's line numbers,
    // so walking them is proportional to the number of hits rather than the
    // size of the log.
    auto add_search_row = [this](size_t slot,
                                 const std::string& name,
                                 const std::string& key) {
        const auto& matches = this->ts_log_view.search_matches_for_slot(slot);

        if (matches.empty()) {
            return;
        }

        auto search_otr = opid_time_range{};
        auto first = true;
        auto last_base = std::optional<content_line_t>{};
        for (const auto& vl : matches.bv_tree) {
            // Fold a multi-line message down to its first line so that
            // its level is only counted once, no matter how many of its
            // lines the search matched.
            auto base_cl = this->ts_lss.at_base(vl);
            const auto* ll = this->ts_lss.find_line(base_cl);

            if (ll == nullptr) {
                continue;
            }

            auto line_time = ll->get_time<>();
            if (first) {
                search_otr.otr_range.tr_begin = line_time;
                search_otr.otr_range.tr_end = line_time;
                first = false;
            } else if (line_time > search_otr.otr_range.tr_end) {
                search_otr.otr_range.tr_end = line_time;
            }
            if (last_base != base_cl) {
                search_otr.otr_level_stats.update_msg_count(
                    ll->get_msg_level());
                last_base = base_cl;
            }
        }
        if (first) {
            // Every match resolved to a line that is no longer around.
            return;
        }

        auto search_key_sk = string_key::from(key).to_owned(this->ts_allocator);
        auto search_name_sk
            = string_key::from(name).to_owned(this->ts_allocator);
        auto search_row = opid_row{
            row_type::search,
            search_name_sk,
            search_otr,
            string_fragment::invalid(),
        };
        search_row.or_search_slot = slot;
        this->ts_active_opids.emplace(search_key_sk, search_row);
    };

    for (const auto& ns : this->ts_log_view.get_named_searches()) {
        if (!ns.ns_enabled) {
            continue;
        }

        add_search_row(ns.ns_slot,
                       ns.ns_name,
                       fmt::format(FMT_STRING("search:{}"), ns.ns_name));
    }
    // The current search has no name to label a row with, so its pattern
    // stands in, quoted so that it cannot be taken for a name.  A search name
    // can hold neither whitespace nor quotes, so neither the label nor the
    // key can be mistaken for a named search.
    //
    // The quotes are the ASCII ones rather than the curly pair the status bar
    // uses: the row name is run through the ANSI scrubber, which mangles the
    // 0x9c byte of an opening curly quote into an escape.
    const auto& current_search = this->ts_log_view.get_current_search();
    if (!current_search.empty()) {
        add_search_row(textview_curses::SEARCH_SLOT_INTERACTIVE,
                       fmt::format(FMT_STRING("\"{}\""), current_search),
                       "search: current");
    }

    std::set<string_key> consumed_tag_keys;
    {
        static const auto START_PREFIX_RE = lnav::pcre2pp::code::from_const(
            R"(^#(?:start(?:ed)?|begin)[-_:.]?(.*)$)", PCRE2_CASELESS);
        static const auto START_SUFFIX_RE = lnav::pcre2pp::code::from_const(
            R"(^(.*?)(?:[-_:.])?\b(?:start(?:ed)?|begin)$)", PCRE2_CASELESS);
        static const auto STOP_PREFIX_RE = lnav::pcre2pp::code::from_const(
            R"(^#(?:stop(?:ped)?|end(?:ed)?|finish(?:ed)?)[-_:.]?(.*)$)",
            PCRE2_CASELESS);
        static const auto STOP_SUFFIX_RE = lnav::pcre2pp::code::from_const(
            R"(^(.*?)(?:[-_:.])?\b(?:stop(?:ped)?|end(?:ed)?|finish(?:ed)?)$)",
            PCRE2_CASELESS);

        struct span_event {
            bool se_is_start;
            std::chrono::microseconds se_time;
            opid_row* se_row;
            string_key se_key;
        };
        std::map<string_fragment, std::vector<span_event>> events_by_base;
        thread_local auto md = lnav::pcre2pp::match_data::unitialized();
        for (auto& pair : this->ts_active_opids) {
            if (pair.second.or_type != row_type::tag) {
                continue;
            }
            auto tag = pair.second.or_name;
            std::optional<bool> is_start;
            std::optional<string_fragment> base;
            if (START_PREFIX_RE.capture_from(tag.to_frag()).into(md).found_p())
            {
                is_start = true;
                base = md[1];
            } else if (START_SUFFIX_RE.capture_from(tag.to_frag())
                           .into(md)
                           .found_p())
            {
                is_start = true;
                base = md[1];
            } else if (STOP_PREFIX_RE.capture_from(tag.to_frag())
                           .into(md)
                           .found_p())
            {
                is_start = false;
                base = md[1];
            } else if (STOP_SUFFIX_RE.capture_from(tag.to_frag())
                           .into(md)
                           .found_p())
            {
                is_start = false;
                base = md[1];
            }
            if (!is_start.has_value()) {
                continue;
            }
            if (base->empty()) {
                continue;
            }
            events_by_base[base.value()].push_back({
                is_start.value(),
                pair.second.or_value.otr_range.tr_begin,
                &pair.second,
                pair.first,
            });
        }

        for (auto& base_pair : events_by_base) {
            auto& events = base_pair.second;
            std::stable_sort(
                events.begin(), events.end(), [](const auto& l, const auto& r) {
                    if (l.se_time != r.se_time) {
                        return l.se_time < r.se_time;
                    }
                    return l.se_is_start && !r.se_is_start;
                });
            opid_row* current_start = nullptr;
            for (const auto& evt : events) {
                if (evt.se_is_start) {
                    if (current_start != nullptr) {
                        current_start->or_value.otr_range.tr_end
                            = evt.se_time - 1us;
                    }
                    current_start = evt.se_row;
                } else if (current_start != nullptr) {
                    current_start->or_value.otr_range.tr_end = evt.se_time;
                    consumed_tag_keys.insert(evt.se_key);
                    current_start = nullptr;
                }
            }
            if (current_start != nullptr) {
                current_start->or_value.otr_range.tr_end = last_log_time;
            }
        }
    }

    for (auto part_iter = part_map.begin(); part_iter != part_map.end();) {
        const auto begin_time = part_iter->first;
        const auto& part_name = part_iter->second;

        auto next_iter = std::next(part_iter);
        while (next_iter != part_map.end() && next_iter->second == part_name) {
            next_iter = std::next(next_iter);
        }

        auto part_key
            = fmt::format(FMT_STRING("{}@{}"), part_name, begin_time.count());
        auto part_key_sk
            = string_key::from(part_key).to_owned(this->ts_allocator);
        auto part_name_sk
            = string_key::from(part_name).to_owned(this->ts_allocator);
        auto part_otr = opid_time_range{};
        part_otr.otr_range.tr_begin = begin_time;
        if (next_iter != part_map.end()) {
            part_otr.otr_range.tr_end = next_iter->first;
        } else {
            part_otr.otr_range.tr_end = last_log_time;
        }
        this->ts_active_opids.emplace(part_key_sk,
                                      opid_row{
                                          row_type::partition,
                                          part_name_sk,
                                          part_otr,
                                          string_fragment::invalid(),
                                      });

        part_iter = next_iter;
    }

    log_info("active opids: %zu", this->ts_active_opids.size());

    size_t filtered_in_count = 0;
    for (const auto& filt : this->tss_filters) {
        if (!filt->is_enabled()) {
            continue;
        }
        if (filt->get_type() == text_filter::INCLUDE) {
            filtered_in_count += 1;
        }
    }
    this->ts_filter_hits = {};

    // Collect all candidates with their filter status, then sort,
    // then apply context expansion.
    struct row_candidate {
        opid_row* rc_row;
        std::string rc_full_desc;
        bool rc_matched;
        bool rc_is_context{false};
    };
    std::vector<row_candidate> candidates;
    candidates.reserve(this->ts_active_opids.size());

    for (auto& pair : this->ts_active_opids) {
        if (consumed_tag_keys.count(pair.first) > 0) {
            continue;
        }
        opid_row& row = pair.second;
        opid_time_range& otr = pair.second.or_value;
        std::string full_desc;
        if (row.or_type == row_type::opid) {
            auto user_desc
                = lnav::session::get_id_field(session_data.sd_opid_states,
                                              pair.first.to_frag(),
                                              &id_state::is_description);
            if (user_desc) {
                row.or_description = string_fragment::from_str(user_desc.value())
                                         .to_owned(this->ts_allocator);
            }
        }
        if (row.or_description.empty()) {
            const auto& desc_defs = row.or_description_defs.odd_defs;
            if (row.or_description_begin) {
                auto desc_def_opt
                    = desc_defs.value_for(row.or_description_def_key);
                if (desc_def_opt) {
                    full_desc = desc_def_opt.value()->to_string(
                        row.or_description_value);
                }
            }
            row.or_description_begin = std::nullopt;
            auto full_desc_sf = string_fragment::from_str(full_desc);
            auto desc_sf_iter = this->ts_descriptions.find(full_desc_sf);
            if (desc_sf_iter == this->ts_descriptions.end()) {
                full_desc_sf = string_fragment::from_str(full_desc).to_owned(
                    this->ts_allocator);
                this->ts_descriptions.insert(full_desc_sf);
            } else {
                full_desc_sf = *desc_sf_iter;
            }
            pair.second.or_description = full_desc_sf;
        } else {
            full_desc += pair.second.or_description;
        }

        if (!this->is_row_type_visible(row.or_type)) {
            this->ts_filtered_count += 1;
            continue;
        }

        auto matched = true;
        shared_buffer sb_opid;
        shared_buffer_ref sbr_opid;
        sbr_opid.share(
            sb_opid, pair.second.or_name.data(), pair.second.or_name.length());
        shared_buffer sb_desc;
        shared_buffer_ref sbr_desc;
        sbr_desc.share(sb_desc, full_desc.c_str(), full_desc.length());
        const auto nickname = nickname_for(row).value_or("");
        shared_buffer sb_nickname;
        shared_buffer_ref sbr_nickname;
        sbr_nickname.share(sb_nickname, nickname.c_str(), nickname.length());
        if (this->tss_apply_filters) {
            auto filtered_in = false;
            auto filtered_out = false;
            for (const auto& filt : this->tss_filters) {
                if (!filt->is_enabled()) {
                    continue;
                }
                for (const auto sbr : {&sbr_opid, &sbr_desc, &sbr_nickname}) {
                    if (sbr == &sbr_nickname && nickname.empty()) {
                        continue;
                    }
                    if (filt->matches(std::nullopt, *sbr)) {
                        this->ts_filter_hits[filt->get_index()] += 1;
                        switch (filt->get_type()) {
                            case text_filter::INCLUDE:
                                filtered_in = true;
                                break;
                            case text_filter::EXCLUDE:
                                filtered_out = true;
                                break;
                            default:
                                break;
                        }
                    }
                }
            }

            if (!marked_rows.empty()
                && marked_rows.count(
                       {row.or_type, pair.second.or_name.to_frag()})
                    > 0)
            {
                filtered_in = true;
                filtered_out = false;
            }

            if (min_log_time_opt
                && otr.otr_range.tr_end < min_log_time_opt.value())
            {
                filtered_out = true;
            }
            if (max_log_time_opt
                && max_log_time_opt.value() < otr.otr_range.tr_begin)
            {
                filtered_out = true;
            }

            if ((filtered_in_count > 0 && !filtered_in) || filtered_out) {
                matched = false;
            }
        }

        candidates.push_back({&pair.second, std::move(full_desc), matched});
    }

    // Sort candidates by time before applying context expansion
    std::stable_sort(candidates.begin(),
                     candidates.end(),
                     [](const auto& lhs, const auto& rhs) {
                         return *lhs.rc_row < *rhs.rc_row;
                     });

    // Apply context expansion on sorted candidates
    auto context_before = this->tss_context_before;
    auto context_after = this->tss_context_after;
    if (context_before > 0 || context_after > 0) {
        // Forward pass: mark after-context rows
        size_t after_remaining = 0;
        for (auto& cand : candidates) {
            if (cand.rc_matched) {
                after_remaining = context_after;
            } else if (after_remaining > 0) {
                cand.rc_matched = true;
                cand.rc_is_context = true;
                after_remaining -= 1;
            }
        }
        // Reverse pass: mark before-context rows
        size_t before_remaining = 0;
        for (auto it = candidates.rbegin(); it != candidates.rend(); ++it) {
            if (it->rc_matched) {
                before_remaining = context_before;
            } else if (before_remaining > 0) {
                it->rc_matched = true;
                it->rc_is_context = true;
                before_remaining -= 1;
            }
        }
    }

    // Emit matched rows
    this->ts_time_order.clear();
    this->ts_time_order.reserve(candidates.size());
    for (auto& cand : candidates) {
        if (!cand.rc_matched) {
            this->ts_filtered_count += 1;
            continue;
        }

        auto* row_ptr = cand.rc_row;
        row_ptr->or_is_context = cand.rc_is_context;
        if (row_ptr->or_name.to_frag().column_width() > this->ts_opid_width) {
            this->ts_opid_width = row_ptr->or_name.to_frag().column_width();
        }
        auto desc_width = cand.rc_full_desc.size();
        if (const auto nickname = nickname_for(*row_ptr)) {
            desc_width += std::min(nickname->size(), MAX_OPID_WIDTH) + 3;
        }
        if (desc_width > max_desc_width) {
            max_desc_width = desc_width;
        }

        if (this->ts_lower_bound == 0us
            || row_ptr->or_value.otr_range.tr_begin < this->ts_lower_bound)
        {
            this->ts_lower_bound = row_ptr->or_value.otr_range.tr_begin;
        }
        if (this->ts_upper_bound == 0us
            || this->ts_upper_bound < row_ptr->or_value.otr_range.tr_end)
        {
            this->ts_upper_bound = row_ptr->or_value.otr_range.tr_end;
        }

        this->ts_time_order.emplace_back(row_ptr);
    }
    for (size_t lpc = 0; lpc < this->ts_time_order.size(); lpc++) {
        const auto& row = *this->ts_time_order[lpc];
        if (row.or_type == row_type::logfile) {
            bm_files.insert_once(vis_line_t(lpc));
        } else if (row.or_type == row_type::tag
                   || row.or_type == row_type::search)
        {
            bm_meta.insert_once(vis_line_t(lpc));
        } else if (row.or_type == row_type::partition) {
            bm_parts.insert_once(vis_line_t(lpc));
        }
        if (row.or_value.otr_level_stats.lls_error_count > 0) {
            bm_errs.insert_once(vis_line_t(lpc));
        }
        if (row.or_value.otr_level_stats.lls_warning_count > 0) {
            bm_warns.insert_once(vis_line_t(lpc));
        }
    }

    this->ts_opid_width = std::min(this->ts_opid_width, MAX_OPID_WIDTH);
    this->ts_total_width
        = std::max<size_t>(22 + this->ts_opid_width + max_desc_width,
                           1 + 16 + 5 + 8 + 5 + 16 + 1 /* header */);

    this->collect_metric_samples();

    this->apply_pending_bookmarks();

    this->tss_view->set_needs_update();
    this->ts_rebuild_in_progress = false;

    ensure(this->ts_time_order.empty() || this->ts_opid_width > 0);

    return true;
}

std::optional<vis_line_t>
timeline_source::row_for_time(timeval time_bucket)
{
    auto time_bucket_us = to_us(time_bucket);
    auto iter = this->ts_time_order.begin();
    while (true) {
        if (iter == this->ts_time_order.end()) {
            return std::nullopt;
        }

        if ((*iter)->or_value.otr_range.contains_inclusive(time_bucket_us)) {
            break;
        }
        ++iter;
    }

    auto closest_iter = iter;
    auto closest_diff = time_bucket_us - (*iter)->or_value.otr_range.tr_begin;
    for (; iter != this->ts_time_order.end(); ++iter) {
        if (time_bucket_us < (*iter)->or_value.otr_range.tr_begin) {
            break;
        }
        if (!(*iter)->or_value.otr_range.contains_inclusive(time_bucket_us)) {
            continue;
        }

        auto diff = time_bucket_us - (*iter)->or_value.otr_range.tr_begin;
        if (diff < closest_diff) {
            closest_iter = iter;
            closest_diff = diff;
        }

        for (const auto& sub : (*iter)->or_value.otr_sub_ops) {
            if (!sub.ostr_range.contains_inclusive(time_bucket_us)) {
                continue;
            }

            diff = time_bucket_us - sub.ostr_range.tr_begin;
            if (diff < closest_diff) {
                closest_iter = iter;
                closest_diff = diff;
            }
        }
    }

    return vis_line_t(std::distance(this->ts_time_order.begin(), closest_iter));
}

std::optional<vis_line_t>
timeline_source::row_for(const row_info& ri)
{
    auto vl_opt = this->ts_lss.row_for(ri);
    if (!vl_opt) {
        return this->row_for_time(ri.ri_time);
    }

    auto vl = vl_opt.value();
    auto win = this->ts_lss.window_at(vl);
    for (const auto& msg_line : *win) {
        auto opid = msg_id(msg_line, msg_id_type::opid);

        if (opid) {
            auto opid_iter = this->ts_active_opids.find(opid.value());
            if (opid_iter != this->ts_active_opids.end()) {
                for (const auto& [index, oprow] :
                     lnav::itertools::enumerate(this->ts_time_order))
                {
                    if (oprow == &opid_iter->second) {
                        return vis_line_t(index);
                    }
                }
            }
        }
    }

    return this->row_for_time(ri.ri_time);
}

std::optional<text_time_translator::row_info>
timeline_source::time_for_row(vis_line_t row)
{
    if (row >= this->ts_time_order.size()) {
        return std::nullopt;
    }

    const auto& otr = this->ts_time_order[row]->or_value;

    if (this->tss_view->get_selection() == row) {
        auto ov_sel = this->tss_view->get_overlay_selection();

        if (ov_sel && ov_sel.value() < otr.otr_sub_ops.size()) {
            return row_info{
                to_timeval(otr.otr_sub_ops[ov_sel.value()].ostr_range.tr_begin),
                row,
            };
        }
    }

    auto preview_selection = this->ts_preview_view.get_selection();
    if (preview_selection && preview_selection < this->ts_preview_rows.size()) {
        return this->ts_preview_rows[preview_selection.value()];
    }

    return row_info{
        to_timeval(otr.otr_range.tr_begin),
        row,
    };
}

size_t
timeline_source::text_line_width(textview_curses& curses)
{
    return this->ts_total_width;
}

void
timeline_source::text_selection_changed(textview_curses& tc)
{
    static const size_t MAX_PREVIEW_LINES = 200;

    auto sel = tc.get_selection();

    this->ts_preview_source.clear();
    this->ts_preview_rows.clear();
    if (!sel || sel.value() >= this->ts_time_order.size()) {
        return;
    }

    const auto& row = *this->ts_time_order[sel.value()];
    auto low_us = row.or_value.otr_range.tr_begin;
    auto high_us = row.or_value.otr_range.tr_end;
    auto id_sf = row.or_name;
    auto level_stats = row.or_value.otr_level_stats;
    auto ov_sel = tc.get_overlay_selection();
    if (ov_sel) {
        const auto& sub = row.or_value.otr_sub_ops[ov_sel.value()];
        id_sf = string_key::from(sub.ostr_subid);
        low_us = sub.ostr_range.tr_begin;
        high_us = sub.ostr_range.tr_end;
        level_stats = sub.ostr_level_stats;
    } else if (row.or_type == row_type::opid || row.or_type == row_type::thread)
    {
        // A message that was out of order is shown later than its own time,
        // which can be past the end of the row's range.
        for (const auto& ld : this->ts_lss) {
            auto* lf = ld->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            const auto skewed_end = row.or_type == row_type::opid
                ? lf->get_opids().readAccess()->los_skewed.end_for(row.or_name)
                : lf->get_thread_ids().readAccess()->ltis_skewed.end_for(
                      row.or_name);
            if (skewed_end) {
                high_us = std::max(high_us, skewed_end.value());
            }
        }
    }
    high_us += 1s;
    auto low_vl = this->ts_lss.row_for_time(to_timeval(low_us));
    auto high_vl = this->ts_lss.row_for_time(to_timeval(high_us))
                       .value_or(vis_line_t(this->ts_lss.text_line_count()));

    if (!low_vl) {
        return;
    }

    auto preview_content = attr_line_t();
    auto lines_remaining = size_t{MAX_PREVIEW_LINES};
    auto msg_count = 0;

    // Add a message to the preview.  @return false when the preview is full.
    auto emit_msg = [this, &preview_content, &lines_remaining, &msg_count](
                        const logline_window::logmsg_info& msg_line) {
        // A single message can be thousands of lines long in a JSON
        // log, and the preview pane only shows a handful, so the
        // budget is spent in lines rather than in whole messages.
        auto line_count = std::min(msg_line.get_line_count(), lines_remaining);

        for (size_t lpc = 0; lpc < line_count; lpc++) {
            auto vl = msg_line.get_vis_line() + vis_line_t(lpc);
            auto cl = this->ts_lss.at(vl);
            auto row_al = attr_line_t();
            this->ts_log_view.textview_value_for_row(vl, row_al);
            preview_content.append(row_al).append("\n");
            this->ts_preview_rows.emplace_back(
                msg_line.get_logline().get_timeval(), cl);
            ++cl;
        }
        msg_count += 1;
        lines_remaining -= line_count;

        return lines_remaining > 0;
    };

    // A search and a tag already know which lines they cover, so their
    // messages come from that index instead of from a scan of the span.  A
    // search row can easily cover the whole log, which makes the difference
    // between touching every message in it and touching only the hits.
    const bookmark_vector<vis_line_t>* index = nullptr;
    switch (row.or_type) {
        case row_type::search:
            index = &this->ts_log_view.search_matches_for_slot(
                row.or_search_slot);
            break;
        case row_type::tag:
            // The lines carrying metadata are tracked by BM_META.  It also
            // covers comments and annotations, so the tag check below still
            // has to run -- just over a handful of candidates rather than
            // every message in the span.
            index
                = &this->ts_log_view.get_bookmarks()[&textview_curses::BM_META];
            break;
        default:
            break;
    }

    if (index != nullptr) {
        // Both vectors are sorted by view line, which is the order the scan
        // below would have produced.
        auto tag_name = row.or_name.to_string();
        auto last_msg_start = std::optional<vis_line_t>{};
        auto index_range = index->equal_range(low_vl.value(), high_vl);

        for (auto iter = index_range.first; iter != index_range.second; ++iter)
        {
            // A hit or a tag can land on a continuation line, so fold it back
            // to the message that contains it.  Several of them in the same
            // message arrive in a row, hence the check against the last one.
            auto msg_line = logline_window::logmsg_info{this->ts_lss, *iter};

            if (last_msg_start == msg_line.get_vis_line()) {
                continue;
            }
            last_msg_start = msg_line.get_vis_line();

            if (row.or_type == row_type::tag) {
                // The tag can be on any line of the message.
                const auto& bm
                    = msg_line.get_file_ptr()->get_bookmark_metadata();
                auto first_line = msg_line.get_file_line_number();
                auto line_count = msg_line.get_line_count();
                auto tagged = false;

                for (size_t lpc = 0; lpc < line_count; lpc++) {
                    auto bm_iter = bm.find(first_line + lpc);

                    if (bm_iter == bm.end()) {
                        continue;
                    }
                    if (bm_iter->second.bm_tags
                        | lnav::itertools::find(tag_name))
                    {
                        tagged = true;
                        break;
                    }
                }
                if (!tagged) {
                    continue;
                }
            }

            if (!emit_msg(msg_line)) {
                break;
            }
        }
    } else {
        // The rest have nothing to look them up by, so every message in the
        // span has to be examined.
        auto win = this->ts_lss.window_at(low_vl.value(), high_vl);

        for (const auto& msg_line : *win) {
            switch (row.or_type) {
                case row_type::logfile:
                    if (msg_line.get_file_ptr() != row.or_logfile) {
                        continue;
                    }
                    break;
                case row_type::thread: {
                    auto tid = msg_id(msg_line, msg_id_type::thread_id);
                    if (!tid || !(tid.value() == row.or_name)) {
                        continue;
                    }
                    break;
                }
                case row_type::opid: {
                    auto opid = msg_id(msg_line, msg_id_type::opid);
                    if (!opid || !(opid.value() == row.or_name)) {
                        continue;
                    }
                    break;
                }
                case row_type::partition:
                    break;
                default:
                    ensure(0);
                    break;
            }

            if (!emit_msg(msg_line)) {
                break;
            }
        }
    }

    this->ts_preview_source.replace_with(preview_content);
    this->ts_preview_view.set_selection(0_vl);
    this->ts_preview_status_source.get_description().set_value(
        " ID %.*s", id_sf.length(), id_sf.data());
    auto err_count = level_stats.lls_error_count;
    if (err_count == 0) {
        this->ts_preview_status_source
            .statusview_value_for_field(timeline_status_source::TSF_ERRORS)
            .set_value("");
    } else {
        this->ts_preview_status_source
            .statusview_value_for_field(timeline_status_source::TSF_ERRORS)
            .set_value("\u2022 %'d", err_count);
    }
    auto warn_count = level_stats.lls_warning_count;
    if (warn_count == 0) {
        this->ts_preview_status_source
            .statusview_value_for_field(timeline_status_source::TSF_WARNINGS)
            .set_value("");
    } else {
        this->ts_preview_status_source
            .statusview_value_for_field(timeline_status_source::TSF_WARNINGS)
            .set_value("\u2022 %'d", warn_count);
    }
    if (msg_count < level_stats.lls_total_count) {
        this->ts_preview_status_source
            .statusview_value_for_field(timeline_status_source::TSF_TOTAL)
            .set_value(
                "%'d of %'d messages ", msg_count, level_stats.lls_total_count);
    } else {
        this->ts_preview_status_source
            .statusview_value_for_field(timeline_status_source::TSF_TOTAL)
            .set_value("%'d messages ", level_stats.lls_total_count);
    }
    this->ts_preview_status_view.set_needs_update();
    this->update_metric_status();
}

void
timeline_source::text_filters_changed()
{
    this->rebuild_indexes();
    this->tss_view->reload_data();
    this->tss_view->redo_search();
}

void
timeline_source::text_mark(const bookmark_type_t* bm,
                           vis_line_t line,
                           bool added)
{
    if (bm == &textview_curses::BM_USER && !added
        && this->has_content_filters())
    {
        this->tss_mark_refilter_pending = true;
    }
}

void
timeline_source::text_clear_marks(const bookmark_type_t* bm)
{
    if (bm == &textview_curses::BM_USER && this->tss_view != nullptr
        && !this->tss_view->get_bookmarks()[bm].empty()
        && this->has_content_filters())
    {
        this->tss_mark_refilter_pending = true;
    }
}

bool
timeline_source::apply_pending_mark_refilter()
{
    if (this->tss_view == nullptr) {
        return false;
    }

    // The rows have the descriptions and were filtered by the nicknames.  A
    // rebuild can be slow, so it waits until the view is showing.
    const auto ids_changed = this->ts_id_states_seq
        && this->ts_id_states_seq.value() != lnav::session::id_states_seq
        && lnav_data.ld_view_stack.top().value_or(nullptr) == this->tss_view;
    if (!std::exchange(this->tss_mark_refilter_pending, false) && !ids_changed)
    {
        return false;
    }

    std::optional<std::pair<row_type, std::string>> sel_row;
    auto sel = this->tss_view->get_selection();
    if (sel && sel.value() < vis_line_t(this->ts_time_order.size())) {
        const auto& row = *this->ts_time_order[sel.value()];
        sel_row = std::make_pair(row.or_type, row.or_name.to_string());
    }

    this->text_filters_changed();

    if (sel_row) {
        for (size_t lpc = 0; lpc < this->ts_time_order.size(); lpc++) {
            const auto& row = *this->ts_time_order[lpc];
            if (row.or_type == sel_row->first
                && row.or_name.to_frag() == sel_row->second)
            {
                this->tss_view->set_selection(vis_line_t(lpc));
                break;
            }
        }
    }
    return true;
}

void
timeline_source::clear_preview()
{
    text_sub_source::clear_preview();
    this->ts_preview_hidden_row_types.clear();
}

void
timeline_source::add_commands_for_session(
    const std::function<void(const std::string&)>& receiver)
{
    text_sub_source::add_commands_for_session(receiver);

    for (const auto& rt : this->ts_hidden_row_types) {
        receiver(fmt::format(FMT_STRING("hide-in-timeline {}"),
                             row_type_to_string(rt)));
    }
    for (const auto& m : this->ts_metrics) {
        if (m.ms_def.md_kind == metric_kind::sql) {
            receiver(fmt::format(FMT_STRING("timeline-metric-sql {} {}"),
                                 m.ms_def.md_label,
                                 m.ms_def.md_query));
        } else {
            receiver(fmt::format(FMT_STRING("timeline-metric {}"),
                                 m.ms_def.md_label));
        }
    }
}

Result<void, lnav::console::user_message>
timeline_source::add_metric(const metric_def& md)
{
    // Replace on duplicate label.
    for (auto& m : this->ts_metrics) {
        if (m.ms_def.md_label == md.md_label) {
            m.ms_def = md;
            this->collect_metric_samples_for(m);
            this->update_metric_status();
            this->tss_view->set_needs_update();
            return Ok();
        }
    }
    if (this->ts_metrics.size() >= MAX_METRICS) {
        attr_line_t active;
        for (const auto& ms : this->ts_metrics) {
            if (!active.empty()) {
                active.append(", ");
            }
            active.append(lnav::roles::identifier(ms.ms_def.md_label));
        }
        return Err(
            lnav::console::user_message::error(
                attr_line_t("too many metrics are being tracked"))
                .with_reason(fmt::format(
                    FMT_STRING("at most {} metrics can be shown at once"),
                    MAX_METRICS))
                .with_note(attr_line_t("currently tracking: ").append(active))
                .with_help(attr_line_t("use ")
                               .append(":clear-timeline-metric"_keyword)
                               .append(" <label> to remove a metric before "
                                       "adding a new one")));
    }
    metric_state ms;
    ms.ms_def = md;
    this->ts_metrics.emplace_back(std::move(ms));
    this->collect_metric_samples_for(this->ts_metrics.back());
    this->update_metric_status();
    this->tss_view->set_needs_update();
    return Ok();
}

bool
timeline_source::remove_metric(const std::string& label)
{
    auto iter = std::find_if(
        this->ts_metrics.begin(),
        this->ts_metrics.end(),
        [&](const metric_state& m) { return m.ms_def.md_label == label; });
    if (iter == this->ts_metrics.end()) {
        return false;
    }
    this->ts_metrics.erase(iter);
    this->update_metric_status();
    this->tss_view->set_needs_update();
    return true;
}

void
timeline_source::clear_metrics()
{
    this->ts_metrics.clear();
    this->update_metric_status();
    this->tss_view->set_needs_update();
}

void
timeline_source::collect_metric_samples()
{
    // Full rebuild path: called from rebuild_indexes when the set of
    // loaded files or the time window may have changed.  Individual
    // add/replace paths use collect_metric_samples_for to avoid
    // re-walking files for metrics that haven't changed.
    for (auto& ms : this->ts_metrics) {
        this->collect_metric_samples_for(ms);
    }
}

void
timeline_source::collect_metric_samples_for(metric_state& ms)
{
    // Reset the per-metric state up front so replace-on-duplicate and
    // full-rebuild share the same clean-slate behavior.  In particular
    // ms_unit_suffix/ms_unit_divisor must be cleared — a replacing
    // definition could target a different column whose unit differs
    // from the previous one.
    ms.ms_samples.clear();
    ms.ms_min = std::numeric_limits<double>::quiet_NaN();
    ms.ms_max = std::numeric_limits<double>::quiet_NaN();
    ms.ms_unit_suffix.clear();
    ms.ms_unit_divisor = 1.0;
    ms.ms_matched = false;
    ms.ms_error.clear();

    if (this->ts_time_order.empty()) {
        return;
    }

    if (ms.ms_def.md_kind == metric_kind::sql) {
        // User query validated at command time, so the columns exist.
        // "matched" here means: we won't render an "unknown metric"
        // error banner for SQL metrics — an empty sample set for SQL
        // is a legitimate "query returned 0 rows" situation, not a
        // typo.
        ms.ms_matched = true;
        this->collect_metric_samples_via_sql(ms);
    } else {
        this->collect_metric_samples_from_files(ms);
    }
}

void
timeline_source::collect_metric_samples_from_files(metric_state& ms)
{
    // Shorthand "source.metric" — walk the loaded log files directly,
    // picking out matching metric files and reading just the one
    // column per line.  Skips the SQL cursor overhead that the
    // `all_metrics` vtable would incur, and avoids re-parsing every
    // non-matching cell.
    const auto dot = ms.ms_def.md_label.find('.');
    std::string source;
    std::string metric_name;
    if (dot == std::string::npos) {
        metric_name = ms.ms_def.md_label;
    } else {
        source = ms.ms_def.md_label.substr(0, dot);
        metric_name = ms.ms_def.md_label.substr(dot + 1);
    }

    for (const auto& ld : lnav_data.ld_log_source) {
        auto* lf = ld->get_file_ptr();
        if (lf == nullptr) {
            continue;
        }
        auto format = lf->get_format();
        if (!format || !format->lf_is_metric) {
            continue;
        }

        // Whether this file has the metric, which for a format whose
        // metrics are columns means having the column.
        auto has_metric = [&lf, &format](intern_string_t name) {
            if (format->metrics_are_columns()) {
                return format->get_metric_meta(name).has_value();
            }
            return lf->stats_for_metric(name) != nullptr;
        };
        // A metric's own name can have dots in it, so the whole label is
        // tried as a name before it is split into a source and a name.
        intern_string_t name = intern_string::lookup(ms.ms_def.md_label);
        if (!has_metric(name)) {
            if (source.empty()
                || lf->get_unique_path().stem().string() != source)
            {
                continue;
            }
            name = intern_string::lookup(metric_name);
            if (!has_metric(name)) {
                continue;
            }
        }
        const auto meta = format->get_metric_meta(name);
        if (!meta) {
            continue;
        }
        ms.ms_matched = true;
        // Seed the unit hint from the format-level column meta if it
        // has one.  metrics_log_format doesn't populate this at
        // format time — the suffix is only known after annotating a
        // row that uses a humanized cell — so the per-sample loop
        // below also looks at each parsed value's meta and fills in
        // ms_unit_suffix the first time it sees one.
        if (ms.ms_unit_suffix.empty() && ms.ms_unit_divisor == 1.0) {
            ms.ms_unit_suffix = meta->lvm_unit_suffix.to_string();
            if (meta->lvm_unit_divisor != 0.0) {
                ms.ms_unit_divisor = meta->lvm_unit_divisor;
            }
        }
        // Pull the column's global min/max from the file's value
        // stats (already computed during indexing) so the sparkline
        // scale stays stable as the user scrolls — a sample doesn't
        // change bar height based on what else is in view.  Stats
        // are in base units, same as the samples we store.
        if (const auto* file_stats = lf->stats_for_metric(name);
            file_stats != nullptr && file_stats->lvs_count > 0)
        {
            double lo = file_stats->lvs_min_value;
            double hi = file_stats->lvs_max_value;
            if (ms.ms_unit_divisor != 0.0 && ms.ms_unit_divisor != 1.0) {
                lo /= ms.ms_unit_divisor;
                hi /= ms.ms_unit_divisor;
            }
            if (std::isnan(ms.ms_min) || lo < ms.ms_min) {
                ms.ms_min = lo;
            }
            if (std::isnan(ms.ms_max) || hi > ms.ms_max) {
                ms.ms_max = hi;
            }
        }

        string_attrs_t sa;
        logline_value_vector values;
        std::vector<logline_value> scratch;
        // Every line is read in order, so the previous sample of the metric
        // is the one seen last.
        std::optional<double> prev_total;
        std::vector<logline_value> cached;
        for (auto line_iter = lf->begin(); line_iter != lf->end(); ++line_iter)
        {
            if (line_iter->is_continued() || line_iter->is_ignored()) {
                continue;
            }
            const auto line_number = std::distance(lf->begin(), line_iter);
            const std::vector<logline_value>* samples = &cached;
            if (!lf->get_cached_metric_values(line_number, cached)) {
                sa.clear();
                values.lvv_values.clear();
                auto read_res = lf->read_line(line_iter);
                if (read_res.isErr()) {
                    continue;
                }
                values.lvv_sbr = read_res.unwrap();
                format->annotate(lf, line_number, sa, values);
                samples = &format->get_metric_values(values, scratch);
            }
            auto lv_iter = std::find_if(samples->begin(),
                                        samples->end(),
                                        logline_value_name_cmp(&name));
            if (lv_iter == samples->end()) {
                continue;
            }
            const auto shown = lf->metric_sample_as_shown(*lv_iter, prev_total);
            prev_total = logfile::metric_sample_number(*lv_iter);
            if (!shown) {
                continue;
            }
            const auto& lv = shown.value();
            double v;
            if (lv.lv_meta.lvm_kind == value_kind_t::VALUE_FLOAT) {
                v = lv.lv_value.d;
            } else if (lv.lv_meta.lvm_kind == value_kind_t::VALUE_INTEGER) {
                v = static_cast<double>(lv.lv_value.i);
            } else {
                continue;
            }
            // First value that carries a unit wins.  Humanized cells
            // ("1.5KB", "20ms") populate lvm_unit_suffix during
            // annotate(); plain numeric cells leave it empty.
            if (ms.ms_unit_suffix.empty()
                && !lv.lv_meta.lvm_unit_suffix.empty())
            {
                ms.ms_unit_suffix = lv.lv_meta.lvm_unit_suffix.to_string();
                if (lv.lv_meta.lvm_unit_divisor != 0.0) {
                    ms.ms_unit_divisor = lv.lv_meta.lvm_unit_divisor;
                }
            }
            if (ms.ms_unit_divisor != 0.0 && ms.ms_unit_divisor != 1.0) {
                v /= ms.ms_unit_divisor;
            }
            ms.ms_samples.emplace_back(line_iter->get_time<>(), v);
            // ms_min/ms_max are seeded from the file's value stats
            // above, which already cover every sample we're about to
            // emit — no need to re-track here.
        }
    }
    // Samples may arrive out of order when the same metric name lives
    // in multiple files with overlapping timestamps.  Downstream
    // rendering assumes ascending time.
    std::sort(ms.ms_samples.begin(),
              ms.ms_samples.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
}

void
timeline_source::collect_metric_samples_via_sql(metric_state& ms)
{
    // The query returns (log_time TEXT, value REAL).  Timestamps
    // get parsed via date_time_scanner below — this avoids the
    // SQL-text/UTC-offset mismatch between how all_metrics stores
    // log_time and what SQLite's datetime() produces.  Windowing
    // happens at render time against ts_lower_bound/ts_upper_bound.
    const auto full_sql
        = fmt::format(FMT_STRING("SELECT log_time, value FROM ({}) "
                                 "ORDER BY log_time"),
                      ms.ms_def.md_query);

    // Route through sqlite3_error_to_user_message so raise_error()
    // JSON payloads get unwrapped to the human-readable message
    // instead of showing up as `lnav-error:{…}` in the banner.  The
    // query validated at command time, so any error here means
    // something about the underlying tables has since changed.
    auto capture_err = [&ms] {
        ms.ms_error
            = sqlite3_error_to_user_message(lnav_data.ld_db.in(), attr_line_t())
                  .um_message.get_string();
    };

    auto_mem<sqlite3_stmt> stmt(sqlite3_finalize);
    auto rc = sqlite3_prepare_v2(lnav_data.ld_db.in(),
                                 full_sql.c_str(),
                                 full_sql.size(),
                                 stmt.out(),
                                 nullptr);
    if (rc != SQLITE_OK) {
        capture_err();
        return;
    }

    while (true) {
        auto step_rc = sqlite3_step(stmt.in());
        if (step_rc == SQLITE_DONE) {
            break;
        }
        if (step_rc != SQLITE_ROW) {
            capture_err();
            return;
        }
        double unix_s = sqlite3_column_double(stmt.in(), 0);
        std::chrono::microseconds ts_us{};
        if (sqlite3_column_type(stmt.in(), 0) == SQLITE_TEXT) {
            const auto* txt = reinterpret_cast<const char*>(
                sqlite3_column_text(stmt.in(), 0));
            exttm tm;
            timeval tv;
            if (txt != nullptr
                && date_time_scanner().scan(txt, strlen(txt), nullptr, &tm, tv)
                    != nullptr)
            {
                ts_us = to_us(tv);
            }
        } else {
            ts_us = std::chrono::microseconds{
                static_cast<int64_t>(unix_s * 1000000.0)};
        }
        const auto val_type = sqlite3_column_type(stmt.in(), 1);
        if (val_type == SQLITE_NULL) {
            continue;
        }
        double v;
        if (val_type == SQLITE_TEXT) {
            // The SQL expression may return humanized strings like
            // "20ms" or "1.5KB"; hand them through try_from so the
            // sparkline draws against the real (base-unit) value and
            // ms_unit_suffix gets populated from the first recognized
            // unit.  If the text isn't parseable, skip the row.
            const auto txt_sf = string_fragment::from_bytes(
                sqlite3_column_text(stmt.in(), 1),
                sqlite3_column_bytes(stmt.in(), 1));
            auto try_res = humanize::try_from<double>(txt_sf);
            if (!try_res) {
                continue;
            }
            v = try_res->value;
            if (ms.ms_unit_suffix.empty() && !try_res->unit_suffix.empty()) {
                ms.ms_unit_suffix = try_res->unit_suffix.to_string();
            }
        } else {
            v = sqlite3_column_double(stmt.in(), 1);
        }
        ms.ms_samples.emplace_back(ts_us, v);
        if (std::isnan(ms.ms_min) || v < ms.ms_min) {
            ms.ms_min = v;
        }
        if (std::isnan(ms.ms_max) || v > ms.ms_max) {
            ms.ms_max = v;
        }
    }
}

void
timeline_source::update_metric_status()
{
    auto& field = this->ts_preview_status_source.statusview_value_for_field(
        timeline_status_source::TSF_METRICS);
    if (this->ts_metrics.empty()) {
        field.clear();
        this->ts_preview_status_view.set_needs_update();
        return;
    }

    auto sel = this->tss_view ? this->tss_view->get_selection() : std::nullopt;
    auto ov_sel = this->tss_view ? this->tss_view->get_overlay_selection()
                                 : std::nullopt;
    // The focused op (or hovered sub-op) spans a range, not a single
    // moment, so report both the min and max the metric hit during
    // that window instead of just the as-of-end value.  When nothing
    // is selected we fall back to the first sample so at least one
    // value shows up.
    std::optional<
        std::pair<std::chrono::microseconds, std::chrono::microseconds>>
        focus_range;
    if (sel && sel.value() < static_cast<ssize_t>(this->ts_time_order.size())) {
        const auto& row = *this->ts_time_order[sel.value()];
        focus_range
            = {row.or_value.otr_range.tr_begin, row.or_value.otr_range.tr_end};
        if (ov_sel && ov_sel.value() < row.or_value.otr_sub_ops.size()) {
            const auto& sub = row.or_value.otr_sub_ops[ov_sel.value()];
            focus_range = {sub.ostr_range.tr_begin, sub.ostr_range.tr_end};
        }
    }

    attr_line_t al;
    auto& vc = view_colors::singleton();
    for (const auto& m : this->ts_metrics) {
        if (m.ms_samples.empty()) {
            continue;
        }
        std::optional<double> range_min;
        std::optional<double> range_max;
        if (!focus_range) {
            // No selection — fall back to the first sample so the
            // status bar has something to show when the view first
            // opens.
            range_min = range_max = m.ms_samples.front().second;
        } else {
            const auto [lb, ub] = *focus_range;
            // Samples are sorted ascending by timestamp; binary-search
            // for the first sample at-or-after lb and the first one
            // strictly after ub, then min/max across the slice.
            auto lo = std::lower_bound(m.ms_samples.begin(),
                                       m.ms_samples.end(),
                                       lb,
                                       [](const auto& sample, const auto& ts) {
                                           return sample.first < ts;
                                       });
            auto hi = std::upper_bound(lo,
                                       m.ms_samples.end(),
                                       ub,
                                       [](const auto& ts, const auto& sample) {
                                           return ts < sample.first;
                                       });
            for (auto it = lo; it != hi; ++it) {
                if (!range_min || it->second < *range_min) {
                    range_min = it->second;
                }
                if (!range_max || it->second > *range_max) {
                    range_max = it->second;
                }
            }
            if (!range_min && lo != m.ms_samples.begin()) {
                // No samples fall inside the op window.  Show the
                // last value observed before the window so the
                // reader still gets a snapshot of the metric's
                // state at op start (LOCF).
                const auto held = std::prev(lo)->second;
                range_min = range_max = held;
            }
        }
        if (!range_min) {
            continue;
        }
        if (!al.empty()) {
            al.append(" ");
        }
        const auto suffix = string_fragment::from_str(m.ms_unit_suffix);
        std::string chunk;
        if (*range_min == *range_max) {
            chunk = fmt::format(FMT_STRING(" {}={} "),
                                m.ms_def.md_label,
                                humanize::format(*range_min, suffix));
        } else {
            chunk = fmt::format(FMT_STRING(" {}={}..{} "),
                                m.ms_def.md_label,
                                humanize::format(*range_min, suffix),
                                humanize::format(*range_max, suffix));
        }
        al.append(chunk, VC_STYLE.value(vc.attrs_for_ident(m.ms_def.md_label)));
    }
    field.set_value(al);
    this->ts_preview_status_view.set_needs_update();
}

void
timeline_source::apply_pending_bookmarks()
{
    if (this->ts_pending_bookmarks.empty()) {
        return;
    }

    auto* tc = this->tss_view;
    for (const auto& pb : this->ts_pending_bookmarks) {
        auto row_name_sk = string_key::from(pb.pb_row_name);
        for (size_t lpc = 0; lpc < this->ts_time_order.size(); lpc++) {
            const auto& row = *this->ts_time_order[lpc];
            if (row.or_name == row_name_sk && row.or_type == pb.pb_row_type) {
                tc->set_user_mark(pb.pb_mark_type, vis_line_t(lpc), true);
                break;
            }
        }
    }
    this->ts_pending_bookmarks.clear();
}

int
timeline_source::get_filtered_count() const
{
    return this->ts_filtered_count;
}

int
timeline_source::get_filtered_count_for(size_t filter_index) const
{
    return this->ts_filter_hits[filter_index];
}

static std::vector<breadcrumb::possibility>
timestamp_poss(string_fragment)
{
    const static std::vector<breadcrumb::possibility> retval = {
        breadcrumb::possibility{"-1 day"},
        breadcrumb::possibility{"-1h"},
        breadcrumb::possibility{"-30m"},
        breadcrumb::possibility{"-15m"},
        breadcrumb::possibility{"-5m"},
        breadcrumb::possibility{"-1m"},
        breadcrumb::possibility{"+1m"},
        breadcrumb::possibility{"+5m"},
        breadcrumb::possibility{"+15m"},
        breadcrumb::possibility{"+30m"},
        breadcrumb::possibility{"+1h"},
        breadcrumb::possibility{"+1 day"},
    };

    return retval;
}

void
timeline_source::text_crumbs_for_line(int line,
                                      std::vector<breadcrumb::crumb>& crumbs)
{
    text_sub_source::text_crumbs_for_line(line, crumbs);

    if (line >= this->ts_time_order.size()) {
        return;
    }

    const auto& row = *this->ts_time_order[line];
    char ts[64];

    sql_strftime(ts, sizeof(ts), row.or_value.otr_range.tr_begin, 'T');

    crumbs.emplace_back(std::string(ts),
                        timestamp_poss,
                        [ec = this->ts_exec_context](const auto& ts) {
                            auto cmd
                                = fmt::format(FMT_STRING(":goto {}"),
                                              ts.template get<std::string>());
                            ec->execute(INTERNAL_SRC_LOC, cmd);
                        });
    crumbs.back().c_expected_input
        = breadcrumb::crumb::expected_input_t::anything;
    crumbs.back().c_search_placeholder = "(Enter an absolute or relative time)";
}
