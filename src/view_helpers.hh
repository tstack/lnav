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
 *
 * @file view_helpers.hh
 */

#ifndef lnav_view_helpers_hh
#define lnav_view_helpers_hh

#include <array>
#include <optional>

#include "bookmarks.hh"
#include "listview_curses.hh"
#include "logfile_fwd.hh"
// for text_anchors::direction, which next_cluster() takes
#include "textview_curses.hh"
#include "vis_line.hh"
#include "xterm_mouse.hh"

class hist_source2;
class logfile_sub_source;

/** The different views available. */
typedef enum {
    LNV_LOG,
    LNV_TEXT,
    LNV_HELP,
    LNV_HISTOGRAM,
    LNV_DB,
    LNV_SCHEMA,
    LNV_PRETTY,
    LNV_SPECTRO,
    LNV_TIMELINE,

    LNV__MAX
} lnav_view_t;

/** The command modes that are available while viewing a file. */
enum class ln_mode_t : int {
    PAGING,
    BREADCRUMBS,
    FILTER,
    FILES,
    FILE_DETAILS,
    SPECTRO_DETAILS,
    SEARCH_SPECTRO_DETAILS,
    COMMAND,
    SEARCH,
    SEARCH_FILTERS,
    SEARCH_FILES,
    CAPTURE,
    SQL,
    EXEC,
    USER,
    BUSY,
};

extern const std::array<string_fragment, LNV__MAX> lnav_view_strings;
extern const char* const lnav_view_titles[LNV__MAX];
extern const char* const
    lnav_mode_strings[lnav::enums::to_underlying(ln_mode_t::BUSY) + 1];

std::optional<lnav_view_t> view_from_string(const char* name);

bool ensure_view(textview_curses* expected_tc);
bool ensure_view(lnav_view_t expected);
bool toggle_view(textview_curses* toggle_tc);
bool handle_winch(screen_curses* sc);
void layout_views();

/**
 * The view whose compact setting applies to the view on top of the stack:
 * the top view itself if it is compactable, or the one that the PRETTY
 * view was opened from.  Returns nullptr for every other view.
 */
textview_curses* compact_view_for_top();

/**
 * Turn the compact UI on or off for the given LOG or TEXT view and lay out
 * the screen again.  A view that was showing the end of its content keeps
 * showing it.
 */
void set_compact_ui(textview_curses& tc, bool val);

/**
 * Apply a committed change to the /ui/compact option: views whose own
 * setting is the same as the new default go back to following the
 * configuration, and the screen is laid out again as in set_compact_ui().
 * This must not be called for the preview of a :config command.
 */
void compact_default_changed();

/**
 * True when the terminal is too short for the full UI, so the compact UI is
 * used whatever the setting of the view.
 */
bool is_compact_forced();

/** True when the compact UI should be laid out right now. */
bool is_compact_layout();

/**
 * Update the hidden-line counts in the filter status bar and the compact
 * status bar.  Called when the count is settled, after the index is
 * rebuilt or the filters change.
 *
 * @param tss The source of the view that the filter status bar shows.
 * @return True if the filter status bar changed.
 */
bool update_filtered_status(text_sub_source* tss);
void update_hits(textview_curses* tc);
void clear_preview();
void set_view_mode(ln_mode_t mode);

std::optional<vis_line_t> next_cluster(text_anchors::direction dir,
                                       const bookmark_type_t* bt,
                                       vis_line_t top);
/** As above, for hits that are not kept in a bookmark type of their own. */
std::optional<vis_line_t> next_cluster(
    std::optional<vis_line_t> (bookmark_vector<vis_line_t>::*f)(vis_line_t)
        const,
    const bookmark_vector<vis_line_t>& bv,
    vis_line_t top);
vis_line_t search_forward_from(textview_curses* tc);
textview_curses* get_textview_for_mode(ln_mode_t mode);

void setup_initial_view_stack();
std::vector<view_curses*> all_views();

class lnav_behavior : public mouse_behavior {
public:
    void mouse_event(
        notcurses* nc, int button, bool release, int x, int y) override;
    void tick(const timeval& now);

    view_curses* lb_last_view{nullptr};
    struct mouse_event lb_last_real_event;
    struct mouse_event lb_last_event;
    struct mouse_event lb_last_release_event;
};

#endif
