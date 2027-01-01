/**
 * Copyright (c) 2018, Timothy Stack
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
#include <utility>

#include "filter_sub_source.hh"

#include "base/attr_line.builder.hh"
#include "base/auto_mem.hh"
#include "base/func_util.hh"
#include "base/itertools.hh"
#include "base/itertools.similar.hh"
#include "base/opt_util.hh"
#include "base/relative_time.hh"
#include "base/text_format_enum.hh"
#include "cmd.parser.hh"
#include "config.h"
#include "lnav.hh"
#include "lnav.prompt.hh"
#include "readline_highlighters.hh"
#include "readline_possibilities.hh"
#include "sql_util.hh"
#include "statement_filter.hh"
#include "textinput_curses.hh"
#include "textview_curses.hh"

using namespace lnav::roles::literals;

filter_sub_source::filter_sub_source(std::shared_ptr<textinput_curses> editor)
    : fss_editor(std::move(editor))
{
    static auto& prompt = lnav::prompt::get();

    this->fss_editor->set_visible(false);
    this->fss_editor->set_x(28);
    this->fss_editor->tc_popup.set_title("Pattern");
    this->fss_editor->tc_height = 1;
    this->fss_editor->tc_on_change
        = bind_mem(&filter_sub_source::rl_change, this);
    this->fss_editor->tc_on_history_search
        = bind_mem(&lnav::prompt::rl_history_search, &prompt);
    this->fss_editor->tc_on_history_list
        = bind_mem(&lnav::prompt::rl_history_list, &prompt);
    this->fss_editor->tc_on_completion_request
        = bind_mem(&filter_sub_source::rl_completion_request, this);
    this->fss_editor->tc_on_completion
        = bind_mem(&lnav::prompt::rl_completion, &prompt);
    this->fss_editor->tc_on_perform
        = bind_mem(&filter_sub_source::rl_perform, this);
    this->fss_editor->tc_on_blur = bind_mem(&filter_sub_source::rl_blur, this);
    this->fss_editor->tc_on_abort
        = bind_mem(&filter_sub_source::rl_abort, this);
}

void
filter_sub_source::register_view(textview_curses* tc)
{
    text_sub_source::register_view(tc);
    tc->add_child_view(this->fss_editor.get());
    tc->set_ensure_selection(true);
}

bool
filter_sub_source::list_input_handle_key(listview_curses& lv, const ncinput& ch)
{
    if (this->fss_editing) {
        return this->fss_editor->handle_key(ch);
    }

    switch (ch.eff_text[0]) {
        case 'f': {
            auto* top_view = *lnav_data.ld_view_stack.top();
            auto* tss = top_view->get_sub_source();

            tss->toggle_apply_filters();
            top_view->reload_data();
            break;
        }
        case ' ':
        case '.':
        case 't':
        case 'D': {
            auto* top_view = *lnav_data.ld_view_stack.top();
            auto rows = this->rows_for(top_view);
            if (rows.empty() || !lv.get_selection()) {
                return true;
            }

            auto& tf = rows[lv.get_selection().value()];
            tf->handle_key(top_view, ch);
            lv.reload_data();
            if (tf->affects_filtering()) {
                top_view->get_sub_source()->text_filters_changed();
            }
            top_view->reload_data();
            return true;
        }
        case 'e': {
            auto* top_view = *lnav_data.ld_view_stack.top();
            auto* lss
                = dynamic_cast<logfile_sub_source*>(top_view->get_sub_source());
            if (lss != nullptr) {
                auto curr_filter = lss->get_sql_filter();
                auto& fs = lss->get_filters();
                if (!curr_filter) {
                    auto ef = std::make_shared<empty_filter>(
                        text_filter::EXCLUDE, filter_lang_t::SQL, 0);
                    fs.add_filter(ef);
                    curr_filter = ef;
                }

                const auto& [index, row]
                    = this->find_row(top_view, curr_filter.value());
                lv.set_selection(index);
                lv.reload_data();

                this->fss_editing = true;
                this->fss_filter_state = true;
                this->tss_view->set_enabled(false);
                this->fss_view_text_possibilities
                    = view_text_possibilities(*top_view);
                row->prime_text_input(top_view, *this->fss_editor, *this);
                this->fss_editor->set_y(lv.get_y_for_selection());
                this->fss_editor->set_visible(true);
                this->fss_editor->focus();
            } else {
            }
            return true;
        }
        case 'l': {
            auto* top_view = *lnav_data.ld_view_stack.top();
            auto* tss = top_view->get_sub_source();
            if (tss->get_min_log_level() == LEVEL_UNKNOWN) {
                tss->set_min_log_level(LEVEL_TRACE);
            }
            const auto& [index, row]
                = this->find_row<level_filter_row>(top_view);
            lv.set_selection(index);
            lv.reload_data();
            this->fss_editing = true;
            this->tss_view->set_enabled(false);
            row->prime_text_input(top_view, *this->fss_editor, *this);
            this->fss_editor->set_y(lv.get_y_for_selection());
            this->fss_editor->set_visible(true);
            this->fss_editor->focus();
            this->tss_view->reload_data();
            return true;
        }
        case 'm': {
            auto* top_view = *lnav_data.ld_view_stack.top();
            auto* ttt = dynamic_cast<text_time_translator*>(
                top_view->get_sub_source());
            if (ttt != nullptr) {
                auto curr_min = ttt->get_min_row_time();
                this->fss_filter_state = curr_min.has_value();
                if (curr_min) {
                    this->fss_min_time = curr_min;
                    ttt->set_min_row_time(text_time_translator::min_time_init);
                    ttt->ttt_preview_min_time = curr_min;
                    top_view->get_sub_source()->text_filters_changed();
                } else {
                    auto sel = top_view->get_selection();
                    if (sel) {
                        auto ri_opt = ttt->time_for_row(sel.value());
                        if (ri_opt) {
                            auto ri = ri_opt.value();

                            this->fss_min_time = to_us(ri.ri_time);
                        }
                    }
                    if (!this->fss_min_time) {
                        this->fss_min_time = to_us(current_timeval());
                    }
                    ttt->ttt_preview_min_time = this->fss_min_time;
                }

                const auto& [index, row]
                    = this->find_row<min_time_filter_row>(top_view);
                lv.set_selection(index);
                lv.reload_data();
                this->fss_editing = true;
                this->tss_view->set_enabled(false);
                row->prime_text_input(top_view, *this->fss_editor, *this);
                this->fss_editor->set_y(lv.get_y_for_selection());
                this->fss_editor->set_visible(true);
                this->fss_editor->focus();
                this->tss_view->reload_data();
                return true;
            }
            break;
        }
        case 'M': {
            auto* top_view = *lnav_data.ld_view_stack.top();
            auto* ttt = dynamic_cast<text_time_translator*>(
                top_view->get_sub_source());
            if (ttt != nullptr) {
                auto curr_max = ttt->get_max_row_time();
                this->fss_filter_state = curr_max.has_value();
                if (curr_max) {
                    this->fss_max_time = curr_max;
                    ttt->ttt_preview_max_time = curr_max;
                    ttt->set_max_row_time(text_time_translator::max_time_init);
                    top_view->get_sub_source()->text_filters_changed();
                } else {
                    auto sel = top_view->get_selection();
                    if (sel) {
                        auto ri_opt = ttt->time_for_row(sel.value());
                        if (ri_opt) {
                            auto ri = ri_opt.value();

                            this->fss_max_time = to_us(ri.ri_time);
                        }
                    }
                    if (!this->fss_max_time) {
                        this->fss_max_time = to_us(current_timeval());
                    }
                    ttt->ttt_preview_max_time = this->fss_max_time;
                }

                const auto& [index, row]
                    = this->find_row<max_time_filter_row>(top_view);
                lv.set_selection(index);
                lv.reload_data();
                this->fss_editing = true;
                this->tss_view->set_enabled(false);
                row->prime_text_input(top_view, *this->fss_editor, *this);
                this->fss_editor->set_y(lv.get_y_for_selection());
                this->fss_editor->set_visible(true);
                this->fss_editor->focus();
                this->tss_view->reload_data();
                return true;
            }
            break;
        }
        case 'i':
        case 'o':
        case 'I':
        case 'O': {
            auto* top_view = *lnav_data.ld_view_stack.top();
            auto* tss = top_view->get_sub_source();
            auto& fs = tss->get_filters();
            // I and O filter by log statement, which only the LOG view has.
            auto by_statement = isupper(ch.eff_text[0]);
            if (by_statement
                && dynamic_cast<logfile_sub_source*>(tss) == nullptr)
            {
                return true;
            }
            auto filter_index = fs.next_index();

            if (!filter_index) {
                lnav_data.ld_filter_help_status_source.fss_error.set_value(
                    "error: too many filters");
                return true;
            }

            auto filter_type = tolower(ch.eff_text[0]) == 'i'
                ? text_filter::type_t::INCLUDE
                : text_filter::type_t::EXCLUDE;
            auto ef = std::make_shared<empty_filter>(
                filter_type,
                by_statement ? filter_lang_t::STATEMENT : filter_lang_t::REGEX,
                *filter_index);
            fs.add_filter(ef);

            const auto& [index, row] = this->find_row(top_view, ef);
            lv.set_selection(index);
            lv.reload_data();

            this->fss_editing = true;
            this->fss_filter_state = true;
            this->tss_view->set_enabled(false);
            this->fss_view_text_possibilities
                = view_text_possibilities(*top_view);
            row->prime_text_input(top_view, *this->fss_editor, *this);
            this->fss_editor->set_y(lv.get_y_for_selection());
            this->fss_editor->set_visible(true);
            this->fss_editor->focus();
            return true;
        }
        case 's': {
            auto* top_view = *lnav_data.ld_view_stack.top();

            this->fss_new_named_search = true;

            auto rows = this->rows_for(top_view);
            lv.set_selection(vis_line_t(rows.size()) - 1_vl);
            auto& row = rows.back();
            lv.reload_data();

            this->fss_editing = true;
            this->tss_view->set_enabled(false);
            this->fss_view_text_possibilities
                = view_text_possibilities(*top_view);
            row->prime_text_input(top_view, *this->fss_editor, *this);
            this->fss_editor->set_y(lv.get_y_for_selection());
            this->fss_editor->set_visible(true);
            this->fss_editor->focus();
            this->fss_filter_state = true;
            return true;
        }
        case '\r':
        case NCKEY_ENTER: {
            auto* top_view = *lnav_data.ld_view_stack.top();
            auto rows = this->rows_for(top_view);

            if (rows.empty() || !lv.get_selection()) {
                return true;
            }

            auto& row = rows[lv.get_selection().value()];
            this->fss_editing = true;
            this->tss_view->set_enabled(false);
            this->fss_editor->set_y(lv.get_y_for_selection());
            this->fss_editor->set_visible(true);
            this->fss_editor->tc_suggestion.clear();
            this->fss_view_text_possibilities
                = view_text_possibilities(*top_view);
            this->fss_editor->focus();
            this->fss_filter_state
                = row->prime_text_input(top_view, *this->fss_editor, *this);
            top_view->get_sub_source()->text_filters_changed();
            return true;
        }
        case 'n': {
            lnav_data.ld_exec_context.execute(INTERNAL_SRC_LOC,
                                              ":next-mark search");
            return true;
        }
        case 'N': {
            lnav_data.ld_exec_context.execute(INTERNAL_SRC_LOC,
                                              ":prev-mark search");
            return true;
        }
        case '/': {
            lnav_data.ld_exec_context.execute(INTERNAL_SRC_LOC,
                                              ":prompt search-filters");
            return true;
        }
        default:
            log_debug("unhandled %x", ch.eff_text[0]);
            break;
    }

    return false;
}

size_t
filter_sub_source::text_line_count()
{
    return (lnav_data.ld_view_stack.top() |
                [this](auto tc) -> std::optional<size_t> {
               auto* tss = tc->get_sub_source();

               if (tss == nullptr) {
                   return std::nullopt;
               }
               auto rows = this->rows_for(tc);
               return std::make_optional(rows.size());
           })
        .value_or(0);
}

size_t
filter_sub_source::text_line_width(textview_curses& curses)
{
    auto* top_view = *lnav_data.ld_view_stack.top();
    auto* tss = top_view->get_sub_source();
    auto& fs = tss->get_filters();
    size_t retval = 0;

    for (auto& filter : fs) {
        retval = std::max(filter->get_id().size() + 8, retval);
    }
    for (const auto& ns : top_view->get_named_searches()) {
        retval = std::max(ns.ns_name.size() + ns.ns_pattern.size() + 9, retval);
    }

    return retval;
}

line_info
filter_sub_source::text_value_for_line(textview_curses& tc,
                                       int line,
                                       std::string& value_out,
                                       line_flags_t flags)
{
    auto* top_view = *lnav_data.ld_view_stack.top();
    auto selected = line == tc.get_selection();
    auto cursor_role = lnav_data.ld_mode == ln_mode_t::FILTER
        ? role_t::VCR_CURSOR_LINE
        : role_t::VCR_DISABLED_CURSOR_LINE;
    auto rows = this->rows_for(top_view);
    auto rs = render_state{top_view};
    auto& al = this->fss_curr_line;

    al.clear();
    if (selected && this->fss_editing) {
        rs.rs_editing = true;
    }
    if (selected) {
        al.append(" ", VC_GRAPHIC.value(NCACS_RARROW));
    } else {
        al.append(" ");
    }
    al.append(" ");

    auto& row = rows[line];

    row->value_for(rs, al);
    if (selected) {
        al.with_attr_for_all(VC_ROLE.value(cursor_role));
    }

    value_out = al.al_string;
    return {};
}

void
filter_sub_source::text_attrs_for_line(textview_curses& tc,
                                       int line,
                                       string_attrs_t& value_out)
{
    value_out = this->fss_curr_line.get_attrs();
}

size_t
filter_sub_source::text_size_for_line(textview_curses& tc,
                                      int line,
                                      text_sub_source::line_flags_t raw)
{
    // XXX
    return 40;
}

void
filter_sub_source::rl_change(textinput_curses& rc)
{
    static auto& prompt = lnav::prompt::get();

    if (rc.tc_popup_type == textinput_curses::popup_type_t::history
        && !prompt.p_replace_from_history)
    {
        rc.tc_on_history_search(rc);
        return;
    }

    auto* top_view = *lnav_data.ld_view_stack.top();
    auto rows = this->rows_for(top_view);
    auto& row = rows[this->tss_view->get_selection().value()];

    row->ti_change(top_view, rc);
}

void
filter_sub_source::rl_completion_request_int(textinput_curses& tc,
                                             completion_request_type_t crt)
{
    auto* top_view = *lnav_data.ld_view_stack.top();
    auto rows = this->rows_for(top_view);
    auto& row = rows[this->tss_view->get_selection().value()];

    row->ti_completion_request(top_view, tc, crt);
}

void
filter_sub_source::rl_completion_request(textinput_curses& tc)
{
    this->rl_completion_request_int(tc, completion_request_type_t::full);
}

void
filter_sub_source::rl_completion(textinput_curses& tc)
{
    static auto& prompt = lnav::prompt::get();

    prompt.rl_completion(tc);
}

void
filter_sub_source::rl_perform(textinput_curses& rc)
{
    auto* top_view = *lnav_data.ld_view_stack.top();
    auto rows = this->rows_for(top_view);
    auto& row = rows[this->tss_view->get_selection().value()];

    row->ti_perform(top_view, rc, *this);
    this->fss_min_time = std::nullopt;
    this->fss_max_time = std::nullopt;
    this->fss_new_named_search = false;
    this->tss_view->reload_data();
}

void
filter_sub_source::rl_blur(textinput_curses& tc)
{
    auto* top_view = *lnav_data.ld_view_stack.top();
    top_view->clear_preview();
    lnav_data.ld_filter_help_status_source.fss_prompt.clear();
    lnav_data.ld_filter_help_status_source.fss_error.clear();
    this->fss_editing = false;
    tc.set_visible(false);
    this->tss_view->set_enabled(true);
}

void
filter_sub_source::rl_abort(textinput_curses& rc)
{
    auto* top_view = *lnav_data.ld_view_stack.top();
    auto rows = this->rows_for(top_view);
    auto& row = rows[this->tss_view->get_selection().value()];

    row->ti_abort(top_view, rc, *this);
    this->fss_min_time = std::nullopt;
    this->fss_max_time = std::nullopt;
    this->fss_new_named_search = false;
    this->tss_view->reload_data();
}

void
filter_sub_source::list_input_handle_scroll_out(listview_curses& lv)
{
    set_view_mode(ln_mode_t::PAGING);
    lnav_data.ld_filter_view.reload_data();
}

bool
filter_sub_source::text_handle_mouse(
    textview_curses& tc,
    const listview_curses::display_line_content_t&,
    mouse_event& me)
{
    if (this->fss_editing) {
        return true;
    }
    auto nci = ncinput{};
    if (me.is_click_in(mouse_button_t::BUTTON_LEFT, 1, 3)) {
        nci.id = ' ';
        nci.eff_text[0] = ' ';
        this->list_input_handle_key(tc, nci);
    }
    if (me.is_click_in(mouse_button_t::BUTTON_LEFT, 4, 7)) {
        nci.id = 't';
        nci.eff_text[0] = 't';
        this->list_input_handle_key(tc, nci);
    }
    if (me.is_double_click_in(mouse_button_t::BUTTON_LEFT, line_range{25, -1}))
    {
        nci.id = '\r';
        nci.eff_text[0] = '\r';
        this->list_input_handle_key(tc, nci);
    }
    return true;
}

bool
filter_sub_source::min_time_filter_row::handle_key(textview_curses* top_view,
                                                   const ncinput& ch)
{
    auto* ttt = dynamic_cast<text_time_translator*>(top_view->get_sub_source());
    switch (ch.eff_text[0]) {
        case 'D':
            ttt->set_min_row_time(text_time_translator::min_time_init);
            top_view->get_sub_source()->text_filters_changed();
            return true;
        default:
            return false;
    }
}

void
filter_sub_source::min_time_filter_row::value_for(const render_state& rs,
                                                  attr_line_t& al)
{
    al.append("Min Time"_table_header).append(" ");
    if (rs.rs_editing) {
        al.append(fmt::format(FMT_STRING("{:>9}"), "-"),
                  VC_ROLE.value(role_t::VCR_NUMBER));
    } else {
        al.append(fmt::format(
                      FMT_STRING("{:>9}"),
                      rs.rs_top_view->get_sub_source()->get_filtered_before()),
                  VC_ROLE.value(role_t::VCR_NUMBER));
    }
    al.append(" hits ").append("|", VC_GRAPHIC.value(NCACS_VLINE)).append(" ");
    al.append(lnav::to_rfc3339_string(this->tfr_time, 'T'));
}

Result<std::chrono::microseconds, std::string>
filter_sub_source::time_filter_row::parse_time(textview_curses* top_view,
                                               textinput_curses& tc)
{
    auto content = tc.get_content();
    if (content.empty()) {
        return Err(std::string("expecting a timestamp or relative time"));
    }

    auto parse_res = relative_time::from_str(content);
    auto* ttt = dynamic_cast<text_time_translator*>(top_view->get_sub_source());
    date_time_scanner dts;

    if (top_view->get_inner_height() > 0_vl) {
        auto top_time_opt = ttt->time_for_row(
            top_view->get_selection().value_or(top_view->get_top()));

        if (top_time_opt) {
            auto top_time_tv = top_time_opt.value().ri_time;
            tm top_tm;

            localtime_r(&top_time_tv.tv_sec, &top_tm);
            dts.set_base_time(to_us(top_time_tv), top_tm);
        }
    }
    if (parse_res.isOk()) {
        auto rt = parse_res.unwrap();
        auto tv_opt
            = ttt->time_for_row(top_view->get_selection().value_or(0_vl));
        auto tv = current_timeval();
        if (tv_opt) {
            tv = tv_opt.value().ri_time;
        }
        auto tm = rt.adjust(tv);
        return Ok(to_us(tm.to_timeval()));
    }
    auto time_str = tc.get_content();
    exttm tm;
    timeval tv;
    const auto* scan_end
        = dts.scan(time_str.c_str(), time_str.size(), nullptr, &tm, tv);
    if (scan_end != nullptr) {
        auto matched_size = scan_end - time_str.c_str();
        if (matched_size == time_str.size()) {
            return Ok(to_us(tv));
        }

        return Err(fmt::format(FMT_STRING("extraneous input '{}'"), scan_end));
    }

    auto pe = parse_res.unwrapErr();
    return Err(pe.pe_msg);
}

void
filter_sub_source::min_time_filter_row::ti_perform(textview_curses* top_view,
                                                   textinput_curses& tc,
                                                   filter_sub_source& parent)
{
    auto* ttt = dynamic_cast<text_time_translator*>(top_view->get_sub_source());
    auto parse_res = this->parse_time(top_view, tc);
    if (parse_res.isOk()) {
        auto tv = parse_res.unwrap();

        ttt->set_min_row_time(tv);
    } else {
        auto msg = parse_res.unwrapErr();
        if (parent.fss_filter_state) {
            ttt->set_min_row_time(parent.fss_min_time.value());
        }

        auto um
            = lnav::console::user_message::error("could not parse timestamp")
                  .with_reason(msg);
        lnav_data.ld_exec_context.ec_msg_callback_stack.back()(um);
    }
    parent.fss_min_time = std::nullopt;
    top_view->get_sub_source()->text_filters_changed();
}

void
filter_sub_source::min_time_filter_row::ti_abort(textview_curses* top_view,
                                                 textinput_curses& tc,
                                                 filter_sub_source& parent)
{
    auto* tss = top_view->get_sub_source();
    auto* ttt = dynamic_cast<text_time_translator*>(tss);

    if (parent.fss_filter_state) {
        ttt->set_min_row_time(parent.fss_min_time.value());
    }
    tss->text_filters_changed();
}

void
filter_sub_source::level_filter_row::value_for(const render_state& rs,
                                               attr_line_t& al)
{
    auto lev = rs.rs_top_view->get_sub_source()->get_min_log_level();

    al.append("  ").append("Level"_table_header).append("  ");
    if (rs.rs_editing) {
        al.append(fmt::format(FMT_STRING("{:>9}"), "-"),
                  VC_ROLE.value(role_t::VCR_NUMBER));
    } else {
        al.append(
            fmt::format(
                FMT_STRING("{:>9}"),
                rs.rs_top_view->get_sub_source()->tss_level_filtered_count),
            VC_ROLE.value(role_t::VCR_NUMBER));
    }
    al.append(" hits ")
        .append("|", VC_GRAPHIC.value(NCACS_VLINE))
        .append(" ")
        .append(level_names[lev]);
}

bool
filter_sub_source::level_filter_row::handle_key(textview_curses* top_view,
                                                const ncinput& ch)
{
    switch (ch.eff_text[0]) {
        case 'D':
            top_view->get_sub_source()->set_min_log_level(LEVEL_UNKNOWN);
            return true;
    }
    return false;
}

bool
filter_sub_source::level_filter_row::prime_text_input(textview_curses* top_view,
                                                      textinput_curses& ti,
                                                      filter_sub_source& parent)
{
    auto* tss = top_view->get_sub_source();
    auto lev = tss->get_min_log_level();
    parent.fss_curr_level = lev;
    tss->set_min_log_level(LEVEL_TRACE);
    tss->text_filters_changed();
    ti.set_content(level_names[lev].to_string());
    ti.tc_selection
        = ti.clamp_selection(textinput_curses::selected_range::from_mouse(
            textinput_curses::input_point::home(),
            textinput_curses::input_point::end()));
    return true;
}

void
filter_sub_source::level_filter_row::ti_change(textview_curses* top_view,
                                               textinput_curses& rc)
{
    auto lev = rc.get_content();
    top_view->get_sub_source()->tss_preview_min_log_level
        = string2level(lev.c_str(), lev.size(), false);
    this->ti_completion_request(
        top_view, rc, completion_request_type_t::partial);
}

void
filter_sub_source::level_filter_row::ti_completion_request(
    textview_curses* top_view,
    textinput_curses& tc,
    completion_request_type_t crt)
{
    auto lev = tc.get_content();
    auto poss = selectable_level_names() | lnav::itertools::similar_to(lev)
        | lnav::itertools::map([](const auto& elem) {
                    return attr_line_t().append(elem).with_attr_for_all(
                        lnav::prompt::SUBST_TEXT.value(elem.to_string()));
                });
    tc.open_popup_for_completion(0, poss);
}

void
filter_sub_source::level_filter_row::ti_perform(textview_curses* top_view,
                                                textinput_curses& tc,
                                                filter_sub_source& parent)
{
    auto lev = tc.get_content();
    auto new_level = string2level(lev.c_str(), lev.size(), false);
    top_view->get_sub_source()->set_min_log_level(new_level);
}

void
filter_sub_source::level_filter_row::ti_abort(textview_curses* top_view,
                                              textinput_curses& tc,
                                              filter_sub_source& parent)
{
    top_view->get_sub_source()->set_min_log_level(parent.fss_curr_level);
}

bool
filter_sub_source::time_filter_row::prime_text_input(textview_curses* top_view,
                                                     textinput_curses& ti,
                                                     filter_sub_source& parent)
{
    ti.tc_text_format = text_format_t::TF_PLAINTEXT;
    ti.set_content(lnav::to_rfc3339_string(this->tfr_time, 'T'));
    return true;
}

void
filter_sub_source::min_time_filter_row::ti_change(textview_curses* top_view,
                                                  textinput_curses& rc)
{
    auto* ttt = dynamic_cast<text_time_translator*>(top_view->get_sub_source());
    auto parse_res = this->parse_time(top_view, rc);

    if (parse_res.isOk()) {
        auto tv = parse_res.unwrap();
        ttt->ttt_preview_min_time = tv;
        lnav_data.ld_filter_help_status_source.fss_error.clear();
    } else {
        ttt->ttt_preview_min_time = std::nullopt;
        auto msg = parse_res.unwrapErr();
        lnav_data.ld_filter_help_status_source.fss_error.set_value(
            "error: could not parse timestamp -- %s", msg.c_str());
    }
}

void
filter_sub_source::max_time_filter_row::ti_change(textview_curses* top_view,
                                                  textinput_curses& rc)
{
    auto* ttt = dynamic_cast<text_time_translator*>(top_view->get_sub_source());
    auto parse_res = this->parse_time(top_view, rc);

    if (parse_res.isOk()) {
        auto tv = parse_res.unwrap();
        ttt->ttt_preview_max_time = tv;
        lnav_data.ld_filter_help_status_source.fss_error.clear();
    } else {
        ttt->ttt_preview_max_time = std::nullopt;
        auto msg = parse_res.unwrapErr();
        lnav_data.ld_filter_help_status_source.fss_error.set_value(
            "error: could not parse timestamp -- %s", msg.c_str());
    }
}

void
filter_sub_source::time_filter_row::ti_completion_request(
    textview_curses* top_view,
    textinput_curses& tc,
    completion_request_type_t crt)
{
}

bool
filter_sub_source::max_time_filter_row::handle_key(textview_curses* top_view,
                                                   const ncinput& ch)
{
    auto* ttt = dynamic_cast<text_time_translator*>(top_view->get_sub_source());
    switch (ch.eff_text[0]) {
        case 'D':
            ttt->set_max_row_time(text_time_translator::max_time_init);
            top_view->get_sub_source()->text_filters_changed();
            return true;
        default:
            return false;
    }
}

void
filter_sub_source::max_time_filter_row::value_for(const render_state& rs,
                                                  attr_line_t& al)
{
    al.append("Max Time"_table_header).append(" ");
    if (rs.rs_editing) {
        al.append(fmt::format(FMT_STRING("{:>9}"), "-"),
                  VC_ROLE.value(role_t::VCR_NUMBER));
    } else {
        al.append(
            fmt::format(FMT_STRING("{:>9}"),
                        rs.rs_top_view->get_sub_source()->get_filtered_after()),
            VC_ROLE.value(role_t::VCR_NUMBER));
    }
    al.append(" hits ").append("|", VC_GRAPHIC.value(NCACS_VLINE)).append(" ");
    al.append(lnav::to_rfc3339_string(this->tfr_time, 'T'));
}

void
filter_sub_source::max_time_filter_row::ti_perform(textview_curses* top_view,
                                                   textinput_curses& tc,
                                                   filter_sub_source& parent)
{
    auto* ttt = dynamic_cast<text_time_translator*>(top_view->get_sub_source());
    auto parse_res = this->parse_time(top_view, tc);
    if (parse_res.isOk()) {
        auto tv = parse_res.unwrap();

        ttt->set_max_row_time(tv);
    } else {
        auto msg = parse_res.unwrapErr();
        if (parent.fss_filter_state) {
            ttt->set_max_row_time(parent.fss_max_time.value());
        }
        auto um
            = lnav::console::user_message::error("could not parse timestamp")
                  .with_reason(msg);
        lnav_data.ld_exec_context.ec_msg_callback_stack.back()(um);
    }
    parent.fss_max_time = std::nullopt;
    top_view->get_sub_source()->text_filters_changed();
}

void
filter_sub_source::max_time_filter_row::ti_abort(textview_curses* top_view,
                                                 textinput_curses& tc,
                                                 filter_sub_source& parent)
{
    auto* tss = top_view->get_sub_source();
    auto* ttt = dynamic_cast<text_time_translator*>(tss);

    if (parent.fss_filter_state) {
        ttt->set_max_row_time(parent.fss_max_time.value());
    }
    tss->text_filters_changed();
}

void
filter_sub_source::text_filter_row::value_for(const render_state& rs,
                                              attr_line_t& al)
{
    attr_line_builder alb(al);
    if (this->tfr_filter->is_enabled()) {
        al.append("\u25c6"_ok);
    } else {
        al.append("\u25c7"_comment);
    }
    al.append(" ");
    switch (this->tfr_filter->get_type()) {
        case text_filter::INCLUDE:
            al.append(" ").append(lnav::roles::ok("IN")).append(" ");
            break;
        case text_filter::EXCLUDE:
            if (this->tfr_filter->get_lang() == filter_lang_t::REGEX
                || this->tfr_filter->get_lang() == filter_lang_t::STATEMENT)
            {
                al.append(lnav::roles::error("OUT")).append(" ");
            } else {
                al.append("    ");
            }
            break;
        default:
            ensure(0);
            break;
    }
    al.append("   ");

    {
        auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_NUMBER));
        if (rs.rs_editing) {
            alb.appendf(FMT_STRING("{:>9}"), "-");
        } else {
            alb.appendf(
                FMT_STRING("{:>9L}"),
                rs.rs_top_view->get_sub_source()->get_filtered_count_for(
                    this->tfr_filter->get_index()));
        }
    }

    al.append(" hits ").append("|", VC_GRAPHIC.value(NCACS_VLINE)).append(" ");

    attr_line_t content{this->tfr_filter->get_id()};
    switch (this->tfr_filter->get_lang()) {
        case filter_lang_t::REGEX:
            readline_regex_highlighter(content, std::nullopt);
            break;
        case filter_lang_t::SQL:
            readline_sql_highlighter(
                content, lnav::sql::dialect::sqlite, std::nullopt);
            break;
        case filter_lang_t::STATEMENT: {
            const auto* sf
                = dynamic_cast<const statement_filter*>(this->tfr_filter.get());
            if (sf != nullptr) {
                // Labeled, so it doesn't read as a pattern for "path:line",
                // and named by its short location and function, not the id.
                content.clear();
                content.append(lnav::roles::keyword("stmt"))
                    .append(" ")
                    .append(lnav::roles::file(sf->get_short_location()));
                auto fn = sf->get_short_function();
                if (!fn.empty()) {
                    content.append(" in ").append(lnav::roles::symbol(fn));
                }
            }
            if (sf != nullptr
                && sf->get_state() == statement_filter::state_t::pending)
            {
                if (sf->get_reason().empty()) {
                    content.append(" (waiting for the source scan)"_comment);
                } else {
                    content.append(" (waiting: "_comment)
                        .append(lnav::roles::comment(sf->get_reason()))
                        .append(")"_comment);
                }
            } else if (sf != nullptr
                       && sf->get_state()
                           == statement_filter::state_t::unresolved)
            {
                content.append(" (not found: "_comment)
                    .append(lnav::roles::comment(sf->get_reason()))
                    .append(")"_comment);
            }
            break;
        }
        case filter_lang_t::NONE:
            break;
    }
    al.append(content);
}

bool
filter_sub_source::text_filter_row::handle_key(textview_curses* top_view,
                                               const ncinput& ch)
{
    switch (ch.eff_text[0]) {
        case ' ': {
            auto& fs = top_view->get_sub_source()->get_filters();
            fs.set_filter_enabled(this->tfr_filter,
                                  !this->tfr_filter->is_enabled());
            return true;
        }
        case 't': {
            if (this->tfr_filter->get_type() == text_filter::INCLUDE) {
                this->tfr_filter->set_type(text_filter::EXCLUDE);
            } else {
                this->tfr_filter->set_type(text_filter::INCLUDE);
            }
            return true;
        }
        case 'D': {
            auto& fs = top_view->get_sub_source()->get_filters();

            fs.delete_filter(this->tfr_filter->get_id());
            return true;
        }
        default:
            return false;
    }
}

bool
filter_sub_source::text_filter_row::prime_text_input(textview_curses* top_view,
                                                     textinput_curses& ti,
                                                     filter_sub_source& parent)
{
    static auto& prompt = lnav::prompt::get();

    auto context = this->tfr_filter->get_lang() == filter_lang_t::SQL
        ? lnav::prompt::context_t::sql_filter
        : lnav::prompt::context_t::regex_filter;
    prompt.focus_for(*top_view, ti, context, '\0', {});
    ti.tc_text_format = this->tfr_filter->get_lang() == filter_lang_t::SQL
        ? text_format_t::TF_SQL
        : text_format_t::TF_PCRE;
    if (this->tfr_filter->get_lang() == filter_lang_t::STATEMENT) {
        ti.tc_text_format = text_format_t::TF_PLAINTEXT;
        const auto* sf
            = dynamic_cast<const statement_filter*>(this->tfr_filter.get());
        ti.set_content(sf != nullptr ? sf->get_short_location() : "");
        auto* lss
            = dynamic_cast<logfile_sub_source*>(top_view->get_sub_source());
        auto sel = top_view->get_selection();
        if (sf == nullptr && lss != nullptr && sel) {
            ti.tc_suggestion
                = lnav::statement_filters::location_at_row(*lss, sel.value())
                      .value_or("");
        }
        auto retval = this->tfr_filter->is_enabled();
        this->tfr_filter->disable();
        return retval;
    }
    if (this->tfr_filter->get_lang() == filter_lang_t::SQL) {
        prompt.refresh_sql_completions(*top_view);
        prompt.refresh_sql_expr_completions(*top_view);
    }
    ti.set_content(this->tfr_filter->get_id());
    if (this->tfr_filter->get_id().empty()) {
        ti.tc_suggestion = top_view->get_input_suggestion();
    } else if (this->tfr_filter->get_lang() == filter_lang_t::REGEX) {
        this->ti_change(top_view, ti);
    }
    auto retval = this->tfr_filter->is_enabled();
    this->tfr_filter->disable();

    return retval;
}

void
filter_sub_source::text_filter_row::ti_change(textview_curses* top_view,
                                              textinput_curses& rc)
{
    auto new_value = rc.get_content();
    auto* tss = top_view->get_sub_source();
    auto& fs = tss->get_filters();

    top_view->get_highlights().erase({highlight_source_t::PREVIEW, "preview"});
    top_view->set_needs_update();
    switch (this->tfr_filter->get_lang()) {
        case filter_lang_t::NONE:
            break;
        case filter_lang_t::STATEMENT: {
            // The focused message's statement, or the rest of it while what
            // was typed is its start; anything else is another statement.
            rc.tc_suggestion.clear();
            auto* lss = dynamic_cast<logfile_sub_source*>(tss);
            auto sel = top_view->get_selection();
            if (lss == nullptr || !sel || !rc.is_cursor_at_end_of_line()) {
                break;
            }
            auto loc
                = lnav::statement_filters::location_at_row(*lss, sel.value());
            if (loc && loc->size() > new_value.size()
                && startswith(loc.value(), new_value))
            {
                rc.tc_suggestion = loc->substr(new_value.size());
            }
            break;
        }
        case filter_lang_t::REGEX: {
            if (new_value.empty()) {
                auto sugg = top_view->get_current_search();
                if (top_view->tc_selected_text) {
                    sugg = top_view->tc_selected_text->sti_value;
                }
                if (fs.get_filter(sugg) == nullptr) {
                    rc.tc_suggestion = sugg;
                } else {
                    rc.tc_suggestion.clear();
                }
            } else {
                auto regex_res
                    = lnav::pcre2pp::code::from(new_value, PCRE2_CASELESS);

                this->ti_completion_request(
                    top_view, rc, completion_request_type_t::partial);
                if (regex_res.isErr()) {
                    auto pe = regex_res.unwrapErr();
                    lnav_data.ld_filter_help_status_source.fss_error.set_value(
                        "error: %s", pe.get_message().c_str());
                } else if (new_value != this->tfr_filter->get_id()
                           && fs.get_filter(new_value) != nullptr)
                {
                    lnav_data.ld_filter_help_status_source.fss_error.set_value(
                        "error: filter already exists");
                } else {
                    auto& hm = top_view->get_highlights();
                    highlighter hl(regex_res.unwrap().to_shared());
                    auto role
                        = this->tfr_filter->get_type() == text_filter::EXCLUDE
                        ? role_t::VCR_DIFF_DELETE
                        : role_t::VCR_DIFF_ADD;
                    hl.with_role(role);
                    hl.with_attrs(text_attrs::with_styles(
                        text_attrs::style::blink, text_attrs::style::reverse));
                    hm[{highlight_source_t::PREVIEW, "preview"}] = hl;
                    top_view->set_needs_update();
                    lnav_data.ld_filter_help_status_source.fss_error.clear();
                }
            }
            break;
        }
        case filter_lang_t::SQL: {
            this->ti_completion_request(
                top_view, rc, completion_request_type_t::partial);

            auto full_sql
                = fmt::format(FMT_STRING("SELECT 1 WHERE {}"), new_value);
            auto_mem<sqlite3_stmt> stmt(sqlite3_finalize);
#ifdef SQLITE_PREPARE_PERSISTENT
            auto retcode = sqlite3_prepare_v3(lnav_data.ld_db.in(),
                                              full_sql.c_str(),
                                              full_sql.size(),
                                              SQLITE_PREPARE_PERSISTENT,
                                              stmt.out(),
                                              nullptr);
#else
            auto retcode = sqlite3_prepare_v2(lnav_data.ld_db.in(),
                                              full_sql.c_str(),
                                              full_sql.size(),
                                              stmt.out(),
                                              nullptr);
#endif
            if (retcode != SQLITE_OK) {
                lnav_data.ld_filter_help_status_source.fss_error.set_value(
                    "error: %s",
                    sqlite3_errmsg_to_string(lnav_data.ld_db.in()).c_str());
            } else {
                auto set_res = lnav_data.ld_log_source.set_preview_sql_filter(
                    stmt.release());

                if (set_res.isErr()) {
                    lnav_data.ld_filter_help_status_source.fss_error.set_value(
                        "error: %s",
                        set_res.unwrapErr()
                            .to_attr_line()
                            .get_string()
                            .c_str());
                } else {
                    top_view->set_needs_update();
                    lnav_data.ld_filter_help_status_source.fss_error.clear();
                }
            }
            break;
        }
    }
}

void
filter_sub_source::text_filter_row::ti_completion_request(
    textview_curses* top_view,
    textinput_curses& tc,
    completion_request_type_t crt)
{
    static const auto FILTER_HELP
        = help_text("filter", "filter the view by a pattern")
              .with_parameter(
                  help_text("pattern", "The pattern to filter by")
                      .with_format(help_parameter_format_t::HPF_REGEX));
    static const auto FILTER_EXPR_HELP
        = help_text("filter-expr", "filter the view by a SQL expression")
              .with_parameter(
                  help_text("expr", "The expression to evaluate")
                      .with_format(help_parameter_format_t::HPF_SQL_EXPR));
    static const auto FILTER_STATEMENT_HELP
        = help_text("filter-statement", "filter the view by a log statement")
              .with_parameter(
                  help_text("location", "The statement's source file and line")
                      .with_format(help_parameter_format_t::HPF_LOG_STATEMENT));
    static auto& prompt = lnav::prompt::get();

    if (this->tfr_filter->get_lang() == filter_lang_t::STATEMENT) {
        // The whole line is the location; keep the suggestion while typing.
        if (crt == completion_request_type_t::full
            || tc.tc_popup_type != textinput_curses::popup_type_t::none)
        {
            const auto& param = FILTER_STATEMENT_HELP.ht_parameters.front();
            auto poss = prompt.get_cmd_parameter_completion(
                *top_view, &FILTER_STATEMENT_HELP, &param, tc.get_content());
            tc.open_popup_for_completion(0, poss);
            tc.tc_popup.set_title(param.ht_name);
        }
        return;
    }

    auto& al = tc.tc_lines[tc.tc_cursor.y];
    auto al_sf = al.to_string_fragment().sub_cell_range(0, tc.tc_cursor.x);
    auto is_regex = tc.tc_text_format == text_format_t::TF_PCRE;
    auto parse_res = lnav::command::parse_for_prompt(
        lnav_data.ld_exec_context,
        al_sf,
        is_regex ? FILTER_HELP : FILTER_EXPR_HELP);

    switch (crt) {
        case completion_request_type_t::partial: {
            if (al_sf.endswith(" ")) {
                if (tc.is_cursor_at_end_of_line()) {
                    tc.tc_suggestion
                        = prompt.get_regex_suggestion(*top_view, al.al_string);
                }
                return;
            }
            break;
        }
        case completion_request_type_t::full:
            break;
    }

    auto byte_x = al_sf.column_to_byte_index(tc.tc_cursor.x);
    auto arg_res_opt = parse_res.arg_at(byte_x);
    if (arg_res_opt) {
        auto arg_pair = arg_res_opt.value();
        if (crt == completion_request_type_t::full
            || tc.tc_popup_type != textinput_curses::popup_type_t::none)
        {
            auto poss = prompt.get_cmd_parameter_completion(
                *top_view,
                &FILTER_HELP,
                arg_pair.aar_help,
                arg_pair.aar_element.se_value);
            auto left = arg_pair.aar_element.se_value.empty()
                ? tc.tc_cursor.x
                : al_sf.byte_to_column_index(
                      arg_pair.aar_element.se_origin.sf_begin);
            tc.open_popup_for_completion(left, poss);
            tc.tc_popup.set_title(arg_pair.aar_help->ht_name);
        } else if (arg_pair.aar_element.se_value.empty()
                   && tc.is_cursor_at_end_of_line())
        {
            tc.tc_suggestion
                = prompt.get_regex_suggestion(*top_view, al.al_string);
        } else {
            log_debug("not at end of line");
            tc.tc_suggestion.clear();
        }
    } else {
        log_debug("no arg");
    }
}

void
filter_sub_source::text_filter_row::ti_perform(textview_curses* top_view,
                                               textinput_curses& ti,
                                               filter_sub_source& parent)
{
    static const intern_string_t INPUT_SRC = intern_string::lookup("input");
    static auto& prompt = lnav::prompt::get();

    auto* tss = top_view->get_sub_source();
    auto& fs = tss->get_filters();
    auto new_value = ti.get_content();

    fs.fs_generation += 1;
    if (new_value.empty() || new_value == this->tfr_filter->get_id()) {
        this->ti_abort(top_view, ti, parent);
    } else {
        switch (this->tfr_filter->get_lang()) {
            case filter_lang_t::STATEMENT: {
                const auto* old_sf = dynamic_cast<const statement_filter*>(
                    this->tfr_filter.get());
                if (old_sf != nullptr
                    && new_value == old_sf->get_short_location())
                {
                    this->ti_abort(top_view, ti, parent);
                    break;
                }
                auto create_res = lnav::statement_filters::create(
                    this->tfr_filter->get_type(),
                    new_value,
                    this->tfr_filter->get_index());
                if (create_res.isErr()) {
                    lnav_data.ld_exec_context.ec_msg_callback_stack.back()(
                        create_res.unwrapErr());
                    this->ti_abort(top_view, ti, parent);
                    break;
                }
                auto sf = create_res.unwrap();
                auto dup = lnav::statement_filters::find_same(
                    fs, *sf, this->tfr_filter.get());
                if (dup != nullptr) {
                    auto um = lnav::console::user_message::error(
                        lnav::statement_filters::already_filtered_message(
                            *dup));
                    lnav_data.ld_exec_context.ec_msg_callback_stack.back()(um);
                    this->ti_abort(top_view, ti, parent);
                    break;
                }

                log_debug("filter panel: statement filter %s",
                          sf->get_id().c_str());
                this->tfr_filter->lf_deleted = true;
                tss->text_filters_changed();
                auto iter = std::find(fs.begin(), fs.end(), this->tfr_filter);
                *iter = sf;
                tss->text_filters_changed();
                break;
            }
            case filter_lang_t::NONE:
            case filter_lang_t::REGEX: {
                auto compile_res
                    = lnav::pcre2pp::code::from(new_value, PCRE2_CASELESS);

                if (compile_res.isErr()) {
                    auto ce = compile_res.unwrapErr();
                    auto um = lnav::console::to_user_message(INPUT_SRC, ce);
                    lnav_data.ld_exec_context.ec_msg_callback_stack.back()(um);
                    this->ti_abort(top_view, ti, parent);
                } else if (fs.get_filter(new_value) != nullptr) {
                    auto snip
                        = lnav::console::snippet::from(INPUT_SRC, new_value);
                    auto um = lnav::console::user_message::error(
                                  "Filter already exists")
                                  .with_snippet(snip);
                    lnav_data.ld_exec_context.ec_msg_callback_stack.back()(um);
                    this->ti_abort(top_view, ti, parent);
                } else {
                    auto code_ptr = compile_res.unwrap().to_shared();
                    this->tfr_filter->lf_deleted = true;
                    tss->text_filters_changed();

                    auto pf = std::make_shared<pcre_filter>(
                        this->tfr_filter->get_type(),
                        new_value,
                        this->tfr_filter->get_index(),
                        code_ptr);

                    prompt.get_history_for().insert_plain_content(new_value);

                    auto iter
                        = std::find(fs.begin(), fs.end(), this->tfr_filter);

                    *iter = pf;
                    tss->text_filters_changed();
                }
                break;
            }
            case filter_lang_t::SQL: {
                auto full_sql
                    = fmt::format(FMT_STRING("SELECT 1 WHERE {}"), new_value);
                auto_mem<sqlite3_stmt> stmt(sqlite3_finalize);
#ifdef SQLITE_PREPARE_PERSISTENT
                auto retcode = sqlite3_prepare_v3(lnav_data.ld_db.in(),
                                                  full_sql.c_str(),
                                                  full_sql.size(),
                                                  SQLITE_PREPARE_PERSISTENT,
                                                  stmt.out(),
                                                  nullptr);
#else
                auto retcode = sqlite3_prepare_v2(lnav_data.ld_db.in(),
                                                  full_sql.c_str(),
                                                  full_sql.size(),
                                                  stmt.out(),
                                                  nullptr);
#endif
                if (retcode != SQLITE_OK) {
                    auto sqlerr = annotate_sql_with_error(
                        lnav_data.ld_db.in(), full_sql.c_str(), nullptr);
                    auto um
                        = lnav::console::user_message::error(
                              "invalid SQL expression")
                              .with_reason(sqlite3_errmsg_to_attr_line(
                                  lnav_data.ld_db.in()))
                              .with_snippet(lnav::console::snippet::from(
                                  INPUT_SRC, sqlerr));
                    lnav_data.ld_exec_context.ec_msg_callback_stack.back()(um);
                    this->ti_abort(top_view, ti, parent);
                } else {
                    prompt.get_history_for().insert_plain_content(new_value);
                    lnav_data.ld_log_source.set_sql_filter(new_value,
                                                           stmt.release());
                    tss->text_filters_changed();
                }
                break;
            }
        }
    }

    top_view->reload_data();
}

void
filter_sub_source::text_filter_row::ti_abort(textview_curses* top_view,
                                             textinput_curses& tc,
                                             filter_sub_source& parent)
{
    auto* tss = top_view->get_sub_source();
    auto& fs = tss->get_filters();

    top_view->reload_data();
    fs.delete_filter("");
    this->tfr_filter->set_enabled(parent.fss_filter_state);
    tss->text_filters_changed();
}

/**
 * The edit line for a named search is the argument text of
 * :create-named-search.  A name cannot contain whitespace, so the first word
 * is the name and whatever follows it is the pattern.
 */
static std::pair<std::string, std::string>
split_named_search_input(const std::string& content)
{
    auto [name, pattern] = string_fragment::from_str(content).trim().split_when(
        [](char ch) { return isspace((unsigned char) ch) != 0; });

    return {name.to_string(), pattern.trim().to_string()};
}

void
filter_sub_source::named_search_row::value_for(const render_state& rs,
                                               attr_line_t& al)
{
    attr_line_builder alb(al);
    const auto* ns = rs.rs_top_view->find_named_search(this->nsr_name);

    if (ns == nullptr || ns->ns_enabled) {
        al.append("\u25c6"_ok);
    } else {
        al.append("\u25c7"_comment);
    }
    // The label is as wide as the IN/OUT field of a filter row so that the
    // hit counts in the two kinds of row line up, and the focus marker sits
    // in that padding so that focusing does not shift the columns.
    al.append(" ").append("SRCH"_table_header);
    if (ns != nullptr
        && rs.rs_top_view->get_focused_search_slot() == ns->ns_slot)
    {
        al.append(" ").append("▸"_ok).append(" ");
    } else {
        al.append("   ");
    }

    {
        auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_NUMBER));
        if (rs.rs_editing || ns == nullptr) {
            alb.appendf(FMT_STRING("{:>9}"), "-");
        } else {
            alb.appendf(
                FMT_STRING("{:>9L}"),
                rs.rs_top_view->search_matches_for_slot(ns->ns_slot).size());
        }
    }

    al.append(" hits ").append("|", VC_GRAPHIC.value(NCACS_VLINE)).append(" ");

    if (ns == nullptr) {
        return;
    }

    // The name is shown with the background that its matches wear in the
    // view, so the row and the highlighting read as the same thing.
    auto name_attrs = text_attrs{};
    name_attrs.ta_bg_color = view_colors::singleton().color_for_ident(
        string_fragment::from_str(ns->ns_name));
    al.append(ns->ns_name, VC_STYLE.value(name_attrs)).append(" ");

    attr_line_t content{ns->ns_pattern};
    readline_regex_highlighter(content, std::nullopt);
    al.append(content);
}

bool
filter_sub_source::named_search_row::handle_key(textview_curses* top_view,
                                                const ncinput& ch)
{
    const auto* ns = top_view->find_named_search(this->nsr_name);

    if (ns == nullptr) {
        return false;
    }

    switch (ch.eff_text[0]) {
        case ' ': {
            top_view->set_named_search_enabled(this->nsr_name, !ns->ns_enabled);
            return true;
        }
        case '.': {
            // Focusing again is how the focus is given up, since there is no
            // "all searches" row to move to.
            if (top_view->get_focused_search_slot() == ns->ns_slot) {
                top_view->clear_search_focus();
            } else {
                top_view->focus_named_search(this->nsr_name);
            }
            return true;
        }
        case 'D': {
            top_view->delete_named_search(this->nsr_name);
            return true;
        }
        default:
            return false;
    }
}

bool
filter_sub_source::named_search_row::prime_text_input(textview_curses* top_view,
                                                      textinput_curses& ti,
                                                      filter_sub_source& parent)
{
    static auto& prompt = lnav::prompt::get();

    prompt.focus_for(
        *top_view, ti, lnav::prompt::context_t::regex_filter, '\0', {});
    ti.tc_text_format = text_format_t::TF_PCRE;

    const auto* ns = top_view->find_named_search(this->nsr_name);
    if (ns == nullptr) {
        ti.set_content("");
        return true;
    }

    ti.set_content(
        fmt::format(FMT_STRING("{} {}"), ns->ns_name, ns->ns_pattern));

    // Hide the search while it is being edited so that the preview is the
    // only highlighting in the view.
    auto retval = ns->ns_enabled;
    top_view->set_named_search_enabled(this->nsr_name, false);

    return retval;
}

void
filter_sub_source::named_search_row::ti_change(textview_curses* top_view,
                                               textinput_curses& rc)
{
    auto& err = lnav_data.ld_filter_help_status_source.fss_error;
    auto [name, pattern] = split_named_search_input(rc.get_content());

    top_view->get_highlights().erase({highlight_source_t::PREVIEW, "preview"});
    top_view->set_needs_update();

    if (name.empty()) {
        err.clear();
        return;
    }

    auto name_res = textview_curses::validate_search_name(name);
    if (name_res.isErr()) {
        err.set_value("error: %s",
                      name_res.unwrapErr().um_message.get_string().c_str());
        return;
    }

    // A name on its own adopts the active search, the same as leaving the
    // pattern off of :create-named-search.
    if (pattern.empty()) {
        pattern = top_view->get_current_search_pattern();
    }
    if (pattern.empty()) {
        err.set_value("error: no active search to adopt, enter a pattern");
        return;
    }

    this->ti_completion_request(
        top_view, rc, completion_request_type_t::partial);

    auto regex_res = lnav::pcre2pp::code::from(pattern, PCRE2_CASELESS);
    if (regex_res.isErr()) {
        auto pe = regex_res.unwrapErr();
        err.set_value("error: %s", pe.get_message().c_str());
        return;
    }

    const auto* ns = top_view->find_named_search(name);
    if (ns != nullptr && name != this->nsr_name) {
        err.set_value("error: named search already exists");
        return;
    }

    // Preview with the background that the search itself will use.
    highlighter hl(regex_res.unwrap().to_shared());
    auto hl_attrs = text_attrs{};
    hl_attrs.ta_bg_color = view_colors::singleton().color_for_ident(
        string_fragment::from_str(name));
    hl_attrs |= text_attrs::style::blink;
    hl.with_attrs(hl_attrs);
    top_view->get_highlights()[{highlight_source_t::PREVIEW, "preview"}] = hl;
    top_view->set_needs_update();
    err.clear();
}

void
filter_sub_source::named_search_row::ti_completion_request(
    textview_curses* top_view,
    textinput_curses& tc,
    completion_request_type_t crt)
{
    static const auto SEARCH_HELP
        = help_text("named-search", "give a name to a search")
              .with_parameter(help_text("name", "The name for the search"))
              .with_parameter(
                  help_text("pattern", "The regular expression to search for")
                      .with_format(help_parameter_format_t::HPF_REGEX));
    static auto& prompt = lnav::prompt::get();

    auto& al = tc.tc_lines[tc.tc_cursor.y];
    auto al_sf = al.to_string_fragment().sub_cell_range(0, tc.tc_cursor.x);
    auto parse_res = lnav::command::parse_for_prompt(
        lnav_data.ld_exec_context, al_sf, SEARCH_HELP);

    switch (crt) {
        case completion_request_type_t::partial: {
            if (al_sf.endswith(" ")) {
                if (tc.is_cursor_at_end_of_line()) {
                    tc.tc_suggestion
                        = prompt.get_regex_suggestion(*top_view, al.al_string);
                }
                return;
            }
            break;
        }
        case completion_request_type_t::full:
            break;
    }

    auto byte_x = al_sf.column_to_byte_index(tc.tc_cursor.x);
    auto arg_res_opt = parse_res.arg_at(byte_x);
    if (!arg_res_opt) {
        return;
    }

    auto arg_pair = arg_res_opt.value();
    if (crt == completion_request_type_t::full
        || tc.tc_popup_type != textinput_curses::popup_type_t::none)
    {
        auto poss = prompt.get_cmd_parameter_completion(
            *top_view,
            &SEARCH_HELP,
            arg_pair.aar_help,
            arg_pair.aar_element.se_value);
        auto left = arg_pair.aar_element.se_value.empty()
            ? tc.tc_cursor.x
            : al_sf.byte_to_column_index(
                  arg_pair.aar_element.se_origin.sf_begin);
        tc.open_popup_for_completion(left, poss);
        tc.tc_popup.set_title(arg_pair.aar_help->ht_name);
    } else if (arg_pair.aar_element.se_value.empty()
               && tc.is_cursor_at_end_of_line())
    {
        tc.tc_suggestion = prompt.get_regex_suggestion(*top_view, al.al_string);
    } else {
        tc.tc_suggestion.clear();
    }
}

void
filter_sub_source::named_search_row::ti_perform(textview_curses* top_view,
                                                textinput_curses& ti,
                                                filter_sub_source& parent)
{
    static const intern_string_t INPUT_SRC = intern_string::lookup("input");

    auto report_error = [](const lnav::console::user_message& um) {
        lnav_data.ld_exec_context.ec_msg_callback_stack.back()(um);
    };
    auto [name, pattern] = split_named_search_input(ti.get_content());

    if (name.empty()) {
        this->ti_abort(top_view, ti, parent);
        return;
    }

    auto name_res = textview_curses::validate_search_name(name);
    if (name_res.isErr()) {
        report_error(name_res.unwrapErr());
        this->ti_abort(top_view, ti, parent);
        return;
    }

    auto adoption = textview_curses::search_adoption_t::keep;
    if (pattern.empty()) {
        // Nothing was typed after the name, so the active search is what is
        // being named -- and it steps aside for the named one.
        pattern = top_view->get_current_search_pattern();
        adoption = textview_curses::search_adoption_t::promote;
    }
    if (pattern.empty()) {
        report_error(lnav::console::user_message::error(
                         "expecting a pattern for the search")
                         .with_reason("there is no active search to adopt"));
        this->ti_abort(top_view, ti, parent);
        return;
    }

    // The pattern is compiled here, before anything is torn down, so that a
    // typo cannot take the original search with it.
    auto compile_res = lnav::pcre2pp::code::from(pattern, PCRE2_CASELESS);
    if (compile_res.isErr()) {
        report_error(
            lnav::console::to_user_message(INPUT_SRC, compile_res.unwrapErr()));
        this->ti_abort(top_view, ti, parent);
        return;
    }

    if (name != this->nsr_name && top_view->find_named_search(name) != nullptr)
    {
        report_error(
            lnav::console::user_message::error(
                attr_line_t().append_quoted(name).append(
                    " is already a named search"))
                .with_snippet(lnav::console::snippet::from(INPUT_SRC, name)));
        this->ti_abort(top_view, ti, parent);
        return;
    }

    // There is no way to change a search in place: the slot has to be given
    // up and the view scanned again, which is the same trade-off that the
    // lnav_view_searches table makes for DELETE followed by INSERT.
    if (!this->nsr_name.empty()) {
        top_view->delete_named_search(this->nsr_name);
    }

    auto create_res = top_view->create_named_search(name, pattern, adoption);
    if (create_res.isErr()) {
        report_error(create_res.unwrapErr());
    } else {
        if (!parent.fss_filter_state) {
            // A search that was disabled before the edit stays that way.
            top_view->set_named_search_enabled(name, false);
        }
        lnav::prompt::get().p_editor.set_alt_value(HELP_MSG_FOCUS_SEARCH);
    }

    top_view->reload_data();
}

void
filter_sub_source::named_search_row::ti_abort(textview_curses* top_view,
                                              textinput_curses& tc,
                                              filter_sub_source& parent)
{
    if (!this->nsr_name.empty()) {
        top_view->set_named_search_enabled(this->nsr_name,
                                           parent.fss_filter_state);
    }
    top_view->reload_data();
}

std::vector<std::unique_ptr<filter_sub_source::filter_row>>
filter_sub_source::rows_for(textview_curses* tc) const
{
    auto retval = row_vector{};
    auto* tss = tc->get_sub_source();
    if (tss == nullptr) {
        return retval;
    }

    const auto* ttt = dynamic_cast<text_time_translator*>(tss);

    if (ttt != nullptr) {
        if (this->fss_min_time) {
            retval.emplace_back(std::make_unique<min_time_filter_row>(
                this->fss_min_time.value()));
        } else {
            auto min_time = ttt->get_min_row_time();
            if (min_time) {
                retval.emplace_back(
                    std::make_unique<min_time_filter_row>(min_time.value()));
            }
        }
        if (this->fss_max_time) {
            retval.emplace_back(std::make_unique<max_time_filter_row>(
                this->fss_max_time.value()));
        } else {
            auto max_time = ttt->get_max_row_time();
            if (max_time) {
                retval.emplace_back(
                    std::make_unique<max_time_filter_row>(max_time.value()));
            }
        }
    }

    if (tss->get_min_log_level() != LEVEL_UNKNOWN) {
        retval.emplace_back(std::make_unique<level_filter_row>());
    }

    auto& fs = tss->get_filters();
    for (auto& tf : fs) {
        retval.emplace_back(std::make_unique<text_filter_row>(tf));
    }

    for (const auto& ns : tc->get_named_searches()) {
        retval.emplace_back(std::make_unique<named_search_row>(ns.ns_name));
    }
    if (this->fss_new_named_search) {
        retval.emplace_back(std::make_unique<named_search_row>(std::string()));
    }

    return retval;
}

std::pair<vis_line_t, std::unique_ptr<filter_sub_source::filter_row>>
filter_sub_source::find_row(textview_curses* tc,
                            const std::shared_ptr<text_filter>& tf)
{
    auto rows = this->rows_for(tc);
    auto index = 0_vl;
    for (auto& row : rows) {
        auto* tfr = dynamic_cast<text_filter_row*>(row.get());

        if (tfr != nullptr && tfr->tfr_filter == tf) {
            return {index, std::move(row)};
        }
        index += 1_vl;
    }
    ensure(false);
}
