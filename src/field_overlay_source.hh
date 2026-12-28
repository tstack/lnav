/**
 * Copyright (c) 2015, Timothy Stack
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

#ifndef LNAV_FIELD_OVERLAY_SOURCE_H
#define LNAV_FIELD_OVERLAY_SOURCE_H

#include <functional>
#include <memory>
#include <optional>
#include <stack>
#include <string>
#include <vector>

#include "base/lrucache.hpp"
#include "hasher.hh"
#include "listview_curses.hh"
#include "log_data_helper.hh"
#include "logfile_sub_source.hh"
#include "text_overlay_menu.hh"

/** What has been found while the files are being discovered and indexed. */
struct discovery_stats {
    size_t ds_files{0};
    size_t ds_log_files{0};
    size_t ds_text_files{0};
    size_t ds_errors{0};
    /** The number of files for each detected format, largest first. */
    std::vector<std::pair<std::string, size_t>> ds_formats;
};

class field_overlay_source : public text_overlay_menu {
public:
    explicit field_overlay_source(logfile_sub_source& lss, text_sub_source& tss)
        : fos_lss(lss), fos_tss(tss), fos_log_helper(lss)
    {
    }

    void add_key_line_attrs(int key_size, bool last_line = false);

    void reset() override;

    bool list_static_overlay(const listview_curses& lv,
                             media_t media,
                             int y,
                             int bottom,
                             attr_line_t& value_out) override;

    std::optional<attr_line_t> list_header_for_overlay(
        const listview_curses& lv, media_t media, vis_line_t vl) override;

    void list_value_for_overlay(const listview_curses& lv,
                                vis_line_t row,
                                std::vector<attr_line_t>& value_out) override;

    void build_field_lines(const listview_curses& lv, vis_line_t row);

    /**
     * Adds every metric sample on the row, from formats whose metrics are
     * named in the data, grouped by the name before its labels.
     */
    void add_metric_samples(vis_line_t row);

    /**
     * The nearest row of metrics above `row`, which is kept at the top of
     * the view when the lines at the top are other log messages, so the
     * metrics for that time can still be seen.  Nothing when `row` is
     * itself a row of metrics, or when there is none close enough above.
     */
    std::optional<vis_line_t> metric_row_above(vis_line_t row) const;
    /**
     * A key for what the rows of metrics look like: the samples in the
     * files and the metrics the user chose to show.  Nothing when no open
     * file has metrics.
     */
    std::optional<size_t> metric_state() const;
    /**
     * Append a row for each named search that matched the message loaded into
     * fos_log_helper, along with the text it matched.
     */
    void build_search_lines(const listview_curses& lv, vis_line_t row);

    /**
     * The search tables with rows for the message, and the values of their
     * pattern's captures.
     */
    void build_search_table_lines();
    /**
     * Append the lines about `row` that are drawn under it: the applicable
     * annotations hint, the user's opid, and the row's comment, tags, and
     * annotations.  Without `mr_screen`, they are rendered with the view's
     * display options at their defaults, as lnav_view_lines() does: not
     * indented past the file-name column, without search hits, the hint, or
     * script icons.
     */
    void build_meta_line(const listview_curses& lv,
                         std::vector<attr_line_t>& dst,
                         vis_line_t row,
                         meta_render mr = {});

    void list_meta_for_row(const listview_curses& lv,
                           vis_line_t row,
                           meta_render mr,
                           std::vector<attr_line_t>& value_out) override
    {
        this->build_meta_line(lv, value_out, row, mr);
    }

    void set_show_details_in_overlay(bool val) override
    {
        this->fos_contexts.top().c_show = val;
    }

    bool get_show_details_in_overlay() const override
    {
        return this->fos_contexts.top().c_show;
    }

    struct context {
        context(std::string prefix,
                bool show,
                bool show_discovered,
                bool show_applicable_annotations)
            : c_prefix(std::move(prefix)), c_show(show),
              c_show_discovered(show_discovered),
              c_show_applicable_annotations(show_applicable_annotations)
        {
        }

        std::string c_prefix;
        bool c_show{false};
        bool c_show_discovered{true};
        bool c_show_applicable_annotations{true};
    };

    std::stack<context> fos_contexts;
    logfile_sub_source& fos_lss;
    text_sub_source& fos_tss;
    uint32_t fos_index_generation{0};
    cache::lru_cache<vis_line_t, std::optional<attr_line_t>> fos_anno_cache{
        256};
    log_data_helper fos_log_helper;
    int fos_known_key_size{0};
    int fos_unknown_key_size{0};
    std::vector<attr_line_t> fos_static_lines;
    hasher::array_t fos_static_lines_state;
    /** Shown in place of the log messages until all files have been found. */
    std::function<discovery_stats()> fos_discovery_stats;
    std::vector<attr_line_t> fos_lines;
    std::vector<attr_line_t> fos_meta_lines;
    std::optional<content_line_t> fos_header_line;
    std::optional<logfile_sub_source::line_context_t> fos_header_line_context;
    bool fos_header_has_time_offset{false};
    bool fos_header_has_time_preview{false};
    bool fos_header_has_hidden_fields{false};
    std::optional<size_t> fos_header_metric_state;

    struct row_info {
        row_info(std::optional<logline_value_meta> meta, std::string value)
            : ri_meta(std::move(meta)),
              ri_value(std::make_shared<const std::string>(std::move(value)))
        {
        }

        row_info(std::optional<logline_value_meta> meta,
                 std::shared_ptr<const std::string> value)
            : ri_meta(std::move(meta)), ri_value(std::move(value))
        {
        }

        std::optional<logline_value_meta> ri_meta;
        /**
         * The value to copy for the row.  Shared since a pretty-printed value
         * can be megabytes long and span many thousands of rows.
         */
        std::shared_ptr<const std::string> ri_value;
    };

    std::map<size_t, row_info> fos_row_to_field_meta;
};

#endif  // LNAV_FIELD_OVERLAY_SOURCE_H
