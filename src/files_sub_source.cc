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

#include <vector>

#include "files_sub_source.hh"

#include "base/ansi_scrubber.hh"
#include "base/attr_line.builder.hh"
#include "base/fs_util.hh"
#include "base/humanize.hh"
#include "base/humanize.network.hh"
#include "base/humanize.time.hh"
#include "base/itertools.enumerate.hh"
#include "base/itertools.hh"
#include "base/opt_util.hh"
#include "base/string_util.hh"
#include "config.h"
#include "lnav.hh"
#include "mapbox/variant.hpp"
#include "md4cpp.hh"
#include "readline_highlighters.hh"
#include "sql_util.hh"

using namespace md4cpp::literals;
using namespace lnav::roles::literals;

namespace files_model {
files_list_selection
from_selection(std::optional<vis_line_t> sel_vis)
{
    if (!sel_vis) {
        return no_selection{};
    }

    auto& fc = lnav_data.ld_active_files;
    int sel = sel_vis.value();

    {
        safe::ReadAccess<safe_name_to_stubs> errs(*fc.fc_name_to_stubs);

        if (sel < (ssize_t) errs->size()) {
            auto iter = errs->begin();

            std::advance(iter, sel);
            return stub_selection::build(sel,
                                         stub_details{
                                             iter->first,
                                             iter->second.fsi_display_name,
                                             iter->second.fsi_description,
                                         });
        }

        sel -= errs->size();
    }

    if (sel < (ssize_t) fc.fc_other_files.size()) {
        auto iter = fc.fc_other_files.begin();

        std::advance(iter, sel);
        return other_selection::build(sel, iter);
    }

    sel -= fc.fc_other_files.size();

    if (sel < (ssize_t) fc.fc_files.size()) {
        auto iter = fc.fc_files.begin();

        std::advance(iter, sel);
        return file_selection::build(sel, iter);
    }

    return no_selection{};
}
}  // namespace files_model

bool
files_sub_source::list_input_handle_key(listview_curses& lv, const ncinput& ch)
{
    switch (ch.eff_text[0]) {
        case NCKEY_ENTER:
        case '\r': {
            auto sel = files_model::from_selection(lv.get_selection());

            sel.match(
                [](files_model::no_selection) {},
                [](files_model::stub_selection) {},
                [](files_model::other_selection) {},
                [&](files_model::file_selection& fs) {
                    auto& lss = lnav_data.ld_log_source;
                    auto lf = *fs.sb_iter;

                    lf->set_indexing(true);
                    lss.find_data(lf) | [](auto ld) {
                        ld->set_visibility(true);
                        lnav_data.ld_log_source.text_filters_changed();
                    };

                    if (lf->get_format() != nullptr) {
                        auto& log_view = lnav_data.ld_views[LNV_LOG];
                        lss.row_for_time(lf->front().get_timeval()) |
                            [](auto row) {
                                lnav_data.ld_views[LNV_LOG].set_selection(row);
                            };
                        ensure_view(&log_view);
                    } else {
                        auto& tv = lnav_data.ld_views[LNV_TEXT];
                        auto& tss = lnav_data.ld_text_source;

                        tss.to_front(lf);
                        tv.reload_data();
                        ensure_view(&tv);
                    }

                    lv.reload_data();
                    set_view_mode(ln_mode_t::PAGING);
                });

            return true;
        }

        case ' ': {
            auto sel = files_model::from_selection(lv.get_selection());

            sel.match([](files_model::no_selection) {},
                      [](files_model::stub_selection) {},
                      [](files_model::other_selection) {},
                      [&](files_model::file_selection& fs) {
                          auto& lss = lnav_data.ld_log_source;
                          auto lf = *fs.sb_iter;

                          log_debug("toggling visibility of file: %s",
                                    lf->get_filename().c_str());
                          lss.find_data(lf) | [](auto ld) {
                              ld->get_file_ptr()->set_indexing(!ld->ld_visible);
                              ld->set_visibility(!ld->ld_visible);
                          };

                          auto top_view = *lnav_data.ld_view_stack.top();
                          auto tss = top_view->get_sub_source();

                          if (tss != nullptr) {
                              if (tss != &lss) {
                                  lss.text_filters_changed();
                                  lnav_data.ld_views[LNV_LOG].reload_data();
                              }
                              tss->text_filters_changed();
                              top_view->reload_data();
                          }

                          lv.reload_data();
                      });
            return true;
        }
        case '/': {
            execute_command(lnav_data.ld_exec_context, "prompt search-files");
            return true;
        }
        case 'X': {
            auto sel = files_model::from_selection(lv.get_selection());

            sel.match([](files_model::no_selection) {},
                      [&](files_model::stub_selection& es) {
                          auto& fc = lnav_data.ld_active_files;

                          const auto& key = es.sb_iter.sd_key;
                          const auto& display_name = es.sb_iter.sd_display_name;

                          fc.fc_file_names.erase(key);
                          fc.fc_file_names.erase(display_name);

                          auto name_iter = fc.fc_file_names.begin();
                          while (name_iter != fc.fc_file_names.end()) {
                              if (name_iter->first == key
                                  || name_iter->first == display_name)
                              {
                                  fc.fc_file_names.erase(name_iter);
                                  name_iter = fc.fc_file_names.begin();
                                  continue;
                              }

                              auto rp_opt = humanize::network::path::from_str(
                                  name_iter->first);

                              if (rp_opt) {
                                  auto rp = *rp_opt;

                                  if (fmt::to_string(rp.home()) == key) {
                                      fc.fc_other_files.erase(name_iter->first);
                                      fc.fc_file_names.erase(name_iter);
                                      name_iter = fc.fc_file_names.begin();
                                      continue;
                                  }
                              }
                              ++name_iter;
                          }

                          // A file turned up by a glob has no fc_file_names
                          // entry of its own, so erasing above is not enough to
                          // keep the next scan from finding it again.
                          fc.fc_closed_files.insert(key);
                          fc.fc_name_to_stubs->writeAccess()->erase(key);
                          lv.reload_data();
                      },
                      [](files_model::other_selection) {},
                      [](files_model::file_selection) {});
            return true;
        }
    }
    return false;
}

void
files_sub_source::list_input_handle_scroll_out(listview_curses& lv)
{
    set_view_mode(ln_mode_t::PAGING);
    lnav_data.ld_filter_view.reload_data();
}

size_t
files_sub_source::text_line_count()
{
    const auto& fc = lnav_data.ld_active_files;
    auto retval = fc.fc_name_to_stubs->readAccess()->size()
        + fc.fc_other_files.size() + fc.fc_files.size();

    return retval;
}

size_t
files_sub_source::text_line_width(textview_curses& curses)
{
    return FOCUSED_WIDTH;
}

line_info
files_sub_source::text_value_for_line(textview_curses& tc,
                                      int line,
                                      std::string& value_out,
                                      text_sub_source::line_flags_t flags)
{
    bool selected = line == tc.get_selection();
    role_t cursor_role = lnav_data.ld_mode == ln_mode_t::FILES
        ? role_t::VCR_CURSOR_LINE
        : role_t::VCR_DISABLED_CURSOR_LINE;
    const auto& fc = lnav_data.ld_active_files;
    auto filename_width = std::min(fc.fc_largest_path_length, (size_t) 30);

    this->fss_curr_line.clear();
    auto& al = this->fss_curr_line;
    attr_line_builder alb(al);

    if (selected) {
        al.append(" ", VC_GRAPHIC.value(NCACS_RARROW));
    } else {
        al.append(" ");
    }
    {
        safe::ReadAccess<safe_name_to_stubs> errs(*fc.fc_name_to_stubs);

        if (line < (ssize_t) errs->size()) {
            auto iter = std::next(errs->begin(), line);
            auto path = std::filesystem::path(iter->second.fsi_display_name);
            auto fn = fmt::to_string(path.filename());

            truncate_to(fn, filename_width);
            al.append("   ");
            {
                auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_FILE));

                al.appendf(FMT_STRING("{:<{}}"), fn, filename_width);
            }
            al.append("   ");
            ui_icon_t icon = ui_icon_t::ok;
            switch (iter->second.fsi_description.um_level) {
                case lnav::console::user_message::level::raw:
                    break;
                case lnav::console::user_message::level::ok:
                    icon = ui_icon_t::ok;
                    break;
                case lnav::console::user_message::level::info:
                    icon = ui_icon_t::info;
                    break;
                case lnav::console::user_message::level::warning:
                    icon = ui_icon_t::warning;
                    break;
                case lnav::console::user_message::level::error:
                    icon = ui_icon_t::error;
                    break;
                case lnav::console::user_message::level::fatal:
                    icon = ui_icon_t::fatal;
                    break;
            }
            al.append(" ", VC_ICON.value(icon));
            if (selected) {
                al.with_attr_for_all(VC_ROLE.value(cursor_role));
            }

            value_out = al.get_string();
            return {};
        }

        line -= errs->size();
    }

    if (line < (ssize_t) fc.fc_other_files.size()) {
        auto iter = std::next(fc.fc_other_files.begin(), line);
        auto path = std::filesystem::path(iter->first);
        auto fn = fmt::to_string(path);

        truncate_to(fn, filename_width);
        al.append("   ");
        {
            auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_FILE));

            al.appendf(FMT_STRING("{:<{}}"), fn, filename_width);
        }
        al.append("   ").appendf(FMT_STRING("{:14}"), iter->second.ofd_format);
        if (selected) {
            al.with_attr_for_all(VC_ROLE.value(cursor_role));
        }
        if (line == (ssize_t) fc.fc_other_files.size() - 1) {
            al.with_attr_for_all(VC_STYLE.value(text_attrs::with_underline()));
        }

        value_out = al.get_string();
        return {};
    }

    line -= fc.fc_other_files.size();

    const auto& lf = fc.fc_files[line];
    const auto& loo = lf->get_open_options();
    auto ld_opt = lnav_data.ld_log_source.find_data(lf);
    auto fn = fmt::to_string(std::filesystem::path(lf->get_unique_path()));

    truncate_to(fn, filename_width);
    al.append(" ");
    if (ld_opt) {
        if (ld_opt.value()->ld_visible) {
            al.append("\u25c6"_ok);
        } else {
            al.append("\u25c7"_comment);
        }
    } else {
        al.append("\u25c6"_comment);
    }
    al.append(" ");
    al.appendf(FMT_STRING("{:<{}}"), fn, filename_width);
    // While a parallel pass is running, a worker owns this file: its size,
    // its stat and its decompress error are all being written from another
    // thread.  Everything drawn for such a file has to come from the tick's
    // reading of the progress slots instead.
    const auto* ipr = this->find_index_progress(lf->get_serial());

    al.append("  ");
    {
        auto ag = alb.with_attr(VC_ROLE.value(role_t::VCR_NUMBER));

        al.appendf(FMT_STRING("{:>8}"),
                   humanize::file_size(
                       ipr == nullptr ? lf->get_index_size() : ipr->ipr_offset,
                       humanize::alignment::columnar));
    }
    al.append(" ");
    if (ipr != nullptr) {
        if (ipr->ipr_has_progress) {
            al.append(humanize::sparkline(ipr->ipr_offset, ipr->ipr_total));
        } else {
            // bzip2 gives no position in the archive, so there is no honest
            // bar to draw -- say "working" rather than make one up.
            al.append(" ", VC_ICON.value(ui_icon_t::busy));
        }
    } else if (!lf->get_decompress_error().empty()) {
        al.append(" ", VC_ICON.value(ui_icon_t::error));
    } else if (!lf->get_notes().empty()) {
        al.append(" ", VC_ICON.value(ui_icon_t::warning));
    } else if (!lf->is_fully_indexed()) {
        auto prog = lf->get_index_progress();

        if (prog) {
            al.append(humanize::sparkline(prog->first, prog->second));
        } else {
            // No honest bar to draw, as above.
            al.append(" ", VC_ICON.value(ui_icon_t::busy));
        }
    } else if ((loo.loo_child_poller && loo.loo_child_poller->is_alive())
               || (loo.loo_piper && !loo.loo_piper->is_finished()))
    {
        al.append(" ", VC_ICON.value(ui_icon_t::busy));
    } else {
        al.append(" ", VC_ICON.value(ui_icon_t::ok));
    }
    if (selected) {
        al.with_attr_for_all(VC_ROLE.value(cursor_role));
    }

    value_out = al.get_string();
    this->fss_last_line_len = value_out.length();

    return {};
}

void
files_sub_source::text_attrs_for_line(textview_curses& tc,
                                      int line,
                                      string_attrs_t& value_out)
{
    value_out = this->fss_curr_line.get_attrs();
}

size_t
files_sub_source::text_size_for_line(textview_curses& tc,
                                     int line,
                                     text_sub_source::line_flags_t raw)
{
    return 0;
}

bool
files_overlay_source::list_static_overlay(const listview_curses& lv,
                                          media_t media,
                                          int y,
                                          int bottom,
                                          attr_line_t& value_out)
{
    if (y != 0) {
        return false;
    }
    auto& fc = lnav_data.ld_active_files;
    auto fc_prog = fc.fc_progress;
    safe::WriteAccess<safe_scan_progress> sp(*fc_prog);

    if (!sp->sp_extractions.empty()) {
        const auto& prog = sp->sp_extractions.front();

        value_out.with_ansi_string(fmt::format(
            FMT_STRING("{} Extracting " ANSI_COLOR(COLOR_CYAN) "{}" ANSI_NORM
                                                               "... {:>8}/{}"),
            humanize::sparkline(prog.ep_out_size, prog.ep_total_size),
            prog.ep_path.filename().string(),
            humanize::file_size(prog.ep_out_size, humanize::alignment::none),
            humanize::file_size(prog.ep_total_size,
                                humanize::alignment::none)));
        return true;
    }
    if (!sp->sp_tailers.empty()) {
        auto first_iter = sp->sp_tailers.begin();

        const auto pulse_role = ui_pulse_role(role_t::VCR_WARNING);

        value_out.append("\u2022", VC_ROLE.value(pulse_role))
            .append(attr_line_t::from_ansi_str(fmt::format(
                FMT_STRING(" Connecting to " ANSI_COLOR(
                    COLOR_CYAN) "{}" ANSI_NORM ": {}"),
                first_iter->first,
                first_iter->second.tp_message)));
        return true;
    }

    return false;
}

bool
files_sub_source::text_handle_mouse(
    textview_curses& tc,
    const listview_curses::display_line_content_t&,
    mouse_event& me)
{
    auto nci = ncinput{};
    if (me.is_click_in(mouse_button_t::BUTTON_LEFT, 1, 3)) {
        nci.id = ' ';
        nci.eff_text[0] = ' ';
        this->list_input_handle_key(tc, nci);
    }
    if (me.is_double_click_in(mouse_button_t::BUTTON_LEFT, line_range{4, -1})) {
        nci.id = '\r';
        nci.eff_text[0] = '\r';
        this->list_input_handle_key(tc, nci);
    }

    return false;
}

void
files_sub_source::text_update_marks(vis_bookmarks& bm)
{
    auto& bm_errs = bm[&textview_curses::BM_ERRORS];
    auto& bm_warn = bm[&textview_curses::BM_WARNINGS];

    bm_errs.clear();
    bm_warn.clear();

    auto index = 0_vl;

    auto& fc = lnav_data.ld_active_files;
    {
        safe::ReadAccess<safe_name_to_stubs> stubs(*fc.fc_name_to_stubs);

        for (const auto& stub_pair : *stubs) {
            switch (stub_pair.second.fsi_description.um_level) {
                case lnav::console::user_message::level::warning:
                    bm_warn.insert_once(index);
                    break;
                case lnav::console::user_message::level::error:
                    bm_errs.insert_once(index);
                    break;
                default:
                    break;
            }
            index += 1_vl;
        }
    }

    index += vis_line_t(fc.fc_other_files.size());

    for (const auto& lf : fc.fc_files) {
        if (!lf->get_decompress_error().empty()) {
            bm_errs.insert_once(index);
        } else if (!lf->get_notes().empty()) {
            bm_warn.insert_once(index);
        }
        index += 1_vl;
    }
}

void
files_sub_source::text_selection_changed(textview_curses& tc)
{
    if (this->is_index_pass_in_flight()) {
        // The tick of a parallel pass moves the selection to follow the file
        // being indexed, and the details below are built from that file's
        // format match messages, invalid-line info and embedded metadata --
        // all of which a worker is writing.  The closing tick calls back here
        // once the pass has joined.
        this->fss_details_stale = true;
        return;
    }
    this->fss_details_stale = false;

    auto sel = files_model::from_selection(tc.get_selection());
    std::vector<attr_line_t> details;

    this->fss_details_mtime = std::chrono::microseconds::zero();
    this->fss_details_netloc = std::nullopt;
    sel.match(
        [](files_model::no_selection) {},

        [&details](const files_model::stub_selection& es) {
            es.sb_iter.sd_description.to_attr_line().split_lines(details);
        },
        [&details, this](const files_model::other_selection& os) {
            auto path = std::filesystem::path(os.sb_iter->first);

            details.emplace_back(
                attr_line_t().appendf(FMT_STRING("Full path: {}"), path));
            if (os.sb_iter->second.ofd_format == file_format_t::REMOTE) {
                this->append_remote_details(os.sb_iter->first, details);
                return;
            }
            details.emplace_back(attr_line_t("  ").append("Match Details"_h3));
            for (const auto& msg : os.sb_iter->second.ofd_details) {
                auto msg_al = msg.to_attr_line();

                for (auto& msg_line : msg_al.rtrim().split_lines()) {
                    msg_line.insert(0, 4, ' ');
                    details.emplace_back(msg_line);
                }
            }
        },
        [&details, this](const files_model::file_selection& fs) {
            static constexpr auto NAME_WIDTH = 17;

            auto lf = *fs.sb_iter;
            this->fss_details_mtime = lf->get_modified_time();
            const auto fd = lf->get_details();
            const auto& path = fd.d_path;
            const auto& actual_path = fd.d_actual_path;

            details.emplace_back(attr_line_t()
                                     .appendf(FMT_STRING("{}"), path.filename())
                                     .with_attr_for_all(VC_STYLE.value(
                                         text_attrs::with_bold())));
            details.emplace_back(
                attr_line_t("  ")
                    .append(":open_file_folder:"_emoji)
                    .appendf(FMT_STRING(" {}"), path.parent_path()));

            if (!fd.d_decompress_error.empty()) {
                details.emplace_back(
                    attr_line_t("  ")
                        .append("Error"_h2)
                        .append(": ")
                        .append(lnav::roles::error(fd.d_decompress_error)));
            }

            if (!fd.d_notes.empty()) {
                details.emplace_back(
                    attr_line_t("  ").append("Notes"_h2).append(":"));
                for (const auto& [note_kind, note_um] : fd.d_notes.entries()) {
                    for (const auto& note_line :
                         note_um.to_attr_line().split_lines())
                    {
                        details.emplace_back(
                            attr_line_t("    ").append(note_line));
                    }
                }
            }
            details.emplace_back(attr_line_t("  ").append("General"_h2));
            if (actual_path) {
                if (path != actual_path.value()) {
                    auto line = attr_line_t()
                                    .append("Actual Path"_h3)
                                    .right_justify(NAME_WIDTH)
                                    .append(": ")
                                    .append(lnav::roles::file(
                                        fmt::to_string(actual_path.value())))
                                    .move();
                    details.emplace_back(line);
                }
            } else {
                details.emplace_back(attr_line_t().append("  Piped"));
            }
            if (fd.d_glob_pattern) {
                details.emplace_back(
                    attr_line_t()
                        .append("Glob Pattern"_h3)
                        .right_justify(NAME_WIDTH)
                        .append(": ")
                        .append(lnav::roles::file(fd.d_glob_pattern.value())));
            }
            if (fd.d_child_command) {
                const auto& child = fd.d_child_command.value();
                auto cmd_al = attr_line_t(child.cc_description);
                readline_shlex_highlighter(cmd_al, std::nullopt);
                cmd_al.with_attr_for_all(
                    VC_ROLE.value(role_t::VCR_QUOTED_CODE));
                auto child_icon = ui_icon_t::ok;
                if (child.cc_running) {
                    child_icon = ui_icon_t::busy;
                } else if (child.cc_exit_status.value_or(0) != 0) {
                    child_icon = ui_icon_t::error;
                }
                details.emplace_back(
                    attr_line_t()
                        .append("Child Command"_h3)
                        .right_justify(NAME_WIDTH)
                        .append(": ")
                        .append("  ", VC_ICON.value(child_icon))
                        .append(cmd_al));
            }
            if (fd.d_text_format) {
                details.emplace_back(
                    attr_line_t()
                        .append("MIME Type"_h3)
                        .right_justify(NAME_WIDTH)
                        .append(": ")
                        .append(fmt::to_string(fd.d_text_format.value())));
            }
            auto ltime
                = std::chrono::seconds{convert_log_time_to_local(fd.d_mtime)};
            auto ltime_str = lnav::to_rfc3339_string(ltime, 'T');
            details.emplace_back(attr_line_t()
                                     .append("Last Modified"_h3)
                                     .right_justify(NAME_WIDTH)
                                     .append(": ")
                                     .append(ltime_str));
            details.emplace_back(
                attr_line_t()
                    .append("Size"_h3)
                    .right_justify(NAME_WIDTH)
                    .append(": ")
                    .append(humanize::file_size(fd.d_size,
                                                humanize::alignment::none)));
            if (fd.d_compressed_size) {
                details.emplace_back(attr_line_t()
                                         .append("Compressed Size"_h3)
                                         .right_justify(NAME_WIDTH)
                                         .append(": ")
                                         .append(humanize::file_size(
                                             fd.d_compressed_size.value(),
                                             humanize::alignment::none)));
            }

            details.emplace_back(attr_line_t()
                                     .append("Lines"_h3)
                                     .right_justify(NAME_WIDTH)
                                     .append(": ")
                                     .append(lnav::roles::number(fmt::format(
                                         FMT_STRING("{:L}"), fd.d_lines))));
            {
                const auto& activity = fd.d_activity;
                if (activity.la_index.is_wall_us
                    > std::chrono::microseconds::zero())
                {
                    auto fmt_us = [](std::chrono::microseconds us) {
                        return humanize::time::duration::from(us)
                            .with_compact(false)
                            .to_string();
                    };
                    auto index_line
                        = attr_line_t()
                              .append("Index Time"_h3)
                              .right_justify(NAME_WIDTH)
                              .append(": ")
                              .append(fmt_us(activity.la_index.is_wall_us))
                              .append(" wall, ")
                              .append(fmt_us(activity.la_index.is_cpu_us))
                              .append(" CPU")
                              .move();
                    details.emplace_back(std::move(index_line));
                }
                if (activity.la_index.is_memory_bytes > 0) {
                    details.emplace_back(
                        attr_line_t()
                            .append("Index Memory"_h3)
                            .right_justify(NAME_WIDTH)
                            .append(": ")
                            .append(humanize::file_size(
                                activity.la_index.is_memory_bytes,
                                humanize::alignment::none)));
                }
                if (activity.la_line_buffer_memory_bytes > 0) {
                    details.emplace_back(
                        attr_line_t()
                            .append("Line Buffer"_h3)
                            .right_justify(NAME_WIDTH)
                            .append(": ")
                            .append(humanize::file_size(
                                activity.la_line_buffer_memory_bytes,
                                humanize::alignment::none)));
                }
                if (activity.la_metric_cache_memory_bytes > 0) {
                    details.emplace_back(
                        attr_line_t()
                            .append("Metric Cache"_h3)
                            .right_justify(NAME_WIDTH)
                            .append(": ")
                            .append(humanize::file_size(
                                activity.la_metric_cache_memory_bytes,
                                humanize::alignment::none)));
                }
            }
            if (fd.d_times) {
                const auto& times = fd.d_times.value();
                const auto& tr = times.t_content;
                details.emplace_back(attr_line_t()
                                         .append("Time Range"_h3)
                                         .right_justify(NAME_WIDTH)
                                         .append(": ")
                                         .append(lnav::to_rfc3339_string(
                                             to_timeval(tr.tr_begin), 'T'))
                                         .append(" - ")
                                         .append(lnav::to_rfc3339_string(
                                             to_timeval(tr.tr_end), 'T')));
                if (times.t_cutoff.has_lower_bound()) {
                    details.emplace_back(
                        attr_line_t()
                            .append("Cutoff From"_h3)
                            .right_justify(NAME_WIDTH)
                            .append(": ")
                            .append(lnav::to_rfc3339_string(
                                to_timeval(times.t_cutoff.tr_begin), 'T')));
                }
                if (times.t_cutoff.has_upper_bound()) {
                    details.emplace_back(
                        attr_line_t()
                            .append("Cutoff To"_h3)
                            .right_justify(NAME_WIDTH)
                            .append(": ")
                            .append(lnav::to_rfc3339_string(
                                to_timeval(times.t_cutoff.tr_end), 'T')));
                }
                details.emplace_back(attr_line_t()
                                         .append("Duration"_h3)
                                         .right_justify(NAME_WIDTH)
                                         .append(": ")
                                         .append(humanize::time::duration::from(
                                                     tr.tr_end - tr.tr_begin)
                                                     .to_string()));
                auto base_line
                    = attr_line_t()
                          .append("Base Time"_h3)
                          .right_justify(NAME_WIDTH)
                          .append(": ")
                          .append(lnav::to_rfc3339_string(times.t_base_time,
                                                          'T'))
                          .append(" UTC");

                times.t_base_time_source.match(
                    [&](const logfile::file_line& fl) {
                        base_line.append(" - provided by line ")
                            .append(
                                lnav::roles::number(fmt::to_string(fl.value_)));
                    },
                    [&](const logfile::file_mtime&) {
                        base_line.append(
                            " - provided by the file's modification time");
                    },
                    [&](const logfile::embedded_file_time&) {
                        base_line.append(
                            " - provided by the modification time embedded in "
                            "the file");
                    });
                details.emplace_back(std::move(base_line));
            }

            const auto& tri = fd.d_time_rollovers;
            if (tri.tri_total > 0) {
                details.emplace_back(
                    attr_line_t()
                        .append("Time Rollovers"_h3)
                        .right_justify(NAME_WIDTH)
                        .append(": ")
                        .append(lnav::roles::number(
                            fmt::format(FMT_STRING("{:L}"), tri.tri_total)))
                        .append(" - the timestamps leave out part of the date, "
                                "so lines before a time that went backward "
                                "were moved back"));
                for (const auto& entry : tri.tri_entries) {
                    const auto& tr = entry.e_rollover;
                    std::string unit;
                    if (tr.tr_off_year != 0) {
                        unit = "1 year";
                    } else if (tr.tr_off_month != 0) {
                        unit = "1 month";
                    } else if (tr.tr_off_day != 0) {
                        unit = "1 day";
                    } else {
                        unit = "1 hour";
                    }
                    auto line = attr_line_t()
                                    .pad_to(NAME_WIDTH + 2)
                                    .append(unit)
                                    .append(" at ")
                                    .move();
                    if (entry.e_line) {
                        line.append("line ").append(lnav::roles::number(
                            fmt::format(FMT_STRING("{:L}"),
                                        entry.e_line.value())));
                    } else {
                        line.append("offset ").append(lnav::roles::number(
                            fmt::format(FMT_STRING("{:L}"), tr.tr_offset)));
                    }
                    details.emplace_back(std::move(line));
                }
                if (tri.tri_total > tri.tri_entries.size()) {
                    details.emplace_back(
                        attr_line_t()
                            .pad_to(NAME_WIDTH + 2)
                            .append(fmt::format(
                                FMT_STRING("... and {:L} more"),
                                tri.tri_total - tri.tri_entries.size())));
                }
            }

            if (fd.d_options_path) {
                details.emplace_back(
                    attr_line_t()
                        .append("Options Path"_h3)
                        .right_justify(NAME_WIDTH)
                        .append(": ")
                        .append(lnav::roles::file(fd.d_options_path.value())));
                if (fd.d_timezone) {
                    details.emplace_back(
                        attr_line_t()
                            .append("Timezone"_h3)
                            .right_justify(NAME_WIDTH)
                            .append(": ")
                            .append(lnav::roles::symbol(fd.d_timezone.value())));
                }
            }

            {
                details.emplace_back(
                    attr_line_t()
                        .append("Provenance"_h3)
                        .right_justify(NAME_WIDTH)
                        .append(": ")
                        .append(fmt::to_string(fd.d_provenance)));
                details.emplace_back(
                    attr_line_t()
                        .append("Flags"_h3)
                        .right_justify(NAME_WIDTH)
                        .append(": ")
                        .append(lnav::roles::for_flag(
                            "\u2022", fd.d_include_in_session))
                        .append("include-in-session")
                        .append(", ")
                        .append(
                            lnav::roles::for_flag("\u2022", fd.d_detect_format))
                        .append("detect-format"));
                if (fd.d_init_location.valid()) {
                    auto loc = fd.d_init_location.match(
                        [](default_for_text_format) {
                            return std::string("default");
                        },
                        [](file_location_tail) { return std::string("tail"); },
                        [](int vl) {
                            return fmt::format(FMT_STRING("L{:L}"), vl);
                        },
                        [](std::string section) { return section; });
                    details.emplace_back(attr_line_t()
                                             .append("Initial Location"_h3)
                                             .right_justify(NAME_WIDTH)
                                             .append(": ")
                                             .append(loc));
                }
            }

            {
                auto line = attr_line_t("  ")
                                .append("Log Format"_h2)
                                .append(": ")
                                .move();

                if (fd.d_format_name) {
                    line.append(lnav::roles::identifier(
                        fd.d_format_name.value().to_string()));
                } else {
                    line.append("(none)"_comment);
                }
                details.emplace_back(line);
            }

            if (fd.d_format_name) {
                const auto um = lnav::console::user_message::info(
                    attr_line_t("The file contents matched this log format and "
                                "will be shown in the LOG view"));
                um.to_attr_line().rtrim().split_lines()
                    | lnav::itertools::for_each([&details](const auto& al) {
                          details.emplace_back(attr_line_t("    ").append(al));
                      });
            } else {
                auto cmd
                    = attr_line_t("lnav -m format ")
                          .append("format-name",
                                  VC_STYLE.value(text_attrs::with_underline()))
                          .append(" test ")
                          .append(path)
                          .with_attr_for_all(
                              VC_ROLE.value(role_t::VCR_QUOTED_CODE));
                const auto um
                    = lnav::console::user_message::info(

                          "The file contents did not match any log "
                          "formats and can be accessed in the TEXT view")
                          .with_help(attr_line_t("If you expected this file to "
                                                 "match a particular "
                                                 "format, you can run the "
                                                 "following to get more "
                                                 "details:\n  ")
                                         .append(cmd));
                um.to_attr_line().rtrim().split_lines()
                    | lnav::itertools::for_each([&details](const auto& al) {
                          details.emplace_back(attr_line_t("    ").append(al));
                      });
            }

            details.emplace_back(
                attr_line_t("    ").append("Match Details"_h3));
            for (const auto& msg : fd.d_format_match_messages) {
                auto msg_al = msg.to_attr_line();

                for (auto& msg_line : msg_al.rtrim().split_lines()) {
                    msg_line.insert(0, 6, ' ');
                    details.emplace_back(msg_line);
                }
            }

            const auto& ili = fd.d_invalid_lines;
            if (ili.ili_total > 0) {
                auto dotdot = ili.ili_total
                    > logfile::invalid_line_info::MAX_INVALID_LINES;
                auto um = lnav::console::user_message::error(
                              attr_line_t()
                                  .append(lnav::roles::number(
                                      fmt::to_string(ili.ili_total)))
                                  .append(" line(s) are not handled by the "
                                          "format and considered invalid"))
                              .with_note(attr_line_t("Lines: ")
                                             .join(ili.ili_lines, ", ")
                                             .append(dotdot ? ", ..." : ""))
                              .with_help(
                                  "The format may be need to be adjusted to "
                                  "capture these lines");

                details.emplace_back(attr_line_t());
                um.to_attr_line().rtrim().split_lines()
                    | lnav::itertools::for_each([&details](const auto& al) {
                          details.emplace_back(attr_line_t("    ").append(al));
                      });
            }

            {
                const auto& meta = lf->get_embedded_metadata();

                if (!meta.empty()) {
                    details.emplace_back(
                        attr_line_t("  ").append("Embedded Metadata:"_h2));
                    for (const auto& [index, meta_pair] :
                         lnav::itertools::enumerate(meta))
                    {
                        details.emplace_back(
                            attr_line_t("  ")
                                .appendf(FMT_STRING("[{}]"), index)
                                .append(" ")
                                .append(lnav::roles::h3(meta_pair.first)));
                        details.emplace_back(
                            attr_line_t("      MIME Type: ")
                                .append(lnav::roles::symbol(fmt::to_string(
                                    meta_pair.second.m_format))));
                        line_range lr{6, -1};
                        details.emplace_back(attr_line_t().with_attr(
                            string_attr{lr, VC_GRAPHIC.value(NCACS_HLINE)}));
                        const auto val_sf = string_fragment::from_str(
                            meta_pair.second.m_value);
                        for (const auto val_line : val_sf.split_lines()) {
                            details.emplace_back(
                                attr_line_t("      ").append(val_line));
                        }
                    }
                }
            }
        });

    this->fss_details_source->replace_with(details);
    if (this->fss_details_netloc) {
        // The panel is only a few lines tall and the remote's log, which
        // is what shows what is going on, is at the end.
        lnav_data.ld_file_details_view.set_selection_to_last_row();
    }
}

void
files_sub_source::append_remote_details(const std::string& path,
                                        std::vector<attr_line_t>& details)
{
    static constexpr auto NAME_WIDTH = 17;

    auto rp_opt = humanize::network::path::from_str(path);
    if (!rp_opt) {
        return;
    }

    const auto& loc = rp_opt->p_locality;
    auto netloc = fmt::to_string(rp_opt->home());
    auto field = [&details](const char* name, auto value) {
        details.emplace_back(attr_line_t()
                                 .append(lnav::roles::h3(name))
                                 .right_justify(NAME_WIDTH)
                                 .append(": ")
                                 .append(value));
    };
    auto level_to_role = [](lnav::console::user_message::level level) {
        switch (level) {
            case lnav::console::user_message::level::ok:
                return role_t::VCR_OK;
            case lnav::console::user_message::level::warning:
                return role_t::VCR_WARNING;
            case lnav::console::user_message::level::error:
            case lnav::console::user_message::level::fatal:
                return role_t::VCR_ERROR;
            default:
                return role_t::VCR_TEXT;
        }
    };

    this->fss_details_netloc = netloc;

    details.emplace_back(attr_line_t("  ").append("Remote"_h2));
    if (loc.l_transport == network::transport_t::kubectl) {
        field("Transport", "kubectl");
        field("Namespace",
              lnav::roles::identifier(loc.l_namespace.value_or("")));
        field("Pod", lnav::roles::identifier(loc.l_hostname));
        if (loc.l_container) {
            field("Container",
                  lnav::roles::identifier(loc.l_container.value()));
        } else {
            field("Container", lnav::roles::comment("(default)"));
        }
    } else {
        field("Transport", "ssh");
        field("Host", lnav::roles::identifier(fmt::to_string(loc)));
    }
    field("Remote Path", lnav::roles::file(rp_opt->p_path));

    auto sp = lnav_data.ld_active_files.fc_progress->readAccess();
    auto status_iter = sp->sp_remotes.find(netloc);
    if (status_iter == sp->sp_remotes.end()) {
        return;
    }

    const auto& rs = status_iter->second;
    field("Status",
          attr_line_t().append(
              rs.rs_state, VC_ROLE.value(level_to_role(rs.rs_state_level))));
    if (!rs.rs_uname.empty()) {
        field("System", rs.rs_uname);
    }

    details.emplace_back(attr_line_t("  ").append("Log"_h2));
    for (const auto& entry : rs.rs_log) {
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(
            entry.le_time.time_since_epoch());
        auto secs = std::chrono::duration_cast<std::chrono::seconds>(us);
        auto local_us = std::chrono::microseconds{
            std::chrono::seconds{convert_log_time_to_local(secs.count())}
            + (us - secs)};
        // Only the time of day, with milliseconds, since the connection
        // steps are close together.
        auto time_str = lnav::to_rfc3339_string(local_us, 'T').substr(11, 12);
        const auto& um = entry.le_message;
        auto lines = um.to_attr_line().rtrim().split_lines();
        for (size_t lpc = 0; lpc < lines.size(); lpc++) {
            auto line = attr_line_t("    ");

            if (lpc == 0) {
                line.append(lnav::roles::time_ago(time_str)).append("  ");
            } else {
                line.append(time_str.size() + 2, ' ');
            }
            details.emplace_back(line.append(lines[lpc]));
        }
    }
}

void
files_sub_source::remote_status_changed(const std::string& netloc)
{
    if (this->fss_details_netloc != netloc
        || this->fss_details_source == nullptr)
    {
        return;
    }

    // Keep following the log, unless the user has moved away from the end
    // to look at something.
    auto& details_view = lnav_data.ld_file_details_view;
    auto old_sel = details_view.get_selection();
    auto at_end = !old_sel
        || old_sel.value() + 1_vl >= details_view.get_inner_height();

    this->text_selection_changed(lnav_data.ld_files_view);
    if (!at_end) {
        details_view.set_selection(old_sel.value());
    }
    details_view.reload_data();
}
