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

#include <algorithm>

#include "compact_status_source.hh"

#include "base/humanize.hh"
#include "base/humanize.time.hh"
#include "base/itertools.hh"
#include "base/portion.hh"
#include "config.h"
#include "fmt/format.h"
#include "logfile_sub_source.hh"
#include "textfile_sub_source.hh"

using namespace std::chrono_literals;
using namespace lnav::roles::literals;
using namespace lnav::literals;

namespace {

/**
 * The paused label is shown in full for PAUSED_HOLD and then taken away
 * from the right, one character at a time.  Each character is drawn in
 * the lighter shade for a step before it goes, so it looks like it fades.
 */
constexpr auto PAUSED_LABEL = std::string_view{" Paused"};
constexpr auto PAUSED_HOLD = 3s;
constexpr auto PAUSED_STEP = 60ms;
constexpr size_t PAUSED_LAST_FRAME = PAUSED_LABEL.size() * 2;


/**
 * Check if an icon comes before the first non-space character of a
 * message, like the level icon on the messages made from a user_message.
 */
bool
starts_with_icon(const attr_line_t& msg)
{
    const auto& str = msg.get_string();
    const auto first = str.find_first_not_of(' ');
    if (first == std::string::npos) {
        return false;
    }

    for (const auto& sa : msg.get_attrs()) {
        if (sa.sa_type == &VC_ICON && sa.sa_range.lr_start <= (int) first) {
            return true;
        }
    }

    return false;
}

/**
 * Put a bullet in front of a message that does not say what kind of
 * message it is, so it is set apart from the line number before it.
 */
attr_line_t
with_message_prefix(const attr_line_t& msg)
{
    if (msg.blank() || starts_with_icon(msg)) {
        return msg;
    }

    const auto& str = msg.get_string();
    const auto first = str.find_first_not_of(' ');

    return attr_line_t()
        .append("\u2022", VC_ROLE.value(role_t::VCR_OK))
        .append(" ")
        .append(msg.subline(first));
}

/**
 * Put a value after a prefix, without its leading spaces.  An empty value
 * stays empty.
 */
attr_line_t
with_prefix(const attr_line_t& prefix, const attr_line_t& value)
{
    if (value.empty()) {
        return value;
    }

    const auto first = value.get_string().find_first_not_of(' ');

    return attr_line_t(prefix).append(
        first == std::string::npos ? attr_line_t() : value.subline(first));
}

}  // namespace

compact_status_source::compact_status_source()
{
    // The shares decide which fields get their space first when the bar is
    // too narrow for all of them.
    this->cs_fields[CSF_PAUSED].set_width(0);
    this->cs_fields[CSF_LINE_NUMBER].set_share(1000);
    this->cs_fields[CSF_FILE_ERRORS].set_share(6);
    this->cs_fields[CSF_HITS].set_share(5);
    this->cs_fields[CSF_SEARCH_TERM].set_share(4);
    this->cs_fields[CSF_HIDDEN].set_share(3);
    this->cs_fields[CSF_FILE_NAME].set_share(2);
    this->cs_fields[CSF_ACTIVITY].set_width(0);
    this->cs_fields[CSF_USER_MSG].set_share(1);
    this->cs_fields[CSF_USER_MSG].right_justify(true);
    this->cs_fields[CSF_MESSAGE].set_left_pad(1);
    this->cs_fields[CSF_MESSAGE].set_share(1);
    this->cs_line_error.set_left_pad(1);
    this->cs_line_error.set_share(1);
}

bool
compact_status_source::update(bottom_status_source& bss,
                              top_status_source& tss,
                              size_t file_error_count,
                              const textview_curses& tc,
                              const textinput_curses& prompt,
                              bool view_settled)
{
    auto retval = this->cs_dismiss_pending;

    this->cs_dismiss_pending = false;
    if (this->cs_last_view != &tc) {
        // The hidden count of another view says nothing about this one.
        this->reset();
        this->cs_last_view = &tc;
    }

    retval = this->cs_line_error.copy_from(bss.get_line_error()) || retval;
    retval = this->cs_fields[CSF_LINE_NUMBER].copy_from(
                 bss.get_field(bottom_status_source::BSF_LINE_NUMBER))
        || retval;
    // The slash sets the search apart from the sections before it.
    static const auto SEARCH_PREFIX
        = attr_line_t(" ")
              .append("/", VC_ROLE.value(role_t::VCR_BREADCRUMB))
              .append(" ");
    const auto& hits = bss.get_field(bottom_status_source::BSF_HITS);
    retval = this->cs_fields[CSF_HITS].copy_from(
                 hits, with_prefix(SEARCH_PREFIX, hits.get_value()))
        || retval;
    retval = this->cs_fields[CSF_SEARCH_TERM].copy_from(
                 bss.get_field(bottom_status_source::BSF_SEARCH_TERM))
        || retval;

    if (view_settled) {
        retval = this->update_file_name(tc) || retval;
    }
    retval = this->update_file_errors(file_error_count) || retval;
    retval = this->update_hidden(tc.get_sub_source()) || retval;
    // The top bar draws its fields in the inactive style, so only the text
    // is taken from it.
    retval = this->cs_fields[CSF_USER_MSG].copy_from(
                 tss.statusview_value_for_field(
                     top_status_source::TSF_USER_MSG),
                 false)
        || retval;

    retval = this->update_paused(bss.is_paused()) || retval;
    retval = this->update_activity(bss) || retval;

    const auto msg_seq = prompt.get_inactive_value_seq();
    if (msg_seq != this->cs_message_seq) {
        this->cs_message_seq = msg_seq;
        this->cs_message_dismissed = prompt.tc_inactive_value.empty()
            || msg_seq <= this->cs_dismissed_seq;
        this->cs_fields[CSF_MESSAGE].set_value(
            with_message_prefix(prompt.tc_inactive_value));
        retval = true;
    }

    return retval;
}

bool
compact_status_source::update_file_name(const textview_curses& tc)
{
    auto& sf = this->cs_fields[CSF_FILE_NAME];
    const logfile* lf = nullptr;
    const auto* tss = tc.get_sub_source();

    if (const auto* lss = dynamic_cast<const logfile_sub_source*>(tss)) {
        const auto sel = tc.get_selection();
        if (sel && sel.value() >= 0_vl && sel.value() < tc.get_inner_height()) {
            auto cl = lss->at(sel.value());
            lf = lss->find_file_ptr(cl);
        }
    } else if (const auto* tfs = dynamic_cast<const textfile_sub_source*>(tss))
    {
        lf = tfs->current_file().get();
    }

    if (lf == nullptr) {
        return sf.clear();
    }

    // The same separator as the breadcrumb bar, since the file changes from
    // line to line when logs are merged.
    return sf.set_value(attr_line_t()
                            .append(" \uff1a"_breadcrumb)
                            .append(lf->get_unique_path().string(),
                                    VC_ROLE.value(role_t::VCR_FILE)));
}

bool
compact_status_source::update_activity(bottom_status_source& bss)
{
    using namespace std::chrono_literals;

    auto& sf = this->cs_fields[CSF_ACTIVITY];
    attr_line_t al;

    // The bottom status bar decides when the indicator is shown, so the two
    // bars agree.
    if (bss.has_recent_activity()) {
        // A bullet that pulses through shades of the warning color, so the
        // bar shows that something is happening before the timer starts
        // counting.
        const auto blink_role = ui_pulse_role(role_t::VCR_WARN_STATUS);

        al.append(" ");
        const auto pct = bss.get_load_portion();
        if (pct > 0_pct) {
            // sparkline() draws zero as a blank, so the bullet stays until
            // the load is past 0%.
            al.append(humanize::sparkline(pct->get_value(), 0, 100),
                      VC_ROLE.value(blink_role));
        } else {
            al.append("\u2022", VC_ROLE.value(blink_role));
        }
        // Only the load that is going on now is timed, since the indicator
        // stays up between the loads of a file that is being followed.
        const auto elapsed = bss.get_load_elapsed().value_or(0s);
        if (elapsed > 1s) {
            auto hduration
                = humanize::time::duration::from(elapsed).with_resolution(1s);
            al.append(" ").append(lnav::roles::time_ago(hduration.to_string()));
        }
    }

    // The pulse only changes the color.
    auto retval = sf.set_styled_value(al);
    const auto width = static_cast<ssize_t>(al.column_width());
    if (sf.get_width() != width) {
        sf.set_width(width);
        retval = true;
    }

    return retval;
}

bool
compact_status_source::update_paused(bool paused)
{
    auto& sf = this->cs_fields[CSF_PAUSED];
    if (!paused) {
        this->cs_paused_start = std::nullopt;
        const auto retval = !sf.empty();
        sf.clear();
        sf.set_width(0);
        return retval;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!this->cs_paused_start) {
        this->cs_paused_start = now;
    }

    const auto elapsed = now - this->cs_paused_start.value();
    const auto frame = elapsed < PAUSED_HOLD
        ? size_t{0}
        : std::min(PAUSED_LAST_FRAME,
                   static_cast<size_t>((elapsed - PAUSED_HOLD) / PAUSED_STEP));
    const auto keep = PAUSED_LABEL.size() - frame / 2;
    const auto fading = frame % 2 == 1;

    auto al = attr_line_t(" ").append(" ", VC_ICON.value(ui_icon_t::paused));
    if (keep > 0) {
        const auto solid = fading ? keep - 1 : keep;
        al.append(PAUSED_LABEL.substr(0, solid),
                  VC_ROLE.value(role_t::VCR_WARN_STATUS));
        if (fading) {
            al.append(PAUSED_LABEL.substr(solid, 1),
                      VC_ROLE.value(role_t::VCR_WARN_STATUS_FADED));
        }
    }

    // A fading step only changes the color.
    auto retval = sf.set_styled_value(al);
    const auto width = static_cast<ssize_t>(al.column_width());
    if (sf.get_width() != width) {
        sf.set_width(width);
        retval = true;
    }

    return retval;
}

bool
compact_status_source::update_file_errors(size_t error_count)
{
    auto& sf = this->cs_fields[CSF_FILE_ERRORS];
    if (error_count == 0) {
        return sf.clear();
    }

    // A file that cannot be opened leaves its lines out without anything
    // else on the screen to say so.
    auto al = attr_line_t(" ")
                  .append("  ", VC_ICON.value(ui_icon_t::error))
                  .append(fmt::format(FMT_STRING(" {} {} to open"),
                                      error_count,
                                      error_count == 1 ? "file failed"
                                                       : "files failed"),
                          VC_ROLE.value(role_t::VCR_ALERT_STATUS));

    return sf.set_value(al);
}

bool
compact_status_source::update_hidden_count(const text_sub_source* tss)
{
    static constexpr size_t HIDDEN_COUNT_FADE_TICKS = 3;

    if (tss == nullptr) {
        return false;
    }

    const auto hidden_count = tss->get_filtered_count();
    if (!this->cs_hidden_count_known) {
        // Lines that were hidden while the bar was not being updated are
        // not news.
        this->cs_last_hidden_count = hidden_count;
        this->cs_hidden_count_known = true;
        return true;
    }
    if (hidden_count == this->cs_last_hidden_count) {
        return false;
    }

    // Flash the count for a moment when it changes, like the filter status
    // bar in the full UI does, so new lines that are being hidden get
    // noticed.
    this->cs_last_hidden_count = hidden_count;
    if (hidden_count > 0) {
        ui_periodic_timer::singleton().start_fade(
            this->cs_hidden_fade, HIDDEN_COUNT_FADE_TICKS + UI_ALERT_FADE_TICKS);
    }
    return true;
}

bool
compact_status_source::update_hidden(const text_sub_source* tss)
{
    auto& sf = this->cs_fields[CSF_HIDDEN];
    if (tss == nullptr) {
        return sf.clear();
    }

    if (!this->cs_hidden_count_known) {
        // The view was just switched to or the bar was just shown, so
        // there has been no update of the count for it yet.
        this->update_hidden_count(tss);
    }

    auto& timer = ui_periodic_timer::singleton();
    const auto hidden_count = this->cs_last_hidden_count;
    attr_line_t al;
    if (!tss->tss_apply_filters) {
        // Turning off filtering shows more than usual, which is just as
        // easy to miss as lines that are hidden.  An empty circle takes the
        // place of the bullet.
        al.append(" ")
            .append("\u25cb", VC_ROLE.value(role_t::VCR_WARN_STATUS))
            .append(" unfiltered", VC_ROLE.value(role_t::VCR_WARN_STATUS_FADED));
    } else if (hidden_count > 0) {
        // The bullet sets this section apart from the line number before it.
        al.append(" ")
            .append("\u2022", VC_ROLE.value(role_t::VCR_WARN_STATUS))
            .append(" ")
            .append(fmt::format(FMT_STRING("{:L}"), hidden_count),
                    VC_STYLE.value(text_attrs::with_bold()))
            .append(" hidden");
    }

    const auto role = ui_alert_fade_role(timer.fade_diff(this->cs_hidden_fade));
    return sf.set_styled_value(al, role);
}

void
compact_status_source::dismiss_message(const textinput_curses& prompt)
{
    if (!this->cs_message_dismissed) {
        this->cs_dismiss_pending = true;
    }
    this->cs_message_seq = prompt.get_inactive_value_seq();
    this->cs_dismissed_seq
        = std::max(this->cs_dismissed_seq, this->cs_message_seq);
    this->cs_message_dismissed = true;
}

std::optional<std::chrono::steady_clock::time_point>
compact_status_source::next_frame_time() const
{
    if (!this->cs_paused_start) {
        return std::nullopt;
    }

    const auto fade_start = this->cs_paused_start.value() + PAUSED_HOLD;
    const auto now = std::chrono::steady_clock::now();
    if (now < fade_start) {
        return fade_start;
    }

    const auto frame = static_cast<size_t>((now - fade_start) / PAUSED_STEP);
    if (frame >= PAUSED_LAST_FRAME) {
        return std::nullopt;
    }

    return fade_start + (frame + 1) * PAUSED_STEP;
}

void
compact_status_source::reset()
{
    this->cs_paused_start = std::nullopt;
    this->cs_hidden_count_known = false;
}

bool
compact_status_source::showing_message() const
{
    return !this->cs_message_dismissed;
}

bool
compact_status_source::showing_activity() const
{
    return this->cs_fields[CSF_ACTIVITY].get_width() > 0;
}

size_t
compact_status_source::statusview_fields()
{
    if (!this->cs_line_error.empty()) {
        return 1;
    }
    if (this->showing_message()) {
        // The paused indicator, the activity indicator, the line number,
        // and the message.  While the activity indicator is up, the line
        // number is left out so the timer sits next to the message that
        // goes with it, since the view cannot be moved during a blocking
        // operation anyway.
        return this->showing_activity() ? 3 : 4;
    }
    return CSF_USER_MSG + 1;
}

status_field&
compact_status_source::statusview_value_for_field(int field)
{
    if (!this->cs_line_error.empty()) {
        return this->cs_line_error;
    }
    if (this->showing_message()) {
        switch (field) {
            case 0:
                return this->cs_fields[CSF_PAUSED];
            case 1:
                return this->cs_fields[CSF_ACTIVITY];
            case 2:
                if (!this->showing_activity()) {
                    return this->cs_fields[CSF_LINE_NUMBER];
                }
                return this->cs_fields[CSF_MESSAGE];
            default:
                return this->cs_fields[CSF_MESSAGE];
        }
    }
    return this->cs_fields[field];
}
