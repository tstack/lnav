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

#include <cstring>
#include <vector>

#include "views_vtab.hh"

#include <unistd.h>

#include "attr_line.ansi.hh"
#include "attr_line.html.hh"
#include "attr_line.render.hh"
#include "base/injector.bind.hh"
#include "base/lnav_log.hh"
#include "base/opt_util.hh"
#include "config.h"
#include "data_scanner.hh"
#include "lnav.hh"
#include "pretty_printer.hh"
#include "sql_help.hh"
#include "sql_util.hh"
#include "statement_filter.hh"
#include "timeline_source.hh"
#include "vtab_module_json.hh"
#include "yajlpp/yajlpp_def.hh"

using namespace lnav::roles::literals;

template<>
struct from_sqlite<lnav_view_t> {
    lnav_view_t operator()(int argc, sqlite3_value** val, int argi)
    {
        const char* view_name = (const char*) sqlite3_value_text(val[argi]);
        auto view_index_opt = view_from_string(view_name);

        if (!view_index_opt) {
            throw from_sqlite_conversion_error("lnav view name", argi);
        }

        return view_index_opt.value();
    }
};

template<>
struct from_sqlite<text_filter::type_t> {
    inline text_filter::type_t operator()(int argc,
                                          sqlite3_value** val,
                                          int argi)
    {
        const char* type_name = (const char*) sqlite3_value_text(val[argi]);

        if (strcasecmp(type_name, "in") == 0) {
            return text_filter::INCLUDE;
        }
        if (strcasecmp(type_name, "out") == 0) {
            return text_filter::EXCLUDE;
        }

        throw from_sqlite_conversion_error("value of 'in' or 'out'", argi);
    }
};

template<>
struct from_sqlite<filter_lang_t> {
    inline filter_lang_t operator()(int argc, sqlite3_value** val, int argi)
    {
        const char* type_name = (const char*) sqlite3_value_text(val[argi]);

        if (strcasecmp(type_name, "regex") == 0) {
            return filter_lang_t::REGEX;
        }
        if (strcasecmp(type_name, "sql") == 0) {
            return filter_lang_t::SQL;
        }
        if (strcasecmp(type_name, "statement") == 0) {
            return filter_lang_t::STATEMENT;
        }

        throw from_sqlite_conversion_error(
            "value of 'regex', 'sql', or 'statement'", argi);
    }
};

template<>
struct from_sqlite<std::shared_ptr<lnav::pcre2pp::code>> {
    inline std::shared_ptr<lnav::pcre2pp::code> operator()(int argc,
                                                           sqlite3_value** val,
                                                           int argi)
    {
        const char* pattern = (const char*) sqlite3_value_text(val[argi]);

        if (pattern == nullptr || pattern[0] == '\0') {
            throw sqlite_func_error("Expecting a non-empty pattern value");
        }

        auto compile_res = lnav::pcre2pp::code::from(
            string_fragment::from_c_str(pattern), PCRE2_CASELESS);

        if (compile_res.isErr()) {
            auto ce = compile_res.unwrapErr();
            throw sqlite_func_error(
                "Invalid regular expression for pattern: {} at offset {}",
                ce.get_message().c_str(),
                ce.ce_offset);
        }

        return compile_res.unwrap().to_shared();
    }
};

namespace {

const typed_json_path_container<breadcrumb::possibility>&
get_breadcrumb_possibility_handlers()
{
    static const typed_json_path_container<breadcrumb::possibility> retval = {
        yajlpp::property_handler("display_value")
            .for_field(&breadcrumb::possibility::p_display_value,
                       &attr_line_t::al_string),
    };

    return retval;
}

struct resolved_crumb {
    resolved_crumb() = default;

    resolved_crumb(std::string display_value,
                   std::string search_placeholder,
                   std::vector<breadcrumb::possibility> possibilities)
        : rc_display_value(std::move(display_value)),
          rc_search_placeholder(std::move(search_placeholder)),
          rc_possibilities(std::move(possibilities))
    {
    }

    std::string rc_display_value;
    std::string rc_search_placeholder;
    std::vector<breadcrumb::possibility> rc_possibilities;
};

const typed_json_path_container<resolved_crumb>&
get_breadcrumb_crumb_handlers()
{
    static const typed_json_path_container<resolved_crumb> retval = {
        yajlpp::property_handler("display_value")
            .for_field(&resolved_crumb::rc_display_value),
        yajlpp::property_handler("search_placeholder")
            .for_field(&resolved_crumb::rc_search_placeholder),
        yajlpp::property_handler("possibilities#")
            .for_field(&resolved_crumb::rc_possibilities)
            .with_children(get_breadcrumb_possibility_handlers()),
    };

    return retval;
}

struct top_line_meta {
    std::optional<std::string> tlm_time;
    std::optional<std::string> tlm_file;
    std::optional<std::string> tlm_anchor;
    std::vector<resolved_crumb> tlm_crumbs;
};

const typed_json_path_container<top_line_meta>&
get_top_line_meta_handlers()
{
    static const typed_json_path_container<top_line_meta> retval = {
        yajlpp::property_handler("time").for_field(&top_line_meta::tlm_time),
        yajlpp::property_handler("file").for_field(&top_line_meta::tlm_file),
        yajlpp::property_handler("anchor").for_field(
            &top_line_meta::tlm_anchor),
        yajlpp::property_handler("breadcrumbs#")
            .for_field(&top_line_meta::tlm_crumbs)
            .with_children(get_breadcrumb_crumb_handlers()),
    };

    return retval;
}

const typed_json_path_container<textview_curses::selected_text_info>&
get_selected_text_handlers()
{
    static const typed_json_path_container<line_range> line_range_handlers = {
        yajlpp::property_handler("start").for_field(&line_range::lr_start),
        yajlpp::property_handler("end").for_field(&line_range::lr_end),
    };

    static const typed_json_path_container<textview_curses::selected_text_info>
        retval = {
            yajlpp::property_handler("line").for_field(
                &textview_curses::selected_text_info::sti_line),
            yajlpp::property_handler("range")
                .for_child(&textview_curses::selected_text_info::sti_range)
                .with_children(line_range_handlers),
            yajlpp::property_handler("value").for_field(
                &textview_curses::selected_text_info::sti_value),
            yajlpp::property_handler("href").for_field(
                &textview_curses::selected_text_info::sti_href),
        };

    return retval;
}

enum class row_details_t {
    hide,
    show,
};

enum class word_wrap_t {
    none,
    normal,
};

/**
 * The lines of context to show around the lines that pass the filters, as
 * set by :filter-context.
 */
struct filter_context_options {
    std::optional<int64_t> fco_before;
    std::optional<int64_t> fco_after;

    bool empty() const
    {
        return !this->fco_before.has_value() && !this->fco_after.has_value();
    }
};

/**
 * Whether each type of row is shown in the TIMELINE view, as set by
 * :hide-in-timeline and :show-in-timeline.  A type that is not given is
 * left as it is.
 */
struct timeline_row_type_options {
    std::optional<row_details_t> trto_logfile;
    std::optional<row_details_t> trto_thread;
    std::optional<row_details_t> trto_opid;
    std::optional<row_details_t> trto_tag;
    std::optional<row_details_t> trto_partition;
    std::optional<row_details_t> trto_search;

    std::optional<row_details_t>& for_type(timeline_source::row_type rt)
    {
        switch (rt) {
            case timeline_source::row_type::logfile:
                return this->trto_logfile;
            case timeline_source::row_type::thread:
                return this->trto_thread;
            case timeline_source::row_type::opid:
                return this->trto_opid;
            case timeline_source::row_type::tag:
                return this->trto_tag;
            case timeline_source::row_type::partition:
                return this->trto_partition;
            case timeline_source::row_type::search:
                return this->trto_search;
        }

        ensure(false);
    }

    bool empty() const
    {
        return !this->trto_logfile.has_value() && !this->trto_thread.has_value()
            && !this->trto_opid.has_value() && !this->trto_tag.has_value()
            && !this->trto_partition.has_value()
            && !this->trto_search.has_value();
    }
};

struct view_options {
    std::optional<row_details_t> vo_row_details;
    std::optional<row_details_t> vo_row_time_offset;
    std::optional<int32_t> vo_overlay_focus;
    std::optional<word_wrap_t> vo_word_wrap;
    std::optional<row_details_t> vo_hidden_fields;
    std::optional<bool> vo_compact;
    filter_context_options vo_filter_context;
    timeline_row_type_options vo_row_types;

    bool empty() const
    {
        return !this->vo_row_details.has_value()
            && !this->vo_row_time_offset.has_value()
            && !this->vo_overlay_focus.has_value()
            && !this->vo_word_wrap.has_value()
            && !this->vo_hidden_fields.has_value()
            && !this->vo_compact.has_value() && this->vo_filter_context.empty()
            && this->vo_row_types.empty();
    }
};

const typed_json_path_container<view_options>&
get_view_options_handlers()
{
    static constexpr json_path_handler_base::enum_value_t ROW_DETAILS_ENUM[] = {
        {"hide"_frag, row_details_t::hide},
        {"show"_frag, row_details_t::show},

        json_path_handler_base::ENUM_TERMINATOR,
    };

    static constexpr json_path_handler_base::enum_value_t WORD_WRAP_ENUM[] = {
        {"none"_frag, word_wrap_t::none},
        {"normal"_frag, word_wrap_t::normal},

        json_path_handler_base::ENUM_TERMINATOR,
    };

    static const typed_json_path_container<filter_context_options>
        FILTER_CONTEXT_HANDLERS = {
            yajlpp::property_handler("before")
                .with_description(
                    "The number of lines to show before a line that passes "
                    "the filters")
                .for_field(&filter_context_options::fco_before),
            yajlpp::property_handler("after")
                .with_description(
                    "The number of lines to show after a line that passes "
                    "the filters")
                .for_field(&filter_context_options::fco_after),
        };

    static const typed_json_path_container<timeline_row_type_options>
        ROW_TYPE_HANDLERS = {
            yajlpp::property_handler("logfile")
                .with_enum_values(ROW_DETAILS_ENUM)
                .with_description("Show or hide the rows for files")
                .for_field(&timeline_row_type_options::trto_logfile),
            yajlpp::property_handler("thread")
                .with_enum_values(ROW_DETAILS_ENUM)
                .with_description("Show or hide the rows for threads")
                .for_field(&timeline_row_type_options::trto_thread),
            yajlpp::property_handler("opid")
                .with_enum_values(ROW_DETAILS_ENUM)
                .with_description("Show or hide the rows for operations")
                .for_field(&timeline_row_type_options::trto_opid),
            yajlpp::property_handler("tag")
                .with_enum_values(ROW_DETAILS_ENUM)
                .with_description("Show or hide the rows for tags")
                .for_field(&timeline_row_type_options::trto_tag),
            yajlpp::property_handler("partition")
                .with_enum_values(ROW_DETAILS_ENUM)
                .with_description("Show or hide the rows for partitions")
                .for_field(&timeline_row_type_options::trto_partition),
            yajlpp::property_handler("search")
                .with_enum_values(ROW_DETAILS_ENUM)
                .with_description("Show or hide the rows for searches")
                .for_field(&timeline_row_type_options::trto_search),
        };

    static const typed_json_path_container<view_options> retval = {
        yajlpp::property_handler("row-details")
            .with_enum_values(ROW_DETAILS_ENUM)
            .with_description(
                "Show or hide the details overlay for the focused row")
            .for_field(&view_options::vo_row_details),
        yajlpp::property_handler("row-time-offset")
            .with_enum_values(ROW_DETAILS_ENUM)
            .with_description(
                "Show or hide the time-offset from a row to the previous mark")
            .for_field(&view_options::vo_row_time_offset),
        yajlpp::property_handler("hidden-fields")
            .with_enum_values(ROW_DETAILS_ENUM)
            .with_description(
                "Show or hide fields that have been hidden by the user")
            .for_field(&view_options::vo_hidden_fields),
        yajlpp::property_handler("overlay-focused-line")
            .with_description("The focused line in an overlay")
            .for_field(&view_options::vo_overlay_focus),
        yajlpp::property_handler("word-wrap")
            .with_enum_values(WORD_WRAP_ENUM)
            .with_description("How to break long lines")
            .for_field(&view_options::vo_word_wrap),
        yajlpp::property_handler("compact")
            .with_description(
                "Show a single status bar at the bottom instead of the full "
                "set of bars.  Only the LOG and TEXT views support it, the "
                "PRETTY view uses the setting of the view it was opened "
                "from.")
            .for_field(&view_options::vo_compact),
        yajlpp::property_handler("filter-context")
            .with_description(
                "The lines of context to show around the lines that pass the "
                "filters, for a view that supports filtering")
            .with_path_provider<view_options>(
                [](view_options* vo, std::vector<std::string>& paths_out) {
                    // Only views that support filtering have a context.
                    if (!vo->vo_filter_context.empty()) {
                        paths_out.emplace_back("filter-context");
                    }
                })
            .for_child(&view_options::vo_filter_context)
            .with_children(FILTER_CONTEXT_HANDLERS),
        yajlpp::property_handler("row-types")
            .with_description(
                "Show or hide each type of row in the TIMELINE view")
            .with_path_provider<view_options>(
                [](view_options* vo, std::vector<std::string>& paths_out) {
                    // Only the TIMELINE view has row types.
                    if (!vo->vo_row_types.empty()) {
                        paths_out.emplace_back("row-types");
                    }
                })
            .for_child(&view_options::vo_row_types)
            .with_children(ROW_TYPE_HANDLERS),
    };

    return retval;
}

struct lnav_views : tvt_iterator_cursor<lnav_views> {
    static constexpr const char* NAME = "lnav_views";
    static constexpr const char* CREATE_STMT = R"(
-- Access lnav's views through this table.
-- Tags: views, navigation
CREATE TABLE lnav_db.lnav_views (
    name TEXT PRIMARY KEY,  -- The name of the view.
    top INTEGER,            -- The number of the line at the top of the view, starting from zero.
    left INTEGER,           -- The left position of the viewport.
    height INTEGER,         -- The height of the viewport.
    inner_height INTEGER,   -- The number of lines in the view.
    top_time DATETIME,      -- The time of the top line in the view, if the content is time-based.
    top_file TEXT,          -- The file the top line is from.
    paused INTEGER,         -- Indicates if the view is paused and will not load new data.
    search TEXT,            -- The text to search for in the view.
    filtering INTEGER,      -- Indicates if the view is applying filters.
    movement TEXT,          -- The movement mode, either 'top' or 'cursor'.
    top_meta TEXT,          -- A JSON object that contains metadata related to the top line in the view.
    selection INTEGER,      -- The number of the line that is focused for selection.
    options TEXT,           -- A JSON object that contains optional settings for this view.
    selected_text TEXT,     -- A JSON object that contains information about the text selected by the mouse in the view.
    row_details TEXT,       -- A JSON object that contains information about the focused row.
    view_details TEXT       -- A JSON object that contains view-specific metadata, such as the last SQL query run for the db view.
);
)";

    using iterator = textview_curses*;

    iterator begin() { return std::begin(lnav_data.ld_views); }

    iterator end() { return std::end(lnav_data.ld_views); }

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        lnav_view_t view_index = (lnav_view_t) std::distance(
            std::begin(lnav_data.ld_views), vc.iter);
        const auto& tc = *vc.iter;
        unsigned long width;
        vis_line_t height;

        tc.get_dimensions(height, width);
        switch (col) {
            case 0: {
                const auto& vs = lnav_view_strings[view_index];
                sqlite3_result_text(ctx, vs.data(), vs.length(), SQLITE_STATIC);
                break;
            }
            case 1:
                sqlite3_result_int(ctx, (int) tc.get_top());
                break;
            case 2:
                sqlite3_result_int(ctx, tc.get_left());
                break;
            case 3:
                sqlite3_result_int(ctx, height);
                break;
            case 4:
                sqlite3_result_int(ctx, tc.get_inner_height());
                break;
            case 5: {
                auto* time_source
                    = dynamic_cast<text_time_translator*>(tc.get_sub_source());
                auto sel = tc.get_selection();

                if (time_source != nullptr && tc.get_inner_height() > 0 && sel)
                {
                    auto top_ri_opt = time_source->time_for_row(sel.value());

                    if (top_ri_opt) {
                        char timestamp[64];

                        sql_strftime(timestamp,
                                     sizeof(timestamp),
                                     top_ri_opt->ri_time,
                                     ' ');
                        sqlite3_result_text(
                            ctx, timestamp, -1, SQLITE_TRANSIENT);
                    } else {
                        sqlite3_result_null(ctx);
                    }
                } else {
                    sqlite3_result_null(ctx);
                }
                break;
            }
            case 6: {
                to_sqlite(ctx, tc.map_top_row([](const auto& al) {
                    return get_string_attr(al.get_attrs(), L_FILE) |
                        [](const auto wrapper) {
                            auto lf = wrapper.get();

                            return std::make_optional(lf->get_filename());
                        };
                }));
                break;
            }
            case 7:
                sqlite3_result_int(ctx, tc.is_paused());
                break;
            case 8:
                to_sqlite(ctx, tc.get_current_search());
                break;
            case 9: {
                auto* tss = tc.get_sub_source();

                if (tss != nullptr && tss->tss_supports_filtering) {
                    sqlite3_result_int(ctx, tss->tss_apply_filters);
                } else {
                    sqlite3_result_int(ctx, 0);
                }
                break;
            }
            case 10: {
                sqlite3_result_text(ctx,
                                    tc.is_selectable() ? "cursor" : "top",
                                    -1,
                                    SQLITE_STATIC);
                break;
            }
            case 11: {
                static constexpr size_t MAX_POSSIBILITIES = 128;

                if (sqlite3_vtab_nochange(ctx)) {
                    return SQLITE_OK;
                }

                auto* tss = tc.get_sub_source();

                if (tss != nullptr && tss->text_line_count() > 0) {
                    auto* time_source = dynamic_cast<text_time_translator*>(
                        tc.get_sub_source());
                    auto* ta = dynamic_cast<text_anchors*>(tc.get_sub_source());
                    auto sel = tc.get_selection();
                    // Like top_time and top_file, the metadata is for the
                    // selected line, which is the top in "top" movement mode.
                    const auto meta_row = sel.value_or(tc.get_top());
                    std::vector<breadcrumb::crumb> crumbs;

                    tss->text_crumbs_for_line(meta_row, crumbs);

                    top_line_meta tlm;
                    if (sel && time_source != nullptr) {
                        auto top_ri_opt
                            = time_source->time_for_row(sel.value());

                        if (top_ri_opt) {
                            char timestamp[64];

                            sql_strftime(timestamp,
                                         sizeof(timestamp),
                                         top_ri_opt->ri_time,
                                         ' ');
                            tlm.tlm_time = timestamp;
                        }
                    }
                    if (ta != nullptr) {
                        tlm.tlm_anchor = ta->anchor_for_row(meta_row);
                    }
                    tlm.tlm_file = tc.map_top_row([](const auto& al) {
                        return get_string_attr(al.get_attrs(), L_FILE) |
                            [](const auto wrapper) {
                                auto lf = wrapper.get();

                                return std::make_optional(lf->get_filename());
                            };
                    });
                    for (const auto& crumb : crumbs) {
                        auto poss
                            = crumb.c_possibility_provider(string_fragment{});
                        if (poss.size() > MAX_POSSIBILITIES) {
                            poss.resize(MAX_POSSIBILITIES);
                        }
                        tlm.tlm_crumbs.emplace_back(
                            crumb.c_display_value.get_string(),
                            crumb.c_search_placeholder,
                            std::move(poss));
                    }
                    to_sqlite(ctx,
                              get_top_line_meta_handlers().to_json_string(tlm));
                } else {
                    sqlite3_result_null(ctx);
                }
                break;
            }
            case 12: {
                auto sel = tc.get_selection();
                if (sel) {
                    sqlite3_result_int(ctx, (int) sel.value());
                } else {
                    sqlite3_result_null(ctx);
                }
                break;
            }
            case 13: {
                if (sqlite3_vtab_nochange(ctx)) {
                    return SQLITE_OK;
                }

                auto* text_accel_p
                    = dynamic_cast<text_accel_source*>(tc.get_sub_source());
                auto vo = view_options{};

                vo.vo_word_wrap = tc.get_word_wrap() ? word_wrap_t::normal
                                                     : word_wrap_t::none;
                vo.vo_hidden_fields = tc.get_hide_fields()
                    ? row_details_t::hide
                    : row_details_t::show;
                if (tc.is_compactable()) {
                    vo.vo_compact = tc.get_compact();
                }
                if (tc.get_overlay_source()) {
                    auto ov_sel = tc.get_overlay_selection();

                    vo.vo_row_details
                        = tc.get_overlay_source()->get_show_details_in_overlay()
                        ? row_details_t::show
                        : row_details_t::hide;
                    if (ov_sel) {
                        vo.vo_overlay_focus = ov_sel.value();
                    }
                }
                if (text_accel_p != nullptr) {
                    vo.vo_row_time_offset
                        = text_accel_p->is_time_offset_enabled()
                        ? row_details_t::show
                        : row_details_t::hide;
                }
                const auto* opt_tss = tc.get_sub_source();
                if (opt_tss != nullptr && opt_tss->tss_supports_filtering) {
                    vo.vo_filter_context.fco_before
                        = opt_tss->tss_context_before;
                    vo.vo_filter_context.fco_after = opt_tss->tss_context_after;
                }
                if (view_index == LNV_TIMELINE) {
                    const auto* ts
                        = static_cast<const timeline_source*>(opt_tss);

                    for (const auto rt : timeline_source::ALL_ROW_TYPES) {
                        vo.vo_row_types.for_type(rt)
                            = ts->is_row_type_visible(rt) ? row_details_t::show
                                                          : row_details_t::hide;
                    }
                }

                if (vo.empty()) {
                    sqlite3_result_null(ctx);
                } else {
                    to_sqlite(ctx,
                              get_view_options_handlers().to_json_string(vo));
                }
                break;
            }
            case 14: {
                if (tc.tc_selected_text) {
                    to_sqlite(ctx,
                              get_selected_text_handlers().to_json_string(
                                  tc.tc_selected_text.value()));
                } else {
                    sqlite3_result_null(ctx);
                }
                break;
            }
            case 15: {
                auto* tdp
                    = dynamic_cast<text_detail_provider*>(tc.get_sub_source());
                if (tdp == nullptr) {
                    sqlite3_result_null(ctx);
                } else {
                    auto dets = tdp->text_row_details(tc);
                    if (!dets) {
                        sqlite3_result_null(ctx);
                    } else {
                        to_sqlite(ctx, std::move(dets.value()));
                    }
                }
                break;
            }
            case 16: {
                auto* tss = tc.get_sub_source();
                if (tss == nullptr) {
                    sqlite3_result_null(ctx);
                } else {
                    auto dets = tss->text_view_details();
                    if (!dets) {
                        sqlite3_result_null(ctx);
                    } else {
                        to_sqlite(ctx, dets.value());
                    }
                }
                break;
            }
        }

        return SQLITE_OK;
    }

    int delete_row(sqlite3_vtab* tab, sqlite3_int64 rowid)
    {
        tab->zErrMsg = sqlite3_mprintf(
            "Rows cannot be deleted from the lnav_views table");
        return SQLITE_ERROR;
    }

    int insert_row(sqlite3_vtab* tab, sqlite3_int64& rowid_out)
    {
        tab->zErrMsg = sqlite3_mprintf(
            "Rows cannot be inserted into the lnav_views table");
        return SQLITE_ERROR;
    }

    int update_row(sqlite3_vtab* tab,
                   sqlite3_int64& index,
                   const char* name,
                   int64_t top_row,
                   int64_t left,
                   int64_t height,
                   int64_t inner_height,
                   const char* top_time,
                   const char* top_file,
                   bool is_paused,
                   const char* search,
                   bool do_filtering,
                   string_fragment movement,
                   const char* top_meta,
                   std::optional<int64_t> selection,
                   std::optional<string_fragment> options,
                   std::optional<string_fragment> selected_text,
                   std::optional<string_fragment> row_details,
                   std::optional<string_fragment> view_details)
    {
        auto& tc = lnav_data.ld_views[index];
        auto* time_source
            = dynamic_cast<text_time_translator*>(tc.get_sub_source());
        auto* text_accel_p
            = dynamic_cast<text_accel_source*>(tc.get_sub_source());
        view_options vo;

        if (options) {
            static const intern_string_t OPTIONS_SRC
                = intern_string::lookup("options");

            auto parse_res = get_view_options_handlers()
                                 .parser_for(OPTIONS_SRC)
                                 .of(options.value());
            if (parse_res.isErr()) {
                auto errmsg = parse_res.unwrapErr();

                set_vtable_errmsg(tab, errmsg[0]);
                return SQLITE_ERROR;
            }

            vo = parse_res.unwrap();

            // Checked before anything else is changed, so a bad value does
            // not leave the update half done.
            if (!vo.vo_filter_context.empty()) {
                const auto* fc_tss = tc.get_sub_source();

                if (fc_tss == nullptr || !fc_tss->tss_supports_filtering) {
                    auto um
                        = lnav::console::user_message::error(
                              attr_line_t("Invalid ")
                                  .append_quoted("filter-context"_symbol)
                                  .append(" option"))
                              .with_reason(attr_line_t("The ")
                                               .append(lnav::roles::symbol(
                                                   lnav_view_strings[index]))
                                               .append(" view does not "
                                                       "support filtering"))
                              .move();
                    set_vtable_errmsg(tab, um);
                    return SQLITE_ERROR;
                }
                if (vo.vo_filter_context.fco_before.value_or(0) < 0
                    || vo.vo_filter_context.fco_after.value_or(0) < 0)
                {
                    auto um = lnav::console::user_message::error(
                                  attr_line_t("Invalid ")
                                      .append_quoted("filter-context"_symbol)
                                      .append(" option"))
                                  .with_reason(
                                      "The number of lines of context "
                                      "cannot be negative")
                                  .move();
                    set_vtable_errmsg(tab, um);
                    return SQLITE_ERROR;
                }
            }
            if (vo.vo_compact && !tc.is_compactable()) {
                auto um = lnav::console::user_message::error(
                              attr_line_t("Invalid ")
                                  .append_quoted("compact"_symbol)
                                  .append(" option"))
                              .with_reason(
                                  "The compact UI can only be set for the "
                                  "LOG and TEXT views")
                              .with_help("The PRETTY view uses the setting of "
                                         "the view that it was opened from")
                              .move();
                set_vtable_errmsg(tab, um);
                return SQLITE_ERROR;
            }
            if (!vo.vo_row_types.empty() && index != LNV_TIMELINE) {
                auto um = lnav::console::user_message::error(
                              attr_line_t("Invalid ")
                                  .append_quoted("row-types"_symbol)
                                  .append(" option"))
                              .with_reason(
                                  "Row types can only be set for the "
                                  "TIMELINE view")
                              .move();
                set_vtable_errmsg(tab, um);
                return SQLITE_ERROR;
            }
        }

        if (tc.get_top() != top_row) {
            log_debug(
                "setting top for %s to %lld", tc.get_title().c_str(), top_row);
            tc.set_top(vis_line_t(top_row));
            if (!tc.is_selectable()) {
                selection = top_row;
            }
        } else if (top_time != nullptr && time_source != nullptr
                   && selection == tc.get_selection())
        {
            auto sel = tc.get_selection();
            date_time_scanner dts;
            timeval tv;

            log_debug("setting top time for %s to %s",
                      tc.get_title().c_str(),
                      top_time);
            if (!dts.convert_to_timeval(top_time, -1, nullptr, tv)) {
                auto um = lnav::console::user_message::error(
                              attr_line_t("Invalid ")
                                  .append_quoted("top_time"_symbol)
                                  .append(" value"))
                              .with_reason(
                                  attr_line_t("Unrecognized time value: ")
                                      .append(lnav::roles::string(top_time)))
                              .move();
                set_vtable_errmsg(tab, um);
                return SQLITE_ERROR;
            }
            if (!sel) {
                log_debug("  %s has no rows to move to the time",
                          tc.get_title().c_str());
            } else {
                auto last_ri_opt = time_source->time_for_row(sel.value());

                if (last_ri_opt) {
                    auto last_time = last_ri_opt->ri_time;
                    if (tv != last_time) {
                        time_source->row_for_time(tv) |
                            [&tc, &selection](auto row) {
                                log_debug("setting top for %s to %d from time",
                                          tc.get_title().c_str(),
                                          (int) row);
                                selection = row;
                                tc.set_selection(row);
                            };
                        if (!tc.is_selectable()) {
                            selection = tc.get_top();
                        }
                    }
                } else {
                    log_warning("  could not get for time top row of %s",
                                tc.get_title().c_str());
                }
            }
        }
        if (tc.get_selection() != selection) {
            tc.set_selection(vis_line_t(selection.value_or(-1_vl)));
        }
        if (top_meta != nullptr) {
            static const intern_string_t SQL_SRC
                = intern_string::lookup("top_meta");

            auto parse_res
                = get_top_line_meta_handlers().parser_for(SQL_SRC).of(
                    string_fragment::from_c_str(top_meta));
            if (parse_res.isErr()) {
                auto errmsg = parse_res.unwrapErr();

                set_vtable_errmsg(tab, errmsg[0]);
                return SQLITE_ERROR;
            }

            auto tlm = parse_res.unwrap();

            if (index == LNV_TEXT && tlm.tlm_file) {
                if (!lnav_data.ld_text_source.to_front(tlm.tlm_file.value())) {
                    auto um
                        = lnav::console::user_message::error(
                              attr_line_t("Invalid ")
                                  .append_quoted("top_meta.file"_symbol)
                                  .append(" value"))
                              .with_reason(attr_line_t("Unknown text file: ")
                                               .append(lnav::roles::file(
                                                   tlm.tlm_file.value())))
                              .move();
                    set_vtable_errmsg(tab, um);
                    return SQLITE_ERROR;
                }
            }

            auto* ta = dynamic_cast<text_anchors*>(tc.get_sub_source());
            if (ta != nullptr && tlm.tlm_anchor
                && !tlm.tlm_anchor.value().empty())
            {
                auto req_anchor = tlm.tlm_anchor.value();
                auto req_anchor_top = ta->row_for_anchor(req_anchor);
                if (req_anchor_top) {
                    auto curr_anchor = ta->anchor_for_row(
                        tc.get_selection().value_or(tc.get_top()));

                    if (!curr_anchor || curr_anchor.value() != req_anchor) {
                        tc.set_selection(req_anchor_top.value());
                    }
                } else {
                    auto um
                        = lnav::console::user_message::error(
                              attr_line_t("Invalid ")
                                  .append_quoted("top_meta.anchor"_symbol)
                                  .append(" value"))
                              .with_reason(
                                  attr_line_t("Unknown anchor: ")
                                      .append(lnav::roles::symbol(req_anchor)))
                              .move();
                    set_vtable_errmsg(tab, um);
                    return SQLITE_ERROR;
                }
            }
        }
        if (movement == "top" && tc.is_selectable()) {
            tc.set_selectable(false);
        } else if (movement == "cursor" && !tc.is_selectable()) {
            // First, toggle modes, otherwise get_selection() returns top
            tc.set_selectable(true);

            auto cur_sel = tc.get_selection();
            auto cur_top = tc.get_top();
            auto cur_bot = tc.get_bottom() - tc.get_tail_space();

            if (cur_sel < cur_top) {
                tc.set_selection(cur_top);
            } else if (cur_sel > cur_bot) {
                tc.set_selection(cur_bot);
            }
        }
        if (vo.vo_row_details && tc.get_overlay_source()) {
            auto enable = vo.vo_row_details.value() == row_details_t::show;
            tc.set_show_details_in_overlay(enable);
            tc.set_needs_update();
        }
        if (vo.vo_overlay_focus && tc.get_overlay_source()) {
            tc.set_overlay_selection(vis_line_t(vo.vo_overlay_focus.value()));
        }
        if (vo.vo_word_wrap) {
            auto wrap_words = vo.vo_word_wrap.value() == word_wrap_t::normal;
            tc.set_word_wrap(wrap_words);
            if (wrap_words) {
                left = 0;  // reset horizontal scroll position
            }
        }
        if (vo.vo_hidden_fields) {
            tc.set_hide_fields(vo.vo_hidden_fields.value()
                               == row_details_t::hide);
        }
        if (vo.vo_compact) {
            set_compact_ui(tc, vo.vo_compact.value());
        }
        if (!vo.vo_filter_context.empty()) {
            auto* fc_tss = tc.get_sub_source();
            const auto before
                = static_cast<size_t>(vo.vo_filter_context.fco_before.value_or(
                    fc_tss->tss_context_before));
            const auto after
                = static_cast<size_t>(vo.vo_filter_context.fco_after.value_or(
                    fc_tss->tss_context_after));

            // The current values come back from an UPDATE that sets the
            // options, so only refilter when they changed.
            if (before != fc_tss->tss_context_before
                || after != fc_tss->tss_context_after)
            {
                fc_tss->tss_context_before = before;
                fc_tss->tss_context_after = after;
                fc_tss->text_filters_changed();
                tc.reload_data();
                update_filtered_status(fc_tss);
                lnav_data.ld_status[LNS_FILTER].set_needs_update();
            }
        }
        if (!vo.vo_row_types.empty()) {
            auto* ts = static_cast<timeline_source*>(tc.get_sub_source());
            auto changed = !ts->ts_preview_hidden_row_types.empty();

            ts->ts_preview_hidden_row_types.clear();
            for (const auto rt : timeline_source::ALL_ROW_TYPES) {
                const auto& opt = vo.vo_row_types.for_type(rt);
                if (!opt) {
                    continue;
                }

                const auto show = opt.value() == row_details_t::show;
                if (show != ts->is_row_type_visible(rt)) {
                    ts->set_row_type_visibility(rt, show);
                    changed = true;
                }
            }
            if (changed) {
                ts->text_filters_changed();
            }
        }
        if (text_accel_p != nullptr && vo.vo_row_time_offset) {
            switch (vo.vo_row_time_offset.value()) {
                case row_details_t::show:
                    text_accel_p->set_time_offset(true);
                    break;
                case row_details_t::hide:
                    text_accel_p->set_time_offset(false);
                    break;
            }
        }
        tc.set_left(left);
        tc.set_paused(is_paused);
        tc.execute_search(search != nullptr ? search : "");
        auto* tss = tc.get_sub_source();
        if (tss != nullptr && tss->tss_supports_filtering
            && tss->tss_apply_filters != do_filtering)
        {
            tss->tss_apply_filters = do_filtering;
            tss->text_filters_changed();
            update_filtered_status(tss);
            lnav_data.ld_status[LNS_FILTER].set_needs_update();
        }

        return SQLITE_OK;
    };
};

struct lnav_view_stack : public tvt_iterator_cursor<lnav_view_stack> {
    using iterator = std::vector<textview_curses*>::iterator;

    static constexpr const char* NAME = "lnav_view_stack";
    static constexpr const char* CREATE_STMT = R"(
-- Access lnav's view stack through this table.
-- Tags: views, navigation
CREATE TABLE lnav_db.lnav_view_stack (
    name TEXT
);
)";

    iterator begin() { return lnav_data.ld_view_stack.begin(); }

    iterator end() { return lnav_data.ld_view_stack.end(); }

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        textview_curses* tc = *vc.iter;
        auto view = lnav_view_t(tc - lnav_data.ld_views);

        switch (col) {
            case 0: {
                const auto& vs = lnav_view_strings[view];
                sqlite3_result_text(ctx, vs.data(), vs.length(), SQLITE_STATIC);
                break;
            }
        }

        return SQLITE_OK;
    }

    int delete_row(sqlite3_vtab* tab, sqlite3_int64 rowid)
    {
        if ((size_t) rowid != lnav_data.ld_view_stack.size() - 1) {
            tab->zErrMsg = sqlite3_mprintf(
                "Only the top view in the stack can be deleted");
            return SQLITE_ERROR;
        }

        lnav_data.ld_last_view = *lnav_data.ld_view_stack.top();
        lnav_data.ld_view_stack.pop_back();
        clear_preview();

        return SQLITE_OK;
    }

    int insert_row(sqlite3_vtab* tab,
                   sqlite3_int64& rowid_out,
                   lnav_view_t view_index)
    {
        textview_curses* tc = &lnav_data.ld_views[view_index];

        ensure_view(tc);
        rowid_out = lnav_data.ld_view_stack.size() - 1;

        return SQLITE_OK;
    }

    int update_row(sqlite3_vtab* tab, sqlite3_int64& index)
    {
        tab->zErrMsg
            = sqlite3_mprintf("The lnav_view_stack table cannot be updated");
        return SQLITE_ERROR;
    }
};

struct lnav_view_filter_base {
    struct iterator {
        using difference_type = int;
        using value_type = text_filter;
        using pointer = text_filter*;
        using reference = text_filter&;
        using iterator_category = std::forward_iterator_tag;

        lnav_view_t i_view_index;
        int i_filter_index;

        iterator(lnav_view_t view = LNV_LOG, int filter = -1)
            : i_view_index(view), i_filter_index(filter)
        {
        }

        iterator& operator++()
        {
            while (this->i_view_index < LNV__MAX) {
                const auto& tc = lnav_data.ld_views[this->i_view_index];
                auto* tss = tc.get_sub_source();

                if (tss == nullptr) {
                    this->i_view_index = lnav_view_t(this->i_view_index + 1);
                    continue;
                }

                const auto& fs = tss->get_filters();

                this->i_filter_index += 1;
                if (this->i_filter_index >= (ssize_t) fs.size()) {
                    this->i_filter_index = -1;
                    this->i_view_index = lnav_view_t(this->i_view_index + 1);
                } else {
                    break;
                }
            }

            return *this;
        }

        bool operator==(const iterator& other) const
        {
            return this->i_view_index == other.i_view_index
                && this->i_filter_index == other.i_filter_index;
        }

        bool operator!=(const iterator& other) const
        {
            return !(*this == other);
        }
    };

    iterator begin()
    {
        iterator retval = iterator();

        return ++retval;
    }

    iterator end() { return {LNV__MAX, -1}; }

    sqlite_int64 get_rowid(iterator iter)
    {
        textview_curses& tc = lnav_data.ld_views[iter.i_view_index];
        text_sub_source* tss = tc.get_sub_source();
        filter_stack& fs = tss->get_filters();
        auto& tf = *(fs.begin() + iter.i_filter_index);

        sqlite_int64 retval = iter.i_view_index;

        retval = retval << 32;
        retval = retval | tf->get_index();

        return retval;
    }
};

struct lnav_view_filters
    : tvt_iterator_cursor<lnav_view_filters>
    , lnav_view_filter_base {
    static constexpr const char* NAME = "lnav_view_filters";
    static constexpr const char* CREATE_STMT = R"(
-- Access lnav's filters through this table.
-- Tags: filtering
CREATE TABLE lnav_db.lnav_view_filters (
    view_name TEXT,                    -- The name of the view.
    filter_id INTEGER DEFAULT 0,       -- The filter identifier.
    enabled   INTEGER DEFAULT 1,       -- Indicates if the filter is enabled/disabled.
    type      TEXT    DEFAULT 'out',   -- The type of filter (i.e. in/out).
    language  TEXT    DEFAULT 'regex', -- The filter language.
    pattern   TEXT                     -- The filter pattern.
);
)";

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        auto& tc = lnav_data.ld_views[vc.iter.i_view_index];
        auto* tss = tc.get_sub_source();
        auto& fs = tss->get_filters();
        auto tf = *(fs.begin() + vc.iter.i_filter_index);

        switch (col) {
            case 0: {
                const auto& vs = lnav_view_strings[vc.iter.i_view_index];
                sqlite3_result_text(ctx, vs.data(), vs.length(), SQLITE_STATIC);
                break;
            }
            case 1:
                to_sqlite(ctx, tf->get_index());
                break;
            case 2:
                sqlite3_result_int(ctx, tf->is_enabled());
                break;
            case 3:
                switch (tf->get_type()) {
                    case text_filter::INCLUDE:
                        sqlite3_result_text(ctx, "in", 2, SQLITE_STATIC);
                        break;
                    case text_filter::EXCLUDE:
                        sqlite3_result_text(ctx, "out", 3, SQLITE_STATIC);
                        break;
                    default:
                        ensure(0);
                }
                break;
            case 4:
                switch (tf->get_lang()) {
                    case filter_lang_t::REGEX:
                        sqlite3_result_text(ctx, "regex", 5, SQLITE_STATIC);
                        break;
                    case filter_lang_t::SQL:
                        sqlite3_result_text(ctx, "sql", 3, SQLITE_STATIC);
                        break;
                    case filter_lang_t::STATEMENT:
                        sqlite3_result_text(ctx, "statement", 9, SQLITE_STATIC);
                        break;
                    default:
                        ensure(0);
                }
                break;
            case 5: {
                // A statement's pattern carries what finds it again, so a
                // session export restores the same statement.
                const auto* sf
                    = dynamic_cast<const statement_filter*>(tf.get());
                if (sf != nullptr) {
                    to_sqlite(ctx, sf->get_point());
                } else {
                    sqlite3_result_text(
                        ctx, tf->get_id().c_str(), -1, SQLITE_TRANSIENT);
                }
                break;
            }
        }

        return SQLITE_OK;
    }

    int insert_row(sqlite3_vtab* tab,
                   sqlite3_int64& rowid_out,
                   lnav_view_t view_index,
                   std::optional<int64_t> _filter_id,
                   std::optional<bool> enabled,
                   std::optional<text_filter::type_t> type,
                   std::optional<filter_lang_t> lang,
                   sqlite3_value* pattern_str)
    {
        auto* mod_vt = (vtab_module<lnav_view_filters>::vtab*) tab;
        auto& tc = lnav_data.ld_views[view_index];
        auto* tss = tc.get_sub_source();
        if (tss == nullptr) {
            log_warning("ignoring INSERT on lnav_view_filters for %s",
                        tc.get_title().c_str());
            return SQLITE_OK;
        }
        auto& fs = tss->get_filters();
        auto filter_index
            = lang.value_or(filter_lang_t::REGEX) != filter_lang_t::SQL
            ? fs.next_index()
            : std::make_optional(size_t{0});
        if (!filter_index) {
            throw sqlite_func_error("Too many filters");
        }
        auto conflict_mode = sqlite3_vtab_on_conflict(mod_vt->v_db);
        std::shared_ptr<text_filter> tf;
        switch (lang.value_or(filter_lang_t::REGEX)) {
            case filter_lang_t::REGEX: {
                auto pattern
                    = from_sqlite<std::shared_ptr<lnav::pcre2pp::code>>()(
                        1, &pattern_str, 0);
                auto pf = std::make_shared<pcre_filter>(
                    type.value_or(text_filter::type_t::EXCLUDE),
                    pattern->get_pattern(),
                    *filter_index,
                    pattern);
                auto new_cmd = pf->to_command();
                for (auto& filter : fs) {
                    if (filter->to_command() == new_cmd) {
                        switch (conflict_mode) {
                            case SQLITE_FAIL:
                            case SQLITE_ABORT:
                                tab->zErrMsg = sqlite3_mprintf(
                                    "filter already exists -- :%s",
                                    new_cmd.c_str());
                                return conflict_mode;
                            case SQLITE_IGNORE:
                                return SQLITE_OK;
                            case SQLITE_REPLACE:
                                if (filter->is_enabled() != pf->is_enabled()) {
                                    filter->set_enabled(pf->is_enabled());
                                    tss->text_filters_changed();
                                    tc.set_needs_update();
                                }
                                return SQLITE_OK;
                            default:
                                break;
                        }
                    }
                }
                fs.add_filter(pf);
                tf = pf;
                break;
            }
            case filter_lang_t::SQL: {
                if (view_index != LNV_LOG) {
                    throw sqlite_func_error(
                        "SQL filters are only supported in the log view");
                }
                if (lnav_data.ld_log_source.get_sql_filter_text() != "") {
                    switch (conflict_mode) {
                        case SQLITE_FAIL:
                        case SQLITE_ABORT:
                            tab->zErrMsg = sqlite3_mprintf(
                                "A SQL expression filter already exists");
                            return conflict_mode;
                        case SQLITE_IGNORE:
                            return SQLITE_OK;
                        default:
                            break;
                    }
                }
                auto clause = from_sqlite<std::string>()(1, &pattern_str, 0);
                auto expr
                    = fmt::format(FMT_STRING("SELECT 1 WHERE {}"), clause);
                auto_mem<sqlite3_stmt> stmt(sqlite3_finalize);
#ifdef SQLITE_PREPARE_PERSISTENT
                auto retcode = sqlite3_prepare_v3(lnav_data.ld_db.in(),
                                                  expr.c_str(),
                                                  expr.size(),
                                                  SQLITE_PREPARE_PERSISTENT,
                                                  stmt.out(),
                                                  nullptr);
#else
                auto retcode = sqlite3_prepare_v2(lnav_data.ld_db.in(),
                                                  expr.c_str(),
                                                  expr.size(),
                                                  stmt.out(),
                                                  nullptr);
#endif
                if (retcode != SQLITE_OK) {
                    throw sqlite_func_error(
                        "Invalid SQL: {}",
                        sqlite3_errmsg_to_string(lnav_data.ld_db.in()));
                }
                auto set_res = lnav_data.ld_log_source.set_sql_filter(
                    clause, stmt.release());
                if (set_res.isErr()) {
                    set_vtable_errmsg(tab, set_res.unwrapErr());
                    return SQLITE_ERROR;
                }
                tf = lnav_data.ld_log_source.get_sql_filter().value();
                break;
            }
            case filter_lang_t::STATEMENT: {
                if (view_index != LNV_LOG) {
                    throw sqlite_func_error(
                        "statement filters are only supported in the log "
                        "view");
                }
                auto point = from_sqlite<std::string>()(1, &pattern_str, 0);
                auto create_res = lnav::statement_filters::create(
                    type.value_or(text_filter::EXCLUDE), point, *filter_index);
                if (create_res.isErr()) {
                    set_vtable_errmsg(tab, create_res.unwrapErr());
                    return SQLITE_ERROR;
                }
                auto sf = create_res.unwrap();
                auto filter = lnav::statement_filters::find_same(fs, *sf);
                if (filter != nullptr && filter->get_type() != sf->get_type()) {
                    tab->zErrMsg = sqlite3_mprintf(
                        "%s",
                        lnav::statement_filters::already_filtered_message(
                            *filter)
                            .c_str());
                    return SQLITE_ERROR;
                }
                if (filter != nullptr) {
                    switch (conflict_mode) {
                        case SQLITE_FAIL:
                        case SQLITE_ABORT:
                            tab->zErrMsg = sqlite3_mprintf(
                                "filter already exists -- :%s",
                                sf->to_command().c_str());
                            return conflict_mode;
                        case SQLITE_IGNORE:
                            return SQLITE_OK;
                        case SQLITE_REPLACE:
                            if (filter->is_enabled() != enabled.value_or(true))
                            {
                                filter->set_enabled(enabled.value_or(true));
                                tss->text_filters_changed();
                                tc.set_needs_update();
                            }
                            return SQLITE_OK;
                        default:
                            break;
                    }
                }
                fs.add_filter(sf);
                tf = sf;
                break;
            }
            default:
                ensure(0);
        }
        if (!enabled.value_or(true)) {
            tf->disable();
        }
        tss->text_filters_changed();
        tc.set_needs_update();

        return SQLITE_OK;
    }

    int delete_row(sqlite3_vtab* tab, sqlite3_int64 rowid)
    {
        auto view_index = lnav_view_t(rowid >> 32);
        size_t filter_index = rowid & 0xffffffffLL;
        textview_curses& tc = lnav_data.ld_views[view_index];
        text_sub_source* tss = tc.get_sub_source();
        filter_stack& fs = tss->get_filters();

        for (const auto& iter : fs) {
            if (iter->get_index() == filter_index) {
                fs.delete_filter(iter->get_id());
                tss->text_filters_changed();
                break;
            }
        }
        tc.set_needs_update();

        return SQLITE_OK;
    }

    int update_row(sqlite3_vtab* tab,
                   sqlite3_int64& rowid,
                   lnav_view_t new_view_index,
                   int64_t new_filter_id,
                   bool enabled,
                   text_filter::type_t type,
                   filter_lang_t lang,
                   sqlite3_value* pattern_val)
    {
        auto* mod_vt = (vtab_module<lnav_view_filters>::vtab*) tab;
        auto view_index = lnav_view_t(rowid >> 32);
        auto filter_index = rowid & 0xffffffffULL;
        auto& tc = lnav_data.ld_views[view_index];
        auto* tss = tc.get_sub_source();
        auto& fs = tss->get_filters();
        auto iter = fs.begin();
        for (; iter != fs.end(); ++iter) {
            if ((*iter)->get_index() == (size_t) filter_index) {
                break;
            }
        }

        auto tf = *iter;

        if (new_view_index != view_index) {
            tab->zErrMsg
                = sqlite3_mprintf("The view for a filter cannot be changed");
            return SQLITE_ERROR;
        }

        if (lang == filter_lang_t::SQL && tf->get_index() == 0) {
            if (view_index != LNV_LOG) {
                throw sqlite_func_error(
                    "SQL filters are only supported in the log view");
            }
            auto clause = from_sqlite<std::string>()(1, &pattern_val, 0);
            auto expr = fmt::format(FMT_STRING("SELECT 1 WHERE {}"), clause);
            auto_mem<sqlite3_stmt> stmt(sqlite3_finalize);
#ifdef SQLITE_PREPARE_PERSISTENT
            auto retcode = sqlite3_prepare_v3(lnav_data.ld_db.in(),
                                              expr.c_str(),
                                              expr.size(),
                                              SQLITE_PREPARE_PERSISTENT,
                                              stmt.out(),
                                              nullptr);
#else
            auto retcode = sqlite3_prepare_v2(lnav_data.ld_db.in(),
                                              expr.c_str(),
                                              expr.size(),
                                              stmt.out(),
                                              nullptr);
#endif
            if (retcode != SQLITE_OK) {
                throw sqlite_func_error(
                    "Invalid SQL: {}",
                    sqlite3_errmsg_to_string(lnav_data.ld_db.in()));
            }
            auto set_res = lnav_data.ld_log_source.set_sql_filter(
                clause, stmt.release());
            if (set_res.isErr()) {
                set_vtable_errmsg(tab, set_res.unwrapErr());
                return SQLITE_ERROR;
            }
            *iter = lnav_data.ld_log_source.get_sql_filter().value();
        } else if (lang == filter_lang_t::STATEMENT
                   || tf->get_lang() == filter_lang_t::STATEMENT)
        {
            if (lang != filter_lang_t::STATEMENT) {
                throw sqlite_func_error(
                    "a statement filter's language must stay 'statement'");
            }
            if (view_index != LNV_LOG) {
                throw sqlite_func_error(
                    "statement filters are only supported in the log view");
            }
            auto point = from_sqlite<std::string>()(1, &pattern_val, 0);
            const auto* sf = dynamic_cast<const statement_filter*>(tf.get());
            // Only a new location makes a new filter; an UPDATE of just
            // enabled leaves the statement as it was found.
            if (sf == nullptr || type != tf->get_type()
                || (point != sf->get_point() && point != sf->get_id()))
            {
                auto create_res = lnav::statement_filters::create(
                    type, point, tf->get_index());
                if (create_res.isErr()) {
                    set_vtable_errmsg(tab, create_res.unwrapErr());
                    return SQLITE_ERROR;
                }
                auto new_sf = create_res.unwrap();
                auto dup
                    = lnav::statement_filters::find_same(fs, *new_sf, tf.get());
                if (dup != nullptr) {
                    tab->zErrMsg = sqlite3_mprintf(
                        "%s",
                        lnav::statement_filters::already_filtered_message(*dup)
                            .c_str());
                    return SQLITE_ERROR;
                }
                tf->lf_deleted = true;
                tss->text_filters_changed();
                *iter = new_sf;
            } else if (tf->is_enabled() == enabled) {
                return SQLITE_OK;
            } else {
                tf->set_enabled(enabled);
            }
        } else {
            tf->lf_deleted = true;
            tss->text_filters_changed();

            auto pattern = from_sqlite<std::shared_ptr<lnav::pcre2pp::code>>()(
                1, &pattern_val, 0);
            auto pf = std::make_shared<pcre_filter>(
                type, pattern->get_pattern(), tf->get_index(), pattern);
            auto conflict_mode = sqlite3_vtab_on_conflict(mod_vt->v_db);
            auto new_cmd = pf->to_command();
            for (auto& filter : fs) {
                if (filter->get_index() == filter_index) {
                    continue;
                }
                if (filter->to_command() == new_cmd) {
                    switch (conflict_mode) {
                        case SQLITE_FAIL:
                        case SQLITE_ABORT:
                            tab->zErrMsg = sqlite3_mprintf(
                                "filter already exists -- :%s",
                                new_cmd.c_str());
                            return conflict_mode;
                        case SQLITE_IGNORE:
                            return SQLITE_OK;
                        case SQLITE_REPLACE:
                            if (filter->is_enabled() != pf->is_enabled()) {
                                filter->set_enabled(pf->is_enabled());
                                tss->text_filters_changed();
                                tc.set_needs_update();
                            }
                            return SQLITE_OK;
                        default:
                            break;
                    }
                }
            }
            *iter = pf;
        }
        if (!enabled) {
            (*iter)->disable();
        }
        tss->text_filters_changed();
        tc.set_needs_update();

        return SQLITE_OK;
    }
};

struct lnav_view_search_base {
    struct iterator {
        using difference_type = int;
        using value_type = textview_curses::named_search;
        using pointer = textview_curses::named_search*;
        using reference = textview_curses::named_search&;
        using iterator_category = std::forward_iterator_tag;

        lnav_view_t i_view_index;
        int i_search_index;

        iterator(lnav_view_t view = LNV_LOG, int search = -1)
            : i_view_index(view), i_search_index(search)
        {
        }

        iterator& operator++()
        {
            while (this->i_view_index < LNV__MAX) {
                const auto& tc = lnav_data.ld_views[this->i_view_index];

                this->i_search_index += 1;
                if (this->i_search_index
                    >= (ssize_t) tc.get_named_searches().size())
                {
                    this->i_search_index = -1;
                    this->i_view_index = lnav_view_t(this->i_view_index + 1);
                } else {
                    break;
                }
            }

            return *this;
        }

        bool operator==(const iterator& other) const
        {
            return this->i_view_index == other.i_view_index
                && this->i_search_index == other.i_search_index;
        }

        bool operator!=(const iterator& other) const
        {
            return !(*this == other);
        }
    };

    iterator begin()
    {
        iterator retval = iterator();

        return ++retval;
    }

    iterator end() { return {LNV__MAX, -1}; }

    sqlite_int64 get_rowid(iterator iter)
    {
        const auto& tc = lnav_data.ld_views[iter.i_view_index];
        const auto& ns = tc.get_named_searches()[iter.i_search_index];

        sqlite_int64 retval = iter.i_view_index;

        retval = retval << 32;
        retval = retval | ns.ns_slot;

        return retval;
    }
};

struct lnav_view_searches
    : tvt_iterator_cursor<lnav_view_searches>
    , lnav_view_search_base {
    static constexpr const char* NAME = "lnav_view_searches";
    static constexpr const char* CREATE_STMT = R"(
-- Access lnav's named searches through this table.
-- Tags: search
CREATE TABLE lnav_db.lnav_view_searches (
    view_name TEXT,      -- The name of the view.
    enabled   INTEGER,   -- Indicates whether this search is enabled or disabled.
    name      TEXT,      -- The name of the search.
    pattern   TEXT,      -- The regular expression being searched for.
    hits      INTEGER,   -- The number of lines that matched this search.
    requests  TEXT,      -- A JSON object with the ranges of lines that are left to search, by request ID. Each has the "start" and "stop" line numbers and how many of the lines have been "searched". It is empty when the search is up-to-date.
    generation INTEGER,  -- Incremented when lines need to be searched again since they changed, like after filtering, but not when lines are added to the end.
    first_line INTEGER,  -- The first line in the view that matched this search, or NULL if there are no hits.
    last_line INTEGER    -- The last line in the view that matched this search, or NULL if there are no hits.
);
)";

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        const auto& tc = lnav_data.ld_views[vc.iter.i_view_index];
        const auto& ns = tc.get_named_searches()[vc.iter.i_search_index];

        switch (col) {
            case 0: {
                const auto& vs = lnav_view_strings[vc.iter.i_view_index];
                sqlite3_result_text(ctx, vs.data(), vs.length(), SQLITE_STATIC);
                break;
            }
            case 1:
                sqlite3_result_int(ctx, ns.ns_enabled);
                break;
            case 2:
                to_sqlite(ctx, ns.ns_name);
                break;
            case 3:
                to_sqlite(ctx, ns.ns_pattern);
                break;
            case 4:
                to_sqlite(
                    ctx,
                    (int64_t) tc.search_matches_for_slot(ns.ns_slot).size());
                break;
            case 5: {
                yajlpp_gen gen;

                yajl_gen_config(gen, yajl_gen_beautify, false);
                {
                    yajlpp_map reqs(gen);

                    for (const auto& req :
                         tc.unfinished_search_requests(ns.ns_slot))
                    {
                        reqs.gen(fmt::to_string(req.r_id));

                        yajlpp_map req_map(gen);
                        req_map.gen("start");
                        req_map.gen((int64_t) req.r_start);
                        req_map.gen("stop");
                        req_map.gen((int64_t) req.r_stop);
                        req_map.gen("searched");
                        req_map.gen((int64_t) req.r_searched);
                    }
                }
                to_sqlite(ctx, gen.to_string_fragment());
                sqlite3_result_subtype(ctx, JSON_SUBTYPE);
                break;
            }
            case 6:
                to_sqlite(ctx, (int64_t) tc.get_search_generation());
                break;
            case 7:
            case 8: {
                const auto& hits
                    = tc.search_matches_for_slot(ns.ns_slot).bv_tree;

                if (hits.empty()) {
                    sqlite3_result_null(ctx);
                } else {
                    to_sqlite(ctx,
                              (int64_t) (col == 7 ? *hits.begin()
                                                  : *hits.rbegin()));
                }
                break;
            }
        }

        return SQLITE_OK;
    }

    int insert_row(sqlite3_vtab* tab,
                   sqlite3_int64& rowid_out,
                   lnav_view_t view_index,
                   std::optional<bool> enabled,
                   const char* name,
                   const char* pattern,
                   std::optional<int64_t> hits,
                   const char* requests,
                   std::optional<int64_t> generation,
                   std::optional<int64_t> first_line,
                   std::optional<int64_t> last_line)
    {
        auto& tc = lnav_data.ld_views[view_index];

        if (name == nullptr || pattern == nullptr) {
            tab->zErrMsg = sqlite3_mprintf(
                "a name and a pattern are required to create a search");
            return SQLITE_ERROR;
        }

        auto create_res = tc.create_named_search(name, pattern);
        if (create_res.isErr()) {
            tab->zErrMsg = sqlite3_mprintf(
                "%s", create_res.unwrapErr().um_message.get_string().c_str());
            return SQLITE_ERROR;
        }
        if (!enabled.value_or(true)) {
            tc.set_named_search_enabled(name, false);
        }
        tc.set_needs_update();

        return SQLITE_OK;
    }

    int delete_row(sqlite3_vtab* tab, sqlite3_int64 rowid)
    {
        auto view_index = lnav_view_t(rowid >> 32);
        size_t slot = rowid & 0xffffffffLL;
        auto& tc = lnav_data.ld_views[view_index];

        for (const auto& ns : tc.get_named_searches()) {
            if (ns.ns_slot == slot) {
                tc.delete_named_search(ns.ns_name);
                break;
            }
        }
        tc.set_needs_update();

        return SQLITE_OK;
    }

    int update_row(sqlite3_vtab* tab,
                   sqlite3_int64& rowid,
                   lnav_view_t new_view_index,
                   std::optional<bool> enabled,
                   const char* new_name,
                   const char* new_pattern,
                   std::optional<int64_t> hits,
                   const char* requests,
                   std::optional<int64_t> generation,
                   std::optional<int64_t> first_line,
                   std::optional<int64_t> last_line)
    {
        auto view_index = lnav_view_t(rowid >> 32);
        size_t slot = rowid & 0xffffffffLL;
        auto& tc = lnav_data.ld_views[view_index];
        const textview_curses::named_search* ns = nullptr;

        for (const auto& iter : tc.get_named_searches()) {
            if (iter.ns_slot == slot) {
                ns = &iter;
                break;
            }
        }

        if (ns == nullptr) {
            tab->zErrMsg = sqlite3_mprintf("no such named search");
            return SQLITE_ERROR;
        }

        if (new_view_index != view_index || new_name == nullptr
            || ns->ns_name != new_name || new_pattern == nullptr
            || ns->ns_pattern != new_pattern)
        {
            // Changing a pattern in place would mean reallocating the slot
            // and re-scanning, which is what DELETE followed by INSERT
            // already does.
            tab->zErrMsg = sqlite3_mprintf(
                "Only the 'enabled' column can be updated in the "
                "lnav_view_searches table, use DELETE and INSERT to change "
                "the rest");
            return SQLITE_ERROR;
        }

        const auto name = ns->ns_name;

        tc.set_named_search_enabled(name, enabled.value_or(true));
        tc.set_needs_update();

        return SQLITE_OK;
    }
};

struct lnav_view_filter_stats
    : tvt_iterator_cursor<lnav_view_filter_stats>
    , lnav_view_filter_base {
    static constexpr const char* NAME = "lnav_view_filter_stats";
    static constexpr const char* CREATE_STMT = R"(
-- Access statistics for filters through this table.
-- Tags: filtering
CREATE TABLE lnav_db.lnav_view_filter_stats (
    view_name TEXT,     -- The name of the view.
    filter_id INTEGER,  -- The filter identifier.
    hits      INTEGER   -- The number of lines that matched this filter.
);
)";

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        textview_curses& tc = lnav_data.ld_views[vc.iter.i_view_index];
        text_sub_source* tss = tc.get_sub_source();
        filter_stack& fs = tss->get_filters();
        auto tf = *(fs.begin() + vc.iter.i_filter_index);

        switch (col) {
            case 0: {
                const auto& vs = lnav_view_strings[vc.iter.i_view_index];
                sqlite3_result_text(ctx, vs.data(), vs.length(), SQLITE_STATIC);
                break;
            }
            case 1:
                to_sqlite(ctx, tf->get_index());
                break;
            case 2:
                to_sqlite(ctx, tss->get_filtered_count_for(tf->get_index()));
                break;
        }

        return SQLITE_OK;
    }
};

struct lnav_view_files : tvt_iterator_cursor<lnav_view_files> {
    static constexpr const char* NAME = "lnav_view_files";
    static constexpr const char* CREATE_STMT = R"(
-- The files shown in each view, and whether each one is visible.  UPDATE the
-- visible column to show or hide a file.
-- Tags: filtering, views
CREATE TABLE lnav_db.lnav_view_files (
    view_name TEXT,     -- The name of the view.
    filepath  TEXT,     -- The path to the file.
    visible   INTEGER   -- Indicates whether or not the file is shown.
);
)";

    using iterator = logfile_sub_source::iterator;

    struct cursor : tvt_iterator_cursor<lnav_view_files>::cursor {
        explicit cursor(sqlite3_vtab* vt)
            : tvt_iterator_cursor<lnav_view_files>::cursor(vt)
        {
        }

        int next()
        {
            if (this->iter != get_handler().end()) {
                do {
                    ++this->iter;
                } while (this->iter != get_handler().end()
                         && (*this->iter)->get_file_ptr() == nullptr);
            }

            return SQLITE_OK;
        }
    };

    iterator begin() { return lnav_data.ld_log_source.begin(); }

    iterator end() { return lnav_data.ld_log_source.end(); }

    int get_column(cursor& vc, sqlite3_context* ctx, int col)
    {
        auto& ld = *vc.iter;

        switch (col) {
            case 0: {
                const auto& vs = lnav_view_strings[LNV_LOG];
                sqlite3_result_text(ctx, vs.data(), vs.length(), SQLITE_STATIC);
                break;
            }
            case 1:
                to_sqlite(ctx,
                          ld->ld_filter_state.lfo_filter_state.tfs_logfile
                              ->get_filename());
                break;
            case 2:
                to_sqlite(ctx, ld->ld_visible);
                break;
        }

        return SQLITE_OK;
    }

    int delete_row(sqlite3_vtab* tab, sqlite3_int64 rowid)
    {
        tab->zErrMsg = sqlite3_mprintf(
            "Rows cannot be deleted from the lnav_view_files table");
        return SQLITE_ERROR;
    }

    int insert_row(sqlite3_vtab* tab, sqlite3_int64& rowid_out)
    {
        tab->zErrMsg = sqlite3_mprintf(
            "Rows cannot be inserted into the lnav_view_files table");
        return SQLITE_ERROR;
    }

    int update_row(sqlite3_vtab* tab,
                   sqlite3_int64& rowid,
                   const char* view_name,
                   const char* file_path,
                   bool visible)
    {
        auto& lss = lnav_data.ld_log_source;
        auto iter = this->begin();

        std::advance(iter, rowid);

        auto& ld = *iter;
        if (ld->ld_visible != visible) {
            ld->get_file_ptr()->set_indexing(visible);
            ld->set_visibility(visible);
            lss.text_filters_changed();
        }

        return SQLITE_OK;
    }
};

enum class view_lines_col : int {
    line,
    overlay,
    content,
    view_name,
    first_line,
    last_line,
    format,
    options,
};

enum class view_lines_format {
    ansi,
    html,
    text,
};

/** Which display options a rendered line reflects. */
enum class view_lines_display {
    /** The view's display options at their defaults (no cursor, searches, line
     * context, ...). */
    defaults,
    /** The lines as the screen draws them. */
    screen,
};

/** The options argument of lnav_view_lines(). */
struct view_lines_options {
    view_lines_display vlo_display{view_lines_display::defaults};
    /** Also render the lines drawn under each line about it ("meta"). */
    bool vlo_meta{false};
    /** Render each log message as the PRETTY view lays it out ("pretty"). */
    bool vlo_pretty{false};
    /** Keep what is drawn to the left of a log message's text ("margin"). */
    bool vlo_margin{true};
    /** Mark the text that the view's named searches matched ("searches"). */
    bool vlo_searches{false};
};

const typed_json_path_container<view_lines_options>&
get_view_lines_options_handlers()
{
    static constexpr json_path_handler_base::enum_value_t DISPLAY_ENUM[] = {
        {"default"_frag, view_lines_display::defaults},
        {"screen"_frag, view_lines_display::screen},

        json_path_handler_base::ENUM_TERMINATOR,
    };

    static const typed_json_path_container<view_lines_options> retval = {
        yajlpp::property_handler("display")
            .with_enum_values(DISPLAY_ENUM)
            .with_description(
                "Which display options to render the lines with: 'default' "
                "for the view's defaults or 'screen' for the lines as the "
                "screen draws them")
            .for_field(&view_lines_options::vlo_display),
        yajlpp::property_handler("meta")
            .with_description(
                "Also render the lines drawn under a line about it, like a "
                "log message's comment, tags, and annotations")
            .for_field(&view_lines_options::vlo_meta),
        yajlpp::property_handler("pretty")
            .with_description(
                "Render a log message as the PRETTY view lays it out, its "
                "body pretty-printed in the line's colors, on lines of its "
                "own in the one content value.  The whole message is in the "
                "row for its first line and there are no rows for its other "
                "lines")
            .for_field(&view_lines_options::vlo_pretty),
        yajlpp::property_handler("margin")
            .with_description(
                "Whether to keep what is drawn to the left of a log "
                "message's text: the bar that groups a file's lines and, "
                "as the screen draws them, the file-name and time columns")
            .for_field(&view_lines_options::vlo_margin),
        yajlpp::property_handler("searches")
            .with_description(
                "Mark the text that each of the view's named searches "
                "matched, including the disabled ones, with a "
                "data-lnav-search attribute in the 'html' format that has "
                "the names of the searches, separated by spaces")
            .for_field(&view_lines_options::vlo_searches),
    };

    return retval;
}

/** The line in al without what is drawn to the left of the log's text. */
static attr_line_t
line_without_margin(const attr_line_t& al)
{
    const auto orig_lr
        = find_string_attr_range(al.get_attrs(), &SA_ORIGINAL_LINE);
    if (!orig_lr.is_valid() || orig_lr.lr_start == 0) {
        return al;
    }

    return al.subline(orig_lr.lr_start);
}

/**
 * The meta line in al without the indent that lines it up with the text of
 * the message it is drawn under.
 */
static attr_line_t
meta_line_without_margin(const attr_line_t& al)
{
    const auto text_start = al.get_string().find_first_not_of(' ');
    if (text_start == std::string::npos || text_start == 0) {
        return al;
    }

    return al.subline(text_start);
}

/**
 * The line in al laid out as the PRETTY view lays out a log message: the
 * body, and any "struct" fields before it, pretty-printed with the line's
 * attributes, after what is drawn before them.  A line without a body is left
 * as it is.
 */
static attr_line_t
pretty_view_line(const attr_line_t& al)
{
    const auto orig_lr
        = find_string_attr_range(al.get_attrs(), &SA_ORIGINAL_LINE);
    const auto pretty_start = pretty_printer::message_start(al.get_attrs());
    if (!orig_lr.is_valid() || !pretty_start) {
        return al;
    }

    auto orig_al = al.subline(orig_lr.lr_start, orig_lr.length());
    auto retval = al.subline(0, orig_lr.lr_start);
    data_scanner ds(orig_al.get_string(),
                    pretty_start.value() - orig_lr.lr_start);
    pretty_printer pp(&ds, orig_al.get_attrs());
    attr_line_t pretty_al;

    pp.append_to(pretty_al);
    // The printer can end the text with a newline, as can the message, which
    // would be empty last lines.
    while (!pretty_al.empty() && pretty_al.get_string().back() == '\n') {
        pretty_al.erase(pretty_al.length() - 1);
    }
    retval.append(pretty_al);

    return retval;
}

struct lnav_view_lines {
    static constexpr const char* NAME = "lnav_view_lines";
    static constexpr const char* CREATE_STMT = R"(
-- The lnav_view_lines() table-valued function renders the lines of a view.
-- Tags: views
CREATE TABLE lnav_db.lnav_view_lines (
    line INTEGER,           -- The number of the line in the view, or NULL for a header line.
    overlay INTEGER,        -- NULL for the line itself, else the number of the line drawn under it about it (with the "meta" option), from zero.
    content TEXT,           -- The rendered line.
    view_name TEXT HIDDEN,
    first_line INTEGER HIDDEN,
    last_line INTEGER HIDDEN,
    format TEXT HIDDEN,     -- 'ansi', 'html', or 'text'.
    options TEXT HIDDEN     -- A JSON object: "display" is 'default' to render the lines with the view's display options at their defaults or 'screen' as the screen draws them; "meta" true adds the lines drawn under each line about it; "pretty" true renders a whole log message, in the row for its first line, as the PRETTY view lays it out; "margin" false leaves out what is drawn to the left of a log message's text, like the bar that groups a file's lines; "searches" true marks the text that the view's named searches matched with their names in the 'html' format.
);
)";

    /** The number of lines to render at a time. */
    static constexpr auto BATCH_SIZE = 256_vl;

    struct cursor {
        sqlite3_vtab_cursor base;
        textview_curses* c_tc{nullptr};
        std::string c_view_name;
        std::optional<int64_t> c_first_arg;
        std::optional<int64_t> c_last_arg;
        view_lines_format c_format{view_lines_format::ansi};
        view_lines_options c_options;
        std::vector<attr_line_t> c_header;
        size_t c_header_index{0};
        vis_line_t c_line{0};
        vis_line_t c_end{0};
        /** Which of c_line's meta lines is current; -1 for the line itself. */
        int c_overlay{-1};
        /**
         * With the "pretty" option, whether a message has been started, so
         * the rows for its other lines are to be skipped.  Until then, the
         * rows are of a message that starts before the range.
         */
        bool c_in_message{false};
        /** The meta lines of c_meta_line, rendered when first needed. */
        mutable std::vector<attr_line_t> c_meta;
        mutable vis_line_t c_meta_line{-1};
        mutable std::vector<attr_line_t> c_batch;
        mutable vis_line_t c_batch_start{-1};
        sqlite3_int64 c_rowid{0};

        explicit cursor(sqlite3_vtab* vt) : base({vt}) {}

        /** c_line's meta lines, with the "meta" option; none without it. */
        const std::vector<attr_line_t>& meta() const
        {
            if (this->c_meta_line != this->c_line) {
                this->c_meta.clear();
                this->c_meta_line = this->c_line;
                auto* los = this->c_options.vlo_meta
                    ? this->c_tc->get_overlay_source()
                    : nullptr;
                if (los != nullptr) {
                    std::vector<vis_line_t> rows;
                    if (this->pretty_message_at(this->c_line)) {
                        // The message's other rows are skipped, but they can
                        // have comments of their own.
                        this->c_tc->get_sub_source()->text_rows_for_message(
                            this->c_line, rows);
                    } else {
                        rows.emplace_back(this->c_line);
                    }
                    for (const auto row : rows) {
                        // HTML keeps a link itself, so it needs no footnote.
                        los->list_meta_for_row(
                            *this->c_tc,
                            row,
                            list_overlay_source::meta_render{
                                this->c_options.vlo_display
                                    == view_lines_display::screen,
                                this->c_format != view_lines_format::html,
                                this->c_options.vlo_searches,
                            },
                            this->c_meta);
                    }
                    if (this->c_options.vlo_searches) {
                        // Comments and tags are searched as well.
                        for (auto& al : this->c_meta) {
                            this->c_tc->mark_meta_search_matches(al);
                        }
                    }
                    if (!this->c_options.vlo_margin) {
                        for (auto& al : this->c_meta) {
                            al = meta_line_without_margin(al);
                        }
                    }
                }
            }

            return this->c_meta;
        }

        /** Whether row is to be rendered as a whole, pretty-printed message. */
        bool pretty_message_at(vis_line_t row) const
        {
            return this->c_options.vlo_pretty
                && this->c_tc->get_sub_source()->text_is_message_start(row);
        }

        /** Move c_line to the next row to return. */
        void next_line()
        {
            if (this->pretty_message_at(this->c_line)) {
                this->c_in_message = true;
            }
            do {
                ++this->c_line;
            } while (this->c_in_message && this->c_line < this->c_end
                     && !this->pretty_message_at(this->c_line));
        }

        int next()
        {
            if (this->c_header_index < this->c_header.size()) {
                this->c_header_index += 1;
            } else if (this->c_line < this->c_end) {
                if (this->c_overlay + 1 < (int) this->meta().size()) {
                    this->c_overlay += 1;
                } else {
                    this->next_line();
                    this->c_overlay = -1;
                }
            }
            this->c_rowid += 1;

            return SQLITE_OK;
        }

        int filter(int idxNum,
                   const char* idxStr,
                   int argc,
                   sqlite3_value** argv);

        int eof() const
        {
            return this->c_header_index >= this->c_header.size()
                && this->c_line >= this->c_end;
        }

        int get_rowid(sqlite3_int64& rowid_out)
        {
            rowid_out = this->c_rowid;

            return SQLITE_OK;
        }

        bool in_header() const
        {
            return this->c_header_index < this->c_header.size();
        }

        const attr_line_t& current() const
        {
            if (this->in_header()) {
                return this->c_header[this->c_header_index];
            }
            if (this->c_overlay >= 0) {
                return this->meta()[this->c_overlay];
            }

            if (this->c_batch_start < 0_vl || this->c_line < this->c_batch_start
                || this->c_line >= this->c_batch_start
                        + vis_line_t(static_cast<int>(this->c_batch.size())))
            {
                auto count = std::min(BATCH_SIZE, this->c_end - this->c_line);

                this->c_batch.clear();
                this->c_batch.resize(count);
                this->c_batch_start = this->c_line;
                text_sub_source::line_flags_t flags = 0;
                if (this->c_options.vlo_pretty) {
                    flags |= text_sub_source::RF_FULL;
                }
                if (this->c_options.vlo_searches) {
                    flags |= text_sub_source::RF_MARK_SEARCHES;
                }
                if (this->c_options.vlo_display == view_lines_display::screen)
                {
                    this->c_tc->textview_value_for_rows(
                        this->c_line, this->c_batch, flags);
                } else {
                    this->c_tc->default_value_for_rows(
                        this->c_line, this->c_batch, flags);
                }
                if (!this->c_options.vlo_margin) {
                    for (auto& al : this->c_batch) {
                        al = line_without_margin(al);
                    }
                }
                if (this->c_options.vlo_pretty) {
                    auto row = this->c_batch_start;
                    for (auto& al : this->c_batch) {
                        if (this->pretty_message_at(row)) {
                            al = pretty_view_line(al);
                        }
                        ++row;
                    }
                }
            }

            return this->c_batch[this->c_line - this->c_batch_start];
        }
    };

    int get_column(const cursor& vc, sqlite3_context* ctx, int col)
    {
        switch (view_lines_col(col)) {
            case view_lines_col::line:
                if (vc.in_header()) {
                    sqlite3_result_null(ctx);
                } else {
                    to_sqlite(ctx, (int64_t) vc.c_line);
                }
                break;
            case view_lines_col::overlay:
                if (vc.in_header() || vc.c_overlay < 0) {
                    sqlite3_result_null(ctx);
                } else {
                    to_sqlite(ctx, (int64_t) vc.c_overlay);
                }
                break;
            case view_lines_col::content: {
                const auto& al = vc.current();

                switch (vc.c_format) {
                    case view_lines_format::ansi:
                        to_sqlite(ctx, lnav::ansi::to_ansi(al));
                        break;
                    case view_lines_format::html:
                        to_sqlite(ctx, lnav::html::to_html(al));
                        break;
                    case view_lines_format::text:
                        to_sqlite(ctx, lnav::render::to_text(al));
                        break;
                }
                break;
            }
            case view_lines_col::view_name:
                to_sqlite(ctx, vc.c_view_name);
                break;
            case view_lines_col::first_line:
                to_sqlite(ctx, vc.c_first_arg);
                break;
            case view_lines_col::last_line:
                to_sqlite(ctx, vc.c_last_arg);
                break;
            case view_lines_col::format:
                switch (vc.c_format) {
                    case view_lines_format::ansi:
                        to_sqlite(ctx, "ansi");
                        break;
                    case view_lines_format::html:
                        to_sqlite(ctx, "html");
                        break;
                    case view_lines_format::text:
                        to_sqlite(ctx, "text");
                        break;
                }
                break;
            case view_lines_col::options:
                to_sqlite(ctx,
                          get_view_lines_options_handlers().to_json_string(
                              vc.c_options));
                break;
        }

        return SQLITE_OK;
    }

    int best_index(sqlite3_vtab* tab, sqlite3_index_info* p_info);
};

/**
 * The arguments can come from a WHERE clause as well as from the function
 * call, so any of them may be missing.  The columns that were given are
 * recorded in idxNum so the filter can tell which value is which.
 */
int
lnav_view_lines::best_index(sqlite3_vtab* tab, sqlite3_index_info* p_info)
{
    auto argv_index = 0;
    auto has_view_name = false;

    p_info->idxNum = 0;
    for (int lpc = 0;
         lpc < lnav::enums::to_underlying(view_lines_col::options) + 1;
         lpc++)
    {
        for (int cons_index = 0; cons_index < p_info->nConstraint; cons_index++)
        {
            const auto& cons = p_info->aConstraint[cons_index];

            if (cons.iColumn != lpc || !cons.usable
                || cons.op != SQLITE_INDEX_CONSTRAINT_EQ
                || lpc < lnav::enums::to_underlying(view_lines_col::view_name))
            {
                continue;
            }
            if (p_info->idxNum & (1 << lpc)) {
                continue;
            }

            p_info->idxNum |= (1 << lpc);
            p_info->aConstraintUsage[cons_index].argvIndex = ++argv_index;
            p_info->aConstraintUsage[cons_index].omit = 1;
            if (view_lines_col(lpc) == view_lines_col::view_name) {
                has_view_name = true;
            }
        }
    }

    if (!has_view_name) {
        p_info->estimatedCost = 2147483647;
        p_info->estimatedRows = 2147483647;
    } else {
        p_info->estimatedCost = 1.0;
        p_info->estimatedRows = 100;
    }

    return SQLITE_OK;
}

int
lnav_view_lines::cursor::filter(int idxNum,
                                const char* idxStr,
                                int argc,
                                sqlite3_value** argv)
{
    auto* p_cur = this;
    auto set_error = [this](const std::string& msg) {
        sqlite3_free(this->base.pVtab->zErrMsg);
        this->base.pVtab->zErrMsg = sqlite3_mprintf("%s", msg.c_str());
        return SQLITE_ERROR;
    };

    p_cur->c_tc = nullptr;
    p_cur->c_header.clear();
    p_cur->c_header_index = 0;
    p_cur->c_batch.clear();
    p_cur->c_batch_start = -1_vl;
    p_cur->c_line = 0_vl;
    p_cur->c_end = 0_vl;
    p_cur->c_rowid = 0;
    p_cur->c_first_arg = std::nullopt;
    p_cur->c_last_arg = std::nullopt;
    p_cur->c_format = view_lines_format::ansi;
    p_cur->c_options = view_lines_options{};
    p_cur->c_overlay = -1;
    p_cur->c_in_message = false;
    p_cur->c_meta.clear();
    p_cur->c_meta_line = -1_vl;

    std::optional<lnav_view_t> view_index;
    auto argi = 0;
    for (int col = lnav::enums::to_underlying(view_lines_col::view_name);
         col <= lnav::enums::to_underlying(view_lines_col::options)
         && argi < argc;
         col++)
    {
        if (!(idxNum & (1 << col))) {
            continue;
        }

        auto* val = argv[argi];
        switch (view_lines_col(col)) {
            case view_lines_col::view_name: {
                const auto* name = (const char*) sqlite3_value_text(val);
                if (name == nullptr) {
                    return set_error("lnav_view_lines() expects a view name");
                }
                p_cur->c_view_name = name;
                view_index = view_from_string(name);
                if (!view_index) {
                    return set_error(fmt::format(
                        FMT_STRING("lnav_view_lines() was given an invalid "
                                   "view name: {}"),
                        name));
                }
                break;
            }
            case view_lines_col::first_line:
                if (sqlite3_value_type(val) != SQLITE_NULL) {
                    p_cur->c_first_arg = sqlite3_value_int64(val);
                }
                break;
            case view_lines_col::last_line:
                if (sqlite3_value_type(val) != SQLITE_NULL) {
                    p_cur->c_last_arg = sqlite3_value_int64(val);
                }
                break;
            case view_lines_col::format: {
                const auto* fmt_name = (const char*) sqlite3_value_text(val);
                auto fmt_sf = string_fragment::from_c_str(
                    fmt_name == nullptr ? "" : fmt_name);

                if (fmt_sf == "ansi") {
                    p_cur->c_format = view_lines_format::ansi;
                } else if (fmt_sf == "html") {
                    p_cur->c_format = view_lines_format::html;
                } else if (fmt_sf == "text") {
                    p_cur->c_format = view_lines_format::text;
                } else {
                    return set_error(fmt::format(
                        FMT_STRING("lnav_view_lines() was given an invalid "
                                   "format: {} (expecting 'ansi', 'html', "
                                   "or 'text')"),
                        fmt_sf));
                }
                break;
            }
            case view_lines_col::options: {
                static const intern_string_t OPTIONS_SRC
                    = intern_string::lookup("options");
                const auto* opts = (const char*) sqlite3_value_text(val);
                if (opts == nullptr) {
                    break;
                }

                auto parse_res = get_view_lines_options_handlers()
                                     .parser_for(OPTIONS_SRC)
                                     .of(string_fragment::from_c_str(opts));
                if (parse_res.isErr()) {
                    auto errmsg = parse_res.unwrapErr();

                    set_vtable_errmsg(this->base.pVtab, errmsg[0]);
                    return SQLITE_ERROR;
                }
                p_cur->c_options = parse_res.unwrap();
                break;
            }
            default:
                break;
        }
        argi += 1;
    }

    if (!view_index) {
        return set_error("lnav_view_lines() expects a view name");
    }

    auto* tc = &lnav_data.ld_views[view_index.value()];
    p_cur->c_tc = tc;

    auto height = tc->get_inner_height();
    auto* los = tc->get_overlay_source();
    auto y = 0_vl;
    attr_line_t ov_al;
    while (los != nullptr
           && los->list_static_overlay(
               *tc, list_overlay_source::media_t::file, y, height, ov_al))
    {
        p_cur->c_header.emplace_back(std::move(ov_al));
        ov_al.clear();
        ++y;
    }

    auto first = std::max(int64_t{0}, p_cur->c_first_arg.value_or(0));
    auto last = std::min(p_cur->c_last_arg.value_or((int64_t) height - 1),
                         (int64_t) height - 1);
    if (first <= last) {
        p_cur->c_line = vis_line_t(first);
        p_cur->c_end = vis_line_t(last + 1);
    }

    return SQLITE_OK;
}

auto a = injector::bind_multiple<vtab_module_base>()
             .add<vtab_module<lnav_views>>()
             .add<vtab_module<lnav_view_stack>>()
             .add<vtab_module<lnav_view_filters>>()
             .add<vtab_module<lnav_view_searches>>()
             .add<vtab_module<tvt_no_update<lnav_view_filter_stats>>>()
             .add<vtab_module<lnav_view_files>>();

}  // namespace

int
register_views_vtab(sqlite3* db)
{
    static const char* CREATE_FILTER_VIEW = R"(
CREATE VIEW lnav_db.lnav_view_filters_and_stats AS
  SELECT *
    FROM lnav_db.lnav_view_filters
    LEFT NATURAL JOIN lnav_db.lnav_view_filter_stats
)";

    static vtab_module<tvt_no_update<lnav_view_lines>> VIEW_LINES_MODULE;
    static auto view_lines_help
        = help_text("lnav_view_lines",
                    "A table-valued function that renders the lines of a view, "
                    "as the screen shows them but, by default, with the view's "
                    "display options at their defaults (see the options "
                    "parameter).  The view's header lines, like the column "
                    "names in the DB view, come first with a NULL line "
                    "number.")
              .sql_table_valued_function()
              .with_parameter({"view_name", "The name of the view."})
              .with_parameter(
                  help_text{"first_line",
                            "The number of the first line to render, "
                            "starting from zero.  Defaults to zero."}
                      .optional())
              .with_parameter(
                  help_text{"last_line",
                            "The number of the last line to render.  Defaults "
                            "to the last line in the view."}
                      .optional())
              .with_parameter(
                  help_text{"format",
                            "The output format: 'ansi' for text with ANSI "
                            "escape sequences that use the theme's colors, "
                            "'html' for HTML that uses the CSS classes from "
                            "the theme (see lnav_theme_css()) and has the "
                            "line's file, format, and any errors in "
                            "tooltips, or 'text' for plain text.  Defaults "
                            "to 'ansi'."}
                      .optional())
              .with_parameter(
                  help_text{"options",
                            "A JSON object of how to render the lines.  "
                            "\"display\" is which display options to "
                            "render them with: 'default' for the view's "
                            "defaults, so the lines don't change with how "
                            "the view is set up (no cursor, search hits, or "
                            "bookmark styles, hidden fields shown, and in "
                            "the log view, no file-name, time, or "
                            "time-offset columns, so each message keeps its "
                            "own timestamp and level), or 'screen' for the "
                            "lines as the screen draws them.  Highlights and "
                            "time conversions apply either way.  \"meta\" "
                            "true adds, after each line, the lines drawn "
                            "under it about it, like a log message's "
                            "comment, tags, and annotations, with their "
                            "number in the overlay column.  \"pretty\" true "
                            "renders a whole log message, in the row for its "
                            "first line, as the PRETTY view lays it out.  "
                            "\"margin\" false leaves out what is drawn to "
                            "the left of a log message's text: the bar that "
                            "groups a file's lines and, with the 'screen' "
                            "display, the file-name, time, and time-offset "
                            "columns.  The time column replaces the "
                            "message's own timestamp and level, so they are "
                            "left out with it.  "
                            "\"searches\" true marks the text that the "
                            "view's named searches matched, whether they are "
                            "enabled or not, with a data-lnav-search "
                            "attribute in the 'html' format that has the "
                            "names of the searches, separated by spaces.  "
                            "Defaults to {\"display\": \"default\", "
                            "\"meta\": false, \"pretty\": false, "
                            "\"margin\": true, \"searches\": false}."}
                      .optional())
              .with_result({"line",
                            "The number of the line in the view, or NULL for "
                            "a header line."})
              .with_result({"content", "The rendered line."})
              .with_tags({"text"})
              .with_example({
                  "To get the lines displayed in the log view as HTML",
                  "SELECT content FROM lnav_views, "
                  "lnav_view_lines(name, top, top + height - 1, 'html') "
                  "WHERE name = 'log'",
              });

    auto rc = VIEW_LINES_MODULE.create(db, lnav_view_lines::NAME);
    ensure(rc == SQLITE_OK);
    sqlite_function_help.emplace(lnav_view_lines::NAME, &view_lines_help);
    view_lines_help.index_tags();

    auto_mem<char> errmsg(sqlite3_free);
    log_info("creating filter view: %s", CREATE_FILTER_VIEW);
    if (sqlite3_exec(db, CREATE_FILTER_VIEW, nullptr, nullptr, errmsg.out())
        != SQLITE_OK)
    {
        log_error("Unable to create filter view: %s", errmsg.in());
    }

    return 0;
}
