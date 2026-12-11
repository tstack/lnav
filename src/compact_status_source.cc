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

#include "compact_status_source.hh"

#include "base/humanize.hh"
#include "base/humanize.time.hh"
#include "base/itertools.hh"
#include "config.h"
#include "fmt/format.h"
#include "logfile_sub_source.hh"
#include "textfile_sub_source.hh"

using namespace lnav::roles::literals;

namespace {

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
 * Copy the value and style of a field in the full status bar to one in
 * the compact bar.  If a prefix is given and the field is not empty, the
 * value is put after the prefix, without its leading spaces.
 *
 * @return True if the copy changed what is drawn.
 */
bool
copy_field(status_field& dst,
           status_field& src,
           const attr_line_t* prefix = nullptr,
           bool copy_role = true)
{
    auto src_val = src.get_value();
    if (prefix != nullptr && !src_val.empty()) {
        const auto& src_str = src_val.get_string();
        const auto first = src_str.find_first_not_of(' ');

        src_val = attr_line_t(*prefix).append(first == std::string::npos
                                                  ? attr_line_t()
                                                  : src_val.subline(first));
    }
    auto retval = dst.get_value().get_string() != src_val.get_string()
        || (copy_role && dst.get_role() != src.get_role())
        || dst.is_cylon() != src.is_cylon();

    if (dst.is_cylon() && !src.is_cylon()) {
        dst.set_cylon(false);
        dst.clear();  // clear the cylon style attribute
    }
    dst.get_value() = src_val;
    if (copy_role) {
        dst.set_role(src.get_role());
    }
    dst.set_cylon(src.is_cylon());

    return retval;
}

}  // namespace

compact_status_source::compact_status_source()
{
    // The shares decide which fields get their space first when the bar is
    // too narrow for all of them.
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
                              const textinput_curses& prompt)
{
    auto retval = this->cs_dismiss_pending;

    this->cs_dismiss_pending = false;
    if (this->cs_last_view != &tc) {
        // The hidden count of another view says nothing about this one.
        this->reset();
        this->cs_last_view = &tc;
    }

    retval = copy_field(this->cs_line_error, bss.get_line_error()) || retval;
    retval = copy_field(this->cs_fields[CSF_LINE_NUMBER],
                        bss.get_field(bottom_status_source::BSF_LINE_NUMBER))
        || retval;
    // The slash sets the search apart from the sections before it.
    static const auto SEARCH_PREFIX
        = attr_line_t(" ")
              .append("/", VC_ROLE.value(role_t::VCR_BREADCRUMB))
              .append(" ");
    retval = copy_field(this->cs_fields[CSF_HITS],
                        bss.get_field(bottom_status_source::BSF_HITS),
                        &SEARCH_PREFIX)
        || retval;
    retval = copy_field(this->cs_fields[CSF_SEARCH_TERM],
                        bss.get_field(bottom_status_source::BSF_SEARCH_TERM))
        || retval;

    retval = this->update_file_name(tc) || retval;
    retval = this->update_file_errors(file_error_count) || retval;
    retval = this->update_hidden(tc.get_sub_source()) || retval;
    // The top bar draws its fields in the inactive style, so only the text
    // is taken from it.
    retval = copy_field(this->cs_fields[CSF_USER_MSG],
                        tss.statusview_value_for_field(
                            top_status_source::TSF_USER_MSG),
                        nullptr,
                        false)
        || retval;

    retval = this->update_activity(bss) || retval;

    const auto msg_seq = prompt.get_inactive_value_seq();
    if (msg_seq != this->cs_message_seq) {
        this->cs_message_seq = msg_seq;
        this->cs_message_dismissed = prompt.tc_inactive_value.empty();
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
    std::optional<role_t> blink_role;
    const auto loading
        = !bss.get_field(bottom_status_source::BSF_LOADING).empty();
    attr_line_t al;

    if (!loading) {
        this->cs_loading_start = std::nullopt;
    } else if (!this->cs_loading_start) {
        this->cs_loading_start = std::chrono::steady_clock::now();
    }

    if (bss.is_paused()) {
        al.append(" \u2016");
    } else if (loading && !bss.is_loading_quiet()) {
        // A bullet that pulses through shades of the warning color, so the
        // bar shows that something is happening before the timer starts
        // counting.
        blink_role = ui_pulse_role(role_t::VCR_WARN_STATUS);

        al.append(" ");
        const auto pct = bss.get_load_percent();
        if (pct > 0) {
            // sparkline() draws zero as a blank, so the start of the load
            // is bumped up to the lowest bar.
            al.append(humanize::sparkline(pct.value(), 0, 100),
                      VC_ROLE.value(blink_role.value()));
        } else {
            al.append("\u2022", VC_ROLE.value(blink_role.value()));
        }
        const auto elapsed
            = std::chrono::steady_clock::now() - this->cs_loading_start.value();
        if (elapsed > 1s) {
            auto hduration
                = humanize::time::duration::from(elapsed).with_resolution(1s);
            al.append(" ").append(lnav::roles::time_ago(hduration.to_string()));
        }
    }

    // set_value() only looks at the text, and the pulse only changes the
    // color.
    auto retval = sf.set_value(al);
    if (blink_role != this->cs_activity_role) {
        this->cs_activity_role = blink_role;
        sf.get_value() = al;
        retval = true;
    }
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
compact_status_source::update_hidden(const text_sub_source* tss)
{
    static constexpr size_t HIDDEN_COUNT_FADE_TICKS = 3;

    auto& sf = this->cs_fields[CSF_HIDDEN];
    if (tss == nullptr) {
        return sf.clear();
    }

    auto& timer = ui_periodic_timer::singleton();
    const auto hidden_count = tss->get_filtered_count();
    if (!this->cs_hidden_count_known) {
        // Lines that were hidden while the bar was not being updated are
        // not news.
        this->cs_last_hidden_count = hidden_count;
        this->cs_hidden_count_known = true;
    } else if (hidden_count != this->cs_last_hidden_count) {
        // Flash the count for a moment when it changes, like the filter
        // status bar in the full UI does, so new lines that are being
        // hidden get noticed.
        this->cs_last_hidden_count = hidden_count;
        if (hidden_count > 0) {
            timer.start_fade(this->cs_hidden_fade, HIDDEN_COUNT_FADE_TICKS);
        }
    }

    attr_line_t al;
    if (!tss->tss_apply_filters) {
        // Turning off filtering shows more than usual, which is just as
        // easy to miss as lines that are hidden.
        al.append(" ")
            .append("  ", VC_ICON.value(ui_icon_t::warning))
            .append(" filtering off", VC_ROLE.value(role_t::VCR_WARN_STATUS));
    }
    if (hidden_count > 0) {
        al.append(" ")
            .append(fmt::format(FMT_STRING("{:L}"), hidden_count),
                    VC_STYLE.value(text_attrs::with_bold()))
            .append(" hidden");
    }
    if (tss->tss_apply_filters && !al.empty()) {
        // The bullet sets this section apart from the line number before
        // it.  The filtering-off warning has its own icon for that.
        al = attr_line_t(" ")
                 .append("\u2022", VC_ROLE.value(role_t::VCR_WARN_STATUS))
                 .append(al);
    }

    const auto role = timer.fade_diff(this->cs_hidden_fade) > 0
        ? role_t::VCR_ALERT_STATUS
        : role_t::VCR_STATUS;
    // set_value() only compares the text, so a change in just the role
    // has to be noticed here.
    auto retval = sf.set_value(al) || sf.get_role() != role;
    sf.get_value() = al;
    sf.set_role(role);

    return retval;
}

void
compact_status_source::dismiss_message(const textinput_curses& prompt)
{
    if (!this->cs_message_dismissed) {
        this->cs_dismiss_pending = true;
    }
    this->cs_message_seq = prompt.get_inactive_value_seq();
    this->cs_message_dismissed = true;
}

void
compact_status_source::reset()
{
    this->cs_loading_start = std::nullopt;
    this->cs_hidden_count_known = false;
}

bool
compact_status_source::showing_message() const
{
    return !this->cs_message_dismissed;
}

size_t
compact_status_source::statusview_fields()
{
    if (!this->cs_line_error.empty()) {
        return 1;
    }
    if (this->showing_message()) {
        // The line number, the activity indicator, and the message.
        return 3;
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
                return this->cs_fields[CSF_LINE_NUMBER];
            case 1:
                return this->cs_fields[CSF_ACTIVITY];
            default:
                return this->cs_fields[CSF_MESSAGE];
        }
    }
    return this->cs_fields[field];
}
