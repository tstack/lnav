/**
 * Copyright (c) 2007-2012, Timothy Stack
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
#include <charconv>
#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "logfile_sub_source.hh"

#include <sqlite3.h>

#include "base/ansi_scrubber.hh"
#include "base/ansi_vars.hh"
#include "base/distributed_slice.hh"
#include "base/gallop.hh"
#include "base/injector.hh"
#include "base/itertools.hh"
#include "base/parallel_for.hh"
#include "base/string_util.hh"
#include "bookmarks.hh"
#include "bookmarks.json.hh"
#include "command_executor.hh"
#include "config.h"
#include "field_overlay_source.hh"
#include "file_collection.hh"
#include "hasher.hh"
#include "lnav.exec-phase.hh"
#include "lnav_util.hh"
#include "log.watch.hh"
#include "log_accel.hh"
#include "logfile_sub_source.cfg.hh"
#include "logline_window.hh"
#include "md2attr_line.hh"
#include "ptimec.hh"
#include "scn/scan.h"
#include "session_data.hh"
#include "shlex.hh"
#include "sql_util.hh"
#include "sqlitepp.client.hh"
#include "sqlitepp.hh"
#include "stack_trace.hh"
#include "tlx/container/btree_set.hpp"
#include "vtab_module.hh"
#include "yajlpp/yajlpp.hh"
#include "yajlpp/yajlpp_def.hh"

using namespace std::chrono_literals;
using namespace std::string_literals;
using namespace lnav::roles::literals;

const DIST_SLICE(bm_types) bookmark_type_t logfile_sub_source::BM_FILES("file");

static int
pretty_sql_callback(exec_context& ec, sqlite3_stmt* stmt)
{
    if (!sqlite3_stmt_busy(stmt)) {
        return 0;
    }

    const auto ncols = sqlite3_column_count(stmt);

    for (int lpc = 0; lpc < ncols; lpc++) {
        if (!ec.ec_accumulator->empty()) {
            ec.ec_accumulator->append(", ");
        }

        const char* res = (const char*) sqlite3_column_text(stmt, lpc);
        if (res == nullptr) {
            continue;
        }

        ec.ec_accumulator->append(res);
    }

    for (int lpc = 0; lpc < ncols; lpc++) {
        const auto* colname = sqlite3_column_name(stmt, lpc);
        auto value_type = sqlite3_column_type(stmt, lpc);
        scoped_value_t value;

        switch (value_type) {
            case SQLITE_INTEGER:
                value = (int64_t) sqlite3_column_int64(stmt, lpc);
                break;
            case SQLITE_FLOAT:
                value = sqlite3_column_double(stmt, lpc);
                break;
            case SQLITE_NULL:
                value = null_value_t{};
                break;
            default:
                value = string_fragment::from_bytes(
                    sqlite3_column_text(stmt, lpc),
                    sqlite3_column_bytes(stmt, lpc));
                break;
        }
        if (!ec.ec_local_vars.empty() && !ec.ec_dry_run) {
            if (sql_ident_needs_quote(colname)) {
                continue;
            }
            auto& vars = ec.ec_local_vars.top();

            if (vars.find(colname) != vars.end()) {
                continue;
            }

            if (value.is<string_fragment>()) {
                value = value.get<string_fragment>().to_string();
            }
            vars[colname] = value;
        }
    }
    return 0;
}

static std::future<std::string>
pretty_pipe_callback(exec_context& ec, const std::string& cmdline, auto_fd& fd)
{
    auto retval = std::async(std::launch::async, [&]() {
        char buffer[1024];
        std::ostringstream ss;
        ssize_t rc;

        while ((rc = read(fd, buffer, sizeof(buffer))) > 0) {
            ss.write(buffer, rc);
        }

        auto retval = ss.str();

        if (endswith(retval, "\n")) {
            retval.resize(retval.length() - 1);
        }

        return retval;
    });

    return retval;
}

logfile_sub_source::logfile_sub_source()
    : text_sub_source(1), lnav_config_listener(__FILE__),
      lss_meta_grepper(*this), lss_location_history(*this)
{
    this->tss_supports_filtering = true;
    this->clear_line_size_cache();
    this->clear_min_max_row_times();
}

std::shared_ptr<logfile>
logfile_sub_source::find(const char* fn, content_line_t& line_base)
{
    std::shared_ptr<logfile> retval = nullptr;

    line_base = content_line_t(0);
    for (auto iter = this->lss_files.begin();
         iter != this->lss_files.end() && retval == nullptr;
         ++iter)
    {
        auto& ld = *(*iter);
        auto* lf = ld.get_file_ptr();

        if (lf == nullptr) {
            continue;
        }
        if (strcmp(lf->get_filename_as_string().c_str(), fn) == 0) {
            retval = ld.get_file();
        } else {
            line_base += content_line_t(MAX_LINES_PER_FILE);
        }
    }

    return retval;
}

struct filtered_logline_cmp {
    filtered_logline_cmp(const logfile_sub_source& lc) : llss_controller(lc) {}

    bool operator()(const uint32_t& lhs, const uint32_t& rhs) const
    {
        auto cl_lhs = llss_controller.lss_index[lhs].value();
        auto cl_rhs = llss_controller.lss_index[rhs].value();
        const auto* ll_lhs = this->llss_controller.find_line(cl_lhs);
        const auto* ll_rhs = this->llss_controller.find_line(cl_rhs);

        if (ll_lhs == nullptr) {
            return true;
        }
        if (ll_rhs == nullptr) {
            return false;
        }
        return (*ll_lhs) < (*ll_rhs);
    }

    bool operator()(const uint32_t& lhs,
                    const std::chrono::microseconds& rhs) const
    {
        const auto cl_lhs = llss_controller.lss_index[lhs].value();
        const auto* ll_lhs = this->llss_controller.find_line(cl_lhs);

        if (ll_lhs == nullptr) {
            return true;
        }
        return (*ll_lhs) < rhs;
    }

    bool operator()(const uint32_t& lhs, const timeval& rhs) const
    {
        const auto cl_lhs = llss_controller.lss_index[lhs].value();
        const auto* ll_lhs = this->llss_controller.find_line(cl_lhs);

        if (ll_lhs == nullptr) {
            return true;
        }
        return (*ll_lhs) < rhs;
    }

    const logfile_sub_source& llss_controller;
};

std::optional<vis_line_t>
logfile_sub_source::find_from_time(const timeval& start) const
{
    const auto lb = std::lower_bound(this->lss_filtered_index.begin(),
                                     this->lss_filtered_index.end(),
                                     start,
                                     filtered_logline_cmp(*this));
    if (lb != this->lss_filtered_index.end()) {
        auto retval = std::distance(this->lss_filtered_index.begin(), lb);
        return vis_line_t(retval);
    }

    return std::nullopt;
}

line_info
logfile_sub_source::text_value_for_line(textview_curses& tc,
                                        int row,
                                        std::string& value_out,
                                        line_flags_t flags)
{
    if (this->lss_indexing_in_progress) {
        value_out = "";
        this->lss_token_al.al_attrs.clear();
        return {};
    }

    line_info retval;
    content_line_t line(0);

    require_ge(row, 0);
    require_lt((size_t) row, this->lss_filtered_index.size());

    line = this->at(vis_line_t(row));

    if (flags & RF_RAW) {
        // find() turns its argument into a file-local line, but `line` is
        // still needed as a content line by the compose path below.
        auto file_line = line;
        auto lf = this->find(file_line);
        // Metric rows render as a composed `<ts> <col>=<val> ...`
        // line, not the raw CSV bytes, so returning the raw row
        // here would make search (which goes through `RF_RAW`) miss
        // every match that lives in the rendered text — e.g. the
        // column names aren't in the raw bytes at all.  Fall through
        // to the compose path so search sees what the user sees.
        if (!lf->get_format_ptr()->lf_is_metric) {
            auto ll = lf->begin() + file_line;
            retval.li_file_range = lf->get_file_range(ll, false);
            retval.li_level = ll->get_msg_level();
            retval.li_partial = false;
            retval.li_utf8_scan_result.usr_has_ansi = ll->has_ansi();
            retval.li_utf8_scan_result.usr_message
                = ll->is_valid_utf() ? nullptr : "bad";
            // Assigning in place keeps the capacity the caller reserved,
            // which matters when grepping every line of a file.
            auto read_res = lf->read_line(ll);
            if (read_res.isOk()) {
                auto sbr = read_res.unwrap();
                value_out.assign(sbr.get_data(), sbr.length());
            } else {
                value_out.clear();
            }
            return retval;
        }
    }

    require_false(this->lss_in_value_for_line);

    this->lss_in_value_for_line = true;
    this->lss_token_flags = flags;
    this->lss_token_file_data = this->find_data(line);
    this->lss_token_file = (*this->lss_token_file_data)->get_file();
    this->lss_token_line = this->lss_token_file->begin() + line;

    this->lss_token_al.clear();
    this->lss_token_values.clear();
    this->lss_share_manager.invalidate_refs();
    if (flags & RF_FULL) {
        shared_buffer_ref sbr;

        this->lss_token_file->read_full_message(this->lss_token_line, sbr);
        this->lss_token_al.al_string = to_string(sbr);
        if (sbr.get_metadata().m_has_ansi) {
            scrub_ansi_string(this->lss_token_al.al_string,
                              &this->lss_token_al.al_attrs);
            sbr.get_metadata().m_has_ansi = false;
        }
    } else {
        auto sub_opts = subline_options{};
        sub_opts.scrub_invalid_utf8 = false;
        this->lss_token_al.al_string
            = this->lss_token_file->read_line(this->lss_token_line, sub_opts)
                  .map([](auto sbr) { return to_string(sbr); })
                  .unwrapOr({});
        if (this->lss_token_line->has_ansi()) {
            scrub_ansi_string(this->lss_token_al.al_string,
                              &this->lss_token_al.al_attrs);
        }
    }
    for (auto& sa : this->lss_token_al.al_attrs) {
        if (sa.sa_type == &VC_HYPERLINK) {
            sa.sa_type = &SAT_UNSUPPORTED;
        }
    }
    this->lss_token_shifts.clear();

    auto format = this->lss_token_file->get_format_ptr();

    auto& sbr = this->lss_token_values.lvv_sbr;
    // The sbr is a slice of al_string rather than a copy of it, and it outlives
    // this call, so every step below that can move that buffer has to point it
    // at the one that took its place.
    const auto reshare_sbr = [this, &sbr]() {
        sbr.share(this->lss_share_manager,
                  this->lss_token_al.al_string.c_str(),
                  this->lss_token_al.al_string.size());
    };

    reshare_sbr();
    format->annotate(this->lss_token_file.get(),
                     line,
                     this->lss_token_al.al_attrs,
                     this->lss_token_values);

    if (format->lf_is_metric) {
        // Compose the LOG-view line from the annotated field values
        // rather than the raw CSV text.  Rows from different metric
        // files that share a timestamp are merged into one visible
        // line so `col=value` pairs from every file at this moment
        // appear together.  The source file for each column is
        // tagged via the L_METRIC_SOURCE string attr so the
        // field_overlay_source can label the columns by file name
        // when the row is focused.
        this->lss_token_al.al_attrs.clear();

        std::string composed;
        composed.reserve(64 + 24 * this->lss_token_values.lvv_values.size());
        // The time of the row, written here instead of rewritten from the
        // file's text, since the row can be made from lines of several files.
        // Every row has the same form: the fraction is there if the time of
        // any open file has one, and the offset if the lead file's times had
        // a zone and were converted to local time.
        {
            const auto tv = this->lss_token_line->get_timeval();
            struct tm row_tm;
            gmtime_r(&tv.tv_sec, &row_tm);
            char ts_buf[64];
            auto ts_len = strftime(
                ts_buf, sizeof(ts_buf), "%Y-%m-%dT%H:%M:%S", &row_tm);
            composed.append(ts_buf, ts_len);
            const auto all_flags = this->lss_all_timestamp_flags;
            if (all_flags & (ETF_MICROS_SET | ETF_NANOS_SET)) {
                fmt::format_to(std::back_inserter(composed),
                               FMT_STRING(".{:06}"),
                               tv.tv_usec);
            } else if (all_flags & ETF_MILLIS_SET) {
                fmt::format_to(std::back_inserter(composed),
                               FMT_STRING(".{:03}"),
                               tv.tv_usec / 1000);
            }
            const auto& lead_dts = this->lss_token_file->get_time_scanner();
            if ((format->lf_timestamp_flags & ETF_ZONE_SET
                 || lead_dts.dts_default_zone != nullptr)
                && lead_dts.dts_zoned_to_local)
            {
                const auto local_secs
                    = date::local_seconds{std::chrono::seconds{tv.tv_sec}};
                const auto offset_mins
                    = std::chrono::duration_cast<std::chrono::minutes>(
                          local_secs.time_since_epoch()
                          - lnav::to_sys_time(local_secs).time_since_epoch())
                          .count();
                if (offset_mins == 0) {
                    composed.push_back('Z');
                } else {
                    fmt::format_to(std::back_inserter(composed),
                                   FMT_STRING("{}{:02}{:02}"),
                                   offset_mins < 0 ? '-' : '+',
                                   std::abs(offset_mins) / 60,
                                   std::abs(offset_mins) % 60);
                }
            }
        }
        this->lss_token_al.al_attrs.emplace_back(
            line_range{0, static_cast<int>(composed.size())},
            L_TIMESTAMP.value());

        constexpr size_t MIN_COLUMN_WIDTH = 10;

        // A sample for the line.  The text of its value is read from the
        // row it came from, which only stays loaded while the sibling walk
        // below is on it.
        struct metric_cell {
            logfile* mc_lf;
            intern_string_t mc_name;
            std::string mc_text;
            std::optional<double> mc_number;
        };

        // Render the cell using the original file text so humanized
        // values ("328.78 GB", "20.0KB") stay as the user wrote them
        // rather than collapsing to the parsed integer.  Fall back to the
        // numeric formatting if we don't have a valid origin range.
        auto to_cell = [](logfile* src_lf,
                          const logline_value& lv,
                          const char* src_data) {
            metric_cell retval{src_lf, lv.lv_meta.lvm_name, {}, std::nullopt};

            switch (lv.lv_meta.lvm_kind) {
                case value_kind_t::VALUE_FLOAT:
                    retval.mc_number = lv.lv_value.d;
                    break;
                case value_kind_t::VALUE_INTEGER:
                    retval.mc_number = static_cast<double>(lv.lv_value.i);
                    break;
                default:
                    break;
            }
            if (retval.mc_number
                && !src_lf->get_format_ptr()->metrics_are_columns())
            {
                // Without a unit, the number is shown like a CSV cell is, as
                // it would be written, rather than padded to two decimals.
                retval.mc_text = lv.lv_meta.to_humanized_value(
                    retval.mc_number.value(),
                    lv.lv_meta.lvm_unit_suffix.empty()
                        ? humanize::alignment::none
                        : humanize::alignment::columnar);
            } else if (src_data != nullptr && lv.lv_origin.is_valid()
                       && lv.lv_origin.length() > 0)
            {
                retval.mc_text.assign(src_data + lv.lv_origin.lr_start,
                                      lv.lv_origin.length());
            } else if (lv.lv_meta.lvm_kind == value_kind_t::VALUE_FLOAT) {
                retval.mc_text = fmt::format(FMT_STRING("{}"), lv.lv_value.d);
            } else if (lv.lv_meta.lvm_kind == value_kind_t::VALUE_INTEGER) {
                retval.mc_text = fmt::format(FMT_STRING("{}"), lv.lv_value.i);
            } else {
                retval.mc_text = lv.to_string();
            }
            return retval;
        };

        // Appends "  <label>=<value>" padded to col_width, with a bar for a
        // number, or blanks in place of the value when there is no cell.
        // The bar spans the range the format declares, or else the file's.
        auto emit_cell = [&](logfile* src_lf,
                             string_fragment label,
                             const metric_cell* cell,
                             const logline_value_stats* stats,
                             size_t col_width,
                             const metric_range& declared) {
            // Two-space gap between adjacent cells so column names
            // don't crowd the previous cell's value / colored bar.
            composed.append("  ");
            const auto col_start = static_cast<int>(composed.size());
            composed.append(label.data(), label.length());
            this->lss_token_al.al_attrs.emplace_back(
                line_range{col_start, static_cast<int>(composed.size())},
                VC_ROLE.value(role_t::VCR_IDENTIFIER));
            composed.push_back('=');
            const auto value_start = static_cast<int>(composed.size());
            if (cell == nullptr) {
                composed.append(col_width, ' ');
            } else {
                const auto& rendered = cell->mc_text;
                const auto have_numeric = cell->mc_number.has_value();
                if (have_numeric && col_width > rendered.size()) {
                    composed.append(col_width - rendered.size(), ' ');
                }
                composed.append(rendered);
                if (!have_numeric && col_width > rendered.size()) {
                    composed.append(col_width - rendered.size(), ' ');
                }

                std::optional<double> lo;
                std::optional<double> hi;
                if (stats != nullptr && stats->lvs_count > 0) {
                    lo = stats->lvs_min_value;
                    hi = stats->lvs_max_value;
                }
                if (declared.mr_min) {
                    lo = declared.mr_min;
                }
                if (declared.mr_max) {
                    hi = declared.mr_max;
                }
                if (have_numeric && lo && hi && col_width > 0) {
                    const auto numeric_value = cell->mc_number.value();
                    const auto range = hi.value() - lo.value();
                    int bar_amount;
                    if (numeric_value == 0.0) {
                        bar_amount = 0;
                    } else if (range <= 0.0) {
                        bar_amount = static_cast<int>(col_width);
                    } else {
                        const auto pct = (numeric_value - lo.value()) / range;
                        bar_amount = static_cast<int>(
                            std::lround(pct * static_cast<double>(col_width)));
                        bar_amount = std::clamp(
                            bar_amount, 1, static_cast<int>(col_width));
                    }
                    if (bar_amount > 0) {
                        const auto bar_range = line_range{
                            value_start,
                            value_start + bar_amount,
                        };
                        this->lss_token_al.al_attrs.emplace_back(
                            bar_range,
                            VC_STYLE.value(text_attrs::with_reverse()));
                    }
                }
            }
            // Tag the column span with its source file so the overlay
            // can render the file name above it.  Using the logfile*
            // avoids a per-cell string copy of the name.
            this->lss_token_al.al_attrs.emplace_back(
                line_range{col_start, static_cast<int>(composed.size())},
                L_METRIC_SOURCE.value(src_lf));
        };

        // Fold each row in the fan-out (lead first, then every
        // suppressed metric sibling at this timestamp) into the
        // composed line.
        std::vector<metric_cell> cells;
        std::vector<logfile*> cell_files;
        std::vector<logline_value> cached;
        logline_window::logmsg_info lead_msg{*this, vis_line_t(row)};
        for (const auto& sib : lead_msg.metric_siblings()) {
            auto* sib_lf = sib.get_file_ptr();
            // A cell of a format whose metrics are columns shows the text in
            // the file, so only the other formats can use the cache.
            const char* sib_data = nullptr;
            const std::vector<logline_value>* samples = &cached;
            if (sib_lf->get_format_ptr()->metrics_are_columns()
                || !sib_lf->get_cached_metric_values(
                    sib.get_file_line_number(), cached))
            {
                sib_data = sib.get_values().lvv_sbr.get_data();
                samples = &sib.get_metric_values();
            }
            for (const auto& lv : *samples) {
                auto shown = sib_lf->metric_sample_as_shown(
                    sib.get_file_line_number(), lv);
                // Respect `:hide-fields metrics_log.<col>` — a user-hidden
                // column drops out of the composed line entirely.
                if (!shown || shown->lv_meta.is_hidden()) {
                    continue;
                }
                cells.emplace_back(to_cell(sib_lf, shown.value(), sib_data));
            }
            if (std::find(cell_files.begin(), cell_files.end(), sib_lf)
                == cell_files.end())
            {
                cell_files.emplace_back(sib_lf);
            }
        }

        // With a window, a line without a display list stops at its edge.
        std::optional<size_t> line_budget;
        if (tc.get_window() != nullptr) {
            line_budget = tc.get_dimensions().second;
        }
        for (auto* cell_lf : cell_files) {
            const auto* cell_format = cell_lf->get_format_ptr();

            if (cell_format->metrics_are_columns()) {
                for (const auto& cell : cells) {
                    if (cell.mc_lf != cell_lf) {
                        continue;
                    }
                    const auto* stats = cell_lf->stats_for_metric(cell.mc_name);
                    const auto col_width = std::max(
                        MIN_COLUMN_WIDTH,
                        stats != nullptr ? static_cast<size_t>(stats->lvs_width)
                                         : cell.mc_text.size());
                    emit_cell(cell_lf,
                              cell.mc_name.to_string_fragment(),
                              &cell,
                              stats,
                              col_width,
                              metric_range{});
                }
                continue;
            }

            const auto* display = cell_format->get_metric_display();
            if (display != nullptr) {
                // One column per entry, in order, so the columns line up
                // from row to row, with blanks for a metric this row has
                // no sample of.  An entry for a metric the file has no
                // samples of at all gets no column.
                // An entry can match several labeled series of a metric
                // (cpu[host:a], cpu[host:b]): the file says which go in a
                // column of their own and which share one.
                for (const auto& mdd : *display) {
                    const auto col_width = cell_lf->metric_display_width(mdd);
                    const auto& columns = cell_lf->metric_display_columns(mdd);
                    for (const auto& column : columns) {
                        const metric_cell* found = nullptr;
                        for (const auto& cell : cells) {
                            if (cell.mc_lf == cell_lf
                                && std::find(column.mdc_series.begin(),
                                             column.mdc_series.end(),
                                             cell.mc_name)
                                    != column.mdc_series.end())
                            {
                                found = &cell;
                                break;
                            }
                        }
                        emit_cell(cell_lf,
                                  string_fragment::from_str(column.mdc_label),
                                  found,
                                  found != nullptr ? cell_lf->stats_for_metric(
                                                         found->mc_name)
                                                   : nullptr,
                                  col_width,
                                  cell_format->get_metric_range(
                                      string_fragment::from_str(mdd.mdd_name)));
                    }
                }
                continue;
            }

            // Without a display list, show the metrics the user asked to see
            // and then those whose values change, each in the order they were
            // first seen, as many as fit.
            std::vector<std::pair<std::pair<bool, size_t>, const metric_cell*>>
                varying;
            for (const auto& cell : cells) {
                if (cell.mc_lf != cell_lf) {
                    continue;
                }
                const auto* stats = cell_lf->stats_for_metric(cell.mc_name);
                if (stats == nullptr || stats->lvs_count == 0) {
                    continue;
                }
                const auto name = cell.mc_name.to_string_fragment();
                const auto user_shown = cell_format->is_metric_shown(name);
                if (!user_shown
                    && (stats->lvs_min_value >= stats->lvs_max_value
                        || cell_format->is_metric_hidden(name)))
                {
                    continue;
                }
                varying.emplace_back(std::make_pair(!user_shown,
                                                    cell_lf->get_metrics()
                                                        .slot_for(cell.mc_name)
                                                        .value_or(0)),
                                     &cell);
            }
            std::stable_sort(varying.begin(),
                             varying.end(),
                             [](const auto& lhs, const auto& rhs) {
                                 return lhs.first < rhs.first;
                             });
            // A cell that doesn't fit is skipped for a shorter one after it,
            // since names with labels can be wider than the view.
            constexpr size_t MORE_WIDTH = 12;  // "  +NNNN more"
            std::vector<const metric_cell*> skipped;
            auto emit_varying = [&](const metric_cell* cell) {
                const auto* stats = cell_lf->stats_for_metric(cell->mc_name);
                const auto col_width = std::max(
                    MIN_COLUMN_WIDTH, static_cast<size_t>(stats->lvs_width));
                emit_cell(cell_lf,
                          cell->mc_name.to_string_fragment(),
                          cell,
                          stats,
                          col_width,
                          cell_format->get_metric_range(
                              cell->mc_name.to_string_fragment()));
            };
            for (const auto& [slot, cell] : varying) {
                const auto* stats = cell_lf->stats_for_metric(cell->mc_name);
                const auto col_width = std::max(
                    MIN_COLUMN_WIDTH, static_cast<size_t>(stats->lvs_width));
                const auto cell_width = 3 + cell->mc_name.size() + col_width;
                if (line_budget
                    && composed.size() + cell_width + MORE_WIDTH
                        > line_budget.value())
                {
                    skipped.emplace_back(cell);
                    continue;
                }
                emit_varying(cell);
            }
            if (!skipped.empty()) {
                if (flags & RF_RAW) {
                    // Search goes through RF_RAW, so the cells that didn't
                    // fit are put after the ones shown, which keeps the
                    // shown text a prefix of the searched one.
                    for (const auto* cell : skipped) {
                        emit_varying(cell);
                    }
                } else {
                    composed.append(
                        fmt::format(FMT_STRING("  +{} more"), skipped.size()));
                }
            }
        }

        this->lss_token_al.al_string = std::move(composed);
        // Every lv_origin was a slice of the previous al_string buffer we
        // just replaced, so drop the now-stale per-cell values.
        this->lss_token_values.lvv_values.clear();
        reshare_sbr();
    }

    auto src_file_attr
        = find_string_attr(this->lss_token_al.al_attrs, &SA_SRC_FILE);
    if (src_file_attr != this->lss_token_al.al_attrs.end()
        && !src_file_attr->sa_range.empty())
    {
        auto lr = src_file_attr->sa_range;
        lr.lr_end = lr.lr_start + 1;
        auto break_ta = text_attrs::with_underline();
        this->lss_token_al.with_attr({lr, VC_STYLE.value(break_ta)})
            .with_attr({lr,
                        VC_COMMAND.value(ui_command{
                            source_location{},
                            "|lnav-src-loc-handler $mouse_button",
                        })});
        if (!this->lss_breakpoints.empty()) {
            if (this->lss_token_values.lvv_src_line_value) {
                auto h = hasher();
                h.update(format->get_name().to_string_fragment());
                h.update(this->lss_token_values.lvv_src_file_value.value());
                h.update(this->lss_token_values.lvv_src_line_value.value());

                auto schema = h.to_string();
                auto& breakpoints = this->lss_breakpoints;
                auto it = breakpoints.find(schema);
                if (it != breakpoints.end()) {
                    lr.lr_end = lr.lr_start;
                    this->lss_token_al.insert(
                        lr.lr_start,
                        it->second.bp_enabled ? ui_icon_t::breakpoint
                                              : ui_icon_t::disabled_breakpoint);
                    lr.lr_end += 2;
                    this->lss_token_al.with_attr(
                        {lr,
                         VC_COMMAND.value(ui_command{
                             source_location{},
                             "|lnav-breakpoint-handler $mouse_button",
                         })});
                    this->lss_token_values.shift_origins_by(lr, 2);
                    reshare_sbr();
                }
            }
        }
    }

    this->add_stack_frame_links();
    this->add_id_values();

    value_out = this->lss_token_al.al_string;

    for (const auto& hl : format->lf_highlighters) {
        auto hl_range = line_range{0, -1};
        auto value_iter = this->lss_token_values.lvv_values.end();
        if (!hl.h_field.empty()) {
            value_iter = std::find_if(this->lss_token_values.lvv_values.begin(),
                                      this->lss_token_values.lvv_values.end(),
                                      logline_value_name_cmp(&hl.h_field));
            if (value_iter == this->lss_token_values.lvv_values.end()) {
                continue;
            }
            hl_range = value_iter->lv_origin;
        }
        if (hl.annotate(this->lss_token_al, hl_range)
            && value_iter != this->lss_token_values.lvv_values.end())
        {
            value_iter->lv_highlighted = true;
        }
    }

    for (const auto& hl : this->lss_highlighters) {
        auto hl_range = line_range{0, -1};
        auto value_iter = this->lss_token_values.lvv_values.end();
        if (!hl.h_field.empty()) {
            value_iter = std::find_if(this->lss_token_values.lvv_values.begin(),
                                      this->lss_token_values.lvv_values.end(),
                                      logline_value_name_cmp(&hl.h_field));
            if (value_iter == this->lss_token_values.lvv_values.end()) {
                continue;
            }
            hl_range = value_iter->lv_origin;
        }
        if (hl.annotate(this->lss_token_al, hl_range)
            && value_iter != this->lss_token_values.lvv_values.end())
        {
            value_iter->lv_highlighted = true;
        }
    }

    if (flags & RF_REWRITE) {
        exec_context ec(
            &this->lss_token_values, pretty_sql_callback, pretty_pipe_callback);
        std::string rewritten_line;
        db_label_source rewrite_label_source;

        ec.with_perms(exec_context::perm_t::READ_ONLY);
        ec.ec_local_vars.push(std::map<std::string, scoped_value_t>());
        ec.ec_top_line = vis_line_t(row);
        ec.ec_label_source_stack.push_back(&rewrite_label_source);
        add_ansi_vars(ec.ec_global_vars);
        add_global_vars(ec);
        format->rewrite(ec, sbr, this->lss_token_al.al_attrs, rewritten_line);
        this->lss_token_al.al_string.assign(rewritten_line);
        reshare_sbr();
        value_out = this->lss_token_al.al_string;
    }

    {
        auto lr = line_range{0, (int) this->lss_token_al.al_string.length()};
        this->lss_token_al.al_attrs.emplace_back(lr, SA_ORIGINAL_LINE.value());
    }

    // Replace VALUE_TIMESTAMP fields right-to-left so that origins
    // for earlier fields remain valid.
    auto& file_dts = this->lss_token_file->get_time_scanner();
    if (file_dts.dts_fmt_lock != -1) {
        for (auto lv_iter = this->lss_token_values.lvv_values.rbegin();
             lv_iter != this->lss_token_values.lvv_values.rend();
             ++lv_iter)
        {
            if (lv_iter->lv_meta.lvm_kind != value_kind_t::VALUE_TIMESTAMP
                || !lv_iter->lv_origin.is_valid())
            {
                continue;
            }

            auto ts_str = lv_iter->to_string();
            value_out.replace(lv_iter->lv_origin.lr_start,
                              lv_iter->lv_origin.length(),
                              ts_str);
            auto shift = (int) (ts_str.size() - lv_iter->lv_origin.length());
            if (shift != 0) {
                this->lss_token_shifts.emplace_back(lv_iter->lv_origin.lr_start,
                                                    shift);
            }
        }
    }

    auto lffs = this->lss_token_file->get_format_file_state();
    auto ts_flags = format->lf_timestamp_flags;
    auto pat_opt = lffs.lffs_pattern_locks.get_pattern_for_line(line);
    if (pat_opt) {
        ts_flags = pat_opt->pfl_timestamp_flags;
    }
    std::optional<exttm> adjusted_tm;
    auto time_attr
        = find_string_attr(this->lss_token_al.al_attrs, &L_TIMESTAMP);
    if (!this->lss_token_line->is_continued() && !format->lf_formatted_lines
        && !format->lf_is_metric
        && (this->lss_token_file->is_time_adjusted()
            || ((ts_flags & ETF_ZONE_SET
                 || file_dts.dts_default_zone != nullptr)
                && file_dts.dts_zoned_to_local)
            || ts_flags & ETF_MACHINE_ORIENTED || !(ts_flags & ETF_DAY_SET)
            || !(ts_flags & ETF_MONTH_SET))
        && file_dts.dts_fmt_lock != -1)
    {
        if (time_attr != this->lss_token_al.al_attrs.end()) {
            const auto time_range = time_attr->sa_range;
            const auto time_sf
                = string_fragment::from_str_range(this->lss_token_al.al_string,
                                                  time_range.lr_start,
                                                  time_range.lr_end);
            adjusted_tm = format->tm_for_display(
                this->lss_token_line, time_sf, file_dts);

            char buffer[128];
            const char* fmt;
            ssize_t len;

            if (ts_flags & ETF_MACHINE_ORIENTED || !(ts_flags & ETF_DAY_SET)
                || !(ts_flags & ETF_MONTH_SET))
            {
                if (ts_flags & ETF_NANOS_SET) {
                    fmt = "%Y-%m-%d %H:%M:%S.%N";
                } else if (ts_flags & ETF_MICROS_SET) {
                    fmt = "%Y-%m-%d %H:%M:%S.%f";
                } else if (ts_flags & ETF_MILLIS_SET) {
                    fmt = "%Y-%m-%d %H:%M:%S.%L";
                } else {
                    fmt = "%Y-%m-%d %H:%M:%S";
                }
                len = ftime_fmt(
                    buffer, sizeof(buffer), fmt, adjusted_tm.value());
            } else {
                len = file_dts.ftime(buffer,
                                     sizeof(buffer),
                                     format->get_timestamp_formats(),
                                     adjusted_tm.value());
            }

            value_out.replace(
                time_range.lr_start, time_range.length(), buffer, len);
            this->lss_token_shifts.emplace_back(
                time_range.lr_start, (int) (len - time_range.length()));
        }
    }

    // Insert space for the file/search-hit markers.
    value_out.insert(0, 1, ' ');
    this->lss_time_column_size = 0;
    if (this->lss_line_context == line_context_t::time_column) {
        if (time_attr != this->lss_token_al.al_attrs.end()) {
            const char* fmt;
            if (this->lss_all_timestamp_flags
                & (ETF_MICROS_SET | ETF_NANOS_SET))
            {
                fmt = "%H:%M:%S.%f";
            } else if (this->lss_all_timestamp_flags & ETF_MILLIS_SET) {
                fmt = "%H:%M:%S.%L";
            } else {
                fmt = "%H:%M:%S";
            }
            if (!adjusted_tm) {
                const auto time_range = time_attr->sa_range;
                const auto time_sf = string_fragment::from_str_range(
                    this->lss_token_al.al_string,
                    time_range.lr_start,
                    time_range.lr_end);
                adjusted_tm = format->tm_for_display(
                    this->lss_token_line, time_sf, file_dts);
            }
            adjusted_tm->et_flags |= this->lss_all_timestamp_flags
                & (ETF_MILLIS_SET | ETF_MICROS_SET | ETF_NANOS_SET);
            char buffer[128];
            const auto time_len
                = ftime_fmt(buffer, sizeof(buffer), fmt, adjusted_tm.value());
            this->lss_time_column_size = time_len;
            if (this->tss_view->is_selectable()
                && this->tss_view->get_selection() == row)
            {
                buffer[this->lss_time_column_size] = ' ';
                buffer[this->lss_time_column_size + 1] = ' ';
                this->lss_time_column_size += 2;
            } else {
                constexpr char block[] = "\u258c ";

                strcpy(&buffer[this->lss_time_column_size], block);
                this->lss_time_column_size += sizeof(block) - 1;
            }
            if (time_attr->sa_range.lr_start != 0) {
                buffer[this->lss_time_column_size] = ' ';
                this->lss_time_column_size += 1;
                this->lss_time_column_padding = 1;
            } else {
                this->lss_time_column_padding = 0;
            }
            // the separator is two columns wide whether it was drawn as the
            // pair of spaces or as the block, even though the two differ in
            // byte length.
            this->lss_time_column_width
                = time_len + 2 + this->lss_time_column_padding;
            value_out.insert(1, buffer, this->lss_time_column_size);
            this->lss_token_al.al_attrs.emplace_back(time_attr->sa_range,
                                                     SA_REPLACED.value());
        }
        if (format->lf_level_hideable) {
            auto level_attr
                = find_string_attr(this->lss_token_al.al_attrs, &L_LEVEL);
            if (level_attr != this->lss_token_al.al_attrs.end()) {
                this->lss_token_al.al_attrs.emplace_back(level_attr->sa_range,
                                                         SA_REPLACED.value());
            }
        }
    } else if (this->lss_line_context < line_context_t::none) {
        size_t file_offset_end;
        std::string name;
        if (this->lss_line_context == line_context_t::filename) {
            file_offset_end = this->lss_filename_width;
            name = fmt::to_string(this->lss_token_file->get_filename());
            if (file_offset_end < name.size()) {
                file_offset_end = name.size();
                this->lss_filename_width = name.size();
            }
        } else {
            file_offset_end = this->lss_basename_width;
            name = fmt::to_string(this->lss_token_file->get_unique_path());
            if (file_offset_end < name.size()) {
                file_offset_end = name.size();
                this->lss_basename_width = name.size();
            }
        }
        value_out.insert(0, file_offset_end - name.size(), ' ');
        value_out.insert(0, name);
    }

    if (this->tas_display_time_offset) {
        auto row_vl = vis_line_t(row);
        auto relstr = this->get_time_offset_for_line(tc, row_vl);
        value_out = fmt::format(FMT_STRING("{: >12}|{}"), relstr, value_out);
    }

    this->lss_in_value_for_line = false;

    return retval;
}

void
logfile_sub_source::text_attrs_for_line(textview_curses& lv,
                                        int row,
                                        string_attrs_t& value_out)
{
    if (this->lss_indexing_in_progress) {
        return;
    }

    auto& vc = view_colors::singleton();
    logline* next_line = nullptr;
    line_range lr;
    int time_offset_end = 0;
    text_attrs attrs;
    auto* format = this->lss_token_file->get_format_ptr();

    if ((row + 1) < (int) this->lss_filtered_index.size()) {
        next_line = this->find_line(this->at(vis_line_t(row + 1)));
    }

    if (next_line != nullptr
        && (day_num(next_line->get_time<std::chrono::seconds>().count())
            > day_num(this->lss_token_line->get_time<std::chrono::seconds>()
                          .count())))
    {
        attrs |= text_attrs::style::underline;
    }

    const auto& line_values = this->lss_token_values;

    lr.lr_start = 0;
    lr.lr_end = -1;
    this->lss_token_al.al_attrs.emplace_back(
        lr, SA_LEVEL.value(this->lss_token_line->get_msg_level()));

    lr.lr_start = time_offset_end;
    lr.lr_end = -1;

    if (!attrs.empty()) {
        this->lss_token_al.al_attrs.emplace_back(lr, VC_STYLE.value(attrs));
    }

    if (this->lss_token_line->get_msg_level() == log_level_t::LEVEL_INVALID) {
        this->lss_token_al.al_attrs.emplace_back(
            line_range{0, -1}, VC_ROLE.value(role_t::VCR_INVALID_MSG));
    }

    const auto token_sub_line
        = (int) this->lss_token_file->sub_line_index(this->lss_token_line);
    for (const auto& line_value : line_values.lvv_values) {
        if ((!(this->lss_token_flags & RF_FULL)
             && line_value.lv_sub_offset != token_sub_line)
            || !line_value.lv_origin.is_valid())
        {
            continue;
        }

        if (line_value.lv_meta.is_hidden()) {
            this->lss_token_al.al_attrs.emplace_back(
                line_value.lv_origin, SA_HIDDEN.value(ui_icon_t::hidden));
        } else if (line_value.lv_meta.lvm_kind == value_kind_t::VALUE_STRUCT
                   && !line_value.lv_origin.empty())
        {
            this->lss_token_al.al_attrs.emplace_back(line_value.lv_origin,
                                                     SA_STRUCT.value());
        }

        if (!line_value.lv_meta.lvm_identifier
            || !line_value.lv_origin.is_valid())
        {
            continue;
        }

        if (line_value.lv_highlighted) {
            continue;
        }

        this->lss_token_al.al_attrs.emplace_back(
            line_value.lv_origin, VC_ROLE.value(role_t::VCR_IDENTIFIER));
    }

    // Apply shifts right-to-left so positions remain valid.
    std::stable_sort(
        this->lss_token_shifts.begin(),
        this->lss_token_shifts.end(),
        [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& shift : this->lss_token_shifts) {
        shift_string_attrs(
            this->lss_token_al.al_attrs, shift.first + 1, shift.second);
    }

    shift_string_attrs(this->lss_token_al.al_attrs, 0, 1);

    lr.lr_start = 0;
    lr.lr_end = 1;
    {
        auto& bm = lv.get_bookmarks();
        bool is_first_for_file = this->is_file_start(vis_line_t(row));
        bool is_last_for_file = this->is_file_start(vis_line_t(row + 1));
        auto graph = NCACS_VLINE;
        if (is_first_for_file) {
            if (is_last_for_file) {
                graph = NCACS_BULLET;
            } else {
                graph = NCACS_ULCORNER;
            }
        } else if (is_last_for_file) {
            graph = NCACS_LLCORNER;
        }
        this->lss_token_al.al_attrs.emplace_back(lr, VC_GRAPHIC.value(graph));

        if (!(this->lss_token_flags & RF_FULL) && !this->lss_default_display) {
            const auto& bv_search = bm[&textview_curses::BM_SEARCH];

            if (bv_search.bv_tree.exists(vis_line_t(row))) {
                lr.lr_start = 0;
                lr.lr_end = 1;
                this->lss_token_al.al_attrs.emplace_back(
                    lr, VC_STYLE.value(text_attrs::with_reverse()));
            }
        }
    }

    // The color for a file comes from the name shown for it, so it does not
    // depend on where the file is.  Until the unique path is worked out, the
    // file name is what it would be if no other open file had the same name.
    const auto file_ident = this->lss_token_file->get_unique_path().empty()
        ? this->lss_token_file->get_filename().filename()
        : this->lss_token_file->get_unique_path();
    this->lss_token_al.al_attrs.emplace_back(
        lr, VC_STYLE.value(vc.attrs_for_ident(file_ident)));

    if (this->lss_line_context < line_context_t::none) {
        size_t file_offset_end
            = (this->lss_line_context == line_context_t::filename)
            ? this->lss_filename_width
            : this->lss_basename_width;

        shift_string_attrs(this->lss_token_al.al_attrs, 0, file_offset_end);

        lr.lr_start = 0;
        lr.lr_end = file_offset_end + 1;
        this->lss_token_al.al_attrs.emplace_back(
            lr, VC_STYLE.value(vc.attrs_for_ident(file_ident)));
    } else if (this->lss_time_column_size > 0) {
        shift_string_attrs(
            this->lss_token_al.al_attrs, 1, this->lss_time_column_size);

        ui_icon_t icon;
        switch (this->lss_token_line->get_msg_level()) {
            case LEVEL_TRACE:
                icon = ui_icon_t::log_level_trace;
                break;
            case LEVEL_DEBUG:
            case LEVEL_DEBUG2:
            case LEVEL_DEBUG3:
            case LEVEL_DEBUG4:
            case LEVEL_DEBUG5:
                icon = ui_icon_t::log_level_debug;
                break;
            case LEVEL_INFO:
                icon = ui_icon_t::log_level_info;
                break;
            case LEVEL_STATS:
                icon = ui_icon_t::log_level_stats;
                break;
            case LEVEL_NOTICE:
                icon = ui_icon_t::log_level_notice;
                break;
            case LEVEL_WARNING:
                icon = ui_icon_t::log_level_warning;
                break;
            case LEVEL_ERROR:
                icon = ui_icon_t::log_level_error;
                break;
            case LEVEL_CRITICAL:
                icon = ui_icon_t::log_level_critical;
                break;
            case LEVEL_FATAL:
                icon = ui_icon_t::log_level_fatal;
                break;
            default:
                icon = ui_icon_t::hidden;
                break;
        }
        auto extra_space_size = this->lss_time_column_padding;
        lr.lr_start = 1 + this->lss_time_column_size - 1 - extra_space_size;
        lr.lr_end = 1 + this->lss_time_column_size - extra_space_size;
        this->lss_token_al.al_attrs.emplace_back(lr, VC_ICON.value(icon));
        if (this->tss_view->is_selectable()
            && this->tss_view->get_selection() != row)
        {
            lr.lr_start = 1;
            lr.lr_end = 1 + this->lss_time_column_size - 2 - extra_space_size;
            this->lss_token_al.al_attrs.emplace_back(
                lr, VC_ROLE.value(role_t::VCR_TIME_COLUMN));
            if (this->lss_token_line->is_time_skewed()) {
                this->lss_token_al.al_attrs.emplace_back(
                    lr, VC_ROLE.value(role_t::VCR_SKEWED_TIME));
            }
            lr.lr_start = 1 + this->lss_time_column_size - 2 - extra_space_size;
            lr.lr_end = 1 + this->lss_time_column_size - 1 - extra_space_size;
            this->lss_token_al.al_attrs.emplace_back(
                lr, VC_ROLE.value(role_t::VCR_TIME_COLUMN_TO_TEXT));
        }
    }

    if (this->tas_display_time_offset) {
        time_offset_end = 13;
        lr.lr_start = 0;
        lr.lr_end = time_offset_end;

        shift_string_attrs(this->lss_token_al.al_attrs, 0, time_offset_end);

        this->lss_token_al.al_attrs.emplace_back(
            lr, VC_ROLE.value(role_t::VCR_OFFSET_TIME));
        this->lss_token_al.al_attrs.emplace_back(line_range(12, 13),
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
            this->lss_token_al.al_attrs.emplace_back(line_range(12, 13),
                                                     VC_ROLE.value(bar_role));
        }
    }

    lr.lr_start = 0;
    lr.lr_end = -1;
    this->lss_token_al.al_attrs.emplace_back(
        lr, L_FILE.value(this->lss_token_file));
    this->lss_token_al.al_attrs.emplace_back(
        lr, SA_FORMAT.value(format->get_name()));

    {
        auto line_meta_context = this->get_bookmark_metadata_context(
            vis_line_t(row + 1), bookmark_metadata::categories::partition);
        if (line_meta_context.bmc_current_metadata) {
            lr.lr_start = 0;
            lr.lr_end = -1;
            this->lss_token_al.al_attrs.emplace_back(
                lr,
                L_PARTITION.value(
                    line_meta_context.bmc_current_metadata.value()));
        }

        auto line_meta_opt = this->find_bookmark_metadata(vis_line_t(row));

        if (line_meta_opt) {
            lr.lr_start = 0;
            lr.lr_end = -1;
            this->lss_token_al.al_attrs.emplace_back(
                lr, L_META.value(line_meta_opt.value()));
        }
    }

    if (this->lss_time_column_size == 0) {
        if (this->lss_token_file->is_time_adjusted()) {
            auto time_range = find_string_attr_range(
                this->lss_token_al.al_attrs, &L_TIMESTAMP);

            if (time_range.lr_end != -1) {
                this->lss_token_al.al_attrs.emplace_back(
                    time_range, VC_ROLE.value(role_t::VCR_ADJUSTED_TIME));
            }
        } else if (this->lss_token_line->is_time_skewed()) {
            auto time_range = find_string_attr_range(
                this->lss_token_al.al_attrs, &L_TIMESTAMP);

            if (time_range.lr_end != -1) {
                this->lss_token_al.al_attrs.emplace_back(
                    time_range, VC_ROLE.value(role_t::VCR_SKEWED_TIME));
            }
        }
    }

    if (this->tss_preview_min_log_level
        && this->lss_token_line->get_msg_level()
            < this->tss_preview_min_log_level)
    {
        auto color = styling::color_unit::from_palette(
            lnav::enums::to_underlying(ansi_color::red));
        this->lss_token_al.al_attrs.emplace_back(line_range{0, 1},
                                                 VC_BACKGROUND.value(color));
    }
    if (this->ttt_preview_min_time
        && this->lss_token_line->get_time() < this->ttt_preview_min_time)
    {
        auto color = styling::color_unit::from_palette(
            lnav::enums::to_underlying(ansi_color::red));
        this->lss_token_al.al_attrs.emplace_back(line_range{0, 1},
                                                 VC_BACKGROUND.value(color));
    }
    if (this->ttt_preview_max_time
        && this->ttt_preview_max_time < this->lss_token_line->get_time())
    {
        auto color = styling::color_unit::from_palette(
            lnav::enums::to_underlying(ansi_color::red));
        this->lss_token_al.al_attrs.emplace_back(line_range{0, 1},
                                                 VC_BACKGROUND.value(color));
    }
    if (!this->lss_token_line->is_continued()) {
        if (this->lss_preview_filter_stmt != nullptr) {
            auto color = styling::color_unit::EMPTY;
            auto eval_res
                = this->eval_sql_filter(this->lss_preview_filter_stmt.in(),
                                        this->lss_token_file_data,
                                        this->lss_token_line);
            if (eval_res.isErr()) {
                color = palette_color{
                    lnav::enums::to_underlying(ansi_color::yellow)};
                this->lss_token_al.al_attrs.emplace_back(
                    line_range{0, -1},
                    SA_ERROR.value(
                        eval_res.unwrapErr().to_attr_line().get_string()));
            } else {
                auto matched = eval_res.unwrap();

                if (matched) {
                    color = palette_color{
                        lnav::enums::to_underlying(ansi_color::green)};
                } else {
                    color = palette_color{
                        lnav::enums::to_underlying(ansi_color::red)};
                    this->lss_token_al.al_attrs.emplace_back(
                        line_range{0, 1},
                        VC_STYLE.value(text_attrs::with_blink()));
                }
            }
            this->lss_token_al.al_attrs.emplace_back(
                line_range{0, 1}, VC_BACKGROUND.value(color));
        }

        auto sql_filter_opt = this->get_sql_filter();
        if (sql_filter_opt) {
            auto* sf = (sql_filter*) sql_filter_opt.value().get();
            auto eval_res = this->eval_sql_filter(sf->sf_filter_stmt.in(),
                                                  this->lss_token_file_data,
                                                  this->lss_token_line);
            if (eval_res.isErr()) {
                auto msg = fmt::format(
                    FMT_STRING(
                        "filter expression evaluation failed with -- {}"),
                    eval_res.unwrapErr().to_attr_line().get_string());
                auto cu = styling::color_unit::from_palette(palette_color{
                    lnav::enums::to_underlying(ansi_color::yellow)});
                this->lss_token_al.al_attrs.emplace_back(line_range{0, -1},
                                                         SA_ERROR.value(msg));
                this->lss_token_al.al_attrs.emplace_back(
                    line_range{0, 1}, VC_BACKGROUND.value(cu));
            }
        }
    }

    if ((this->tss_context_before > 0 || this->tss_context_after > 0)
        && this->tss_apply_filters)
    {
        uint32_t ctx_filter_in_mask, ctx_filter_out_mask;
        this->get_filters().get_enabled_mask(ctx_filter_in_mask,
                                             ctx_filter_out_mask);
        uint64_t line_number;
        auto cl = this->at(vis_line_t(row));
        auto ld = this->find_data(cl, line_number);
        auto line_iter = (*ld)->get_file_ptr()->begin() + line_number;
        if (!this->check_filters(ld,
                                 line_iter,
                                 line_number,
                                 ctx_filter_in_mask,
                                 ctx_filter_out_mask,
                                 this->is_msg_marked(ld, line_iter)))
        {
            this->lss_token_al.al_attrs.emplace_back(
                line_range{0, -1}, VC_ROLE.value(role_t::VCR_CONTEXT_LINE));
        }
    }

    value_out = std::move(this->lss_token_al.al_attrs);
}

void
logfile_sub_source::text_horiz_columns(textview_curses& tc,
                                       vis_line_t start_row,
                                       vis_line_t end_row,
                                       std::set<int>& columns_out)
{
    if (this->lss_indexing_in_progress) {
        return;
    }

    auto count = vis_line_t((int) this->text_line_count());
    auto begin = std::max(0_vl, start_row);
    auto last = std::min(count, end_row);
    if (last <= begin) {
        return;
    }
    auto win = this->window_at(begin, last);
    std::map<intern_string_t, int> field2left;
    std::optional<int> ts_left_opt;
    std::optional<int> level_left_opt;
    std::optional<int> body_left_opt;
    // a rendered row is "[marker][time column][message]" and the horizontal
    // offset counts from the marker, so every column below is shifted by the
    // part that precedes the message.  note that the filename/basename
    // prefixes are not accounted for here.
    const auto row_indent = 1
        + ((this->lss_line_context == line_context_t::time_column)
               ? (int) this->lss_time_column_width
               : 0);
    for (const auto& msg : *win) {
        const auto& values = msg.get_values();
        auto line_sf = values.lvv_sbr.to_string_fragment();
        // the buffer holds the entire message, so anything at or past the
        // first line feed is on a continuation row.  those rows are free-form
        // text with no columns to snap to and none of the adjustments below
        // apply to them, so they are skipped.
        const auto first_row_end
            = line_sf.find('\n').value_or(line_sf.length());
        std::optional<line_range> ts_range;
        std::optional<line_range> level_range;
        for (const auto& sa : msg.get_attrs()) {
            if (sa.sa_type != &L_TIMESTAMP && sa.sa_type != &L_LEVEL) {
                continue;
            }
            if (!sa.sa_range.is_valid()) {
                continue;
            }
            if (sa.sa_range.lr_start >= first_row_end) {
                continue;
            }
            if (this->lss_line_context == line_context_t::time_column) {
                if (sa.sa_type == &L_TIMESTAMP) {
                    ts_range = sa.sa_range;
                } else {
                    level_range = sa.sa_range;
                }
            } else {
                auto sa_left
                    = (int) line_sf.byte_to_column_index(sa.sa_range.lr_start)
                    + row_indent;
                if (sa.sa_type == &L_TIMESTAMP) {
                    if (!ts_left_opt || sa_left < ts_left_opt.value()) {
                        ts_left_opt = sa_left;
                    }
                } else {
                    if (!level_left_opt || sa_left < level_left_opt.value()) {
                        level_left_opt = sa_left;
                    }
                }
            }
        }
        for (const auto& sa : msg.get_attrs()) {
            if (sa.sa_type != &SA_BODY) {
                continue;
            }
            if (!sa.sa_range.is_valid()) {
                continue;
            }
            if (sa.sa_range.lr_start >= first_row_end) {
                continue;
            }
            auto curr_range = sa.sa_range;
            if (ts_range && ts_range.value() < sa.sa_range) {
                curr_range.lr_start -= ts_range->length();
            }
            if (level_range && level_range.value() < sa.sa_range) {
                curr_range.lr_start -= level_range->length();
            }
            auto body_left
                = (int) line_sf.byte_to_column_index(curr_range.lr_start)
                + row_indent;
            if (!body_left_opt || body_left < body_left_opt.value()) {
                body_left_opt = body_left;
            }
        }
        for (const auto& lv : values.lvv_values) {
            if (!lv.lv_origin.is_valid() || lv.lv_origin.lr_start < 0) {
                continue;
            }
            if (lv.lv_meta.lvm_column.is<logline_value_meta::internal_column>())
            {
                continue;
            }
            if (lv.lv_origin.lr_start >= first_row_end) {
                continue;
            }
            auto curr_range = lv.lv_origin;
            if (ts_range && ts_range.value() < lv.lv_origin) {
                curr_range.lr_start -= ts_range->length();
            }
            if (level_range && level_range.value() < lv.lv_origin) {
                curr_range.lr_start -= level_range->length();
            }

            auto left_for_value
                = (int) line_sf.byte_to_column_index(curr_range.lr_start)
                + row_indent;
            auto iter = field2left.find(lv.lv_meta.lvm_name);
            if (iter == field2left.end()) {
                field2left.emplace(lv.lv_meta.lvm_name, left_for_value);
            } else if (left_for_value < iter->second) {
                iter->second = left_for_value;
            }
        }
    }

    for (const auto& [name, left] : field2left) {
        columns_out.insert(left);
    }
    if (body_left_opt) {
        columns_out.insert(body_left_opt.value());
    }
    if (ts_left_opt) {
        columns_out.insert(ts_left_opt.value());
    }
    if (level_left_opt) {
        columns_out.insert(level_left_opt.value());
    }
}

struct logline_cmp {
    explicit logline_cmp(logfile_sub_source& lc) : llss_controller(lc) {}

    bool operator()(const logfile_sub_source::indexed_content& lhs,
                    const logfile_sub_source::indexed_content& rhs) const
    {
        const auto* ll_lhs = this->llss_controller.find_line(lhs.value());
        const auto* ll_rhs = this->llss_controller.find_line(rhs.value());

        return (*ll_lhs) < (*ll_rhs);
    }

    bool operator()(const logfile_sub_source::indexed_content& lhs,
                    const std::chrono::microseconds& rhs) const
    {
        const auto* ll_lhs = this->llss_controller.find_line(lhs.value());

        return *ll_lhs < rhs;
    }

    logfile_sub_source& llss_controller;
};

lnav::progress_result_t
logfile_sub_source::tick_scan_progress(
    index_pass_t pass,
    const std::vector<logfile*>& work,
    std::vector<index_progress_report>& in_flight) const
{
    file_off_t off = 0;
    file_ssize_t total = 0;

    in_flight.clear();
    for (const auto* lf : work) {
        const auto& prog = lf->indexing_progress();
        // Read each field once.  The scan publishes the offset and the total
        // as two separate stores, so the pair seen here can be a fresh offset
        // next to a stale total; the sum is clamped because running past the
        // denominator would trip the require() in
        // foreground_progress::update().
        const auto file_total = prog.ip_total.load(std::memory_order_relaxed);
        const auto file_off = prog.ip_offset.load(std::memory_order_relaxed);

        // What was indexed before the pass counts as done, so a pass over
        // files that have not grown adds up to nothing left to load.
        off += std::min(
            std::max(file_off, prog.ip_start.load(std::memory_order_relaxed)),
            file_total);
        total += file_total;
        if (file_off > 0 && !prog.ip_done.load(std::memory_order_relaxed)) {
            // A total of zero is a file that cannot say how big it is.  The
            // row still gets the offset, so it can show the bytes read so far
            // beside a "working" icon instead of a bar drawn against a
            // denominator that does not exist.
            in_flight.emplace_back(index_progress_report{
                lf->get_serial(), file_off, file_total, file_total > 0});
        }
    }

    if (!this->lss_scan_progress) {
        return lnav::progress_result_t::ok;
    }

    return this->lss_scan_progress(pass, off, total, in_flight);
}

logfile_sub_source::prescan_map
logfile_sub_source::prescan_files(const std::vector<size_t>& file_order,
                                  std::optional<ui_clock::time_point> deadline)
{
    prescan_map retval;

    if (this->tss_view == nullptr || this->tss_view->is_paused()) {
        return retval;
    }

    // Until the scan is done, a file that has been read to the end is left
    // out of the fan-out entirely.  A pass costs as long as its slowest
    // file, so carrying the finished files along makes every pass pay the
    // straggler tail again for work that is already done.  It does mean a
    // file that grows during startup is not picked up until the scan
    // completes -- rebuild_index() is what re-stats a file, so skipping it
    // leaves lf_stat behind -- which is the trade startup is willing to
    // make.
    std::vector<logfile*> work;
    for (const auto file_index : file_order) {
        auto* ld = this->lss_files[file_index].get();
        auto* lf = ld->get_file_ptr();

        if (lf == nullptr) {
            continue;
        }
        if (this->lss_merge_deferred && lf->is_fully_indexed()) {
            auto& res = retval[lf];
            res.psr_timestamp_flags = lf->get_format_ptr()->lf_timestamp_flags;
            continue;
        }
        work.emplace_back(lf);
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
    // Not vector<bool>: it packs bits, so workers writing different indices
    // would be writing the same word.
    std::vector<char> ok(work.size(), 0);

    for (size_t lpc = 0; lpc < work.size(); lpc++) {
        work[lpc]->begin_indexing_progress();
    }

    auto curr_opid = lnav_current_opid();

    bool ticked = false;
    lnav::parallel_for_each(
        work.size(),
        width,
        [&](size_t index) {
            auto op = lnav_opid_guard::resume(curr_opid);
            auto* lf = work[index];
            auto& res = results[index];

            // Read before the scan, because that is where the loop reads it.
            res.psr_timestamp_flags = lf->get_format_ptr()->lf_timestamp_flags;
            try {
                res.psr_result = lf->rebuild_index(deadline);
            } catch (...) {
                // Carry the failure back to the loop instead of letting the
                // fan-out drop it, which would leave the file to be scanned a
                // second time just to reach the same throw.
                res.psr_exception = std::current_exception();
            }
            ok[index] = 1;
            lf->finish_indexing_progress();
        },
        [&]() {
            ticked = true;
            if (this->tick_scan_progress(index_pass_t::indexing, work, in_flight)
                == lnav::progress_result_t::interrupt)
            {
                for (auto* lf : work) {
                    lf->abort_indexing();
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
        // it -- and any progress that is not finished turns the cylon on.  The serial observer clears the field when a file is
        // done; this is the equivalent for a pass.
        if (this->lss_scan_progress) {
            this->lss_scan_progress(index_pass_t::indexing, 0, 0, {});
        }
    }

    for (size_t lpc = 0; lpc < work.size(); lpc++) {
        // A worker that did not make it to the end of the body leaves no
        // entry, so the loop scans that file itself.
        if (ok[lpc]) {
            retval[work[lpc]] = results[lpc];
        }
    }

    return retval;
}

struct sort_input {
    logfile_sub_source::logfile_data* si_file_data;
    logfile* si_file_ptr;
    /**
     * The file's lines in time order, or nullptr when the index is already in
     * time order.  The merge works in positions of this order.
     */
    const uint32_t* si_order;

    sort_input(logfile_sub_source::logfile_data* file_data, logfile* file_ptr)
        : si_file_data(file_data), si_file_ptr(file_ptr),
          si_order(file_ptr->get_time_order().empty()
                       ? nullptr
                       : file_ptr->get_time_order().data())
    {
    }

    size_t next_pos() const { return this->si_file_data->ld_lines_indexed; }

    size_t end_pos() const { return this->si_file_ptr->size(); }

    const logline& next() const
    {
        const auto pos = this->next_pos();

        return *(this->si_file_ptr->begin()
                 + (this->si_order == nullptr ? pos : this->si_order[pos]));
    }

    /**
     * Lines with the same time are ordered by file, so the lines that share a
     * timestamp come in the same order of files every time.  That keeps the
     * metric rows that are folded together in the same order, with the same
     * lead, on every line.  Within a file, the order is the file's own.
     */
    bool sorts_before(const sort_input& other) const
    {
        const auto lhs_time = this->next().get_time<>();
        const auto rhs_time = other.next().get_time<>();

        if (lhs_time != rhs_time) {
            return lhs_time < rhs_time;
        }
        return this->si_file_data->ld_file_index
            < other.si_file_data->ld_file_index;
    }

    /**
     * Find the end of the run of lines that sort before the next line of the
     * other input.  The search is bounded below by the next unmerged line
     * since the lines before it are already in the index and a whole-file
     * search could otherwise land behind it.
     */
    size_t find_run_end(const sort_input& other) const
    {
        const auto begin = this->si_file_ptr->begin();
        const auto limit_time = other.next().get_time<>();
        // The lines at the limit's time come first if this file does.
        const auto take_ties = this->si_file_data->ld_file_index
            < other.si_file_data->ld_file_index;
        size_t retval;

        // Galloping rather than bisecting: the more the files overlap, the
        // shorter each run is and the more often this is called, so the cost
        // should scale with the length of the run and not with what is left
        // of the file.
        if (this->si_order == nullptr) {
            auto iter = lnav::gallop_lower_bound(
                begin + this->next_pos(), this->si_file_ptr->end(), limit_time);
            while (take_ties && iter != this->si_file_ptr->end()
                   && iter->get_time<>() == limit_time)
            {
                ++iter;
            }
            retval = std::distance(begin, iter);
        } else {
            const auto* order_end = this->si_order + this->end_pos();
            const auto* iter = lnav::gallop_lower_bound(
                this->si_order + this->next_pos(),
                order_end,
                limit_time,
                [begin](uint32_t index, std::chrono::microseconds rhs) {
                    return begin[index] < rhs;
                });
            while (take_ties && iter != order_end
                   && begin[*iter].get_time<>() == limit_time)
            {
                ++iter;
            }
            retval = std::distance(this->si_order, iter);
        }
        if (retval == this->next_pos()) {
            // Consume a single line to guarantee that the merge makes
            // progress.
            retval += 1;
        }
        return retval;
    }

    bool operator<(const sort_input& other) const
    {
        return other.sorts_before(*this);
    }
};

logfile_sub_source::rebuild_result
logfile_sub_source::rebuild_index(std::optional<ui_clock::time_point> deadline)
{
    if (this->tss_view == nullptr) {
        return {};
    }

    this->lss_filtered_count_before_indexing = this->get_filtered_count();
    this->lss_indexing_in_progress = true;
    auto fin
        = lnav::finally([this]() { this->lss_indexing_in_progress = false; });

    iterator iter;
    size_t total_lines = 0;
    size_t est_remaining_lines = 0;
    int file_count = 0;
    rebuild_result retval;
    retval.rr_removed_files = std::exchange(this->lss_removed_files, 0);
    auto force = std::exchange(this->lss_force_rebuild, false);
    std::optional<std::chrono::microseconds> lowest_us = std::nullopt;
    auto search_start = 0_vl;

    if (force) {
        log_debug("forced to full rebuild");
        retval.rr_change = rebuild_change::full_rebuild;
        this->tss_level_filtered_count = 0;
        this->lss_index.clear();
    }

    std::vector<size_t> file_order(this->lss_files.size());

    for (size_t lpc = 0; lpc < file_order.size(); lpc++) {
        file_order[lpc] = lpc;
    }
    std::stable_sort(
        file_order.begin(),
        file_order.end(),
        [this](const auto& left, const auto& right) {
            const auto& left_ld = this->lss_files[left];
            const auto& right_ld = this->lss_files[right];

            if (left_ld->get_file_ptr() == nullptr) {
                return true;
            }
            if (right_ld->get_file_ptr() == nullptr) {
                return false;
            }

            // Group metrics_log files together so the
            // index-build dedup and render-side sibling
            // walk don't get interrupted by a regular
            // log message that happens to share a
            // timestamp with a metric row.
            const auto left_metric
                = left_ld->get_file_ptr()->get_format_ptr()->lf_is_metric;
            const auto right_metric
                = right_ld->get_file_ptr()->get_format_ptr()->lf_is_metric;
            if (left_metric != right_metric) {
                return left_metric;
            }

            return left_ld->get_file_ptr()->back()
                < right_ld->get_file_ptr()->back();
        });

    // Index the files up front and in parallel; the loop below then works
    // through the results in file_order, exactly as it always has.
    const auto prescan = this->prescan_files(file_order, deadline);

    auto needs_more_indexing = false;

    this->lss_all_timestamp_flags = 0;
    for (const auto file_index : file_order) {
        auto& ld = *(this->lss_files[file_index]);
        auto* lf = ld.get_file_ptr();

        if (lf == nullptr) {
            if (ld.ld_lines_indexed > 0) {
                log_debug("%zu: file closed, doing full rebuild",
                          ld.ld_file_index);
                force = true;
                retval.rr_change = rebuild_change::full_rebuild;
            }
        } else {
            const auto pre_iter = prescan.find(lf);

            this->lss_all_timestamp_flags |= pre_iter == prescan.end()
                ? lf->get_format_ptr()->lf_timestamp_flags
                : pre_iter->second.psr_timestamp_flags;

            if (!lf->is_fully_indexed()) {
                needs_more_indexing = true;
            }

            if (!this->tss_view->is_paused()) {
                if (pre_iter != prescan.end()
                    && pre_iter->second.psr_exception != nullptr)
                {
                    std::rethrow_exception(pre_iter->second.psr_exception);
                }

                // A worker that threw before finishing leaves no entry
                // behind, so this file has not been scanned yet.
                auto log_rebuild_res = pre_iter == prescan.end()
                    ? lf->rebuild_index(deadline)
                    : pre_iter->second.psr_result;

                if (log_rebuild_res.rr_format_changed) {
                    retval.rr_format_changes += 1;
                }
                if (!log_rebuild_res.rr_valid) {
                    retval.rr_invalidated_files += 1;
                }
                if (log_rebuild_res.rr_valid && ld.ld_lines_indexed < lf->size()
                    && log_rebuild_res.rr_change == logfile::index_change::none)
                {
                    // This is a bit awkward... if the logfile indexing was
                    // complete before being added to us, we need to adjust
                    // the rebuild result to make it look like new lines
                    // were added.
                    log_rebuild_res.rr_change = logfile::index_change::append;
                }
                // Invalid files also require the merged index to be rebuilt.
                const auto change = log_rebuild_res.rr_valid
                    ? log_rebuild_res.rr_change
                    : logfile::index_change::reorder;
                switch (change) {
                    case logfile::index_change::none:
                        break;
                    case logfile::index_change::append:
                        if (retval.rr_change == rebuild_change::none) {
                            retval.rr_change = rebuild_change::append;
                        }
                        log_debug("new lines for %s:%zu",
                                  lf->get_filename_as_string().c_str(),
                                  lf->size());
                        if (!this->lss_index.empty()
                            && lf->size() > ld.ld_lines_indexed)
                        {
                            const auto& new_file_line
                                = lf->earliest_line_from(ld.ld_lines_indexed);
                            auto cl = this->lss_index.back().value();
                            auto* last_indexed_line = this->find_line(cl);

                            // If there are new lines that are older than what
                            // we have in the index, we need to resort.
                            if (last_indexed_line == nullptr
                                || new_file_line
                                    < last_indexed_line->get_timeval())
                            {
                                log_debug(
                                    "%s:%ld: found older lines, full "
                                    "rebuild: %p  %lld < %lld",
                                    lf->get_filename().c_str(),
                                    ld.ld_lines_indexed,
                                    last_indexed_line,
                                    new_file_line.get_time<>().count(),
                                    last_indexed_line == nullptr
                                        ? (uint64_t) -1
                                        : last_indexed_line->get_time<>()
                                              .count());
                                if (retval.rr_change
                                    <= rebuild_change::partial_rebuild)
                                {
                                    retval.rr_change
                                        = rebuild_change::partial_rebuild;
                                    if (!lowest_us
                                        || new_file_line.get_time()
                                            < lowest_us.value())
                                    {
                                        lowest_us = new_file_line.get_time();
                                    }
                                } else {
                                    log_debug(
                                        "already doing full rebuild, forcing");
                                    force = true;
                                }
                            }
                        }
                        break;
                    case logfile::index_change::reorder:
                        log_debug("%s: log file has a new order, full rebuild",
                                  lf->get_filename().c_str());
                        retval.rr_change = rebuild_change::full_rebuild;
                        force = true;
                        break;
                }
            }
            file_count += 1;
            total_lines += lf->size();

            est_remaining_lines += lf->estimated_remaining_lines();
        }
    }

    if (this->lss_merge_deferred || needs_more_indexing) {
        // The files have been indexed, but merging them waits until they
        // have all been found.
        this->lss_force_rebuild = this->lss_force_rebuild || force;
        log_debug(
            "merge deferred (files=%d; lines=%zu)", file_count, total_lines);
        retval.rr_change = rebuild_change::none;
        retval.rr_merge_complete = false;
        this->lss_merge_complete = false;
        return retval;
    }
    if (this->lss_index.reserve(total_lines + est_remaining_lines)) {
        // The index array was reallocated, just do a full rebuild since it's
        // been cleared out.
        log_debug("expanding index capacity %zu", this->lss_index.ba_capacity);
        force = true;
        retval.rr_change = rebuild_change::full_rebuild;
        this->tss_level_filtered_count = 0;
    }

    auto& vis_bm = this->tss_view->get_bookmarks();

    if (force) {
        for (iter = this->lss_files.begin(); iter != this->lss_files.end();
             iter++)
        {
            (*iter)->ld_lines_indexed = 0;
        }

        this->lss_index.clear();
        this->lss_filtered_index.clear();
        this->lss_metric_folds.clear();
        this->tss_level_filtered_count = 0;
        this->lss_longest_line = 0;
        this->lss_basename_width = 0;
        this->lss_filename_width = 0;
        vis_bm[&textview_curses::BM_USER_EXPR].clear();
        if (this->lss_index_delegate) {
            this->lss_index_delegate->index_start(*this);
        }
    } else if (retval.rr_change == rebuild_change::partial_rebuild) {
        size_t remaining = 0;

        log_debug("partial rebuild with lowest time: %lld",
                  lowest_us.value().count());
        for (iter = this->lss_files.begin(); iter != this->lss_files.end();
             ++iter)
        {
            logfile_data& ld = *(*iter);
            auto* lf = ld.get_file_ptr();

            if (lf == nullptr) {
                continue;
            }

            ld.ld_lines_indexed = lf->time_order_lower_bound(lowest_us.value());
            log_debug("lowest line position %zu; size %zu; path=%s",
                      ld.ld_lines_indexed,
                      lf->size(),
                      lf->get_filename_as_string().c_str());
            remaining += lf->size() - ld.ld_lines_indexed;
        }

        auto* row_iter = std::lower_bound(this->lss_index.begin(),
                                          this->lss_index.end(),
                                          lowest_us.value(),
                                          logline_cmp(*this));
        this->lss_index.shrink_to(
            std::distance(this->lss_index.begin(), row_iter));
        log_debug("new index size %ld/%ld; remain %ld",
                  this->lss_index.ba_size,
                  this->lss_index.ba_capacity,
                  remaining);
        auto filt_row_iter = std::lower_bound(this->lss_filtered_index.begin(),
                                              this->lss_filtered_index.end(),
                                              lowest_us.value(),
                                              filtered_logline_cmp(*this));
        this->lss_filtered_index.resize(
            std::distance(this->lss_filtered_index.begin(), filt_row_iter));
        this->truncate_metric_folds(this->lss_filtered_index.size());
        search_start = vis_line_t(this->lss_filtered_index.size());

        // Drop any before-context entries that reference trimmed indices
        auto trimmed_index_size = this->lss_index.size();
        while (!this->lss_ctx_before_msgs.empty()
               && this->lss_ctx_before_msgs.back().cmr_start
                   >= trimmed_index_size)
        {
            this->lss_ctx_before_msgs.pop_back();
        }
        // Reset after-context state since the trimmed tail may have
        // been in an after-context sequence
        this->lss_ctx_after_msgs_remaining = 0;
        this->lss_ctx_in_after = false;

        if (this->lss_index_delegate) {
            this->lss_index_delegate->index_start(*this);
            for (const auto row_in_full_index : this->lss_filtered_index) {
                auto cl = this->lss_index[row_in_full_index].value();
                uint64_t line_number;
                auto ld_iter = this->find_data(cl, line_number);
                auto& ld = *ld_iter;
                auto line_iter = ld->get_file_ptr()->begin() + line_number;

                this->lss_index_delegate->index_line(
                    *this, ld->get_file_ptr(), line_iter);
            }
        }
    }

    if (this->lss_index.empty() && deadline
        && ui_clock::now() >= deadline.value())
    {
        log_info("ran out of time, skipping rebuild");
        // need to make sure we rebuild in case no new data comes in
        this->lss_force_rebuild = true;
        this->update_regions(this->lss_filtered_index.size());
        retval.rr_change = rebuild_change::append;
        retval.rr_merge_complete = false;
        this->lss_merge_complete = false;
        return retval;
    }
    // The rest of this call merges every file's new lines.
    this->lss_merge_complete = true;

    if (retval.rr_change != rebuild_change::none || force) {
        size_t index_size = 0, start_size = this->lss_index.size();

        // Metric files compose their LOG-view line at render time from
        // timestamp + ` name=value` pairs across every sibling metric
        // file that shares a timestamp.  Sum the worst-case per-file
        // widths so hscroll reserves enough room for a fully merged
        // metric row.
        constexpr size_t METRIC_TS_WIDTH = 26;  // 2026-04-14T10:00:00.000000
        constexpr size_t METRIC_MIN_COL_WIDTH = 10;
        size_t metric_total_width = 0;
        for (auto& ld : this->lss_files) {
            auto* lf = ld->get_file_ptr();

            if (lf == nullptr) {
                continue;
            }
            this->lss_longest_line = std::max(
                this->lss_longest_line, lf->get_longest_line_length() + 1);
            this->lss_basename_width
                = std::max(this->lss_basename_width,
                           lf->get_unique_path().native().size());
            this->lss_filename_width = std::max(
                this->lss_filename_width, lf->get_filename().native().size());

            if (lf->get_format_ptr()->lf_is_metric) {
                if (metric_total_width == 0) {
                    metric_total_width = METRIC_TS_WIDTH;
                }
                const auto* display
                    = lf->get_format_ptr()->get_metric_display();
                if (display != nullptr) {
                    for (const auto& mdd : *display) {
                        metric_total_width
                            += lf->metric_display_line_width(mdd);
                    }
                    continue;
                }
                if (!lf->get_format_ptr()->metrics_are_columns()) {
                    // Without a display list, the line stops at the
                    // window's edge, so it needs no room beyond it.
                    continue;
                }
                for (const auto& name : lf->get_metric_names()) {
                    const auto* stats = lf->stats_for_metric(name);
                    const auto width = std::max(
                        METRIC_MIN_COL_WIDTH,
                        stats != nullptr ? static_cast<size_t>(stats->lvs_width)
                                         : METRIC_MIN_COL_WIDTH);
                    // Layout: "  " + name + '=' + padded value.
                    metric_total_width += 3 + name.size() + width;
                }
            }
        }
        this->lss_longest_line
            = std::max(this->lss_longest_line, metric_total_width + 1);

        if (this->lss_index.empty()) {
            // The merge only consumes [ld_lines_indexed, end) of each file,
            // so the counters have to be at zero for it to see every line.
            // They are on a first build and after the force block above, this
            // covers any other way of arriving here with an empty index.
            for (auto& ld : this->lss_files) {
                ld->ld_lines_indexed = 0;
            }
        }

        // Every file is walked in time order, either through its lf_index
        // directly or through its time order, so a k-way merge builds the
        // index for N*log2(file_count) comparisons.
        std::vector<sort_input> sort_inputs;

        for (auto& ld : this->lss_files) {
            auto* lf = ld->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            index_size += lf->size();
            if (ld->ld_lines_indexed >= lf->size()) {
                // Nothing left to merge, and an input with no next() line
                // cannot be compared.
                continue;
            }
            sort_inputs.emplace_back(ld.get(), lf);
        }
        std::stable_sort(sort_inputs.begin(), sort_inputs.end());
        for (const auto& si : sort_inputs) {
            log_debug("sort_input: %s:%zu%s",
                      si.si_file_ptr->get_filename_as_string().c_str(),
                      si.si_file_data->ld_lines_indexed,
                      si.si_order == nullptr ? "" : " (time order)");
        }

        file_off_t index_off = 0;
        if (this->lss_sorting_observer) {
            this->lss_sorting_observer(*this, index_off, index_size);
        }

        // Appends the lines at merge positions [start, end) of a file.  The
        // caller picks index_of once per run, so a file whose lf_index is
        // already in time order does not pay for the lookup on every line.
        auto append_run = [this, &index_off, index_size](logfile_data& ld,
                                                         size_t start,
                                                         size_t end,
                                                         auto index_of) {
            auto* lf = ld.get_file_ptr();
            const auto lf_begin = lf->begin();
            const auto file_base = ld.ld_file_index * MAX_LINES_PER_FILE;

            for (auto pos = start; pos < end; ++pos) {
                const auto line_index = index_of(pos);
                const auto lf_iter = lf_begin + line_index;

                if (!lf_iter->is_ignored()) {
                    content_line_t con_line(file_base + line_index);

                    if (lf_iter->is_meta_marked()) {
                        auto start_iter = lf_iter;
                        while (start_iter->is_continued()) {
                            --start_iter;
                        }
                        int start_index = start_iter - lf_begin;
                        content_line_t start_con_line(file_base + start_index);

                        auto& line_meta
                            = lf->get_bookmark_metadata()[start_index];
                        if (line_meta.has(bookmark_metadata::categories::notes))
                        {
                            // A format's tag on a new line is a note
                            // clients haven't seen.
                            if (this->lss_user_marks[&textview_curses::BM_META]
                                    .insert_once(start_con_line)
                                    .second)
                            {
                                this->lss_notes_seq += 1;
                            }
                        }
                        if (line_meta.has(
                                bookmark_metadata::categories::partition))
                        {
                            this->lss_user_marks[&textview_curses::BM_PARTITION]
                                .insert_once(start_con_line);
                        }
                    }
                    this->lss_index.push_back(
                        indexed_content{con_line, lf_iter});
                }

                index_off += 1;
                if (index_off % (1024 * 1024) == 0
                    && this->lss_sorting_observer)
                {
                    this->lss_sorting_observer(*this, index_off, index_size);
                }
            }
        };

        log_trace("k-way merge");
        while (!sort_inputs.empty()) {
            auto& next_si = sort_inputs.back();
            auto* ld = next_si.si_file_data;
            const auto run_start = next_si.next_pos();
            const auto run_end = sort_inputs.size() == 1
                ? next_si.end_pos()
                : next_si.find_run_end(sort_inputs[sort_inputs.size() - 2]);

            if (next_si.si_order == nullptr) {
                append_run(
                    *ld, run_start, run_end, [](size_t pos) { return pos; });
            } else {
                const auto* order = next_si.si_order;
                append_run(*ld, run_start, run_end, [order](size_t pos) {
                    return static_cast<size_t>(order[pos]);
                });
            }
            ld->ld_lines_indexed = run_end;

            if (run_end == next_si.end_pos()) {
                log_debug(
                    "fully consumed %s",
                    next_si.si_file_ptr->get_filename_as_string().c_str());
                sort_inputs.pop_back();
            } else {
                for (auto si_iter = std::next(sort_inputs.rbegin());
                     si_iter != sort_inputs.rend();
                     ++si_iter)
                {
                    auto prev_si_iter = std::prev(si_iter);
                    if (prev_si_iter->sorts_before(*si_iter)) {
                        break;
                    }
                    std::swap(*si_iter, *prev_si_iter);
                }
            }
        }
        if (this->lss_sorting_observer) {
            this->lss_sorting_observer(*this, index_size, index_size);
        }

        for (iter = this->lss_files.begin(); iter != this->lss_files.end();
             ++iter)
        {
            auto* lf = (*iter)->get_file_ptr();

            if (lf == nullptr) {
                continue;
            }

            (*iter)->ld_lines_indexed = lf->size();
        }

        // The rows the region table has already counted.  Everything the
        // loop below appends lands past this point.
        const auto filt_start_rows = this->lss_filtered_index.size();

        this->lss_filtered_index.reserve(this->lss_index.size());

        uint32_t filter_in_mask, filter_out_mask;
        this->get_filters().get_enabled_mask(filter_in_mask, filter_out_mask);

        if (start_size == 0 && this->lss_index_delegate != nullptr) {
            this->lss_index_delegate->index_start(*this);
        }

        log_trace("filtered index");

        auto ri_context_before = this->tss_context_before;
        auto ri_context_after = this->tss_context_after;

        if (start_size == 0) {
            this->lss_ctx_before_msgs.clear();
            this->lss_ctx_after_msgs_remaining = 0;
            this->lss_ctx_in_after = false;
        }

        const logfile* msg_lf = nullptr;
        auto msg_marked = false;
        for (size_t index_index = start_size;
             index_index < this->lss_index.size();
             index_index++)
        {
            const auto cl = this->lss_index[index_index].value();
            uint64_t line_number;
            auto ld = this->find_data(cl, line_number);

            if (!(*ld)->ld_visible) {
                continue;
            }

            auto* lf = (*ld)->get_file_ptr();
            auto line_iter = lf->begin() + line_number;

            if (line_iter->is_ignored()) {
                continue;
            }

            if (!line_iter->is_continued() || msg_lf != lf) {
                msg_lf = lf;
                msg_marked = this->eval_msg_marks(ld, line_iter);
            }

            if (this->check_filters(ld,
                                    line_iter,
                                    line_number,
                                    filter_in_mask,
                                    filter_out_mask,
                                    msg_marked))
            {
                this->flush_context_before_msgs();
                if (line_iter->is_expr_marked()) {
                    vis_bm[&textview_curses::BM_USER_EXPR].insert_once(
                        vis_line_t(this->lss_filtered_index.size()));
                    this->lss_user_marks[&textview_curses::BM_USER_EXPR]
                        .insert_once(cl);
                }
                if (!this->fold_metric_sibling(lf, line_iter)) {
                    this->lss_filtered_index.push_back(index_index);
                }
                if (this->lss_index_delegate != nullptr) {
                    this->lss_index_delegate->index_line(*this, lf, line_iter);
                }
                if (!line_iter->is_continued()) {
                    this->lss_ctx_after_msgs_remaining = ri_context_after;
                }
                this->lss_ctx_in_after = false;
            } else if (this->lss_ctx_in_after && line_iter->is_continued()) {
                this->lss_filtered_index.push_back(index_index);
            } else if (this->lss_ctx_after_msgs_remaining > 0
                       && !line_iter->is_continued())
            {
                this->lss_ctx_after_msgs_remaining -= 1;
                this->lss_ctx_in_after = true;
                this->lss_filtered_index.push_back(index_index);
            } else {
                this->lss_ctx_in_after = false;
                if (ri_context_before > 0) {
                    if (!line_iter->is_continued()
                        || this->lss_ctx_before_msgs.empty())
                    {
                        if (this->lss_ctx_before_msgs.size()
                            >= ri_context_before)
                        {
                            this->lss_ctx_before_msgs.pop_front();
                        }
                        this->lss_ctx_before_msgs.push_back({index_index, 1});
                    } else {
                        this->lss_ctx_before_msgs.back().cmr_count += 1;
                    }
                }
            }
        }

        this->update_regions(filt_start_rows);
        if (retval.rr_change == rebuild_change::full_rebuild
            || retval.rr_change == rebuild_change::partial_rebuild
            || this->lss_filtered_index.size() != filt_start_rows)
        {
            this->record_index_change(vis_line_t(filt_start_rows));
        }

        this->lss_indexing_in_progress = false;

        if (this->lss_index_delegate != nullptr) {
            this->lss_index_delegate->index_complete(*this);
        }
    }

    switch (retval.rr_change) {
        case rebuild_change::none:
            break;
        case rebuild_change::full_rebuild:
            log_debug("redoing search");
            this->lss_index_generation += 1;
            this->tss_view->reload_data();
            this->tss_view->redo_search();
            break;
        case rebuild_change::partial_rebuild:
            log_debug("redoing search from: %d", (int) search_start);
            this->lss_index_generation += 1;
            this->tss_view->reload_data();
            this->tss_view->search_new_data(search_start);
            break;
        case rebuild_change::append:
            this->tss_view->reload_data();
            this->tss_view->search_new_data();
            break;
    }

    return retval;
}

bool
logfile_sub_source::is_file_start(vis_line_t vl) const
{
    if (vl < 0_vl || vl >= vis_line_t(this->lss_filtered_index.size())) {
        return false;
    }
    if (vl == 0_vl) {
        return true;
    }

    return file_index_for(this->at(vl)) != file_index_for(this->at(vl - 1_vl));
}

bool
logfile_sub_source::row_has_mark(vis_line_t vl, region_mark_t rm) const
{
    switch (rm) {
        case region_mark_t::warning:
            return this->level_for_row(vl) == indexed_content::level_t::warning;
        case region_mark_t::error:
            return this->level_for_row(vl) == indexed_content::level_t::error;
        case region_mark_t::file_start:
            return this->is_file_start(vl);
        case region_mark_t::RM__MAX:
            break;
    }

    ensure(false);
    return false;
}

void
logfile_sub_source::update_regions(size_t valid_rows)
{
    static constexpr auto SIZE = index_region::SIZE;

    // The table cannot be trusted past what it has actually counted, so a
    // watermark from beyond that is pulled back rather than leaving a gap that
    // would read as zeroes.
    valid_rows = std::min(valid_rows, this->lss_regions_rows);

    if (valid_rows < this->lss_regions_rows) {
        // Rows that were counted have gone away, so fall back to a region
        // boundary and recount from there.
        const auto keep = valid_rows / SIZE;

        this->lss_regions.resize(keep);
        this->lss_regions_rows = this->lss_regions.size() * SIZE;
    }

    const auto row_count = this->lss_filtered_index.size();

    // The file the row ahead of this span came from.  is_file_start() finds it
    // by indexing back a row, which reads every row of the span twice over the
    // loop; carrying it forward reads each one once.  MAX_FILES is not a file
    // index any content line can hold, so seeding with it makes row 0 a file
    // start, the way is_file_start() does.
    auto prev_file = this->lss_regions_rows == 0
        ? MAX_FILES
        : file_index_for(this->at(vis_line_t(this->lss_regions_rows - 1)));

    // Both predicates are local -- a level is the row's own, and a file start
    // is a comparison with the row before it, which the truncation above has
    // already made sure is present and unchanged.  That is what lets the count
    // resume into a partial region instead of redoing the whole thing.
    //
    // The file comparison is spelled out here rather than going through
    // is_file_start() so that the row's index entry is read once for both
    // marks.  validate_regions() recounts through is_file_start(), so the two
    // are held to the same answer.
    for (auto row = this->lss_regions_rows; row < row_count; row++) {
        if (row % SIZE == 0) {
            this->lss_regions.emplace_back();
        }
        auto& region = this->lss_regions.back();
        const auto& ic = this->lss_index[this->lss_filtered_index[row]];

        switch (ic.level()) {
            case indexed_content::level_t::warning:
                region.count_for(region_mark_t::warning) += 1;
                break;
            case indexed_content::level_t::error:
                region.count_for(region_mark_t::error) += 1;
                break;
            case indexed_content::level_t::normal:
                break;
        }

        const auto file_index = file_index_for(ic.value());
        if (file_index != prev_file) {
            region.count_for(region_mark_t::file_start) += 1;
        }
        prev_file = file_index;
    }
    this->lss_regions_rows = row_count;

    // roundup() is the ceiling; roundup_size() would step a size that is
    // already a multiple up to the next one.
    require(this->lss_regions.size()
            == roundup(this->lss_regions_rows, SIZE) / SIZE);

    this->validate_regions();
}

void
logfile_sub_source::validate_regions() const
{
#ifdef DEBUG_REGIONS
    static constexpr auto SIZE = index_region::SIZE;

    auto failed = false;

    for (size_t ri = 0; ri < this->lss_regions.size(); ri++) {
        size_t expected[REGION_MARK_MAX] = {};
        const auto stop
            = std::min((ri + 1) * SIZE, this->lss_filtered_index.size());

        for (auto row = ri * SIZE; row < stop; row++) {
            for (size_t lpc = 0; lpc < REGION_MARK_MAX; lpc++) {
                if (this->row_has_mark(vis_line_t(row),
                                       static_cast<region_mark_t>(lpc)))
                {
                    expected[lpc] += 1;
                }
            }
        }
        for (size_t lpc = 0; lpc < REGION_MARK_MAX; lpc++) {
            if (expected[lpc] != this->lss_regions[ri].ir_counts[lpc]) {
                log_error("region %zu mark %zu: expected %zu, found %u",
                          ri,
                          lpc,
                          expected[lpc],
                          this->lss_regions[ri].ir_counts[lpc]);
                failed = true;
            }
        }
    }

    ensure(!failed);
#endif
}

std::optional<logfile_sub_source::region_mark_t>
logfile_sub_source::region_mark_for(const bookmark_type_t* bt)
{
    if (bt == &textview_curses::BM_ERRORS) {
        return region_mark_t::error;
    }
    if (bt == &textview_curses::BM_WARNINGS) {
        return region_mark_t::warning;
    }
    if (bt == &BM_FILES) {
        return region_mark_t::file_start;
    }

    return std::nullopt;
}

bool
logfile_sub_source::any_mark_in_range(vis_line_t start,
                                      vis_line_t stop,
                                      region_mark_t rm) const
{
    static constexpr auto SIZE = index_region::SIZE;

    require(rm != region_mark_t::RM__MAX);

    const auto row_count = this->lss_filtered_index.size();
    const auto first = static_cast<size_t>(std::max(0, (int) start));
    const auto last
        = std::min(static_cast<size_t>(std::max(0, (int) stop)), row_count);

    if (first >= last) {
        return false;
    }

    // Every region the range reaches into being empty rules the range out
    // without looking at a row.  This is the reject that makes a wide range
    // over a quiet stretch cheap.
    auto empty_throughout = true;
    for (auto ri = first / SIZE; ri <= (last - 1) / SIZE; ri++) {
        if (this->lss_regions[ri].count_for(rm) > 0) {
            empty_throughout = false;
            break;
        }
    }
    if (empty_throughout) {
        return false;
    }

    // A wholly covered region with a non-zero count is an answer on its own.
    const auto first_whole = roundup(first, SIZE) / SIZE;
    const auto last_whole = last / SIZE;

    for (auto ri = first_whole; ri < last_whole; ri++) {
        if (this->lss_regions[ri].count_for(rm) > 0) {
            return true;
        }
    }

    // What is left is the rows before the first wholly covered region and
    // after the last.  When no region was wholly covered the two spans meet
    // and cover the whole range between them, which is why the head bound is
    // clamped to `last` and the tail start to the end of the head.
    const auto head_end = std::min(first_whole * SIZE, last);
    const auto tail_start
        = std::max(std::max(last_whole * SIZE, first), head_end);

    for (auto row = first; row < head_end; row++) {
        if (this->row_has_mark(vis_line_t(row), rm)) {
            return true;
        }
    }
    for (auto row = tail_start; row < last; row++) {
        if (this->row_has_mark(vis_line_t(row), rm)) {
            return true;
        }
    }

    return false;
}

size_t
logfile_sub_source::count_marks(vis_line_t start,
                                vis_line_t stop,
                                region_mark_t rm) const
{
    static constexpr auto SIZE = index_region::SIZE;

    require(rm != region_mark_t::RM__MAX);

    const auto row_count = this->lss_filtered_index.size();
    const auto first = static_cast<size_t>(std::max(0, (int) start));
    const auto last
        = std::min(static_cast<size_t>(std::max(0, (int) stop)), row_count);

    if (first >= last) {
        return 0;
    }

    size_t retval = 0;
    // The regions the two ends land in are only partly inside the range, so
    // their rows are looked at one at a time.  Everything between them is a
    // whole region and comes from the table.
    const auto first_whole = roundup(first, SIZE) / SIZE;
    const auto last_whole = last / SIZE;

    if (first_whole >= last_whole) {
        for (auto row = first; row < last; row++) {
            if (this->row_has_mark(vis_line_t(row), rm)) {
                retval += 1;
            }
        }

        return retval;
    }

    for (auto row = first; row < first_whole * SIZE; row++) {
        if (this->row_has_mark(vis_line_t(row), rm)) {
            retval += 1;
        }
    }
    for (auto ri = first_whole; ri < last_whole; ri++) {
        retval += this->lss_regions[ri].count_for(rm);
    }
    for (auto row = last_whole * SIZE; row < last; row++) {
        if (this->row_has_mark(vis_line_t(row), rm)) {
            retval += 1;
        }
    }

    return retval;
}

std::optional<vis_line_t>
logfile_sub_source::find_mark(vis_line_t from,
                              direction dir,
                              region_mark_t rm) const
{
    static constexpr auto SIZE = index_region::SIZE;

    require(rm != region_mark_t::RM__MAX);

    const auto row_count = this->lss_filtered_index.size();

    if (row_count == 0) {
        return std::nullopt;
    }

    // A zero count rules a region out whichever row the search enters it on,
    // so every region is either stepped over or scanned.  Only the region the
    // search starts in can hold a mark that is behind the starting row, which
    // is why the scan there starts at that row rather than the boundary.
    if (dir == direction::next) {
        const auto after = static_cast<int64_t>(from) + 1;

        if (after >= static_cast<int64_t>(row_count)) {
            return std::nullopt;
        }

        const auto row = after < 0 ? size_t{0} : static_cast<size_t>(after);
        const auto first_region = row / SIZE;

        for (auto ri = first_region; ri < this->lss_regions.size(); ri++) {
            if (this->lss_regions[ri].count_for(rm) == 0) {
                continue;
            }

            const auto stop = std::min((ri + 1) * SIZE, row_count);
            for (auto r = std::max(row, ri * SIZE); r < stop; r++) {
                if (this->row_has_mark(vis_line_t(r), rm)) {
                    return vis_line_t(r);
                }
            }
        }

        return std::nullopt;
    }

    const auto before = static_cast<int64_t>(from) - 1;

    if (before < 0) {
        return std::nullopt;
    }

    const auto row = std::min(static_cast<size_t>(before), row_count - 1);
    const auto first_region = row / SIZE;

    for (auto ri = first_region + 1; ri > 0; ri--) {
        const auto region = ri - 1;

        if (this->lss_regions[region].count_for(rm) == 0) {
            continue;
        }

        const auto top = region == first_region ? row : (region + 1) * SIZE - 1;
        const auto bottom = region * SIZE;
        for (auto r = top + 1; r > bottom; r--) {
            if (this->row_has_mark(vis_line_t(r - 1), rm)) {
                return vis_line_t(r - 1);
            }
        }
    }

    return std::nullopt;
}

void
logfile_sub_source::text_update_marks(vis_bookmarks& bm)
{
    std::vector<const bookmark_type_t*> used_marks;
    for (const auto* bmt :
         {
             &textview_curses::BM_USER,
             &textview_curses::BM_USER_EXPR,
             &textview_curses::BM_PARTITION,
             &textview_curses::BM_META,
             &textview_curses::BM_STICKY,
         })
    {
        bm[bmt].clear();
        if (!this->lss_user_marks[bmt].empty()) {
            used_marks.emplace_back(bmt);
        }
    }

    // The error, warning, and file marks are answered out of `lss_regions` by
    // find_mark() and row_has_mark(), so no row is held for them here.  The
    // user marks are the only thing left that has to be translated from a
    // content line to a row, and with none set there is nothing to walk --
    // which is what keeps a reload off the whole filtered index.
    if (used_marks.empty()) {
        return;
    }

    for (auto vl = 0_vl; vl < vis_line_t(this->lss_filtered_index.size());
         vl += 1_vl)
    {
        const auto cl = this->at(vl);

        for (const auto* bmt : used_marks) {
            if (this->lss_user_marks[bmt].bv_tree.exists(cl)) {
                bm[bmt].insert_once(vl);
            }
        }
    }
}

void
logfile_sub_source::flush_context_before_msgs()
{
    for (const auto& msg : this->lss_ctx_before_msgs) {
        for (size_t lpc = 0; lpc < msg.cmr_count; lpc++) {
            this->lss_filtered_index.push_back(msg.cmr_start + lpc);
        }
    }
    this->lss_ctx_before_msgs.clear();
}

void
logfile_sub_source::reobserve_files()
{
    std::vector<logfile*> work;
    std::vector<logfile::iterator> starts;

    for (auto& ld : *this) {
        auto* lf = ld->get_file_ptr();

        if (lf == nullptr) {
            continue;
        }
        ld->ld_filter_state.clear_deleted_filter_state();

        auto start
            = lf->begin() + ld->ld_filter_state.get_min_count(lf->size());
        if (start == lf->end()) {
            continue;
        }

        log_debug("reobserving %s from %zu",
                  lf->get_filename_as_string().c_str(),
                  start - lf->begin());
        lf->begin_reobserve_progress(start);
        work.emplace_back(lf);
        starts.emplace_back(start);
    }

    if (work.empty()) {
        return;
    }

    const auto width = lnav::logfile_indexing_width(work.size());
    std::vector<index_progress_report> in_flight;
    auto curr_opid = lnav_current_opid();
    bool ticked = false;

    lnav::parallel_for_each(
        work.size(),
        width,
        [&](size_t index) {
            auto op = lnav_opid_guard::resume(curr_opid);
            auto* lf = work[index];

            lf->reobserve_from(starts[index]);
            lf->finish_indexing_progress();
        },
        [&]() {
            ticked = true;
            // Not interruptible: a file left part-way would keep stale
            // filter results for the rest of its lines until the next
            // filter change.
            this->tick_scan_progress(index_pass_t::filtering, work, in_flight);
        },
        100ms);

    if (ticked && this->lss_scan_progress) {
        this->lss_scan_progress(index_pass_t::filtering, 0, 0, {});
    }
}

void
logfile_sub_source::text_filters_changed()
{
    static auto op = lnav_operation{"text_filters_changed"};

    auto op_guard = lnav_opid_guard::internal(op);
    this->lss_index_generation += 1;
    this->tss_level_filtered_count = 0;
    this->tss_mark_refilter_pending = false;

    if (this->lss_line_meta_changed) {
        this->invalidate_sql_filter();
        this->lss_line_meta_changed = false;
    }

    log_debug("filtering files");
    this->reobserve_files();

    if (this->lss_force_rebuild) {
        log_debug("skipping update since in the middle of force rebuild");
        // The generation changed, so record it: anything keyed by the change
        // log must not assume the old rows are still valid.
        this->record_index_change(0_vl);
        return;
    }

    if (std::exchange(this->lss_levels_changed, false)) {
        log_debug("updating the levels in the index");
        for (auto& ic : this->lss_index) {
            uint64_t line_number;
            auto ld = this->find_data(ic.value(), line_number);
            const auto* lf = (*ld)->get_file_ptr();
            if (lf == nullptr) {
                continue;
            }
            ic.ic_level = lnav::enums::to_underlying(
                indexed_content::level_from_log(lf->begin() + line_number));
        }
    }

    auto& vis_bm = this->tss_view->get_bookmarks();
    uint32_t filtered_in_mask, filtered_out_mask;

    this->get_filters().get_enabled_mask(filtered_in_mask, filtered_out_mask);

    if (this->lss_index_delegate != nullptr) {
        this->lss_index_delegate->index_start(*this);
    }
    vis_bm[&textview_curses::BM_USER_EXPR].clear();
    this->lss_user_marks[&textview_curses::BM_USER_EXPR].clear();

    this->lss_filtered_index.clear();
    this->lss_metric_folds.clear();
    this->lss_ctx_before_msgs.clear();
    this->lss_ctx_after_msgs_remaining = 0;
    this->lss_ctx_in_after = false;

    auto context_before = this->tss_context_before;
    auto context_after = this->tss_context_after;
    const logfile* msg_lf = nullptr;
    auto msg_marked = false;

    for (size_t index_index = 0; index_index < this->lss_index.size();
         index_index++)
    {
        auto cl = this->lss_index[index_index].value();
        uint64_t line_number;
        auto ld = this->find_data(cl, line_number);

        if (!(*ld)->is_visible()) {
            continue;
        }

        auto lf = (*ld)->get_file_ptr();
        auto line_iter = lf->begin() + line_number;

        if (!line_iter->is_continued() || msg_lf != lf) {
            msg_lf = lf;
            msg_marked = this->eval_msg_marks(ld, line_iter);
        }

        if (this->check_filters(ld,
                                line_iter,
                                line_number,
                                filtered_in_mask,
                                filtered_out_mask,
                                msg_marked))
        {
            this->flush_context_before_msgs();
            if (line_iter->is_expr_marked()) {
                vis_bm[&textview_curses::BM_USER_EXPR].insert_once(
                    vis_line_t(this->lss_filtered_index.size()));
                this->lss_user_marks[&textview_curses::BM_USER_EXPR]
                    .insert_once(cl);
            }
            if (!this->fold_metric_sibling(lf, line_iter)) {
                this->lss_filtered_index.push_back(index_index);
            }
            if (this->lss_index_delegate != nullptr) {
                this->lss_index_delegate->index_line(*this, lf, line_iter);
            }
            if (!line_iter->is_continued()) {
                this->lss_ctx_after_msgs_remaining = context_after;
            }
            this->lss_ctx_in_after = false;
        } else if (this->lss_ctx_in_after && line_iter->is_continued()) {
            this->lss_filtered_index.push_back(index_index);
        } else if (this->lss_ctx_after_msgs_remaining > 0
                   && !line_iter->is_continued())
        {
            this->lss_ctx_after_msgs_remaining -= 1;
            this->lss_ctx_in_after = true;
            this->lss_filtered_index.push_back(index_index);
        } else {
            this->lss_ctx_in_after = false;
            if (context_before > 0) {
                if (!line_iter->is_continued()
                    || this->lss_ctx_before_msgs.empty())
                {
                    if (this->lss_ctx_before_msgs.size() >= context_before) {
                        this->lss_ctx_before_msgs.pop_front();
                    }
                    this->lss_ctx_before_msgs.push_back({index_index, 1});
                } else {
                    this->lss_ctx_before_msgs.back().cmr_count += 1;
                }
            }
        }
    }

    this->update_regions(0);
    this->record_index_change(0_vl);

    if (this->lss_index_delegate != nullptr) {
        this->lss_index_delegate->index_complete(*this);
    }

    if (this->tss_view != nullptr) {
        log_debug("reloading view");
        this->tss_view->reload_data();
        this->tss_view->redo_search();
    }
    log_debug("finished filter update");
}

std::optional<std::string>
logfile_sub_source::text_view_details() const
{
    yajlpp_gen gen;
    {
        yajlpp_map root(gen);
        root.gen("zoom-level");
        root.gen(this->format_zoom_level());
        root.gen("index-seq");
        root.gen(this->lss_index_change_seq);
    }
    return gen.to_string_fragment().to_string();
}

void
logfile_sub_source::record_index_change(vis_line_t from_row)
{
    this->lss_index_change_seq += 1;
    this->lss_index_changes.push_back(index_change{
        this->lss_index_change_seq,
        this->lss_index_generation,
        from_row,
        this->lss_filtered_index.size(),
    });
    while (this->lss_index_changes.size() > MAX_INDEX_CHANGES) {
        this->lss_index_changes.pop_front();
    }
}

std::optional<json_string>
logfile_sub_source::text_row_details(const textview_curses& tc)
{
    if (this->lss_index.empty()) {
        log_trace("logfile_sub_source::text_row_details empty");
        return std::nullopt;
    }

    auto ov_sel = tc.get_overlay_selection();
    if (ov_sel.has_value()) {
        auto* fos
            = dynamic_cast<field_overlay_source*>(tc.get_overlay_source());
        auto iter = fos->fos_row_to_field_meta.find(ov_sel.value());
        if (iter != fos->fos_row_to_field_meta.end()) {
            auto find_res = this->find_line_with_file(tc.get_top());
            if (find_res) {
                yajlpp_gen gen;

                {
                    yajlpp_map root(gen);

                    root.gen("value");
                    root.gen(*iter->second.ri_value);
                }

                return json_string(gen);
            }
        }
    }

    return std::nullopt;
}

bool
logfile_sub_source::list_input_handle_key(listview_curses& lv,
                                          const ncinput& ch)
{
    switch (ch.eff_text[0]) {
        case ' ': {
            auto ov_vl = lv.get_overlay_selection();
            if (ov_vl) {
                auto* fos = dynamic_cast<field_overlay_source*>(
                    lv.get_overlay_source());
                auto iter = fos->fos_row_to_field_meta.find(ov_vl.value());
                if (iter != fos->fos_row_to_field_meta.end()
                    && iter->second.ri_meta)
                {
                    // Route the toggle through the meta's owning
                    // format rather than the lead file's format so
                    // metric-sibling columns (which live in a
                    // different file's format instance) get handled.
                    const auto& meta = iter->second.ri_meta.value();
                    auto* format = meta.lvm_format.value_or(nullptr);
                    if (format == nullptr) {
                        auto find_res = this->find_line_with_file(lv.get_top());
                        if (find_res) {
                            format = find_res.value().first->get_format_ptr();
                        }
                    }
                    if (format != nullptr) {
                        auto fstates = format->get_field_states();
                        auto state_iter = fstates.find(meta.lvm_name);
                        const bool currently_hidden
                            = state_iter != fstates.end()
                            ? state_iter->second.is_hidden()
                            : meta.is_hidden();
                        format->hide_field(meta.lvm_name, !currently_hidden);
                        lv.set_needs_update();
                    }
                }
                return true;
            }
            return false;
        }
        case '#': {
            auto ov_vl = lv.get_overlay_selection();
            if (ov_vl) {
                auto* fos = dynamic_cast<field_overlay_source*>(
                    lv.get_overlay_source());
                auto iter = fos->fos_row_to_field_meta.find(ov_vl.value());
                if (iter != fos->fos_row_to_field_meta.end()
                    && iter->second.ri_meta)
                {
                    const auto& meta = iter->second.ri_meta.value();
                    std::string cmd;

                    switch (meta.to_chart_type()) {
                        case chart_type_t::none:
                            break;
                        case chart_type_t::hist: {
                            auto prql = fmt::format(
                                FMT_STRING(
                                    "from {} | stats.hist {} slice:'1h'"),
                                meta.lvm_format.value()->get_name(),
                                meta.lvm_name);
                            cmd = fmt::format(FMT_STRING(":prompt sql ; '{}'"),
                                              shlex::escape(prql));
                            break;
                        }
                        case chart_type_t::spectro:
                            cmd = fmt::format(FMT_STRING(":spectrogram {}"),
                                              meta.lvm_name);
                            break;
                    }
                    if (!cmd.empty()) {
                        this->lss_exec_context
                            ->with_provenance(exec_context::mouse_input{})
                            ->execute(INTERNAL_SRC_LOC, cmd);
                    }
                }
                return true;
            }
            return false;
        }
        case 'h':
        case 'H':
        case NCKEY_LEFT:
            if (lv.get_left() == 0) {
                this->increase_line_context();
                lv.set_needs_update();
                return true;
            }
            break;
        case 'l':
        case 'L':
        case NCKEY_RIGHT:
            if (this->decrease_line_context()) {
                lv.set_needs_update();
                return true;
            }
            break;
    }
    return text_sub_source::list_input_handle_key(lv, ch);
}

std::optional<
    std::pair<grep_proc_source<vis_line_t>*, grep_proc_sink<vis_line_t>*>>
logfile_sub_source::get_grepper()
{
    return std::make_pair(
        (grep_proc_source<vis_line_t>*) &this->lss_meta_grepper,
        (grep_proc_sink<vis_line_t>*) &this->lss_meta_grepper);
}

/**
 * Functor for comparing the ld_file field of the logfile_data struct.
 */
struct logfile_data_eq {
    explicit logfile_data_eq(std::shared_ptr<logfile> lf)
        : lde_file(std::move(lf))
    {
    }

    bool operator()(
        const std::unique_ptr<logfile_sub_source::logfile_data>& ld) const
    {
        return this->lde_file == ld->get_file();
    }

    std::shared_ptr<logfile> lde_file;
};

bool
logfile_sub_source::insert_file(const std::shared_ptr<logfile>& lf)
{
    require(lf->size() <= MAX_LINES_PER_FILE);

    auto existing = std::find_if(this->lss_files.begin(),
                                 this->lss_files.end(),
                                 logfile_data_eq(nullptr));
    if (existing == this->lss_files.end()) {
        if (this->lss_files.size() >= MAX_FILES) {
            return false;
        }

        auto ld = std::make_unique<logfile_data>(
            this->lss_files.size(), this->get_filters(), lf);
        ld->set_visibility(lf->get_open_options().loo_is_visible);
        this->lss_files.push_back(std::move(ld));
    } else {
        (*existing)->set_file(lf);
    }
    this->lss_file_generation += 1;

    return true;
}

/**
 * A filter expression is evaluated once per message as it is indexed, and the
 * answer is stored in a bitmask that is not recomputed.  So the expression has
 * to be a pure function of the message: anything that reads state outside it
 * would give a different answer depending on when it ran, and the mask would
 * no longer mean anything.
 *
 * lnav::sql::thread_local_db() has exactly the functions that qualify
 * registered, so preparing against it is the test.
 */
static Result<void, lnav::console::user_message>
check_filter_expr_is_pure(sqlite3_stmt* stmt)
{
    auto* db = lnav::sql::thread_local_db();

    if (db == nullptr) {
        // Nothing to check against; better to accept the filter than to
        // reject every one of them.
        return Ok();
    }

    const auto* sql = sqlite3_sql(stmt);
    if (sql == nullptr) {
        return Ok();
    }

    auto_mem<sqlite3_stmt> probe(sqlite3_finalize);
    if (sqlite3_prepare_v2(db, sql, -1, probe.out(), nullptr) == SQLITE_OK) {
        return Ok();
    }

    return Err(
        lnav::console::user_message::error(
            "filter expression must depend only on the log message")
            .with_reason(sqlite3_errmsg_to_attr_line(db))
            .with_help(
                "The expression is evaluated as each message is indexed and "
                "the result is remembered, so a function that reads anything "
                "else -- the state of a view, say -- would give a different "
                "answer every time it ran and leave the filter meaning "
                "nothing.  Those functions are not available here; refer to "
                "the message's own fields instead.")
            .move());
}

Result<void, lnav::console::user_message>
logfile_sub_source::set_sql_filter(std::string stmt_str, sqlite3_stmt* stmt)
{
    if (stmt != nullptr) {
        auto pure_res = check_filter_expr_is_pure(stmt);

        if (pure_res.isErr()) {
            sqlite3_finalize(stmt);
            return Err(pure_res.unwrapErr());
        }
    }
    if (stmt != nullptr && !this->lss_filtered_index.empty()) {
        auto top_cl = this->at(0_vl);
        auto ld = this->find_data(top_cl);
        auto eval_res
            = this->eval_sql_filter(stmt, ld, (*ld)->get_file_ptr()->begin());

        if (eval_res.isErr()) {
            sqlite3_finalize(stmt);
            return Err(eval_res.unwrapErr());
        }
    }

    for (auto& ld : *this) {
        ld->ld_filter_state.lfo_filter_state.clear_filter_state(0);
    }

    auto old_filter_iter = this->tss_filters.find(0);
    if (stmt != nullptr) {
        auto new_filter
            = std::make_shared<sql_filter>(*this, std::move(stmt_str), stmt);

        if (old_filter_iter != this->tss_filters.end()) {
            *old_filter_iter = new_filter;
        } else {
            this->tss_filters.add_filter(new_filter);
        }
    } else if (old_filter_iter != this->tss_filters.end()) {
        this->tss_filters.delete_filter((*old_filter_iter)->get_id());
    }

    return Ok();
}

Result<void, lnav::console::user_message>
logfile_sub_source::set_sql_marker(std::string stmt_str, sqlite3_stmt* stmt)
{
    static auto op = lnav_operation{"set_sql_marker"};
    if (stmt != nullptr && !this->lss_filtered_index.empty()) {
        auto top_cl = this->at(0_vl);
        auto ld = this->find_data(top_cl);
        auto eval_res
            = this->eval_sql_filter(stmt, ld, (*ld)->get_file_ptr()->begin());

        if (eval_res.isErr()) {
            sqlite3_finalize(stmt);
            return Err(eval_res.unwrapErr());
        }
    }

    auto op_guard = lnav_opid_guard::internal(op);
    log_info("setting SQL marker: %s", stmt_str.c_str());
    this->lss_marker_stmt_text = std::move(stmt_str);
    this->lss_marker_stmt = stmt;

    if (this->tss_view == nullptr || this->lss_force_rebuild) {
        log_info("skipping SQL marker update");
        return Ok();
    }

    if (this->has_content_filters()) {
        // Marked lines are shown through the filters, so changing the
        // expression changes which lines are visible.
        this->text_filters_changed();
    } else {
        auto& vis_bm = this->tss_view->get_bookmarks();
        auto& expr_marks_bv = vis_bm[&textview_curses::BM_USER_EXPR];
        auto& cl_marks_bv
            = this->lss_user_marks[&textview_curses::BM_USER_EXPR];

        expr_marks_bv.clear();
        if (this->lss_index_delegate) {
            this->lss_index_delegate->index_start(*this);
        }
        for (auto row = 0_vl; row < vis_line_t(this->lss_filtered_index.size());
             row += 1_vl)
        {
            auto cl = this->at(row);
            uint64_t line_number;
            auto ld = this->find_data(cl, line_number);

            if (!(*ld)->is_visible()) {
                continue;
            }
            auto ll = (*ld)->get_file()->begin() + line_number;
            if (ll->is_continued() || ll->is_ignored()) {
                continue;
            }
            auto eval_res
                = this->eval_sql_filter(this->lss_marker_stmt.in(), ld, ll);

            if (eval_res.isErr()) {
                ll->set_expr_mark(false);
            } else {
                auto matched = eval_res.unwrap();

                ll->set_expr_mark(matched);
                if (matched) {
                    expr_marks_bv.insert_once(row);
                    cl_marks_bv.insert_once(cl);
                }
            }
            if (this->lss_index_delegate) {
                this->lss_index_delegate->index_line(
                    *this, (*ld)->get_file_ptr(), ll);
            }
        }
        if (this->lss_index_delegate) {
            this->lss_index_delegate->index_complete(*this);
        }
    }
    log_info("SQL marker update complete");

    return Ok();
}

Result<void, lnav::console::user_message>
logfile_sub_source::set_preview_sql_filter(sqlite3_stmt* stmt,
                                           expr_purity purity)
{
    if (stmt != nullptr && purity == expr_purity::required) {
        auto pure_res = check_filter_expr_is_pure(stmt);

        if (pure_res.isErr()) {
            sqlite3_finalize(stmt);
            return Err(pure_res.unwrapErr());
        }
    }

    if (stmt != nullptr && !this->lss_filtered_index.empty()) {
        auto top_cl = this->at(0_vl);
        auto ld = this->find_data(top_cl);
        auto eval_res
            = this->eval_sql_filter(stmt, ld, (*ld)->get_file_ptr()->begin());

        if (eval_res.isErr()) {
            sqlite3_finalize(stmt);
            return Err(eval_res.unwrapErr());
        }
    }

    this->lss_preview_filter_stmt = stmt;

    return Ok();
}

Result<bool, lnav::console::user_message>
logfile_sub_source::eval_sql_filter(sqlite3_stmt* stmt,
                                    iterator ld,
                                    logfile::const_iterator ll)
{
    if (stmt == nullptr) {
        return Ok(false);
    }

    auto* lf = (*ld)->get_file_ptr();
    char timestamp_buffer[64];
    shared_buffer_ref raw_sbr;
    logline_value_vector values;
    auto& sbr = values.lvv_sbr;
    lf->read_full_message(ll,
                          sbr,
                          logfile::read_message_options::erasing_ansi());
    auto format = lf->get_format();
    string_attrs_t sa;
    auto line_number = std::distance(lf->cbegin(), ll);
    format->annotate(lf, line_number, sa, values);
    auto lffs = lf->get_format_file_state();

    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);

    auto count = sqlite3_bind_parameter_count(stmt);
    for (int lpc = 0; lpc < count; lpc++) {
        const auto* name = sqlite3_bind_parameter_name(stmt, lpc + 1);

        if (name[0] == '$') {
            const char* env_value;

            if ((env_value = getenv(&name[1])) != nullptr) {
                sqlite3_bind_text(stmt, lpc + 1, env_value, -1, SQLITE_STATIC);
            }
            continue;
        }
        if (strcmp(name, ":log_level") == 0) {
            auto lvl = ll->get_level_name();
            sqlite3_bind_text(
                stmt, lpc + 1, lvl.data(), lvl.length(), SQLITE_STATIC);
            continue;
        }
        if (strcmp(name, ":log_time") == 0) {
            auto len = sql_strftime(timestamp_buffer,
                                    sizeof(timestamp_buffer),
                                    ll->get_timeval(),
                                    'T');
            sqlite3_bind_text(
                stmt, lpc + 1, timestamp_buffer, len, SQLITE_STATIC);
            continue;
        }
        if (strcmp(name, ":log_time_msecs") == 0) {
            sqlite3_bind_int64(
                stmt,
                lpc + 1,
                ll->get_time<std::chrono::milliseconds>().count());
            continue;
        }
        if (strcmp(name, ":log_time_usecs") == 0) {
            sqlite3_bind_int64(
                stmt,
                lpc + 1,
                ll->get_time<std::chrono::microseconds>().count());
            continue;
        }
        if (strcmp(name, ":log_mark") == 0) {
            sqlite3_bind_int(stmt, lpc + 1, ll->is_marked());
            continue;
        }
        if (strcmp(name, ":log_comment") == 0) {
            const auto& bm = lf->get_bookmark_metadata();
            auto line_number
                = static_cast<uint32_t>(std::distance(lf->cbegin(), ll));
            auto bm_iter = bm.find(line_number);
            if (bm_iter != bm.end() && !bm_iter->second.bm_comment.empty()) {
                const auto& meta = bm_iter->second;
                sqlite3_bind_text(stmt,
                                  lpc + 1,
                                  meta.bm_comment.c_str(),
                                  meta.bm_comment.length(),
                                  SQLITE_STATIC);
            }
            continue;
        }
        if (strcmp(name, ":log_annotations") == 0) {
            const auto& bm = lf->get_bookmark_metadata();
            auto line_number
                = static_cast<uint32_t>(std::distance(lf->cbegin(), ll));
            auto bm_iter = bm.find(line_number);
            if (bm_iter != bm.end()
                && !bm_iter->second.bm_annotations.la_pairs.empty())
            {
                const auto& meta = bm_iter->second;
                auto anno_str = logmsg_annotations_handlers.to_string(
                    meta.bm_annotations);

                sqlite3_bind_text(stmt,
                                  lpc + 1,
                                  anno_str.c_str(),
                                  anno_str.length(),
                                  SQLITE_TRANSIENT);
            }
            continue;
        }
        if (strcmp(name, ":log_tags") == 0) {
            const auto& bm = lf->get_bookmark_metadata();
            auto line_number
                = static_cast<uint32_t>(std::distance(lf->cbegin(), ll));
            auto bm_iter = bm.find(line_number);
            if (bm_iter != bm.end() && !bm_iter->second.bm_tags.empty()) {
                const auto& meta = bm_iter->second;
                yajlpp_gen gen;

                yajl_gen_config(gen, yajl_gen_beautify, false);

                {
                    yajlpp_array arr(gen);

                    for (const auto& entry : meta.bm_tags) {
                        arr.gen(entry.te_tag);
                    }
                }

                string_fragment sf = gen.to_string_fragment();

                sqlite3_bind_text(
                    stmt, lpc + 1, sf.data(), sf.length(), SQLITE_TRANSIENT);
            }
            continue;
        }
        if (strcmp(name, ":log_format") == 0) {
            const auto format_name = format->get_name();
            sqlite3_bind_text(stmt,
                              lpc + 1,
                              format_name.get(),
                              format_name.size(),
                              SQLITE_STATIC);
            continue;
        }
        if (strcmp(name, ":log_format_regex") == 0) {
            const auto pat_name = format->get_pattern_name(
                lffs.lffs_pattern_locks, line_number);
            sqlite3_bind_text(
                stmt, lpc + 1, pat_name.get(), pat_name.size(), SQLITE_STATIC);
            continue;
        }
        if (strcmp(name, ":log_path") == 0) {
            const auto& filename = lf->get_filename();
            sqlite3_bind_text(stmt,
                              lpc + 1,
                              filename.c_str(),
                              filename.native().length(),
                              SQLITE_STATIC);
            continue;
        }
        if (strcmp(name, ":log_unique_path") == 0) {
            const auto& filename = lf->get_unique_path();
            sqlite3_bind_text(stmt,
                              lpc + 1,
                              filename.c_str(),
                              filename.native().length(),
                              SQLITE_STATIC);
            continue;
        }
        if (strcmp(name, ":log_text") == 0) {
            sqlite3_bind_text(
                stmt, lpc + 1, sbr.get_data(), sbr.length(), SQLITE_STATIC);
            continue;
        }
        if (strcmp(name, ":log_body") == 0) {
            auto body_attr_opt = get_string_attr(sa, SA_BODY);
            if (body_attr_opt) {
                const auto& sar
                    = body_attr_opt.value().saw_string_attr->sa_range;

                sqlite3_bind_text(stmt,
                                  lpc + 1,
                                  sbr.get_data_at(sar.lr_start),
                                  sar.length(),
                                  SQLITE_STATIC);
            } else {
                sqlite3_bind_null(stmt, lpc + 1);
            }
            continue;
        }
        if (strcmp(name, ":log_raw_text") == 0) {
            auto res = lf->read_raw_message(ll);

            if (res.isOk()) {
                raw_sbr = res.unwrap();
                sqlite3_bind_text(stmt,
                                  lpc + 1,
                                  raw_sbr.get_data(),
                                  raw_sbr.length(),
                                  SQLITE_STATIC);
            }
            continue;
        }
        if (strcmp(name, ":log_opid") == 0) {
            bind_to_sqlite(stmt, lpc + 1, values.lvv_opid_value);
            continue;
        }
        if (strcmp(name, ":log_opid_definition") == 0) {
            if (values.lvv_opid_value) {
                auto opids = lf->get_opids().readAccess();

                auto iter = opids->los_opid_ranges.find(
                    values.lvv_opid_value.value());
                if (iter != opids->los_opid_ranges.end()
                    && iter->second.otr_description.lod_index)
                {
                    const auto& opid_def
                        = (*format->lf_opid_description_def_vec)
                            [iter->second.otr_description.lod_index.value()];
                    bind_to_sqlite(stmt, lpc + 1, opid_def->od_name);
                } else {
                    sqlite3_bind_null(stmt, lpc + 1);
                }
            } else {
                sqlite3_bind_null(stmt, lpc + 1);
            }
            continue;
        }
        if (strcmp(name, ":log_src_file") == 0) {
            bind_to_sqlite(stmt, lpc + 1, values.lvv_src_file_value);
            continue;
        }
        if (strcmp(name, ":log_src_line") == 0) {
            bind_to_sqlite(stmt, lpc + 1, values.lvv_src_line_value);
            continue;
        }
        if (strcmp(name, ":log_thread_id") == 0) {
            bind_to_sqlite(stmt, lpc + 1, values.lvv_thread_id_value);
            continue;
        }
        if (strcmp(name, ":log_duration") == 0) {
            if (values.lvv_duration_value) {
                bind_to_sqlite(stmt,
                               lpc + 1,
                               values.lvv_duration_value->count() / 1000000.0);
            } else {
                sqlite3_bind_null(stmt, lpc + 1);
            }
            continue;
        }
        if (strcmp(name, ":log_msg_line_count") == 0) {
            sqlite3_bind_int64(
                stmt, lpc + 1, (int64_t) lf->message_line_count(ll));
            continue;
        }
        for (const auto& lv : values.lvv_values) {
            if (lv.lv_meta.lvm_name != &name[1]) {
                continue;
            }

            switch (lv.lv_meta.lvm_kind) {
                case value_kind_t::VALUE_BOOLEAN:
                    sqlite3_bind_int64(stmt, lpc + 1, lv.lv_value.i);
                    break;
                case value_kind_t::VALUE_FLOAT:
                    sqlite3_bind_double(stmt, lpc + 1, lv.lv_value.d);
                    break;
                case value_kind_t::VALUE_INTEGER:
                    sqlite3_bind_int64(stmt, lpc + 1, lv.lv_value.i);
                    break;
                case value_kind_t::VALUE_NULL:
                    sqlite3_bind_null(stmt, lpc + 1);
                    break;
                default:
                    sqlite3_bind_text(stmt,
                                      lpc + 1,
                                      lv.text_value(),
                                      lv.text_length(),
                                      SQLITE_TRANSIENT);
                    break;
            }
            break;
        }
    }

    auto step_res = sqlite3_step(stmt);

    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    switch (step_res) {
        case SQLITE_OK:
        case SQLITE_DONE:
            return Ok(false);
        case SQLITE_ROW:
            return Ok(true);
        default:
            return Err(sqlite3_error_to_user_message(sqlite3_db_handle(stmt),
                                                     attr_line_t()));
    }
}

std::pair<logfile::iterator, logfile::iterator>
logfile_sub_source::msg_range(iterator ld, logfile::iterator ll)
{
    auto* lf = (*ld)->get_file_ptr();
    auto head = ll;
    while (head != lf->begin() && head->is_continued()) {
        --head;
    }
    auto tail = std::next(head);
    while (tail != lf->end() && tail->is_continued()) {
        ++tail;
    }
    return {head, tail};
}

bool
logfile_sub_source::is_msg_marked(iterator ld, logfile::iterator ll) const
{
    auto [head, tail] = msg_range(ld, ll);
    return std::any_of(head, tail, [](const auto& line) {
        return line.is_marked() || line.is_expr_marked();
    });
}

bool
logfile_sub_source::eval_msg_marks(iterator ld, logfile::iterator ll)
{
    auto [head, tail] = msg_range(ld, ll);
    auto retval = false;
    for (auto iter = head; iter != tail; ++iter) {
        auto matched = false;
        if (this->lss_marker_stmt != nullptr) {
            auto eval_res
                = this->eval_sql_filter(this->lss_marker_stmt.in(), ld, iter);
            matched = eval_res.isOk() && eval_res.unwrap();
        }
        iter->set_expr_mark(matched);
        if (iter->is_marked() || matched) {
            retval = true;
        }
    }
    return retval;
}

bool
logfile_sub_source::check_filters(iterator ld,
                                  logfile::iterator ll,
                                  uint64_t line_number,
                                  uint32_t filter_in_mask,
                                  uint32_t filter_out_mask,
                                  bool msg_marked)
{
    if (!this->tss_apply_filters) {
        return true;
    }

    if (*ll < this->ttt_min_row_time) {
        return false;
    }

    if (!(*ll <= this->ttt_max_row_time)) {
        return false;
    }

    if (msg_marked) {
        return true;
    }

    if (this->lss_marked_only) {
        return false;
    }

    if ((*ld)->ld_filter_state.excluded(
            filter_in_mask, filter_out_mask, line_number))
    {
        return false;
    }

    if (ll->get_msg_level() < this->tss_min_log_level) {
        this->tss_level_filtered_count += 1;
        return false;
    }

    return true;
}

bool
logfile_sub_source::has_content_filters() const
{
    if (!this->tss_apply_filters) {
        return false;
    }
    if (this->lss_marked_only || this->tss_min_log_level > LEVEL_UNKNOWN) {
        return true;
    }

    return text_sub_source::has_content_filters();
}

bool
logfile_sub_source::apply_pending_mark_refilter()
{
    if (!std::exchange(this->tss_mark_refilter_pending, false)) {
        return false;
    }
    if (this->tss_view == nullptr) {
        return false;
    }

    log_debug("marks were removed or levels changed, refiltering");
    std::optional<row_info> sel_ri;
    auto sel = this->tss_view->get_selection();
    if (sel) {
        sel_ri = this->time_for_row(sel.value());
    }
    this->text_filters_changed();
    if (sel_ri) {
        auto row_opt = this->row_for(sel_ri.value());
        if (row_opt) {
            this->tss_view->set_selection(row_opt.value());
        }
    }
    return true;
}

void
logfile_sub_source::set_user_mark(const bookmark_type_t* bm, content_line_t cl)
{
    this->lss_user_marks[bm].insert_once(cl);
    if (bm == &textview_curses::BM_USER) {
        this->lss_marks_seq += 1;
        auto* ll = this->find_line(cl);
        if (ll != nullptr) {
            ll->set_mark(true);
        }
    }
}

void
logfile_sub_source::invalidate_sql_filter()
{
    for (auto& ld : *this) {
        ld->ld_filter_state.lfo_filter_state.clear_filter_state(0);
    }
}

void
logfile_sub_source::invalidate_filter(size_t index)
{
    for (auto& ld : *this) {
        ld->ld_filter_state.lfo_filter_state.clear_filter_state(index);
    }
}

void
logfile_sub_source::text_mark(const bookmark_type_t* bm,
                              vis_line_t line,
                              bool added)
{
    // at() maps the row through the filtered index, so that is what bounds it.
    // lss_index counts the lines a filter is hiding as well, which is not the
    // same thing: a search mark recorded before a filter change can point past
    // the last visible row.
    if (line >= (int) this->text_line_count()) {
        return;
    }

    auto cl = this->at(line);

    this->lss_user_marks[bm].apply(cl, added);
    const auto is_user = (bm == &textview_curses::BM_USER);
    const auto is_sticky = (bm == &textview_curses::BM_STICKY);
    if (is_user) {
        this->lss_marks_seq += 1;
    }
    if (is_user || is_sticky) {
        // For metric rows the mark has to fan out to every row in the
        // fan-out group (lead + suppressed siblings) so the state
        // reflects the whole composed line.  `metric_siblings()`
        // yields the lead first; the outer `apply()` above and the
        // loop's apply for the lead are idempotent.
        logline_window::logmsg_info lead_msg{*this, line};
        if (lead_msg.is_metric_line()) {
            for (const auto& sib : lead_msg.metric_siblings()) {
                if (is_user) {
                    sib.get_logline().set_mark(added);
                }
                this->lss_user_marks[bm].apply(sib.get_content_line(), added);
            }
        } else if (is_user) {
            auto find_res = this->find_line_with_file(line);
            if (find_res) {
                auto& [lf, ll] = find_res.value();
                ll->set_mark(added);
            }
        }
        if (is_user && !added && this->has_content_filters()) {
            this->tss_mark_refilter_pending = true;
        }
    }

    if (bm == &textview_curses::BM_META
        && this->lss_meta_grepper.gps_proc != nullptr)
    {
        this->tss_view->rescan_range(line, line + 1_vl);
    }
}

void
logfile_sub_source::text_clear_marks(const bookmark_type_t* bm)
{
    if (bm == &textview_curses::BM_USER) {
        if (!this->lss_user_marks[bm].empty()) {
            this->lss_marks_seq += 1;
        }
        for (auto iter = this->lss_user_marks[bm].bv_tree.begin();
             iter != this->lss_user_marks[bm].bv_tree.end();
             ++iter)
        {
            this->find_line(*iter)->set_mark(false);
        }
        if (!this->lss_user_marks[bm].empty() && this->has_content_filters()) {
            this->tss_mark_refilter_pending = true;
        }
    }
    this->lss_user_marks[bm].clear();
}

void
logfile_sub_source::remove_file(std::shared_ptr<logfile> lf)
{
    auto iter = std::find_if(
        this->lss_files.begin(), this->lss_files.end(), logfile_data_eq(lf));
    if (iter != this->lss_files.end()) {
        int file_index = iter - this->lss_files.begin();

        (*iter)->clear();
        for (auto& bv : this->lss_user_marks) {
            auto mark_curr = content_line_t(file_index * MAX_LINES_PER_FILE);
            auto mark_end
                = content_line_t((file_index + 1) * MAX_LINES_PER_FILE);
            auto file_range = bv.equal_range(mark_curr, mark_end);

            if (file_range.first != file_range.second) {
                auto to_del = std::vector<content_line_t>{};
                for (auto file_iter = file_range.first;
                     file_iter != file_range.second;
                     ++file_iter)
                {
                    to_del.emplace_back(*file_iter);
                }

                for (auto cl : to_del) {
                    bv.erase(cl);
                }
            }
        }

        this->lss_removed_files += 1;
        this->lss_file_generation += 1;
        this->lss_force_rebuild = true;
    }
    while (!this->lss_files.empty()) {
        if (this->lss_files.back()->get_file_ptr() == nullptr) {
            this->lss_files.pop_back();
        } else {
            break;
        }
    }
    this->lss_token_file = nullptr;
}

std::optional<vis_line_t>
logfile_sub_source::find_from_content(content_line_t cl)
{
    content_line_t line = cl;
    std::shared_ptr<logfile> lf = this->find(line);

    if (lf != nullptr) {
        auto ll_iter = lf->begin() + line;
        auto& ll = *ll_iter;
        auto vis_start_opt = this->find_from_time(ll.get_timeval());

        if (!vis_start_opt) {
            return std::nullopt;
        }

        auto vis_start = *vis_start_opt;

        while (vis_start < vis_line_t(this->text_line_count())) {
            content_line_t guess_cl = this->at(vis_start);

            if (cl == guess_cl) {
                return vis_start;
            }

            auto guess_line = this->find_line(guess_cl);

            // Rows with the same time can be from other files, whose offsets
            // are not comparable.
            if (!guess_line || ll.get_timeval() < guess_line->get_timeval()) {
                return std::nullopt;
            }

            ++vis_start;
        }
    }

    return std::nullopt;
}

void
logfile_sub_source::reload_index_delegate()
{
    if (this->lss_index_delegate == nullptr) {
        return;
    }

    this->lss_index_delegate->index_start(*this);
    for (const auto index : this->lss_filtered_index) {
        auto cl = this->lss_index[index].value();
        uint64_t line_number;
        auto ld = this->find_data(cl, line_number);
        std::shared_ptr<logfile> lf = (*ld)->get_file();

        this->lss_index_delegate->index_line(
            *this, lf.get(), lf->begin() + line_number);
    }
    this->lss_index_delegate->index_complete(*this);
}

std::optional<std::shared_ptr<text_filter>>
logfile_sub_source::get_sql_filter()
{
    return this->tss_filters | lnav::itertools::find_if([](const auto& filt) {
               return filt->get_index() == 0
                   && dynamic_cast<sql_filter*>(filt.get()) != nullptr;
           })
        | lnav::itertools::deref();
}

void
log_location_history::loc_history_append(vis_line_t top)
{
    if (top < 0_vl || top >= vis_line_t(this->llh_log_source.text_line_count()))
    {
        return;
    }

    auto cl = this->llh_log_source.at(top);

    auto iter = this->llh_history.begin();
    iter += this->llh_history.size() - this->lh_history_position;
    this->llh_history.erase_from(iter);
    this->lh_history_position = 0;
    this->llh_history.push_back(cl);
}

std::optional<vis_line_t>
log_location_history::loc_history_back(vis_line_t current_top)
{
    while (this->lh_history_position < this->llh_history.size()) {
        auto iter = this->llh_history.rbegin();

        auto vis_for_pos = this->llh_log_source.find_from_content(*iter);

        if (this->lh_history_position == 0 && vis_for_pos != current_top) {
            return vis_for_pos;
        }

        if ((this->lh_history_position + 1) >= this->llh_history.size()) {
            break;
        }

        this->lh_history_position += 1;

        iter += this->lh_history_position;

        vis_for_pos = this->llh_log_source.find_from_content(*iter);

        if (vis_for_pos) {
            return vis_for_pos;
        }
    }

    return std::nullopt;
}

std::optional<vis_line_t>
log_location_history::loc_history_forward(vis_line_t current_top)
{
    while (this->lh_history_position > 0) {
        this->lh_history_position -= 1;

        auto iter = this->llh_history.rbegin();

        iter += this->lh_history_position;

        auto vis_for_pos = this->llh_log_source.find_from_content(*iter);

        if (vis_for_pos) {
            return vis_for_pos;
        }
    }

    return std::nullopt;
}

sqlite3_stmt*
sql_filter::stmt_for_this_thread()
{
    // Every thread steps its own copy, prepared the same way the filter was
    // created.  Thread local because a statement cannot be stepped from two
    // threads at once, and keyed by serial rather than by address: a filter
    // is replaced wholesale on every change, so a new one can be handed the
    // address a freed one had, and would then step the old expression.
    // set_sql_filter() rejects an expression that will not prepare here, so
    // reaching the null below means the filter changed under a pass.
    thread_local std::map<uint64_t, auto_mem<sqlite3_stmt>> tl_stmts;

    auto iter = tl_stmts.find(this->sf_serial);
    if (iter != tl_stmts.end()) {
        return iter->second.in();
    }

    // Filter slot 0 is the only SQL filter, so exactly one is live at a time
    // and a miss means the one this cache was holding is gone.  Dropping it
    // finalizes its statement and keeps the map from growing by one entry per
    // edit for the lifetime of a thread that never exits, like the main one.
    tl_stmts.clear();

    auto_mem<sqlite3_stmt> stmt(sqlite3_finalize);
    auto* db = lnav::sql::thread_local_db();
    if (db != nullptr) {
        auto full_sql
            = fmt::format(FMT_STRING("SELECT 1 WHERE {}"), this->lf_id);

        if (sqlite3_prepare_v2(
                db, full_sql.c_str(), full_sql.size(), stmt.out(), nullptr)
            != SQLITE_OK)
        {
            log_error("unable to prepare filter for this thread -- %s",
                      sqlite3_errmsg_to_string(db).c_str());
            stmt.reset();
        }
    }

    return tl_stmts.emplace(this->sf_serial, std::move(stmt))
        .first->second.in();
}

bool
sql_filter::matches(std::optional<line_source> ls_opt,
                    const shared_buffer_ref& line)
{
    if (!ls_opt) {
        return false;
    }

    auto ls = ls_opt;

    if (!ls->ls_line->is_message()) {
        return false;
    }
    if (this->sf_filter_stmt == nullptr) {
        return false;
    }

    auto* stmt = this->stmt_for_this_thread();
    if (stmt == nullptr) {
        return false;
    }

    auto lfp = ls->ls_file.shared_from_this();
    auto ld = this->sf_log_source.find_data_i(lfp);
    if (ld == this->sf_log_source.end()) {
        return false;
    }

    auto eval_res = this->sf_log_source.eval_sql_filter(stmt, ld, ls->ls_line);
    if (eval_res.unwrapOr(true)) {
        return false;
    }

    return true;
}

std::string
sql_filter::to_command() const
{
    return fmt::format(FMT_STRING("filter-expr {}"), this->lf_id);
}

std::optional<line_info>
logfile_sub_source::meta_grepper::grep_value_for_line(vis_line_t line,
                                                      std::string& value_out)
{
    auto line_meta_opt = this->lmg_source.find_bookmark_metadata(line);
    if (!line_meta_opt) {
        value_out.clear();
    } else {
        auto& bm = *(line_meta_opt.value());

        {
            md2attr_line mdal;

            auto parse_res = md4cpp::parse(bm.bm_comment, mdal);
            if (parse_res.isOk()) {
                value_out.append(parse_res.unwrap().get_string());
            } else {
                value_out.append(bm.bm_comment);
            }
        }

        value_out.append("\x1c");
        for (const auto& entry : bm.bm_tags) {
            value_out.append(entry.te_tag);
            value_out.append("\x1c");
        }
        value_out.append("\x1c");
        for (const auto& pair : bm.bm_annotations.la_pairs) {
            value_out.append(pair.first);
            value_out.append("\x1c");

            md2attr_line mdal;

            auto parse_res = md4cpp::parse(pair.second, mdal);
            if (parse_res.isOk()) {
                value_out.append(parse_res.unwrap().get_string());
            } else {
                value_out.append(pair.second);
            }
            value_out.append("\x1c");
        }
        value_out.append("\x1c");
        value_out.append(bm.bm_opid);
    }

    if (!this->lmg_done) {
        return line_info{};
    }

    return std::nullopt;
}

vis_line_t
logfile_sub_source::meta_grepper::grep_initial_line(vis_line_t start)
{
    auto& bm = this->lmg_source.tss_view->get_bookmarks();
    auto& bv = bm[&textview_curses::BM_META];

    // A child works through several requests in a row, so the walk has to be
    // rearmed here.  Otherwise the first request to run off the end of the
    // bookmarks leaves this set and every later request in that child stops on
    // its first line.
    this->lmg_done = false;
    if (bv.empty()) {
        return -1_vl;
    }
    return *bv.bv_tree.begin();
}

void
logfile_sub_source::meta_grepper::grep_next_line(vis_line_t& line)
{
    auto& bm = this->lmg_source.tss_view->get_bookmarks();
    auto& bv = bm[&textview_curses::BM_META];

    auto line_opt = bv.next(vis_line_t(line));
    if (!line_opt) {
        this->lmg_done = true;
    }
    line = line_opt.value_or(-1_vl);
}

void
logfile_sub_source::meta_grepper::grep_quiesce()
{
    // Called right before the fork, which is the point that matters -- the
    // quiesce() in grep_begin() happens when the request is queued, and is
    // skipped entirely when the request is merged into another one.
    this->lmg_source.quiesce();
}

void
logfile_sub_source::meta_grepper::grep_reset(grep_proc<vis_line_t>& gp,
                                             vis_line_t start,
                                             vis_line_t stop,
                                             grep_pattern_mask_t patterns)
{
    this->lmg_source.tss_view->grep_reset(gp, start, stop, patterns);
}

void
logfile_sub_source::meta_grepper::grep_begin(grep_proc<vis_line_t>& gp,
                                             vis_line_t start,
                                             vis_line_t stop,
                                             grep_pattern_mask_t patterns)
{
    this->lmg_source.quiesce();

    this->lmg_source.tss_view->grep_begin(gp, start, stop, patterns);
}

void
logfile_sub_source::meta_grepper::grep_end(grep_proc<vis_line_t>& gp)
{
    this->lmg_source.tss_view->grep_end(gp);
}

void
logfile_sub_source::meta_grepper::grep_match(grep_proc<vis_line_t>& gp,
                                             vis_line_t line,
                                             grep_pattern_mask_t patterns)
{
    this->lmg_source.tss_view->grep_match(gp, line, patterns);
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

/** The crumb text for an operation or thread: its nickname, if any, and ID. */
static attr_line_t
id_crumb_display(const string_fragment& id,
                 const std::optional<std::string>& nickname)
{
    static constexpr size_t MAX_NICKNAME_WIDTH = 40;

    attr_line_t retval;

    if (nickname) {
        retval
            .append(attr_line_t::from_table_cell_content(
                string_fragment::from_str(nickname.value()),
                MAX_NICKNAME_WIDTH))
            .append(" \u00b7 ");
    }
    return retval.append(lnav::roles::identifier(id));
}

/**
 * Add the current ID, so the view can select it, and then the IDs that have a
 * nickname and are in one of the files.
 *
 * @param is_loaded Whether a given ID is in one of the files.
 */
static void
add_named_ids(breadcrumb::possibility_collector& collector,
              const id_state_map& states,
              const std::string& curr_id,
              bool searching,
              const std::function<bool(const string_fragment&)>& is_loaded)
{
    auto add_id = [&collector, &states](const std::string& id) {
        auto id_frag = string_fragment::from_str(id);
        auto nickname = lnav::session::get_id_field(
            states, id_frag, &id_state::is_nickname);
        if (nickname) {
            collector.add_named(id_frag,
                                nickname.value(),
                                id_crumb_display(id_frag, nickname));
        }
        return nickname.has_value();
    };

    if (!searching && !curr_id.empty() && !add_id(curr_id)) {
        collector.add(string_fragment::from_str(curr_id));
    }
    for (const auto& [id, state] : states) {
        if (state.has_nickname() && is_loaded(string_fragment::from_str(id))) {
            add_id(id);
        }
    }
}

void
logfile_sub_source::text_crumbs_for_line(int line,
                                         std::vector<breadcrumb::crumb>& crumbs)
{
    text_sub_source::text_crumbs_for_line(line, crumbs);

    if (this->lss_filtered_index.empty() || this->lss_indexing_in_progress) {
        return;
    }

    auto vl = vis_line_t(line);
    auto bmc = this->get_bookmark_metadata_context(
        vl, bookmark_metadata::categories::partition);
    if (bmc.bmc_current_metadata) {
        const auto& name = bmc.bmc_current_metadata.value()->bm_name;
        auto key = to_anchor_string(name);
        auto display = attr_line_t()
                           .append("\u2291 "_symbol)
                           .append(lnav::roles::variable(name))
                           .move();
        crumbs.emplace_back(
            key,
            display,
            [this](string_fragment) -> std::vector<breadcrumb::possibility> {
                auto& vb = this->tss_view->get_bookmarks();
                const auto& bv = vb[&textview_curses::BM_PARTITION];
                std::vector<breadcrumb::possibility> retval;

                for (const auto& vl : bv.bv_tree) {
                    auto meta_opt = this->find_bookmark_metadata(vl);
                    if (!meta_opt || meta_opt.value()->bm_name.empty()) {
                        continue;
                    }

                    const auto& name = meta_opt.value()->bm_name;
                    retval.emplace_back(to_anchor_string(name), name);
                }

                return retval;
            },
            [ec = this->lss_exec_context](const auto& part) {
                auto cmd = fmt::format(FMT_STRING(":goto {}"),
                                       part.template get<std::string>());
                ec->execute(INTERNAL_SRC_LOC, cmd);
            });
    }

    auto line_pair_opt = this->find_line_with_file(vl);
    if (!line_pair_opt) {
        return;
    }
    auto line_pair = line_pair_opt.value();
    auto& lf = line_pair.first;
    auto format = lf->get_format();
    char ts[64];

    sql_strftime(ts, sizeof(ts), line_pair.second->get_timeval(), 'T');

    crumbs.emplace_back(std::string(ts),
                        timestamp_poss,
                        [ec = this->lss_exec_context](const auto& ts) {
                            auto cmd
                                = fmt::format(FMT_STRING(":goto {}"),
                                              ts.template get<std::string>());
                            ec->execute(INTERNAL_SRC_LOC, cmd);
                        });
    crumbs.back().c_expected_input
        = breadcrumb::crumb::expected_input_t::anything;
    crumbs.back().c_search_placeholder = "(Enter an absolute or relative time)";

    auto format_name = format->get_name().to_string();

    crumbs.emplace_back(
        format_name,
        attr_line_t().append(format_name),
        [this](string_fragment) -> std::vector<breadcrumb::possibility> {
            return this->lss_files
                | lnav::itertools::filter_in([](const auto& file_data) {
                       return file_data->is_visible();
                   })
                | lnav::itertools::map(&logfile_data::get_file_ptr)
                | lnav::itertools::map(&logfile::get_format_name)
                | lnav::itertools::unique()
                | lnav::itertools::map([](const auto& elem) {
                       return breadcrumb::possibility{
                           elem.to_string(),
                       };
                   })
                | lnav::itertools::to_vector();
        },
        [ec = this->lss_exec_context](const auto& format_name) {
            static const std::string MOVE_STMT = R"(;UPDATE lnav_views
     SET selection = ifnull(
         (SELECT log_line FROM all_logs WHERE log_format = $format_name LIMIT 1),
         (SELECT raise_error(
            'Could not find format: ' || $format_name,
            'The corresponding log messages might have been filtered out'))
       )
     WHERE name = 'log'
)";

            ec->execute_with(
                INTERNAL_SRC_LOC,
                MOVE_STMT,
                std::make_pair("format_name",
                               format_name.template get<std::string>()));
        });

    auto msg_start_iter = lf->message_start(line_pair.second);
    auto file_line_number = std::distance(lf->begin(), msg_start_iter);
    crumbs.emplace_back(
        lf->get_unique_path(),
        to_display(lf).appendf(FMT_STRING("[{:L}]"), file_line_number),
        [this](string_fragment) -> std::vector<breadcrumb::possibility> {
            return this->lss_files
                | lnav::itertools::filter_in([](const auto& file_data) {
                       return file_data->is_visible();
                   })
                | lnav::itertools::map([](const auto& file_data) {
                       return breadcrumb::possibility{
                           file_data->get_file_ptr()->get_unique_path(),
                           to_display(file_data->get_file()),
                       };
                   });
        },
        [ec = this->lss_exec_context](const auto& uniq_path) {
            static const std::string MOVE_STMT = R"(;UPDATE lnav_views
     SET selection = ifnull(
          (SELECT log_line FROM all_logs WHERE log_unique_path = $uniq_path LIMIT 1),
          (SELECT raise_error(
            'Could not find file: ' || $uniq_path,
            'The corresponding log messages might have been filtered out'))
         )
     WHERE name = 'log'
)";

            ec->execute_with(
                INTERNAL_SRC_LOC,
                MOVE_STMT,
                std::make_pair("uniq_path",
                               uniq_path.template get<std::string>()));
        });

    shared_buffer sb;
    logline_value_vector values;
    auto& sbr = values.lvv_sbr;

    lf->read_full_message(msg_start_iter, sbr);
    attr_line_t al(to_string(sbr));
    if (!sbr.get_metadata().m_valid_utf) {
        scrub_to_utf8(al.al_string.data(), al.al_string.length());
    }
    if (sbr.get_metadata().m_has_ansi) {
        // bleh
        scrub_ansi_string(al.get_string(), &al.al_attrs);
        sbr.share(sb, al.al_string.data(), al.al_string.size());
    }
    format->annotate(lf.get(), file_line_number, al.get_attrs(), values);

    {
        static const std::string MOVE_STMT = R"(;UPDATE lnav_views
          SET selection = ifnull(
            (SELECT log_line FROM all_logs WHERE log_thread_id = $tid LIMIT 1),
            (SELECT raise_error('Could not find thread ID: ' || $tid,
                                'The corresponding log messages might have been filtered out')))
          WHERE name = 'log'
        )";
        static constexpr auto ELLIPSIS = "\u22ef"_frag;

        auto tid_display = values.lvv_thread_id_value.has_value()
            ? id_crumb_display(
                  values.lvv_thread_id_value.value(),
                  lnav::session::get_id_field(session_data.sd_thread_states,
                                              values.lvv_thread_id_value.value(),
                                              &id_state::is_nickname))
            : attr_line_t().append(lnav::roles::hidden(ELLIPSIS));
        crumbs.emplace_back(
            (values.lvv_thread_id_value.has_value()
                 ? values.lvv_thread_id_value.value()
                 : ""_frag)
                .to_string(),
            attr_line_t()
                .append(ui_icon_t::thread)
                .append(" ")
                .append(tid_display),
            [this,
             curr_tid
             = values.lvv_thread_id_value.value_or(""_frag).to_string()](
                string_fragment search)
                -> std::vector<breadcrumb::possibility> {
                breadcrumb::possibility_collector collector(search);

                add_named_ids(
                    collector,
                    session_data.sd_thread_states,
                    curr_tid,
                    !search.empty(),
                    [this](const auto& id) {
                        for (const auto& file_data : this->lss_files) {
                            if (file_data->get_file_ptr() == nullptr) {
                                continue;
                            }
                            safe::ReadAccess<logfile::safe_thread_id_state> r_map(
                                file_data->get_file_ptr()->get_thread_ids());
                            if (r_map->ltis_tid_ranges.find(id)
                                != r_map->ltis_tid_ranges.end())
                            {
                                return true;
                            }
                        }
                        return false;
                    });
                for (const auto& file_data : this->lss_files) {
                    if (file_data->get_file_ptr() == nullptr) {
                        continue;
                    }
                    safe::ReadAccess<logfile::safe_thread_id_state> r_tid_map(
                        file_data->get_file_ptr()->get_thread_ids());

                    for (const auto& pair : r_tid_map->ltis_tid_ranges) {
                        collector.add(pair.first.to_frag());
                    }
                }

                return collector.release();
            },
            [ec = this->lss_exec_context](const auto& tid) {
                ec->execute_with(
                    INTERNAL_SRC_LOC,
                    MOVE_STMT,
                    std::make_pair("tid", tid.template get<std::string>()));
            });
    }

    {
        static const std::string MOVE_STMT = R"(;UPDATE lnav_views
          SET selection = ifnull(
            (SELECT log_line FROM all_logs WHERE log_opid = $opid LIMIT 1),
            (SELECT raise_error('Could not find opid: ' || $opid,
                                'The corresponding log messages might have been filtered out')))
          WHERE name = 'log'
        )";
        static constexpr auto ELLIPSIS = "\u22ef"_frag;

        // A copy, since the possibilities are gathered after values is gone.
        auto curr_opid = values.lvv_opid_value.value_or(""_frag).to_string();
        auto opid_display = values.lvv_opid_value.has_value()
            ? id_crumb_display(
                  values.lvv_opid_value.value(),
                  lnav::session::get_id_field(session_data.sd_opid_states,
                                              values.lvv_opid_value.value(),
                                              &id_state::is_nickname))
            : attr_line_t().append(lnav::roles::hidden(ELLIPSIS));
        crumbs.emplace_back(
            curr_opid,
            attr_line_t().append(opid_display),
            [this, curr_opid](string_fragment search)
                -> std::vector<breadcrumb::possibility> {
                breadcrumb::possibility_collector collector(search);

                add_named_ids(
                    collector,
                    session_data.sd_opid_states,
                    curr_opid,
                    !search.empty(),
                    [this](const auto& id) {
                        for (const auto& file_data : this->lss_files) {
                            if (file_data->get_file_ptr() == nullptr) {
                                continue;
                            }
                            safe::ReadAccess<logfile::safe_opid_state> r_map(
                                file_data->get_file_ptr()->get_opids());
                            if (r_map->los_opid_ranges.find(id)
                                != r_map->los_opid_ranges.end())
                            {
                                return true;
                            }
                        }
                        return false;
                    });
                for (const auto& file_data : this->lss_files) {
                    if (file_data->get_file_ptr() == nullptr) {
                        continue;
                    }
                    safe::ReadAccess<logfile::safe_opid_state> r_opid_map(
                        file_data->get_file_ptr()->get_opids());

                    for (const auto& pair : r_opid_map->los_opid_ranges) {
                        collector.add(pair.first.to_frag());
                    }
                }

                return collector.release();
            },
            [ec = this->lss_exec_context](const auto& opid) {
                ec->execute_with(
                    INTERNAL_SRC_LOC,
                    MOVE_STMT,
                    std::make_pair("opid", opid.template get<std::string>()));
            });
    }

    auto sf = string_fragment::from_str(al.get_string());
    auto body_opt = get_string_attr(al.get_attrs(), SA_BODY);
    auto nl_pos_opt = sf.find('\n');
    auto msg_line_number = std::distance(msg_start_iter, line_pair.second);
    auto line_from_top = line - msg_line_number;
    if (body_opt && nl_pos_opt) {
        if (this->lss_token_meta_line != file_line_number
            || this->lss_token_meta_size != sf.length())
        {
            if (body_opt->saw_string_attr->sa_range.length() < 128 * 1024) {
                this->lss_token_meta
                    = lnav::document::discover(al)
                          .over_range(
                              body_opt.value().saw_string_attr->sa_range)
                          .perform();
                // XXX discover_structure() changes `al`, have to recompute
                // stuff
                sf = al.to_string_fragment();
                body_opt = get_string_attr(al.get_attrs(), SA_BODY);
            } else {
                this->lss_token_meta = lnav::document::metadata{};
            }
            this->lss_token_meta_line = file_line_number;
            this->lss_token_meta_size = sf.length();
        }

        const auto initial_size = crumbs.size();
        auto sf_body
            = sf.sub_range(body_opt->saw_string_attr->sa_range.lr_start,
                           body_opt->saw_string_attr->sa_range.lr_end);
        file_off_t line_offset = body_opt->saw_string_attr->sa_range.lr_start;
        file_off_t line_end_offset = sf.length();
        ssize_t line_number = 0;

        for (const auto& sf_line : sf_body.split_lines()) {
            if (line_number >= msg_line_number) {
                line_end_offset = line_offset + sf_line.length();
                break;
            }
            line_number += 1;
            line_offset += sf_line.length();
        }

        this->lss_token_meta.m_sections_tree.visit_overlapping(
            line_offset,
            line_end_offset,
            [this,
             initial_size,
             meta = &this->lss_token_meta,
             &crumbs,
             line_from_top](const auto& iv) {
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
                    [this, curr_node, path, line_from_top](const auto& key) {
                        if (!curr_node) {
                            return;
                        }
                        auto* parent_node = curr_node.value()->hn_parent;
                        if (parent_node == nullptr) {
                            return;
                        }
                        key.match(
                            [parent_node](const std::string& str) {
                                return parent_node->find_line_number(str);
                            },
                            [parent_node](size_t index) {
                                return parent_node->find_line_number(index);
                            })
                            | [this, line_from_top](auto line_number) {
                                  this->tss_view->set_selection(
                                      vis_line_t(line_from_top + line_number));
                              };
                    });
                if (curr_node
                    && !curr_node.value()->hn_parent->is_named_only()) {
                    auto node = lnav::document::hier_node::lookup_path(
                        meta->m_sections_root.get(), path);

                    crumbs.back().c_expected_input
                        = curr_node.value()
                              ->hn_parent->hn_named_children.empty()
                        ? breadcrumb::crumb::expected_input_t::index
                        : breadcrumb::crumb::expected_input_t::index_or_exact;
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
            this->lss_token_meta.m_sections_root.get(), path);

        if (node && !node.value()->hn_children.empty()) {
            auto poss_provider = [curr_node = node.value()](string_fragment) {
                std::vector<breadcrumb::possibility> retval;
                for (const auto& child : curr_node->hn_named_children) {
                    retval.emplace_back(child.first);
                }
                return retval;
            };
            auto path_performer
                = [this, curr_node = node.value(), line_from_top](
                      const breadcrumb::crumb::key_t& value) {
                      value.match(
                          [curr_node](const std::string& str) {
                              return curr_node->find_line_number(str);
                          },
                          [curr_node](size_t index) {
                              return curr_node->find_line_number(index);
                          })
                          | [this, line_from_top](size_t line_number) {
                                this->tss_view->set_selection(
                                    vis_line_t(line_from_top + line_number));
                            };
                  };
            crumbs.emplace_back("", "\u22ef", poss_provider, path_performer);
            crumbs.back().c_expected_input
                = node.value()->hn_named_children.empty()
                ? breadcrumb::crumb::expected_input_t::index
                : breadcrumb::crumb::expected_input_t::index_or_exact;
        }
    }
}

void
logfile_sub_source::quiesce()
{
    for (auto& ld : this->lss_files) {
        auto* lf = ld->get_file_ptr();

        if (lf == nullptr) {
            continue;
        }

        lf->quiesce();
    }
}

bookmark_metadata&
logfile_sub_source::get_bookmark_metadata(content_line_t cl)
{
    auto line_pair = this->find_line_with_file(cl).value();
    auto line_number = static_cast<uint32_t>(
        std::distance(line_pair.first->begin(), line_pair.second));

    return line_pair.first->get_bookmark_metadata()[line_number];
}

logfile_sub_source::bookmark_metadata_context
logfile_sub_source::get_bookmark_metadata_context(
    vis_line_t vl, bookmark_metadata::categories desired) const
{
    const auto& vb = this->tss_view->get_bookmarks();
    const auto& bv = vb[desired == bookmark_metadata::categories::partition
                            ? &textview_curses::BM_PARTITION
                            : &textview_curses::BM_META];
    auto vl_iter = bv.bv_tree.lower_bound(vl + 1_vl);

    std::optional<vis_line_t> next_line;
    for (auto next_vl_iter = vl_iter; next_vl_iter != bv.bv_tree.end();
         ++next_vl_iter)
    {
        auto bm_opt = this->find_bookmark_metadata(*next_vl_iter);
        if (!bm_opt) {
            continue;
        }

        if (bm_opt.value()->has(desired)) {
            next_line = *next_vl_iter;
            break;
        }
    }
    if (vl_iter == bv.bv_tree.begin()) {
        return bookmark_metadata_context{std::nullopt, std::nullopt, next_line};
    }

    --vl_iter;
    while (true) {
        auto bm_opt = this->find_bookmark_metadata(*vl_iter);
        if (bm_opt) {
            if (bm_opt.value()->has(desired)) {
                return bookmark_metadata_context{
                    *vl_iter, bm_opt.value(), next_line};
            }
        }

        if (vl_iter == bv.bv_tree.begin()) {
            return bookmark_metadata_context{
                std::nullopt, std::nullopt, next_line};
        }
        --vl_iter;
    }
    return bookmark_metadata_context{std::nullopt, std::nullopt, next_line};
}

std::optional<bookmark_metadata*>
logfile_sub_source::find_bookmark_metadata(content_line_t cl) const
{
    auto line_pair = this->find_line_with_file(cl).value();
    auto line_number = static_cast<uint32_t>(
        std::distance(line_pair.first->begin(), line_pair.second));

    auto& bm = line_pair.first->get_bookmark_metadata();
    auto bm_iter = bm.find(line_number);
    if (bm_iter == bm.end()) {
        return std::nullopt;
    }

    return &bm_iter->second;
}

void
logfile_sub_source::erase_bookmark_metadata(content_line_t cl)
{
    auto line_pair = this->find_line_with_file(cl).value();
    auto line_number = static_cast<uint32_t>(
        std::distance(line_pair.first->begin(), line_pair.second));

    auto& bm = line_pair.first->get_bookmark_metadata();
    auto bm_iter = bm.find(line_number);
    if (bm_iter != bm.end()) {
        bm.erase(bm_iter);
    }
}

void
logfile_sub_source::clear_bookmark_metadata()
{
    for (auto& ld : *this) {
        if (ld->get_file_ptr() == nullptr) {
            continue;
        }

        auto& bm_map = ld->get_file_ptr()->get_bookmark_metadata();
        auto iter = bm_map.begin();
        while (iter != bm_map.end()) {
            auto& meta = iter->second;
            meta.bm_comment.clear();
            meta.bm_annotations.la_pairs.clear();
            meta.bm_opid.clear();
            if (meta.bm_name_source == bookmark_metadata::meta_source::user) {
                meta.bm_name.clear();
            }
            auto tag_iter = meta.bm_tags.begin();
            while (tag_iter != meta.bm_tags.end()) {
                if (tag_iter->te_source == bookmark_metadata::meta_source::user)
                {
                    tag_iter = meta.bm_tags.erase(tag_iter);
                } else {
                    ++tag_iter;
                }
            }
            if (meta.empty(bookmark_metadata::categories::any)) {
                iter = bm_map.erase(iter);
            } else {
                ++iter;
            }
        }
    }
}

void
logfile_sub_source::increase_line_context()
{
    auto old_context = this->lss_line_context;

    switch (this->lss_line_context) {
        case line_context_t::filename:
            // nothing to do
            break;
        case line_context_t::basename:
            this->lss_line_context = line_context_t::filename;
            break;
        case line_context_t::none:
            this->lss_line_context = line_context_t::basename;
            break;
        case line_context_t::time_column:
            this->lss_line_context = line_context_t::none;
            break;
    }
    if (old_context != this->lss_line_context) {
        this->clear_line_size_cache();
    }
}

bool
logfile_sub_source::decrease_line_context()
{
    static const auto& cfg
        = injector::get<const logfile_sub_source_ns::config&>();
    auto old_context = this->lss_line_context;

    switch (this->lss_line_context) {
        case line_context_t::filename:
            this->lss_line_context = line_context_t::basename;
            break;
        case line_context_t::basename:
            this->lss_line_context = line_context_t::none;
            break;
        case line_context_t::none:
            if (cfg.c_time_column
                != logfile_sub_source_ns::time_column_feature_t::Disabled)
            {
                this->lss_line_context = line_context_t::time_column;
            }
            break;
        case line_context_t::time_column:
            break;
    }
    if (old_context != this->lss_line_context) {
        this->clear_line_size_cache();

        return true;
    }

    return false;
}

bool
logfile_sub_source::text_is_message_start(vis_line_t row)
{
    const auto* ll = this->find_line(this->at(row));

    return ll == nullptr || ll->is_message();
}

void
logfile_sub_source::text_rows_for_message(vis_line_t row,
                                          std::vector<vis_line_t>& rows_out)
{
    rows_out.emplace_back(row);

    auto msg_cl = this->at(row);
    const auto* msg_lf = this->find_file_ptr(msg_cl);
    const auto msg_line = msg_lf->begin() + msg_cl;
    const auto row_count = vis_line_t(this->lss_filtered_index.size());

    // Rows from other files with the same time can be between the message's.
    for (auto vl = row + 1_vl; vl < row_count; ++vl) {
        auto cl = this->at(vl);
        const auto* lf = this->find_file_ptr(cl);
        const auto ll = lf->begin() + cl;

        if (lf == msg_lf) {
            if (ll->is_message()) {
                break;
            }
            rows_out.emplace_back(vl);
        } else if (msg_line->get_timeval() < ll->get_timeval()) {
            break;
        }
    }
}

std::function<void()>
logfile_sub_source::push_default_display()
{
    // The members are set directly: the setters clear caches and schedule a
    // redraw, and the screen keeps these options.
    auto saved_context = this->lss_line_context;
    auto saved_time_offset = this->tas_display_time_offset;
    auto saved_breakpoints
        = std::make_shared<std::map<std::string, breakpoint_info>>();

    this->lss_line_context = line_context_t::none;
    this->tas_display_time_offset = false;
    // lnav's own breakpoints insert an icon into the line.
    saved_breakpoints->swap(this->lss_breakpoints);
    // No search-hit marker on the file bracket.
    this->lss_default_display = true;

    return [this, saved_context, saved_time_offset, saved_breakpoints] {
        this->lss_line_context = saved_context;
        this->tas_display_time_offset = saved_time_offset;
        this->lss_breakpoints.swap(*saved_breakpoints);
        this->lss_default_display = false;
    };
}

size_t
logfile_sub_source::get_filename_offset() const
{
    switch (this->lss_line_context) {
        case line_context_t::filename:
            return this->lss_filename_width;
        case line_context_t::basename:
            return this->lss_basename_width;
        default:
            return 0;
    }
}

size_t
logfile_sub_source::file_count() const
{
    size_t retval = 0;
    const_iterator iter;

    for (iter = this->cbegin(); iter != this->cend(); ++iter) {
        if (*iter != nullptr && (*iter)->get_file() != nullptr) {
            retval += 1;
        }
    }

    return retval;
}

size_t
logfile_sub_source::text_size_for_line(textview_curses& tc,
                                       int row,
                                       text_sub_source::line_flags_t flags)
{
    size_t index = row % LINE_SIZE_CACHE_SIZE;

    if (this->lss_line_size_cache[index].first != row) {
        std::string value;

        this->text_value_for_line(tc, row, value, flags);
        scrub_ansi_string(value, nullptr);
        auto line_width = string_fragment::from_str(value).column_width();
        if (this->lss_line_context == line_context_t::time_column) {
            auto time_attr
                = find_string_attr(this->lss_token_al.al_attrs, &L_TIMESTAMP);
            if (time_attr != this->lss_token_al.al_attrs.end()) {
                line_width -= time_attr->sa_range.length();
                auto format = this->lss_token_file->get_format();
                if (format->lf_level_hideable) {
                    auto level_attr = find_string_attr(
                        this->lss_token_al.al_attrs, &L_LEVEL);
                    if (level_attr != this->lss_token_al.al_attrs.end()) {
                        line_width -= level_attr->sa_range.length();
                    }
                }
            }
        }
        this->lss_line_size_cache[index].second = line_width;
        this->lss_line_size_cache[index].first = row;
    }
    return this->lss_line_size_cache[index].second;
}

bool
logfile_sub_source::fold_metric_sibling(const logfile* lf,
                                        logfile::iterator line_iter)
{
    if (!lf->get_format_ptr()->lf_is_metric || this->lss_filtered_index.empty())
    {
        return false;
    }

    const auto prev_cl
        = this->lss_index[this->lss_filtered_index.back()].value();
    uint64_t prev_line_number;
    const auto prev_ld = this->find_data(prev_cl, prev_line_number);
    const auto* prev_lf = (*prev_ld)->get_file_ptr();
    if (!prev_lf->get_format_ptr()->lf_is_metric
        || (prev_lf->begin() + prev_line_number)->get_time<>()
            != line_iter->get_time<>())
    {
        return false;
    }

    const auto row = static_cast<uint32_t>(this->lss_filtered_index.size() - 1);
    if (!this->lss_metric_folds.empty()
        && this->lss_metric_folds.back().mf_row == row)
    {
        this->lss_metric_folds.back().mf_total += 1;
    } else {
        const auto total = this->lss_metric_folds.empty()
            ? 0
            : this->lss_metric_folds.back().mf_total;
        this->lss_metric_folds.emplace_back(metric_fold{row, total + 1});
    }

    return true;
}

void
logfile_sub_source::truncate_metric_folds(size_t filtered_size)
{
    while (!this->lss_metric_folds.empty()
           && this->lss_metric_folds.back().mf_row >= filtered_size)
    {
        this->lss_metric_folds.pop_back();
    }
}

int
logfile_sub_source::get_filtered_count_for(size_t filter_index) const
{
    int retval = 0;

    for (const auto& ld : this->lss_files) {
        retval += ld->ld_filter_state.lfo_filter_state
                      .tfs_filter_hits[filter_index];
    }

    return retval;
}

bool
logfile_sub_source::row_is_filtered_out(size_t idx,
                                        uint32_t filter_in_mask,
                                        uint32_t filter_out_mask)
{
    if (!this->tss_apply_filters || idx >= this->lss_index.size()) {
        return false;
    }
    const auto cl = this->lss_index[idx].value();
    uint64_t line_number;
    auto ld = this->find_data(cl, line_number);
    if (ld == this->end()) {
        return false;
    }
    if (!(*ld)->is_visible()) {
        return true;
    }
    auto line_iter = (*ld)->get_file_ptr()->begin() + line_number;
    // check_filters() counts the lines hidden by the minimum level, which
    // is only meant to happen while the filtered index is being built.
    const auto level_filtered_count = this->tss_level_filtered_count;
    const auto retval
        = !this->check_filters(ld,
                               line_iter,
                               line_number,
                               filter_in_mask,
                               filter_out_mask,
                               this->is_msg_marked(ld, line_iter));
    this->tss_level_filtered_count = level_filtered_count;
    return retval;
}

std::optional<vis_line_t>
logfile_sub_source::row_for(const row_info& ri)
{
    auto lb = std::lower_bound(this->lss_filtered_index.begin(),
                               this->lss_filtered_index.end(),
                               ri.ri_time,
                               filtered_logline_cmp(*this));
    if (lb != this->lss_filtered_index.end()) {
        auto first_lb = lb;
        while (true) {
            auto cl = this->lss_index[*lb].value();
            if (content_line_t(ri.ri_id) == cl) {
                first_lb = lb;
                break;
            }
            auto ll = this->find_line(cl);
            if (ll->get_timeval() != ri.ri_time) {
                break;
            }
            auto next_lb = std::next(lb);
            if (next_lb == this->lss_filtered_index.end()) {
                break;
            }
            lb = next_lb;
        }

        const auto dst
            = std::distance(this->lss_filtered_index.begin(), first_lb);
        return vis_line_t(dst);
    }

    return std::nullopt;
}

std::unique_ptr<logline_window>
logfile_sub_source::window_at(vis_line_t start_vl, vis_line_t end_vl)
{
    return std::make_unique<logline_window>(*this, start_vl, end_vl);
}

std::unique_ptr<logline_window>
logfile_sub_source::window_at(vis_line_t start_vl)
{
    return std::make_unique<logline_window>(*this, start_vl, start_vl + 1_vl);
}

std::unique_ptr<logline_window>
logfile_sub_source::window_to_end(vis_line_t start_vl)
{
    return std::make_unique<logline_window>(
        *this, start_vl, vis_line_t(this->text_line_count()));
}

std::optional<vis_line_t>
logfile_sub_source::row_for_anchor(const std::string& id)
{
    if (startswith(id, "#msg")) {
        static const auto ANCHOR_RE
            = lnav::pcre2pp::code::from_const(R"(#msg([0-9a-fA-F]+)-(.+))");
        thread_local auto md = lnav::pcre2pp::match_data::unitialized();

        if (ANCHOR_RE.capture_from(id).into(md).found_p()) {
            auto scan_res = scn::scan<int64_t>(md[1]->to_string_view(), "{:x}");
            if (scan_res) {
                auto ts_low = std::chrono::microseconds{scan_res->value()};
                auto ts_high = ts_low + 1us;

                auto low_vl = this->row_for_time(to_timeval(ts_low));
                auto high_vl = this->row_for_time(to_timeval(ts_high));
                if (low_vl) {
                    // Every row at the link's time: up to the first later
                    // one, or the end when none is later.  Stopping after
                    // one row missed a message that shares its time with
                    // the last rows of the log.
                    auto lw = high_vl
                        ? this->window_at(low_vl.value(), high_vl.value())
                        : this->window_to_end(low_vl.value());

                    for (const auto& li : *lw) {
                        auto hash_res = li.get_line_hash();
                        if (hash_res.isErr()) {
                            auto errmsg = hash_res.unwrapErr();

                            log_error("unable to get line hash: %s",
                                      errmsg.c_str());
                            continue;
                        }

                        auto hash = hash_res.unwrap();
                        if (hash == md[2]) {
                            return li.get_vis_line();
                        }
                    }
                }
            }
        }

        return std::nullopt;
    }

    auto& vb = this->tss_view->get_bookmarks();
    const auto& bv = vb[&textview_curses::BM_PARTITION];

    for (const auto& vl : bv.bv_tree) {
        auto meta_opt = this->find_bookmark_metadata(vl);
        if (!meta_opt || meta_opt.value()->bm_name.empty()) {
            continue;
        }

        const auto& name = meta_opt.value()->bm_name;
        if (id == text_anchors::to_anchor_string(name)) {
            return vl;
        }
    }

    return std::nullopt;
}

std::optional<vis_line_t>
logfile_sub_source::adjacent_anchor(vis_line_t vl, text_anchors::direction dir)
{
    if (vl < this->lss_filtered_index.size()) {
        auto file_and_line_pair = this->find_line_with_file(vl);
        if (file_and_line_pair) {
            const auto& [lf, line] = file_and_line_pair.value();
            if (line->is_continued()) {
                auto retval = vl;
                switch (dir) {
                    case direction::prev: {
                        auto first_line = line;
                        while (first_line->is_continued()) {
                            --first_line;
                            retval -= 1_vl;
                        }
                        return retval;
                    }
                    case direction::next: {
                        auto first_line = line;
                        while (first_line->is_continued()) {
                            ++first_line;
                            retval += 1_vl;
                        }
                        return retval;
                    }
                }
            }
        }
    }

    auto bmc = this->get_bookmark_metadata_context(
        vl, bookmark_metadata::categories::partition);
    switch (dir) {
        case direction::prev: {
            if (bmc.bmc_current && bmc.bmc_current.value() != vl) {
                return bmc.bmc_current;
            }
            if (!bmc.bmc_current || bmc.bmc_current.value() == 0_vl) {
                return 0_vl;
            }
            auto prev_bmc = this->get_bookmark_metadata_context(
                bmc.bmc_current.value() - 1_vl,
                bookmark_metadata::categories::partition);
            if (!prev_bmc.bmc_current) {
                return 0_vl;
            }
            return prev_bmc.bmc_current;
        }
        case direction::next:
            return bmc.bmc_next_line;
    }
    return std::nullopt;
}

std::optional<std::string>
logfile_sub_source::anchor_for_row(vis_line_t vl)
{
    auto line_meta = this->get_bookmark_metadata_context(
        vl, bookmark_metadata::categories::partition);
    if (!line_meta.bmc_current || vl != line_meta.bmc_current
        || !line_meta.bmc_current_metadata
        || line_meta.bmc_current_metadata.value()->bm_name.empty())
    {
        auto lw = window_at(vl);

        for (const auto& li : *lw) {
            auto hash_res = li.get_line_hash();
            if (hash_res.isErr()) {
                auto errmsg = hash_res.unwrapErr();
                log_error("unable to compute line hash: %s", errmsg.c_str());
                break;
            }
            auto hash = hash_res.unwrap();
            auto retval = fmt::format(FMT_STRING("#msg{:016x}-{}"),
                                      li.get_logline().get_time<>().count(),
                                      hash);

            return retval;
        }

        return std::nullopt;
    }

    return to_anchor_string(line_meta.bmc_current_metadata.value()->bm_name);
}

std::unordered_set<std::string>
logfile_sub_source::get_anchors()
{
    auto& vb = this->tss_view->get_bookmarks();
    const auto& bv = vb[&textview_curses::BM_PARTITION];
    std::unordered_set<std::string> retval;

    for (const auto& vl : bv.bv_tree) {
        auto meta_opt = this->find_bookmark_metadata(vl);
        if (!meta_opt || meta_opt.value()->bm_name.empty()) {
            continue;
        }

        const auto& name = meta_opt.value()->bm_name;
        retval.emplace(text_anchors::to_anchor_string(name));
    }

    return retval;
}

bool
logfile_sub_source::text_handle_mouse(
    textview_curses& tc,
    const listview_curses::display_line_content_t& mouse_line,
    mouse_event& me)
{
    if (mouse_line.is<listview_curses::static_overlay_content>()
        && this->text_line_count() > 0)
    {
        auto top = tc.get_top();
        if (top > 0) {
            auto win = this->window_at(top - 1_vl);
            for (const auto& li : *win) {
                tc.set_top(li.get_vis_line());
                tc.set_selection(li.get_vis_line());
                return true;
            }
        }
    }

    if (tc.get_overlay_selection()) {
        auto nci = ncinput{};
        if (me.is_click_in(mouse_button_t::BUTTON_LEFT, 2, 4)) {
            nci.id = ' ';
            nci.eff_text[0] = ' ';
            this->list_input_handle_key(tc, nci);
        } else if (me.is_click_in(mouse_button_t::BUTTON_LEFT, 5, 6)) {
            nci.id = '#';
            nci.eff_text[0] = '#';
            this->list_input_handle_key(tc, nci);
        }
    }
    return true;
}

void
logfile_sub_source::reload_config(error_reporter&)
{
    static const auto& cfg
        = injector::get<const logfile_sub_source_ns::config&>();

    switch (cfg.c_time_column) {
        case logfile_sub_source_ns::time_column_feature_t::Default:
            if (this->lss_line_context == line_context_t::none) {
                this->lss_line_context = line_context_t::time_column;
            }
            break;
        case logfile_sub_source_ns::time_column_feature_t::Disabled:
            if (this->lss_line_context == line_context_t::time_column) {
                this->lss_line_context = line_context_t::none;
            }
            break;
        case logfile_sub_source_ns::time_column_feature_t::Enabled:
            break;
    }
}

void
logfile_sub_source::add_id_values()
{
    auto& al = this->lss_token_al;
    const auto& values = this->lss_token_values;
    auto ids = std::vector<string_attr>{};
    std::optional<line_range> src_loc;
    std::optional<line_range> src_file;
    std::optional<line_range> src_line;

    for (const auto& sa : al.al_attrs) {
        if (sa.sa_type == &SA_SRC_LOC) {
            src_loc = sa.sa_range;
        } else if (sa.sa_type == &SA_SRC_FILE) {
            src_file = sa.sa_range;
        } else if (sa.sa_type == &SA_SRC_LINE) {
            src_line = sa.sa_range;
        }
        if (sa.sa_type == &L_OPID && values.lvv_opid_value
            && !values.lvv_opid_value->empty())
        {
            ids.emplace_back(
                sa.sa_range,
                SA_OPID_VALUE.value(values.lvv_opid_value->to_string()));
        } else if (sa.sa_type == &SA_THREAD_ID && values.lvv_thread_id_value
                   && !values.lvv_thread_id_value->empty())
        {
            ids.emplace_back(sa.sa_range,
                             SA_THREAD_ID_VALUE.value(
                                 values.lvv_thread_id_value->to_string()));
        } else if (sa.sa_type == &L_LEVEL && sa.sa_range.is_valid()
                   && !sa.sa_range.empty())
        {
            ids.emplace_back(
                sa.sa_range,
                SA_LEVEL_VALUE.value(
                    level_names[this->lss_token_line->get_msg_level()]
                        .to_string()));
        }
    }
    // The source location, from the file through the line number: a JSON
    // format's one field for both, or the file and line when they are next to
    // each other, as in "file.cc:42".  Not when something else is between
    // them, which the mark would take along.
    auto loc = src_loc;
    if (!loc && src_file && src_line && src_file->is_valid()
        && src_line->is_valid() && src_file->lr_end <= src_line->lr_start
        && src_line->lr_start - src_file->lr_end <= 1)
    {
        loc = line_range{src_file->lr_start, src_line->lr_end};
    }
    if (loc && loc->is_valid() && !loc->empty() && loc->lr_end > 0
        && (size_t) loc->lr_end <= al.al_string.size())
    {
        ids.emplace_back(*loc,
                         SA_SRC_LOC_VALUE.value(al.al_string.substr(
                             loc->lr_start, loc->length())));
    }
    for (auto& id : ids) {
        al.al_attrs.emplace_back(std::move(id));
    }
}

void
logfile_sub_source::add_stack_frame_links()
{
    auto& al = this->lss_token_al;
    auto body = find_string_attr_range(al.al_attrs, &SA_BODY);
    if (!body.is_valid()) {
        // The value in a JSON log's detail line, like "  exc: <value>", so
        // that the scanner sees the start of the original line.
        body = find_string_attr_range(al.al_attrs, &SA_EXTRA_CONTENT);
    }
    if (!body.is_valid()) {
        body = line_range{0, static_cast<int>(al.al_string.size())};
    }

    auto body_sf = string_fragment::from_str_range(
        al.al_string, body.lr_start, body.lr_end);
    struct frame_link {
        line_range fl_range;
        std::string fl_command;
        /** The location as JSON, for SA_STACK_FRAME. */
        std::string fl_frame;
        /** A file:// link, when the path is a file on this machine. */
        std::string fl_href;
    };
    std::vector<frame_link> links;
    // Links can open frames from any language, even outside the source paths.
    lnav::stack_trace::for_each_frame(
        {},
        body_sf,
        [this, &links](const lnav::stack_trace::frame_view& frame) {
            auto end = frame.fv_column ? frame.fv_column->sf_end
                                       : frame.fv_line.sf_end;
            auto lr = line_range{frame.fv_file.sf_begin, end};
            for (const auto& link : links) {
                if (link.fl_range.intersects(lr)) {
                    return;
                }
            }

            auto path = frame.path();

            // As numbers, when a pattern's captures are digits.
            auto gen_number = [](yajlpp_map& root,
                                 const char* key,
                                 const string_fragment& sf) {
                int64_t num = 0;
                auto [ptr, ec] = std::from_chars(sf.begin(), sf.end(), num);
                if (ec == std::errc{} && ptr == sf.end()) {
                    root.gen(key);
                    root.gen(num);
                }
            };
            yajlpp_gen gen;
            {
                yajlpp_map root(gen);
                root.gen("path");
                root.gen(path);
                gen_number(root, "line", frame.fv_line);
                if (frame.fv_column) {
                    gen_number(root, "col", frame.fv_column.value());
                }
            }
            auto href = std::string();
            if (this->is_local_source_file(path)) {
                href = fmt::format(FMT_STRING("file://{}#L{}"),
                                   path,
                                   frame.fv_line.to_string_view());
            }
            links.emplace_back(frame_link{
                lr,
                fmt::format(FMT_STRING("|lnav-stack-frame-handler "
                                       "$mouse_button '{}' {}"),
                            shlex::escape(path),
                            frame.fv_line.to_string_view()),
                gen.to_string_fragment().to_string(),
                std::move(href),
            });
        });

    for (auto& link : links) {
        al.with_attr(
              {link.fl_range, VC_STYLE.value(text_attrs::with_underline())})
            .with_attr({link.fl_range,
                        VC_COMMAND.value(ui_command{
                            source_location{},
                            std::move(link.fl_command),
                        })})
            .with_attr({link.fl_range,
                        SA_STACK_FRAME.value(std::move(link.fl_frame))});
        if (!link.fl_href.empty()) {
            al.with_attr({link.fl_range,
                          SA_STACK_FRAME_HREF.value(std::move(link.fl_href))});
        }
    }
}

bool
logfile_sub_source::is_local_source_file(const std::string& path)
{
    // Only absolute paths: a relative one is relative to wherever the
    // program ran, not here.
    if (path.empty() || path[0] != '/') {
        return false;
    }

    // Lines are drawn over and over, so the answers are kept.  The cache is
    // dropped when it gets big, rather than tracking what's in use.
    static constexpr size_t MAX_CACHED = 1024;
    auto iter = this->lss_local_source_files.find(path);
    if (iter != this->lss_local_source_files.end()) {
        return iter->second;
    }
    if (this->lss_local_source_files.size() >= MAX_CACHED) {
        this->lss_local_source_files.clear();
    }
    std::error_code ec;
    auto exists = std::filesystem::is_regular_file(path, ec);
    this->lss_local_source_files.emplace(path, exists);
    return exists;
}

void
logfile_sub_source::clear_preview()
{
    text_sub_source::clear_preview();

    this->set_preview_sql_filter(nullptr);
    auto last = std::remove_if(this->lss_highlighters.begin(),
                               this->lss_highlighters.end(),
                               [](const auto& hl) { return hl.h_preview; });
    this->lss_highlighters.erase(last, this->lss_highlighters.end());
}

void
logfile_sub_source::add_commands_for_session(
    const std::function<void(const std::string&)>& receiver)
{
    text_sub_source::add_commands_for_session(receiver);

    auto mark_expr = this->get_sql_marker_text();
    if (!mark_expr.empty()) {
        receiver(fmt::format(FMT_STRING("mark-expr {}"), mark_expr));
    }

    for (const auto& hl : this->lss_highlighters) {
        auto cmd = "highlight-field "s;
        if (hl.h_attrs.has_style(text_attrs::style::bold)) {
            cmd += "--bold ";
        }
        if (hl.h_attrs.has_style(text_attrs::style::underline)) {
            cmd += "--underline ";
        }
        if (hl.h_attrs.has_style(text_attrs::style::blink)) {
            cmd += "--blink ";
        }
        if (hl.h_attrs.has_style(text_attrs::style::struck)) {
            cmd += "--strike ";
        }
        if (hl.h_attrs.has_style(text_attrs::style::italic)) {
            cmd += "--italic ";
        }
        cmd += hl.h_field.to_string() + " " + hl.h_regex->get_pattern();
        receiver(cmd);
    }

    for (const auto& format : log_format::get_root_formats()) {
        auto field_states = format->get_field_states();

        for (const auto& fs_pair : field_states) {
            if (!fs_pair.second.lvm_user_hidden) {
                continue;
            }

            if (fs_pair.second.lvm_user_hidden.value()) {
                receiver(fmt::format(FMT_STRING("hide-fields {}.{}"),
                                     format->get_name().to_string(),
                                     fs_pair.first.to_string()));
            } else if (fs_pair.second.lvm_hidden) {
                receiver(fmt::format(FMT_STRING("show-fields {}.{}"),
                                     format->get_name().to_string(),
                                     fs_pair.first.to_string()));
            }
        }
    }

    for (const auto& [schema_id, bp] : this->lss_breakpoints) {
        if (bp.bp_source != breakpoint_info::source_type::src_location) {
            continue;
        }
        receiver(fmt::format(FMT_STRING("breakpoint {}"), bp.bp_description));
    }
}

void
logfile_sub_source::update_filter_hash_state(hasher& h) const
{
    text_sub_source::update_filter_hash_state(h);

    for (const auto& ld : this->lss_files) {
        if (ld->get_file_ptr() == nullptr || !ld->is_visible()) {
            h.update(0);
        } else {
            h.update(1);
        }
    }
    h.update(this->tss_min_log_level);
    h.update(this->lss_marked_only);
}
