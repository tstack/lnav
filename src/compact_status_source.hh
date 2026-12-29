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

#ifndef lnav_compact_status_source_hh
#define lnav_compact_status_source_hh

#include <chrono>
#include <cstdint>
#include <optional>

#include "bottom_status_source.hh"
#include "statusview_curses.hh"
#include "textinput_curses.hh"
#include "textview_curses.hh"
#include "top_status_source.hh"

/**
 * The single status bar shown at the bottom of the screen in the compact
 * UI.  It shows whether the view is paused, the focused line number and
 * the file it is from, how long files have been loading, the current
 * search, the number of hidden lines, files that could not be opened, and
 * the latest user notification.  An error attached to the focused line
 * takes the whole bar, and a message from the prompt takes everything
 * after the paused indicator, the line number, and the activity indicator
 * until the next keypress.
 *
 * The values come from the full status bars, so this source only decides
 * what to show and keeps its own fields for the layout.
 */
class compact_status_source : public status_data_source {
public:
    compact_status_source();

    /**
     * Refresh the fields from the bottom status bar, the view that is
     * shown, and the prompt.
     *
     * @param view_settled False while the view's content is being
     *   rebuilt and should not be read, like when the view itself is not
     *   redrawn.  The fields that come from the view's content keep the
     *   values they had.
     * @return True if anything that is drawn has changed.
     */
    bool update(bottom_status_source& bss,
                top_status_source& tss,
                size_t file_error_count,
                const textview_curses& tc,
                const textinput_curses& prompt,
                bool view_settled);

    /**
     * Take the number of hidden lines from the view's source.  Called at
     * the same times as the filter status bar in the full UI is updated,
     * when the count is known to be settled.
     *
     * @return True if the count changed.
     */
    bool update_hidden_count(const text_sub_source* tss);

    /**
     * Stop showing the prompt's current message.  Only a message that is
     * set after this call is shown.
     */
    void dismiss_message(const textinput_curses& prompt);

    /**
     * @return When the next step of an animation in the bar is due, if
     * one is running.  The bar is only redrawn when update() is called,
     * so the caller should call it again by then.
     */
    std::optional<std::chrono::steady_clock::time_point> next_frame_time()
        const;

    /**
     * Forget the state that is tracked between updates, like when the
     * view was paused.  Called while the bar is hidden, since it does not
     * see the changes that happen then.
     */
    void reset();

    size_t statusview_fields() override;

    status_field& statusview_value_for_field(int field) override;

private:
    /**
     * The fields in the order they are laid out.  The right-justified ones
     * are placed from the right edge in this order.
     */
    enum field_t {
        CSF_PAUSED,
        CSF_ACTIVITY,
        CSF_LINE_NUMBER,
        CSF_FILE_NAME,
        CSF_HITS,
        CSF_SEARCH_TERM,
        CSF_HIDDEN,
        CSF_FILE_ERRORS,
        CSF_USER_MSG,
        CSF_MESSAGE,

        CSF__MAX
    };

    bool showing_message() const;

    /** True while the activity indicator is drawn. */
    bool showing_activity() const;

    /** Update the field that says what is hidden from the view. */
    bool update_hidden(const text_sub_source* tss);

    /** Update the field for files that could not be opened. */
    bool update_file_errors(size_t error_count);

    /** Update the field with the name of the focused line's file. */
    bool update_file_name(const textview_curses& tc);

    /** Update the field that says files are loading. */
    bool update_activity(bottom_status_source& bss);

    /** Update the field that says the view is paused. */
    bool update_paused(bool paused);

    status_field cs_fields[CSF__MAX];
    status_field cs_line_error{1024, role_t::VCR_ALERT_STATUS};
    /** The view that the last update was for. */
    const textview_curses* cs_last_view{nullptr};
    /** When the view was paused, if it is paused. */
    std::optional<std::chrono::steady_clock::time_point> cs_paused_start;
    /** The prompt message that was last seen and whether it was dismissed. */
    uint64_t cs_message_seq{0};
    bool cs_message_dismissed{true};
    /**
     * The newest message that was dismissed.  A message that is put back
     * after being temporarily replaced keeps its sequence number, so anything
     * up to this one should stay dismissed.
     */
    uint64_t cs_dismissed_seq{0};
    /** Set when a dismissal changed what is drawn since the last update. */
    bool cs_dismiss_pending{false};
    /**
     * The hidden-line count from the last update and the timer for the
     * flash that marks a change in it.
     */
    int cs_last_hidden_count{0};
    /** False until cs_last_hidden_count holds a count from this view. */
    bool cs_hidden_count_known{false};
    sig_atomic_t cs_hidden_fade{0};
};

#endif
