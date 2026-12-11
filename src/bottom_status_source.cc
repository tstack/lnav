/**
 * Copyright (c) 2019, Timothy Stack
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

#include "bottom_status_source.hh"

#include "base/snippet_highlighters.hh"
#include "config.h"
#include "fmt/format.h"

using namespace lnav::roles::literals;

bottom_status_source::bottom_status_source()
{
    this->bss_fields[BSF_LINE_NUMBER].set_min_width(10);
    this->bss_fields[BSF_LINE_NUMBER].set_share(1000);
    this->bss_fields[BSF_PERCENT].set_width(6);
    this->bss_fields[BSF_PERCENT].set_left_pad(1);
    this->bss_fields[BSF_HITS].set_min_width(10);
    this->bss_fields[BSF_HITS].set_share(5);
    this->bss_fields[BSF_SEARCH_TERM].set_min_width(10);
    this->bss_fields[BSF_SEARCH_TERM].set_share(1);
    this->bss_fields[BSF_LOADING].set_width(0);
    this->bss_fields[BSF_LOADING].right_justify(true);
    this->bss_fields[BSF_HELP].set_width(14);
    auto help_al = attr_line_t(" ").append("?"_hotkey).append(":View Help ");
    this->bss_fields[BSF_HELP].set_value(help_al);
    this->bss_fields[BSF_HELP].right_justify(true);
    this->bss_prompt.set_left_pad(1);
    this->bss_prompt.set_min_width(35);
    this->bss_prompt.set_share(1);
    this->bss_error.set_left_pad(1);
    this->bss_error.set_min_width(35);
    this->bss_error.set_share(1);
    this->bss_line_error.set_left_pad(1);
    this->bss_line_error.set_min_width(35);
    this->bss_line_error.set_share(1);
}

void
bottom_status_source::update_line_number(listview_curses* lc)
{
    auto& sf = this->bss_fields[BSF_LINE_NUMBER];
    auto sel = lc->get_selection();

    if (lc->get_inner_height() == 0) {
        sf.set_value(" L0"_frag);
    } else if (sel) {
        sf.set_value(" L%'d", (int) sel.value());
    } else {
        sf.set_value(" L-"_frag);
    }

    this->bss_line_error.set_value(
        lc->map_top_row([](const attr_line_t& top_row)
                            -> std::optional<std::string> {
              const auto& sa = top_row.get_attrs();
              auto error_wrapper = get_string_attr(sa, SA_ERROR);
              if (error_wrapper) {
                  return error_wrapper.value().get();
              }
              return std::nullopt;
          }).value_or(""));
}

bottom_status_source::search_report_t
bottom_status_source::search_report_for(textview_curses& tc)
{
    if (tc.get_focused_search_slot()) {
        return search_report_t::focused;
    }
    // With no named search in play, n/N covers the interactive search and
    // nothing else, so there is no distinction to draw.
    if (tc.get_named_searches().empty()) {
        return search_report_t::interactive;
    }

    return search_report_t::all;
}

void
bottom_status_source::update_search_term(textview_curses& tc)
{
    auto& sf = this->bss_fields[BSF_SEARCH_TERM];
    auto search_term = tc.get_current_search();

    this->bss_focused_search_slot = tc.get_focused_search_slot();
    this->bss_search_report = search_report_for(tc);
    sf.clear();
    switch (this->bss_search_report) {
        case search_report_t::all: {
            // n/N is moving through more than one pattern, so there is no
            // single term to put here.
            sf.get_value().append("all searches"_variable);
            search_term.clear();
            break;
        }
        case search_report_t::focused: {
            auto focused_name = tc.get_focused_search_name();

            if (focused_name) {
                const auto* ns = tc.find_named_search(focused_name.value());
                // The name wears the background that its matches wear in the
                // view, so the field and the highlighting read as the same
                // search.
                auto name_attrs = text_attrs{};

                name_attrs.ta_bg_color
                    = view_colors::singleton().color_for_ident(
                        string_fragment::from_str(focused_name.value()));
                sf.get_value()
                    .append(" ")
                    .append(focused_name.value(), VC_STYLE.value(name_attrs))
                    .append(" ");
                search_term = ns == nullptr ? std::string() : ns->ns_pattern;
            }
            break;
        }
        case search_report_t::interactive:
            break;
    }
    if (!search_term.empty()) {
        auto search_term_al = attr_line_t(search_term);

        lnav::snippets::regex_highlighter(
            search_term_al, -1, line_range{0, (int) search_term_al.length()});
        sf.get_value().append_quoted(search_term_al);
    }

    this->bss_paused = tc.is_paused();
    this->update_activity();
}

void
bottom_status_source::update_percent(listview_curses* lc)
{
    status_field& sf = this->bss_fields[BSF_PERCENT];
    vis_line_t top = lc->get_top();
    vis_line_t bottom, height;
    unsigned long width;
    double percent;

    lc->get_dimensions(height, width);

    if (lc->get_inner_height() > 0) {
        bottom = std::min(top + height - 1_vl, lc->get_inner_height() - 1_vl);
        percent = (double) (bottom + 1);
        percent /= (double) lc->get_inner_height();
        percent *= 100.0;
    } else {
        percent = 0.0;
    }
    sf.set_value("%3d%% ", (int) percent);
}

bool
bottom_status_source::update_marks(listview_curses* lc)
{
    auto* tc = static_cast<textview_curses*>(lc);
    status_field& sf = this->bss_fields[BSF_HITS];
    auto retval = false;

    // The count has to cover the same hits that n/N moves through, since the
    // term it is labelled with names them.
    auto focused_slot = tc->get_focused_search_slot();

    if (focused_slot != this->bss_focused_search_slot
        || search_report_for(*tc) != this->bss_search_report)
    {
        this->update_search_term(*tc);
    }

    auto report = search_report_for(*tc);
    const auto& bv = [tc, report, focused_slot]() -> const vis_bm_vec& {
        switch (report) {
            case search_report_t::focused:
                return tc->search_matches_for_slot(focused_slot.value());
            case search_report_t::all:
                return tc->get_bookmarks()[&textview_curses::BM_SEARCH];
            case search_report_t::interactive:
                break;
        }
        return tc->get_interactive_matches();
    }();

    // The count is emboldened for a moment after it changes so that new hits
    // arriving in a live log can be noticed without the field flashing.  A
    // count for a different search is not a change in this sense.
    auto& timer = ui_periodic_timer::singleton();
    auto hit_count = bv.size();
    auto search_id
        = std::make_tuple(report, focused_slot, tc->get_current_search());
    if (search_id != this->bss_hit_count_search) {
        this->bss_hit_count_search = std::move(search_id);
        this->bss_hit_count_fade = 0;
    } else if (hit_count != this->bss_last_hit_count) {
        timer.start_fade(this->bss_hit_count_fade, HIT_COUNT_FADE_TICKS);
    }
    this->bss_last_hit_count = hit_count;
    auto emphasize = timer.fade_diff(this->bss_hit_count_fade) > 0;

    // A focused search and the "all searches" label always name something, so
    // they get a count even when it is zero.  The interactive search on its
    // own leaves the field empty until there is a pattern to count.
    if (!bv.empty() || report != search_report_t::interactive
        || !tc->get_current_search().empty())
    {
        auto vl = tc->get_selection();
        if (vl) {
            auto count_al
                = attr_line_t().appendf(FMT_STRING("{:L}"), hit_count);
            if (emphasize) {
                count_al.with_attr_for_all(
                    VC_STYLE.value(text_attrs::with_bold()));
            }

            attr_line_t al;
            auto lb = bv.bv_tree.find(vl.value());
            if (lb != bv.bv_tree.end()) {
                al.append("  Hit ")
                    .appendf(FMT_STRING("{:L}"), lb - bv.bv_tree.begin() + 1)
                    .append(" of ")
                    .append(count_al)
                    .append(" for ");
            } else {
                al.append("  ")
                    .append(count_al)
                    .append(hit_count == 1 ? " hit for " : " hits for ");
            }
            if (sf.set_value(al) || emphasize != this->bss_hit_count_bold) {
                // set_value() only compares the text, so a change in just
                // the emphasis has to be applied here.
                sf.get_value() = al;
                retval = true;
            }
            this->bss_hit_count_bold = emphasize;
        }
    } else if (tc->is_searching_for(SEARCH_ANIMATION_DELAY)) {
        // A search that this field is not counting -- a named search, say --
        // is running, so update_hits() has the cylon going.  Say what is
        // happening instead of animating an empty field.
        retval = sf.set_value("  Searching...  "_frag);
    } else {
        retval = sf.clear();
    }
    return retval;
}

bool
bottom_status_source::update_hits(textview_curses* tc)
{
    auto& sf = this->bss_fields[BSF_HITS];
    bool retval = false;
    role_t new_role;

    // Short searches, like the scans of lines appended to a live log, are
    // over before the animation would mean anything, so it only starts once
    // a search has run for a while.
    if (tc->is_searching_for(SEARCH_ANIMATION_DELAY)) {
        this->bss_hit_spinner += 1;
        if (this->bss_hit_spinner % 2) {
            new_role = role_t::VCR_ACTIVE_STATUS;
        } else {
            new_role = role_t::VCR_ACTIVE_STATUS2;
        }
        if (!sf.is_cylon()) {
            sf.set_cylon(true);
        }
        retval = true;
    } else {
        new_role = role_t::VCR_STATUS;
        if (sf.is_cylon()) {
            sf.set_cylon(false);
            sf.clear();  // clear cylon style attribute
            retval = true;
        }
    }
    // this->bss_error.clear();
    sf.set_role(new_role);
    retval = this->update_marks(tc) || retval;
    return retval;
}

namespace {

/** The width of the loading field while it shows the progress of a load. */
constexpr ssize_t LOADING_PROGRESS_WIDTH = 13;

/** How long a load goes on before its progress is shown. */
constexpr auto PROGRESS_DELAY = std::chrono::seconds{1};

/**
 * How long the activity indicator stays after loading stops.  Appends to
 * files that are being followed are indexed in passes that are over almost
 * as soon as they start, so without this the indicator would flicker on
 * and off with each one.
 */
constexpr auto ACTIVITY_LINGER = std::chrono::seconds{2};

}  // namespace

void
bottom_status_source::update_loading(file_off_t off,
                                     file_ssize_t total,
                                     const char* term,
                                     bool quiet)
{
    require_ge(off, 0);
    require_ge(total, off);

    const auto now = std::chrono::steady_clock::now();
    if (total == 0 || off == total) {
        this->bss_load_percent = std::nullopt;
    }
    if (total == 0) {
        if (this->bss_load_start && this->bss_progress_shown) {
            this->bss_progress_end = now;
        }
        this->bss_load_start = std::nullopt;
        this->bss_loading_quiet = false;
        this->bss_load_working = false;
    } else {
        if (!this->bss_load_start) {
            this->bss_load_start = now;
        }
        this->bss_loading_quiet = quiet;
        this->bss_load_term = term;
        this->bss_load_working = off == total;
        if (off == total) {
            this->bss_working_step += 1;
        } else {
            // off < total here, so this is always less than 100.
            this->bss_load_percent = static_cast<uint8_t>(off * 100 / total);
        }
    }

    this->update_activity();
}

void
bottom_status_source::update_file_loading(file_off_t off, file_ssize_t total)
{
    if (off == total && !this->bss_load_start) {
        // A pass over files that have not grown has nothing to load.
        return;
    }
    if (off < total) {
        this->bss_last_file_load = std::chrono::steady_clock::now();
    }
    this->update_loading(off, total);
}

bool
bottom_status_source::has_recent_activity() const
{
    if (this->bss_paused) {
        return false;
    }
    if (this->is_loading() && !this->bss_loading_quiet) {
        return true;
    }

    return this->bss_last_file_load
        && std::chrono::steady_clock::now() - this->bss_last_file_load.value()
        < ACTIVITY_LINGER;
}

bool
bottom_status_source::update_activity()
{
    static const char* const DOTS[] = {
        "   ",
        ".  ",
        ".. ",
        "...",
        ".. ",
        ".  ",
    };
    static constexpr auto DOTS_LEN = std::size(DOTS);

    auto& sf = this->bss_fields[BSF_LOADING];
    const auto elapsed = this->get_load_elapsed();
    auto value = attr_line_t();
    auto role = role_t::VCR_STATUS;
    auto cylon = false;

    // The file loads that come right after one that showed its progress
    // are part of it, so the bar goes back to the help without lingering.
    const auto follows_progress = this->bss_progress_end
        && this->bss_last_file_load
        && this->bss_last_file_load.value() - this->bss_progress_end.value()
            < ACTIVITY_LINGER;

    this->bss_progress_shown = false;
    if (this->is_loading()
        && (this->bss_loading_quiet || elapsed.value() >= PROGRESS_DELAY))
    {
        this->bss_progress_shown = !this->bss_loading_quiet;
        cylon = !this->bss_loading_quiet;
        role = this->bss_loading_quiet ? role_t::VCR_STATUS
                                       : role_t::VCR_ACTIVE_STATUS2;
        if (this->bss_load_working) {
            value = attr_line_t(
                fmt::format(FMT_STRING(" Working{}  "),
                            DOTS[this->bss_working_step % DOTS_LEN]));
        } else {
            value = attr_line_t(
                fmt::format(FMT_STRING(" {} {:2}% "),
                            this->bss_load_term,
                            this->bss_load_percent.value_or(0)));
        }
    } else if (this->has_recent_activity()
               && (this->is_loading() || !follows_progress))
    {
        // A bullet that pulses through shades of the warning color, the same
        // as the one in the compact status bar.
        value = attr_line_t(" ").append(
            "\u2022", VC_ROLE.value(ui_pulse_role(role_t::VCR_WARN_STATUS)));
    } else if (this->bss_paused) {
        value = attr_line_t("\xE2\x80\x96 Paused");
    }

    // The progress keeps the same width as it changes, the bullet and the
    // paused marker only take the room they need beside the help.
    const auto width = this->bss_progress_shown
        ? LOADING_PROGRESS_WIDTH
        : static_cast<ssize_t>(value.column_width());
    auto retval = false;
    if (sf.get_width() != width) {
        sf.set_width(width);
        retval = true;
    }
    if (sf.is_cylon() != cylon) {
        sf.set_cylon(cylon);
        retval = true;
    }
    if (cylon) {
        // The cylon draws its own highlight into the value each time it is
        // drawn, so only a change in the text counts.
        retval = sf.set_value(value) || retval;
        if (sf.get_role() != role) {
            sf.set_role(role);
            retval = true;
        }
    } else {
        retval = sf.set_styled_value(value, role) || retval;
    }

    return retval;
}

size_t
bottom_status_source::statusview_fields()
{
    size_t retval;

    if (this->bss_prompt.empty() && this->bss_error.empty()
        && this->bss_line_error.empty())
    {
        // The progress of a load takes the place of the help, but the
        // bullet and the paused marker are small enough to go beside it.
        retval = this->bss_fields[BSF_LOADING].empty() || this->bss_progress_shown
            ? BSF__MAX - 1
            : BSF__MAX;
    } else {
        retval = 1;
    }

    return retval;
}

status_field&
bottom_status_source::statusview_value_for_field(int field)
{
    if (!this->bss_error.empty()) {
        return this->bss_error;
    }
    if (!this->bss_prompt.empty()) {
        return this->bss_prompt;
    }
    if (!this->bss_line_error.empty()) {
        return this->bss_line_error;
    }
    if (field == BSF_LOADING) {
        if (this->bss_progress_shown) {
            return this->bss_fields[BSF_LOADING];
        }
        return this->bss_fields[BSF_HELP];
    }
    if (field == BSF_HELP) {
        // The right-justified fields are placed from the right edge, so this
        // puts the bullet to the left of the help.
        return this->bss_fields[BSF_LOADING];
    }
    return this->get_field((field_t) field);
}
