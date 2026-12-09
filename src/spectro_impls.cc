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

#include <memory>
#include <optional>

#include "spectro_impls.hh"

#include "base/itertools.hh"
#include "lnav.hh"
#include "logfile_sub_source.hh"
#include "logline_window.hh"
#include "textview_curses.hh"

using namespace lnav::roles::literals;

namespace {
// Scale a raw column value into the display unit declared by the
// column's `lvm_unit_divisor`.  Spectro consumers (axis labels,
// bucket boundaries, mark-range comparison) all see display units,
// so the divisor is applied once at the source instead of being a
// parameter on the spectrogram_value_source interface.
double
scale_for_display(const std::optional<logline_value_meta>& meta, double v)
{
    if (meta && meta->lvm_unit_divisor > 0.0
        && meta->lvm_unit_divisor != 1.0)
    {
        return v / meta->lvm_unit_divisor;
    }
    return v;
}
}  // namespace

class filtered_sub_source
    : public text_sub_source
    , public text_time_translator
    , public list_overlay_source {
public:
    bool empty() const override { return this->fss_delegate->empty(); }

    size_t text_line_count() override { return this->fss_lines.size(); }

    line_info text_value_for_line(textview_curses& tc,
                                  int line,
                                  std::string& value_out,
                                  line_flags_t flags) override
    {
        this->fss_lines | lnav::itertools::nth(line)
            | lnav::itertools::for_each([&](const auto row) {
                  this->fss_delegate->text_value_for_line(
                      tc, *row, value_out, flags);
              });

        return {};
    }

    size_t text_size_for_line(textview_curses& tc,
                              int line,
                              line_flags_t raw) override
    {
        return this->fss_lines | lnav::itertools::nth(line)
            | lnav::itertools::map([&](const auto row) {
                   return this->fss_delegate->text_size_for_line(tc, *row, raw);
               })
            | lnav::itertools::unwrap_or(size_t{0});
    }

    void text_attrs_for_line(textview_curses& tc,
                             int line,
                             string_attrs_t& value_out) override
    {
        this->fss_lines | lnav::itertools::nth(line)
            | lnav::itertools::for_each([&](const auto row) {
                  this->fss_delegate->text_attrs_for_line(tc, *row, value_out);
              });
    }

    std::optional<vis_line_t> row_for_time(struct timeval time_bucket) override
    {
        return this->fss_time_delegate->row_for_time(time_bucket);
    }

    std::optional<row_info> time_for_row(vis_line_t row) override
    {
        return this->fss_lines | lnav::itertools::nth(row)
            | lnav::itertools::flat_map([this](const auto row) {
                   return this->fss_time_delegate->time_for_row(*row);
               });
    }

    void list_value_for_overlay(const listview_curses& lv,
                                vis_line_t line,
                                std::vector<attr_line_t>& value_out) override
    {
        if (this->fss_overlay_delegate != nullptr) {
            this->fss_overlay_delegate->list_value_for_overlay(
                lv, line, value_out);
        }
    }

    text_sub_source* fss_delegate;
    text_time_translator* fss_time_delegate;
    list_overlay_source* fss_overlay_delegate{nullptr};
    std::vector<vis_line_t> fss_lines;
};

// Invoke the callback for each metric row in the fan-out behind `vl`
// (the lead row plus any suppressed metric siblings at the same
// timestamp) that carries `colname` in its parsed values.  Siblings
// get suppressed from the filtered index by rebuild_index, so they're
// invisible to logline_window but still contribute samples to a
// spectrogram for a column that lives in a sibling file.
template<typename F>
static void
for_each_metric_row_value(logfile_sub_source& lss,
                          vis_line_t vl,
                          const intern_string_t& colname,
                          F&& on_value)
{
    logline_window::logmsg_info lead_msg{lss, vl};
    for (const auto& sib : lead_msg.metric_siblings()) {
        auto* sib_lf = sib.get_file_ptr();
        if (sib_lf->stats_for_metric(colname) == nullptr) {
            // A field of the format that is not one of its metrics.  It
            // might not be in the line-format, so the whole message is read
            // rather than just the row.
            if (sib_lf->stats_for_value(colname) == nullptr) {
                continue;
            }
            auto line_iter = sib_lf->begin() + sib.get_file_line_number();
            logline_value_vector values;
            sib_lf->read_full_message(
                line_iter,
                values.lvv_sbr,
                logfile::read_message_options::erasing_ansi());
            string_attrs_t sa;
            sib_lf->get_format_ptr()->annotate(
                sib_lf, sib.get_file_line_number(), sa, values);
            auto lv_iter = std::find_if(values.lvv_values.begin(),
                                        values.lvv_values.end(),
                                        logline_value_name_cmp(&colname));
            if (lv_iter != values.lvv_values.end()) {
                on_value(*lv_iter);
            }
            continue;
        }
        const auto& samples = sib.get_metric_values();
        auto lv_iter = std::find_if(
            samples.begin(), samples.end(), logline_value_name_cmp(&colname));
        if (lv_iter == samples.end()) {
            continue;
        }
        auto shown = sib_lf->metric_sample_as_shown(
            sib.get_file_line_number(), *lv_iter);
        if (shown) {
            on_value(shown.value());
        }
    }
}

log_spectro_value_source::log_spectro_value_source(intern_string_t colname)
    : lsvs_colname(colname)
{
    for (auto& ls : lnav_data.ld_log_source) {
        auto* lf = ls->get_file_ptr();
        if (lf == nullptr) {
            continue;
        }
        const auto* format = lf->get_format_ptr();
        for (auto& lvm : format->get_value_metadata()) {
            if (lvm.lvm_name == this->lsvs_colname) {
                this->lsvs_meta = lvm;
                break;
            }
        }
        if (!this->lsvs_meta && format->lf_is_metric
            && lf->stats_for_metric(this->lsvs_colname) != nullptr)
        {
            this->lsvs_meta = format->get_metric_meta(this->lsvs_colname);
        }
        if (this->lsvs_meta) {
            break;
        }
    }
    this->update_stats();
}

void
log_spectro_value_source::update_stats()
{
    auto& lss = lnav_data.ld_log_source;

    this->lsvs_begin_time = std::chrono::microseconds::zero();
    this->lsvs_end_time = std::chrono::microseconds::zero();
    this->lsvs_stats = {};
    for (auto& ls : lss) {
        auto* lf = ls->get_file_ptr();

        if (lf == nullptr) {
            continue;
        }

        // A metric that isn't a column has its stats kept by name.
        const auto* stats = lf->get_format_ptr()->lf_is_metric
            ? lf->stats_for_metric(this->lsvs_colname)
            : nullptr;
        if (stats == nullptr) {
            stats = lf->stats_for_value(this->lsvs_colname);
        }

        if (stats == nullptr) {
            continue;
        }

        // Skip ignored lines (e.g., the metric-format header row
        // carries a zeroed timestamp) when probing the time range.
        auto ll = lf->begin();
        while (ll != lf->end() && ll->is_ignored()) {
            ++ll;
        }
        if (ll == lf->end()) {
            continue;
        }
        if (this->lsvs_begin_time == std::chrono::microseconds::zero()
            || ll->get_time<>() < this->lsvs_begin_time)
        {
            this->lsvs_begin_time = ll->get_time<>();
        }
        auto last = lf->end();
        --last;
        while (last != ll && last->is_ignored()) {
            --last;
        }
        if (last->get_time<>() > this->lsvs_end_time) {
            this->lsvs_end_time = last->get_time<>();
        }

        this->lsvs_found = true;
        this->lsvs_stats.merge(*stats);
    }

    if (this->lsvs_begin_time > std::chrono::microseconds::zero()) {
        auto filtered_begin_time = lss.find_line(lss.at(0_vl))->get_time<>();
        auto filtered_end_time
            = lss.find_line(lss.at(vis_line_t(lss.text_line_count() - 1)))
                  ->get_time<>();

        if (filtered_begin_time > this->lsvs_begin_time) {
            this->lsvs_begin_time = filtered_begin_time;
        }
        if (filtered_end_time < this->lsvs_end_time) {
            this->lsvs_end_time = filtered_end_time;
        }
    }
}

void
log_spectro_value_source::spectro_bounds(spectrogram_bounds& sb_out)
{
    auto& lss = lnav_data.ld_log_source;

    if (lss.text_line_count() == 0) {
        return;
    }

    this->update_stats();

    sb_out.sb_begin_time = this->lsvs_begin_time;
    sb_out.sb_end_time = this->lsvs_end_time;
    sb_out.sb_min_value_out
        = scale_for_display(this->lsvs_meta, this->lsvs_stats.lvs_min_value);
    sb_out.sb_max_value_out
        = scale_for_display(this->lsvs_meta, this->lsvs_stats.lvs_max_value);
    sb_out.sb_count = this->lsvs_stats.lvs_count;
    sb_out.sb_mark_generation = lnav_data.ld_views[LNV_LOG]
                                    .get_bookmarks()[&textview_curses::BM_USER]
                                    .bv_generation;
    if (this->lsvs_stats.lvs_tdigest) {
        // A source with no numbers in it never built one, and sb_tdigest is
        // already empty in that case.
        sb_out.sb_tdigest = this->lsvs_stats.lvs_tdigest.value();
    }
}

void
log_spectro_value_source::spectro_row(spectrogram_request& sr,
                                      spectrogram_row& row_out)
{
    auto& lss = lnav_data.ld_log_source;
    auto begin_line
        = lss.find_from_time(timeval{to_time_t(sr.sr_begin_time), 0})
              .value_or(0_vl);
    auto end_line = lss.find_from_time(timeval{to_time_t(sr.sr_end_time), 0})
                        .value_or(vis_line_t(lss.text_line_count()));

    auto add_value_from = [&](const logline_value& lv, bool marked) {
        switch (lv.lv_meta.lvm_kind) {
            case value_kind_t::VALUE_FLOAT: {
                auto d = scale_for_display(this->lsvs_meta, lv.lv_value.d);
                row_out.add_value(
                    sr, spectrogram_row::value_type::real, d, marked);
                break;
            }
            case value_kind_t::VALUE_INTEGER: {
                auto d = scale_for_display(
                    this->lsvs_meta, static_cast<double>(lv.lv_value.i));
                row_out.add_value(
                    sr, spectrogram_row::value_type::integer, d, marked);
                break;
            }
            default:
                break;
        }
    };

    auto win = lss.window_at(begin_line, end_line);
    for (const auto& msg_info : *win) {
        const auto& ll = msg_info.get_logline();
        if (ll.get_time<>() >= sr.sr_end_time) {
            break;
        }

        if (msg_info.is_metric_line()) {
            // Metric rows fan out across sibling files at the same
            // timestamp; helper iterates the lead + suppressed
            // siblings together.
            for_each_metric_row_value(
                lss,
                msg_info.get_vis_line(),
                this->lsvs_colname,
                [&](const logline_value& lv) {
                    add_value_from(lv, ll.is_marked());
                });
        } else {
            const auto& values = msg_info.get_values();
            auto lv_iter
                = find_if(values.lvv_values.begin(),
                          values.lvv_values.end(),
                          logline_value_name_cmp(&this->lsvs_colname));
            if (lv_iter != values.lvv_values.end()) {
                add_value_from(*lv_iter, ll.is_marked());
            }
        }
    }

    row_out.sr_details_source_provider = [this](const spectrogram_request& sr,
                                                double range_min,
                                                double range_max) {
        auto& lss = lnav_data.ld_log_source;
        auto retval = std::make_unique<filtered_sub_source>();
        auto begin_line
            = lss.find_from_time(timeval{to_time_t(sr.sr_begin_time), 0})
                  .value_or(0_vl);
        auto end_line
            = lss.find_from_time(timeval{to_time_t(sr.sr_end_time), 0})
                  .value_or(vis_line_t(lss.text_line_count()));

        retval->fss_delegate = &lss;
        retval->fss_time_delegate = &lss;
        retval->fss_overlay_delegate = nullptr;

        auto in_range = [&](const logline_value& lv) {
            switch (lv.lv_meta.lvm_kind) {
                case value_kind_t::VALUE_FLOAT:
                    return range_min <= lv.lv_value.d
                        && lv.lv_value.d < range_max;
                case value_kind_t::VALUE_INTEGER:
                    return range_min <= lv.lv_value.i
                        && lv.lv_value.i < range_max;
                default:
                    return false;
            }
        };

        auto win = lss.window_at(begin_line, end_line);
        for (const auto& msg_info : *win) {
            const auto& ll = msg_info.get_logline();
            if (ll.get_time<>() >= sr.sr_end_time) {
                break;
            }

            bool matched = false;
            if (msg_info.is_metric_line()) {
                for_each_metric_row_value(
                    lss,
                    msg_info.get_vis_line(),
                    this->lsvs_colname,
                    [&](const logline_value& lv) {
                        if (in_range(lv)) {
                            matched = true;
                        }
                    });
            } else {
                const auto& values = msg_info.get_values();
                auto lv_iter = find_if(
                    values.lvv_values.begin(),
                    values.lvv_values.end(),
                    logline_value_name_cmp(&this->lsvs_colname));
                if (lv_iter != values.lvv_values.end() && in_range(*lv_iter))
                {
                    matched = true;
                }
            }
            if (matched) {
                retval->fss_lines.emplace_back(msg_info.get_vis_line());
            }
        }

        return retval;
    };
}

bool
log_spectro_value_source::spectro_is_marked(spectrogram_request& sr)
{
    auto& lss = lnav_data.ld_log_source;
    auto begin_line
        = lss.find_from_time(timeval{to_time_t(sr.sr_begin_time), 0})
              .value_or(0_vl);
    auto end_line = lss.find_from_time(timeval{to_time_t(sr.sr_end_time), 0})
                        .value_or(vis_line_t(lss.text_line_count()));
    auto win = lss.window_at(begin_line, end_line);
    for (const auto& msg_info : *win) {
        const auto& ll = msg_info.get_logline();
        if (ll.get_time<>() >= sr.sr_end_time) {
            break;
        }

        if (ll.is_marked()) {
            return true;
        }
    }
    return false;
}

void
log_spectro_value_source::spectro_mark(textview_curses& tc,
                                       std::chrono::microseconds begin_time,
                                       std::chrono::microseconds end_time,
                                       double range_min,
                                       double range_max,
                                       mark_op_t op)
{
    // XXX need to refactor this and the above method
    auto& log_tc = lnav_data.ld_views[LNV_LOG];
    auto& lss = lnav_data.ld_log_source;
    auto begin_line
        = lss.find_from_time(timeval{to_time_t(begin_time), 0}).value_or(0_vl);
    auto end_line = lss.find_from_time(timeval{to_time_t(end_time), 0})
                        .value_or(vis_line_t(lss.text_line_count()));
    logline_value_vector values;
    string_attrs_t sa;

    auto in_range = [&](const logline_value& lv) {
        switch (lv.lv_meta.lvm_kind) {
            case value_kind_t::VALUE_FLOAT: {
                auto d = scale_for_display(this->lsvs_meta, lv.lv_value.d);
                return range_min <= d && d <= range_max;
            }
            case value_kind_t::VALUE_INTEGER: {
                auto d = scale_for_display(
                    this->lsvs_meta, static_cast<double>(lv.lv_value.i));
                return range_min <= d && d <= range_max;
            }
            default:
                return false;
        }
    };

    for (auto curr_line = begin_line; curr_line < end_line; ++curr_line) {
        auto cl = lss.at(curr_line);
        const auto lf = lss.find(cl);
        auto ll = lf->begin() + cl;
        const auto* format = lf->get_format_ptr();

        if (!ll->is_message()) {
            continue;
        }

        bool matched = false;
        if (format->lf_is_metric) {
            // Metric rows fan out across sibling files at the same
            // timestamp; helper iterates lead + suppressed siblings.
            for_each_metric_row_value(
                lss,
                curr_line,
                this->lsvs_colname,
                [&](const logline_value& lv) {
                    if (in_range(lv)) {
                        matched = true;
                    }
                });
        } else {
            values.clear();
            lf->read_full_message(
                ll,
                values.lvv_sbr,
                logfile::read_message_options::erasing_ansi());
            sa.clear();
            format->annotate(lf.get(), cl, sa, values);

            auto lv_iter
                = find_if(values.lvv_values.begin(),
                          values.lvv_values.end(),
                          logline_value_name_cmp(&this->lsvs_colname));
            if (lv_iter != values.lvv_values.end() && in_range(*lv_iter)) {
                matched = true;
            }
        }
        if (matched) {
            // Mark the lead; text_mark fan-out covers the siblings.
            log_tc.set_user_mark(&textview_curses::BM_USER,
                                 curr_line,
                                 op == mark_op_t::add);
        }
    }
}

std::string
log_spectro_value_source::spectro_value_suffix() const
{
    if (this->lsvs_meta && !this->lsvs_meta->lvm_unit_suffix.empty()) {
        return this->lsvs_meta->lvm_unit_suffix.to_string();
    }
    return {};
}

db_spectro_value_source::db_spectro_value_source(std::string colname)
    : dsvs_colname(std::move(colname))
{
    this->update_stats();
}

void
db_spectro_value_source::update_stats()
{
    this->dsvs_begin_time = std::chrono::microseconds::zero();
    this->dsvs_end_time = std::chrono::microseconds::zero();
    this->dsvs_stats = {};

    auto& dls = lnav_data.ld_db_row_source;

    this->dsvs_column_index = dls.column_name_to_index(this->dsvs_colname);

    if (!dls.has_log_time_column()) {
        if (dls.dls_time_column_invalidated_at) {
            static const auto order_by_help = attr_line_t()
                                                  .append("ORDER BY"_keyword)
                                                  .append(" ")
                                                  .append("log_time"_variable)
                                                  .append(" ")
                                                  .append("ASC"_keyword)
                                                  .move();

            this->dsvs_error_msg
                = lnav::console::user_message::error(
                      "Cannot generate spectrogram for database results")
                      .with_reason(
                          attr_line_t()
                              .append("The ")
                              .append_quoted("log_time"_variable)
                              .appendf(
                                  FMT_STRING(" column is not in ascending "
                                             "order between rows {} and {}"),
                                  int(dls.dls_time_column_invalidated_at->first),
                                  int(dls.dls_time_column_invalidated_at->second)))
                      .with_note(
                          attr_line_t("An ascending ")
                              .append_quoted("log_time"_variable)
                              .append(
                                  " column is needed to render a spectrogram"))
                      .with_help(attr_line_t("Add an ")
                                     .append_quoted(order_by_help)
                                     .append(" clause to your ")
                                     .append("SELECT"_keyword)
                                     .append(" statement"))
                      .move();
        } else if (dls.dls_time_column_index != SIZE_MAX) {
            this->dsvs_error_msg
                = lnav::console::user_message::error(
                      "Cannot generate spectrogram for database results")
                      .with_reason(dls.dls_row_cursors.empty()
                                       ? "the query did not return any rows"
                                       : "the query did not return any usable timestamps")
                      .move();
        } else {
            this->dsvs_error_msg
                = lnav::console::user_message::error(
                      "Cannot generate spectrogram for database results")
                      .with_reason(
                          attr_line_t()
                              .append("No ")
                              .append_quoted("log_time"_variable)
                              .append(" column found in the result set"))
                      .with_note(
                          attr_line_t("An ascending ")
                              .append_quoted("log_time"_variable)
                              .append(", ")
                              .append_quoted("log_time_msecs"_variable)
                              .append(", or ")
                              .append_quoted("log_time_usecs"_variable)
                              .append(
                                  " column is needed to render a spectrogram"))
                      .with_help(
                          attr_line_t("Include one of those columns in your ")
                              .append("SELECT"_keyword)
                              .append(" statement.  Use an ")
                              .append("AS"_keyword)
                              .append(
                                  " directive to alias a computed timestamp"))
                      .move();
        }
        return;
    }

    if (!this->dsvs_column_index) {
        this->dsvs_error_msg
            = lnav::console::user_message::error(
                  "Cannot generate spectrogram for database results")
                  .with_reason(attr_line_t("unknown column -- ")
                                   .append_quoted(lnav::roles::variable(
                                       this->dsvs_colname)))
                  .with_help("Expecting a numeric column to visualize")
                  .move();
        return;
    }

    if (!dls.dls_headers[this->dsvs_column_index.value()].is_graphable()) {
        this->dsvs_error_msg
            = lnav::console::user_message::error(
                  "Cannot generate spectrogram for database results")
                  .with_reason(attr_line_t()
                                   .append_quoted(lnav::roles::variable(
                                       this->dsvs_colname))
                                   .append(" is not a numeric column"))
                  .with_help("Only numeric columns can be visualized")
                  .move();
        return;
    }

    if (dls.dls_row_cursors.empty()) {
        this->dsvs_error_msg
            = lnav::console::user_message::error(
                  "Cannot generate spectrogram for database results")
                  .with_reason("Result set is empty")
                  .move();
        return;
    }

    this->dsvs_begin_time = dls.dls_time_column.front().tr_time;
    this->dsvs_end_time = dls.dls_time_column.back().tr_time;

    const auto column = this->dsvs_column_index.value();
    if (dls.dls_time_column.size() == dls.dls_row_cursors.size()) {
        auto& hm = dls.dls_headers[column];
        const auto& bs = hm.hm_chart.get_stats_for(this->dsvs_colname);
        this->dsvs_stats.lvs_min_value = bs.bs_min_value;
        this->dsvs_stats.lvs_max_value = bs.bs_max_value;
        this->dsvs_stats.lvs_tdigest = hm.hm_tdigest;
        this->dsvs_stats.lvs_count = dls.dls_time_column.size();
    } else {
        for (const auto& entry : dls.dls_time_column) {
            if (auto value = dls.get_cell_as_double(entry.tr_row, column)) {
                this->dsvs_stats.add_value(*value);
            }
        }
    }
}

std::string
db_spectro_value_source::spectro_value_suffix() const
{
    if (!this->dsvs_column_index) {
        return {};
    }
    auto& dls = lnav_data.ld_db_row_source;
    return dls.dls_headers[this->dsvs_column_index.value()].hm_unit_suffix;
}

void
db_spectro_value_source::spectro_bounds(spectrogram_bounds& sb_out)
{
    auto& dls = lnav_data.ld_db_row_source;

    if (dls.text_line_count() == 0) {
        return;
    }

    this->update_stats();

    sb_out.sb_begin_time = this->dsvs_begin_time;
    sb_out.sb_end_time = this->dsvs_end_time;
    sb_out.sb_min_value_out = this->dsvs_stats.lvs_min_value;
    sb_out.sb_max_value_out = this->dsvs_stats.lvs_max_value;
    sb_out.sb_count = this->dsvs_stats.lvs_count;
    if (this->dsvs_stats.lvs_tdigest) {
        sb_out.sb_tdigest = this->dsvs_stats.lvs_tdigest.value();
    }
}

void
db_spectro_value_source::spectro_row(spectrogram_request& sr,
                                     spectrogram_row& row_out)
{
    auto& dls = lnav_data.ld_db_row_source;
    const auto [first, last]
        = dls.timed_rows_between(sr.sr_begin_time, sr.sr_end_time);
    for (auto iter = first; iter != last; ++iter) {
        const auto lpc = iter->tr_row;
        auto get_res
            = dls.get_cell_as_numeric(lpc, this->dsvs_column_index.value());

        if (get_res.valid()) {
            if (get_res.is<int64_t>()) {
                row_out.add_value(sr,
                                  spectrogram_row::value_type::integer,
                                  get_res.get<int64_t>(),
                                  false);
            } else {
                row_out.add_value(sr,
                                  spectrogram_row::value_type::real,
                                  get_res.get<double>(),
                                  false);
            }
        }
    }

    row_out.sr_details_source_provider = [this](const spectrogram_request& sr,
                                                double range_min,
                                                double range_max) {
        auto& dls = lnav_data.ld_db_row_source;
        auto retval = std::make_unique<filtered_sub_source>();

        retval->fss_delegate = &dls;
        retval->fss_time_delegate = &dls;
        retval->fss_overlay_delegate = &lnav_data.ld_db_overlay;
        const auto [first, last]
            = dls.timed_rows_between(sr.sr_begin_time, sr.sr_end_time);
        for (auto iter = first; iter != last; ++iter) {
            const auto lpc = iter->tr_row;
            auto get_res
                = dls.get_cell_as_double(lpc, this->dsvs_column_index.value());
            if (!get_res) {
                continue;
            }
            auto value = get_res.value();
            if ((range_min == value)
                || (range_min < value && value < range_max))
            {
                retval->fss_lines.emplace_back(lpc);
            }
        }

        return retval;
    };
}
