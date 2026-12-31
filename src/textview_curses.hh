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
 *
 * @file textview_curses.hh
 */

#ifndef textview_curses_hh
#define textview_curses_hh

#include <array>
#include <bitset>
#include <chrono>
#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "base/enum_util.hh"
#include "base/func_util.hh"
#include "base/lnav.console.hh"
#include "base/lnav_log.hh"
#include "base/result.h"
#include "base/text_format_enum.hh"
#include "bookmarks.hh"
#include "breadcrumb.hh"
#include "grep_proc.hh"
#include "hasher.hh"
#include "highlighter.hh"
#include "listview_curses.hh"
#include "lnav_config_fwd.hh"
#include "log_accel.hh"
#include "logfile_fwd.hh"
#include "ring_span.hh"
#include "textview_curses_fwd.hh"
#include "vis_line.hh"

class textview_curses;
struct exec_context;

using vis_bookmarks_t = bookmarks<vis_line_t>;
using vis_bookmarks = bookmarks<vis_line_t>::type;
using vis_bm_vec = bookmark_vector<vis_line_t>;

class logfile_filter_state {
public:
    logfile_filter_state(std::shared_ptr<logfile> lf = nullptr);

    void clear();

    void clear_for_rebuild();

    void clear_filter_state(size_t index);

    void clear_deleted_filter_state(uint32_t used_mask);

    void resize(size_t newsize);

    void reserve(size_t expected);

    /** The filters, as a mask of their indexes, that matched the line. */
    uint32_t mask_at(size_t line) const;

    /** Records whether the filter at index matched the line. */
    void set_mask_bit(size_t line, size_t index, bool val);

    std::optional<size_t> content_line_to_vis_line(uint32_t line);

    const static int MAX_FILTERS = 32;

    std::shared_ptr<logfile> tfs_logfile;
    size_t tfs_filter_count[MAX_FILTERS];
    int tfs_filter_hits[MAX_FILTERS];
    bool tfs_message_matched[MAX_FILTERS];
    size_t tfs_lines_for_message[MAX_FILTERS];
    size_t tfs_hits_for_message[MAX_FILTERS];
    bool tfs_last_message_matched[MAX_FILTERS];
    size_t tfs_last_lines_for_message[MAX_FILTERS];
    size_t tfs_last_hits_for_message[MAX_FILTERS];
    /**
     * The results of the filters with an index of logline::FILTER_BITS or
     * more, by line; the lower ones are kept in the loglines.  Only sized
     * once one of those filters has been used, so tfs_wide is set.
     */
    std::vector<uint32_t> tfs_mask;
    bool tfs_wide{false};
    /** The filters, as a mask of their indexes, that have matched a line. */
    uint32_t tfs_any_matches_mask{0};
    std::vector<uint32_t> tfs_index;
};

enum class filter_lang_t : int {
    NONE,
    REGEX,
    SQL,
    /**
     * The messages of a log statement log2src found
     * (:filter-in-statement, :filter-out-statement).
     */
    STATEMENT,
};

class text_filter {
public:
    typedef enum {
        INCLUDE,
        EXCLUDE,
    } type_t;

    text_filter(type_t type, filter_lang_t lang, std::string id, size_t index)
        : lf_type(type), lf_lang(lang), lf_id(std::move(id)), lf_index(index)
    {
    }
    virtual ~text_filter() = default;

    type_t get_type() const { return this->lf_type; }
    filter_lang_t get_lang() const { return this->lf_lang; }
    void set_type(type_t t) { this->lf_type = t; }
    std::string get_id() const { return this->lf_id; }
    void set_id(std::string id) { this->lf_id = std::move(id); }
    size_t get_index() const { return this->lf_index; }

    bool is_enabled() const { return this->lf_enabled; }
    void enable() { this->lf_enabled = true; }
    void disable() { this->lf_enabled = false; }
    void set_enabled(bool value) { this->lf_enabled = value; }

    /**
     * Whether the filter takes part in filtering when enabled.  A filter
     * that can't match anything yet (a statement filter waiting for the
     * source, or whose statement is gone) isn't, so it doesn't make an
     * "in" filter hide every line.
     */
    virtual bool is_active() const { return true; }

    void revert_to_last(logfile_filter_state& lfs, size_t rollback_size);

    bool add_line(logfile_filter_state& lfs,
                  logfile_const_iterator ll,
                  const shared_buffer_ref& line);

    void end_of_message(logfile_filter_state& lfs);

    struct line_source {
        const logfile& ls_file;
        logfile_const_iterator ls_line;
    };

    virtual bool matches(std::optional<line_source> ls,
                         const shared_buffer_ref& line) = 0;

    virtual std::string to_command() const = 0;

    bool operator==(const std::string& rhs) const { return this->lf_id == rhs; }

    bool lf_deleted{false};

protected:
    bool lf_enabled{true};
    type_t lf_type;
    filter_lang_t lf_lang;
    std::string lf_id;
    size_t lf_index;
};

class empty_filter : public text_filter {
public:
    empty_filter(type_t type, filter_lang_t lang, size_t index)
        : text_filter(type, lang, "", index)
    {
    }

    bool matches(std::optional<line_source> ls,
                 const shared_buffer_ref& line) override;

    std::string to_command() const override;
};

class pcre_filter : public text_filter {
public:
    pcre_filter(type_t type,
                const std::string& id,
                size_t index,
                std::shared_ptr<lnav::pcre2pp::code> code)
        : text_filter(type, filter_lang_t::REGEX, id, index),
          pf_pcre(std::move(code))
    {
    }

    ~pcre_filter() override = default;

    bool matches(std::optional<line_source> ls,
                 const shared_buffer_ref& line) override;

    std::string to_command() const override
    {
        return (this->lf_type == text_filter::INCLUDE ? "filter-in "
                                                      : "filter-out ")
            + this->lf_id;
    }

protected:
    std::shared_ptr<lnav::pcre2pp::code> pf_pcre;
};

class filter_stack {
public:
    using iterator = std::vector<std::shared_ptr<text_filter>>::iterator;
    using const_iterator
        = std::vector<std::shared_ptr<text_filter>>::const_iterator;
    using value_type = std::shared_ptr<text_filter>;

    explicit filter_stack(size_t reserved = 0) : fs_reserved(reserved) {}

    iterator begin() { return this->fs_filters.begin(); }

    iterator end() { return this->fs_filters.end(); }

    const_iterator begin() const { return this->fs_filters.begin(); }

    const_iterator end() const { return this->fs_filters.end(); }

    iterator find(size_t index);

    size_t size() const { return this->fs_filters.size(); }

    bool empty() const { return this->fs_filters.empty(); };

    bool full() const
    {
        return (this->fs_reserved + this->fs_filters.size())
            == logfile_filter_state::MAX_FILTERS;
    }

    std::optional<size_t> next_index();

    void add_filter(const std::shared_ptr<text_filter>& filter);

    void clear_filters()
    {
        while (!this->fs_filters.empty()) {
            this->fs_filters.pop_back();
        }
        this->fs_generation += 1;
    }

    void set_filter_enabled(const std::shared_ptr<text_filter>& filter,
                            bool enabled)
    {
        if (enabled) {
            filter->enable();
        } else {
            filter->disable();
        }
        this->fs_generation += 1;
    }

    std::shared_ptr<text_filter> get_filter(const std::string& id);

    bool delete_filter(const std::string& id);

    void get_mask(uint32_t& filter_mask);

    void get_enabled_mask(uint32_t& filter_in_mask,
                          uint32_t& filter_out_mask) const;

    uint32_t fs_generation{0};

private:
    const size_t fs_reserved;
    std::vector<std::shared_ptr<text_filter>> fs_filters;
};

class text_time_translator {
public:
    struct row_info {
        row_info() = default;

        row_info(timeval tv, int64_t id) : ri_time(tv), ri_id(id) {}

        bool operator==(const row_info& rhs) const
        {
            return this->ri_time == rhs.ri_time && this->ri_id == rhs.ri_id;
        }

        timeval ri_time{0, 0};
        int64_t ri_id{-1};
    };

    virtual ~text_time_translator() = default;

    virtual std::optional<vis_line_t> row_for_time(timeval time_bucket) = 0;

    virtual std::optional<vis_line_t> row_for(const row_info& ri)
    {
        return this->row_for_time(ri.ri_time);
    }

    virtual std::optional<row_info> time_for_row(vis_line_t row) = 0;

    void data_reloaded(textview_curses* tc);

    void ttt_scroll_invoked(textview_curses* tc);

    static constexpr ssize_t ZOOM_COUNT = 12;

    static const std::chrono::microseconds ZOOM_LEVELS[ZOOM_COUNT];

    static const std::array<string_fragment, ZOOM_COUNT> ZOOM_STRINGS;

    std::chrono::microseconds get_zoom_level() const
    {
        return this->ttt_zoom_level;
    }

    void set_zoom_level(std::chrono::microseconds level);

    std::string format_zoom_level() const;

    std::optional<std::chrono::microseconds> get_min_row_time() const
    {
        if (this->ttt_min_row_time == min_time_init) {
            return std::nullopt;
        }

        return this->ttt_min_row_time;
    }

    void set_min_row_time(const std::chrono::microseconds& tv)
    {
        if (this->ttt_min_row_time != tv) {
            this->ttt_min_row_time = tv;
            this->ttt_time_filter_generation += 1;
        }
    }

    std::optional<std::chrono::microseconds> get_max_row_time() const
    {
        if (this->ttt_max_row_time == max_time_init) {
            return std::nullopt;
        }

        return this->ttt_max_row_time;
    }

    void set_max_row_time(const std::chrono::microseconds& tv)
    {
        if (this->ttt_max_row_time != tv) {
            this->ttt_max_row_time = tv;
            this->ttt_time_filter_generation += 1;
        }
    }

    void clear_min_max_row_times()
    {
        if (this->ttt_min_row_time != min_time_init
            || this->ttt_max_row_time != max_time_init)
        {
            this->ttt_min_row_time = min_time_init;
            this->ttt_max_row_time = max_time_init;
            this->ttt_time_filter_generation += 1;
        }
    }

    static constexpr auto min_time_init = std::chrono::microseconds::zero();
    static constexpr auto max_time_init = std::chrono::microseconds::max();

    void clear_preview_times()
    {
        this->ttt_preview_min_time = std::nullopt;
        this->ttt_preview_max_time = std::nullopt;
    }

    void add_time_commands_for_session(
        const std::function<void(const std::string&)>& receiver);

    std::optional<std::chrono::microseconds> ttt_preview_min_time;
    std::optional<std::chrono::microseconds> ttt_preview_max_time;

protected:
    std::chrono::microseconds ttt_min_row_time
        = std::chrono::microseconds::zero();
    std::chrono::microseconds ttt_max_row_time
        = std::chrono::microseconds::max();
    uint32_t ttt_time_filter_generation{0};
    std::optional<row_info> ttt_top_row_info;
    std::chrono::microseconds ttt_zoom_level{ZOOM_LEVELS[3]};
};

class text_accel_source {
public:
    virtual ~text_accel_source() = default;

    virtual log_accel::direction_t get_line_accel_direction(vis_line_t vl);

    void toggle_time_offset()
    {
        this->tas_display_time_offset = !this->tas_display_time_offset;
        this->text_accel_display_changed();
    }

    void set_time_offset(bool enabled)
    {
        if (this->tas_display_time_offset != enabled) {
            this->tas_display_time_offset = enabled;
            this->text_accel_display_changed();
        }
    }

    bool is_time_offset_enabled() const
    {
        return this->tas_display_time_offset;
    }

    virtual bool is_time_offset_supported() const { return true; }

    virtual logline* text_accel_get_line(vis_line_t vl) = 0;

    std::string get_time_offset_for_line(textview_curses& tc, vis_line_t vl);

protected:
    virtual void text_accel_display_changed() {}

    bool tas_display_time_offset{false};
};

class text_anchors {
public:
    virtual ~text_anchors() = default;

    static std::string to_anchor_string(const std::string& raw);

    virtual std::optional<vis_line_t> row_for_anchor(const std::string& id) = 0;

    enum class direction {
        prev,
        next,
    };

    virtual std::optional<vis_line_t> adjacent_anchor(vis_line_t vl,
                                                      direction dir)
    {
        return std::nullopt;
    }

    virtual std::optional<std::string> anchor_for_row(vis_line_t vl) = 0;

    virtual std::unordered_set<std::string> get_anchors() = 0;
};

/**
 * A source that knows where its marks of a given type are from its own index,
 * so that the view does not have to hold a row per mark.
 *
 * The queries here are the whole surface that the mark readers use: stepping
 * to the next or previous one, asking about a single row, and asking whether a
 * range holds any.  A source that does not answer a given type leaves it to
 * the view's bookmark vector, which is what keeps the sources that still store
 * their marks working unchanged.
 */
class text_mark_scanner {
public:
    virtual ~text_mark_scanner() = default;

    virtual bool text_scans_mark(const bookmark_type_t* bt) const = 0;

    virtual std::optional<vis_line_t> text_adjacent_mark(
        const bookmark_type_t* bt,
        vis_line_t from,
        text_anchors::direction dir) const = 0;

    virtual bool text_mark_at_row(const bookmark_type_t* bt,
                                  vis_line_t vl) const = 0;

    // Whether any row in the half-open range [start, stop) carries the mark.
    virtual bool text_any_mark_in_range(const bookmark_type_t* bt,
                                        vis_line_t start,
                                        vis_line_t stop) const = 0;
};

class location_history {
public:
    virtual ~location_history() = default;

    virtual void loc_history_append(vis_line_t top) = 0;

    virtual std::optional<vis_line_t> loc_history_back(vis_line_t current_top)
        = 0;

    virtual std::optional<vis_line_t> loc_history_forward(
        vis_line_t current_top) = 0;

    const static int MAX_SIZE = 100;

protected:
    size_t lh_history_position{0};
};

/**
 * Source for the text to be shown in a textview_curses view.
 */
class text_sub_source : public list_input_delegate {
public:
    ~text_sub_source() override = default;

    enum {
        RB_RAW,
        RB_FULL,
        RB_REWRITE,
        RB_MARK_SEARCHES,
    };

    enum {
        RF_RAW = (1UL << RB_RAW),
        RF_FULL = (1UL << RB_FULL),
        RF_REWRITE = (1UL << RB_REWRITE),
        /**
         * Mark what the named searches matched (SA_SEARCH_MATCH).  This is
         * handled by textview_curses and not passed on to the sub-source.
         */
        RF_MARK_SEARCHES = (1UL << RB_MARK_SEARCHES),
    };

    typedef long line_flags_t;

    text_sub_source(size_t reserved_filters = 0) : tss_filters(reserved_filters)
    {
    }

    virtual void register_view(textview_curses* tc) { this->tss_view = tc; }

    /**
     * Resets this source's display options (the LOG view's line context,
     * time offsets, ...) to their defaults so that lines can be rendered
     * without them.  The returned function puts them back as they were.
     * The caller must not let the screen be redrawn in between.
     */
    virtual std::function<void()> push_default_display()
    {
        return [] {};
    }

    textview_curses* get_view() const { return this->tss_view; }

    virtual bool empty() const = 0;

    /**
     * @return The total number of lines available from the source.
     */
    virtual size_t text_line_count() = 0;

    virtual size_t text_line_width(textview_curses& curses) { return INT_MAX; }

    virtual bool text_is_row_selectable(textview_curses& tc, vis_line_t row)
    {
        return true;
    }

    virtual void text_selection_changed(textview_curses& tc) {}

    /**
     * @return True if the row is the first line of a message, or the source
     * does not have messages that span rows.
     */
    virtual bool text_is_message_start(vis_line_t row) { return true; }

    /**
     * Get the rows with the lines of the message that starts at the given
     * row, including that row.  The rows might not be contiguous.
     */
    virtual void text_rows_for_message(vis_line_t row,
                                       std::vector<vis_line_t>& rows_out)
    {
        rows_out.emplace_back(row);
    }

    /**
     * Get the value for a line.
     *
     * @param tc The textview_curses object that is delegating control.
     * @param line The line number to retrieve.
     * @param value_out The string object that should be set to the line
     *   contents.
     * @param raw Indicates that the raw contents of the line should be returned
     *   without any post processing.
     */
    virtual line_info text_value_for_line(textview_curses& tc,
                                          int line,
                                          std::string& value_out,
                                          line_flags_t flags = 0) = 0;

    virtual size_t text_size_for_line(textview_curses& tc,
                                      int line,
                                      line_flags_t raw = 0) = 0;

    /**
     * Inform the source that the given line has been marked/unmarked.  This
     * callback function can be used to translate between between visible line
     * numbers and content line numbers.  For example, when viewing a log file
     * with filters being applied, we want the bookmarked lines to be stable
     * across changes in the filters.
     *
     * @param bm    The type of bookmark.
     * @param line  The line that has been marked/unmarked.
     * @param added True if the line was bookmarked and false if it was
     *   unmarked.
     */
    virtual void text_mark(const bookmark_type_t* bm,
                           vis_line_t line,
                           bool added)
    {
    }

    /**
     * Clear the bookmarks for a particular type in the text source.
     *
     * @param bm The type of bookmarks to clear.
     */
    virtual void text_clear_marks(const bookmark_type_t* bm) {}

    /**
     * Get the attributes for a line of text.
     *
     * @param tc The textview_curses object that is delegating control.
     * @param line The line number to retrieve.
     * @param value_out A string_attrs_t object that should be updated with the
     *   attributes for the line.
     */
    virtual void text_attrs_for_line(textview_curses& tc,
                                     int line,
                                     string_attrs_t& value_out)
    {
    }

    /**
     * Insert column offsets where logical "fields" start in the rows
     * [start_row, end_row).  Used by horizontal-snap navigation.  The
     * view (not the source) decides which offset to scroll to relative
     * to its current position.  `0` is implicitly always a snap target,
     * so sources do NOT need to insert it.  Default inserts nothing,
     * which causes navigation to fall through to the listview's default
     * half-screen step.
     */
    virtual void text_horiz_columns(textview_curses& tc,
                                    vis_line_t start_row,
                                    vis_line_t end_row,
                                    std::set<int>& columns_out)
    {
    }

    bool list_input_handle_key(listview_curses& lv, const ncinput& ch) override;

    /**
     * Update the bookmarks used by the text view based on the bookmarks
     * maintained by the text source.
     *
     * @param bm The bookmarks data structure used by the text view.
     */
    virtual void text_update_marks(vis_bookmarks& bm) {}

    filter_stack& get_filters() { return this->tss_filters; }

    virtual void text_filters_changed() {}

    /**
     * True when a filter that a mark can override is active, so that
     * unmarking a line can hide it.  Marked lines are shown even when
     * these filters would hide them.
     */
    virtual bool has_content_filters() const;

    /**
     * Unmarking a line can hide it, but the caller is usually in a loop
     * over view rows, so the refilter is deferred until this is called.
     * Returns true if the filters were reapplied.
     */
    virtual bool apply_pending_mark_refilter();

    virtual int get_filtered_count() const { return 0; }

    virtual int get_filtered_count_for(size_t filter_index) const { return 0; }

    virtual size_t get_filtered_before() const { return 0; }

    virtual size_t get_filtered_after() const { return 0; }

    virtual void update_filter_hash_state(hasher& h) const;

    virtual std::optional<text_format_t> get_text_format() const
    {
        return text_format_t::TF_PLAINTEXT;
    }

    virtual std::optional<
        std::pair<grep_proc_source<vis_line_t>*, grep_proc_sink<vis_line_t>*>>
    get_grepper()
    {
        return std::nullopt;
    }

    virtual std::optional<location_history*> get_location_history()
    {
        return std::nullopt;
    }

    void toggle_apply_filters();

    virtual void text_crumbs_for_line(int line,
                                      std::vector<breadcrumb::crumb>& crumbs);

    virtual void quiesce() {}

    virtual void scroll_invoked(textview_curses* tc);

    virtual void clear_preview();

    virtual void add_commands_for_session(
        const std::function<void(const std::string&)>& receiver);

    virtual std::optional<std::string> text_view_details() const;

    // Re-run whatever operation populated this view.  Default behavior
    // is to report that the view cannot be reloaded; views like the DB
    // view and the TIMELINE view override this to re-execute the last
    // SQL query or rebuild the timeline index, respectively.
    virtual Result<std::string, lnav::console::user_message> text_reload_data(
        exec_context& ec);

    [[nodiscard]] log_level_t get_min_log_level() const
    {
        return this->tss_min_log_level;
    }

    void set_min_log_level(log_level_t level)
    {
        if (this->tss_min_log_level != level) {
            this->tss_min_log_level = level;
            this->text_filters_changed();
        }
    }

    bool tss_supports_filtering{false};
    bool tss_apply_filters{true};
    size_t tss_context_before{0};
    size_t tss_context_after{0};
    uint64_t tss_level_filtered_count{0};
    std::optional<log_level_t> tss_preview_min_log_level;

protected:
    textview_curses* tss_view{nullptr};
    filter_stack tss_filters;
    log_level_t tss_min_log_level{LEVEL_UNKNOWN};
    bool tss_mark_refilter_pending{false};
};

class vis_location_history : public location_history {
public:
    vis_location_history()
        : vlh_history(std::begin(this->vlh_backing),
                      std::end(this->vlh_backing))
    {
    }

    void loc_history_append(vis_line_t top) override;

    std::optional<vis_line_t> loc_history_back(vis_line_t current_top) override;

    std::optional<vis_line_t> loc_history_forward(
        vis_line_t current_top) override;

    nonstd::ring_span<vis_line_t> vlh_history;

private:
    vis_line_t current_position()
    {
        auto iter = this->vlh_history.rbegin();

        iter += this->lh_history_position;

        return *iter;
    }

    vis_line_t vlh_backing[MAX_SIZE];
};

class text_delegate {
public:
    virtual ~text_delegate() = default;

    virtual bool text_handle_mouse(
        textview_curses& tc,
        const listview_curses::display_line_content_t&,
        mouse_event& me)
    {
        return false;
    }
};

class text_detail_provider {
public:
    virtual ~text_detail_provider() = default;

    virtual std::optional<json_string> text_row_details(
        const textview_curses& tc) = 0;
};

/**
 * The textview_curses class adds user bookmarks and searching to the standard
 * list view interface.
 */
class textview_curses
    : public listview_curses
    , public list_data_source
    , public grep_proc_source<vis_line_t>
    , public grep_proc_sink<vis_line_t>
    , public lnav_config_listener {
public:
    using action = std::function<void(textview_curses*)>;

    const static bookmark_type_t BM_ERRORS;
    const static bookmark_type_t BM_WARNINGS;
    const static bookmark_type_t BM_USER;
    const static bookmark_type_t BM_USER_EXPR;
    const static bookmark_type_t BM_SEARCH;
    const static bookmark_type_t BM_META;
    const static bookmark_type_t BM_PARTITION;
    const static bookmark_type_t BM_STICKY;

    textview_curses();

    ~textview_curses();

    void deinit() override;

    void reload_config(error_reporter& reporter) override;

    void set_paused(bool paused)
    {
        this->tc_paused = paused;
        if (this->tc_state_event_handler) {
            this->tc_state_event_handler(*this);
        }
    }

    bool is_paused() const { return this->tc_paused; }

    vis_bookmarks& get_bookmarks() { return this->tc_bookmarks; }

    const vis_bookmarks& get_bookmarks() const { return this->tc_bookmarks; }

    /**
     * Where the marks of the given type are.
     *
     * A source that implements text_mark_scanner answers these from its own
     * index; for everything else they come from the view's bookmark vector.
     * Readers have to come through here rather than indexing the bookmarks
     * directly, since a scanned type has no vector to look in.
     */
    std::optional<vis_line_t> adjacent_mark(const bookmark_type_t* bt,
                                            vis_line_t from,
                                            text_anchors::direction dir) const;

    bool mark_at_row(const bookmark_type_t* bt, vis_line_t vl) const;

    // Whether any row in the half-open range [start, stop) carries the mark.
    bool any_mark_in_range(const bookmark_type_t* bt,
                           vis_line_t start,
                           vis_line_t stop) const;

    // The source, when it answers this mark type by scanning; null otherwise,
    // which is the signal to use the bookmark vector.
    const text_mark_scanner* mark_scanner_for(const bookmark_type_t* bt) const;

    struct mark_toggle_result {
        int mtr_marked{0};
        int mtr_unmarked{0};
    };

    mark_toggle_result toggle_user_mark(const bookmark_type_t* bm,
                                        vis_line_t start_line,
                                        vis_line_t end_line = vis_line_t(-1));

    void set_user_mark(const bookmark_type_t* bm, vis_line_t vl, bool marked);

    /**
     * Point the view at a source that is owned by someone else and outlives
     * it.  Use set_owned_sub_source() to hand over one that the view should
     * free.
     */
    textview_curses& set_sub_source(text_sub_source* src);

    /**
     * Hand the view a sub-source that it owns.  The source being replaced is
     * released only after the view has been pointed at the new one, which is
     * what keeps the two from ever sharing an address: set_sub_source() does
     * nothing at all when the pointer it is given compares equal to the one
     * already installed, so a caller that freed the old source first could
     * get its address back for the new one and leave the view holding the
     * bookmarks and search hits of text that is gone.
     */
    textview_curses& set_owned_sub_source(std::unique_ptr<text_sub_source> src);

    text_sub_source* get_sub_source() const { return this->tc_sub_source; }

    textview_curses& set_supports_marks(bool m)
    {
        this->tc_supports_marks = m;
        return *this;
    }

    textview_curses& set_delegate(std::shared_ptr<text_delegate> del)
    {
        this->tc_delegate = del;

        return *this;
    }

    std::shared_ptr<text_delegate> get_delegate() const
    {
        return this->tc_delegate;
    }

    std::optional<std::pair<int, int>> horiz_shift(vis_line_t start,
                                                   vis_line_t end,
                                                   int off_start);

    void set_search_action(action sa)
    {
        this->tc_search_action = std::move(sa);
    }

    void grep_end_batch(grep_proc<vis_line_t>& gp) override;
    void grep_end(grep_proc<vis_line_t>& gp) override;

    size_t listview_rows(const listview_curses& lv) override
    {
        return this->tc_sub_source == nullptr
            ? 0
            : this->tc_sub_source->text_line_count();
    }

    size_t listview_width(const listview_curses& lv) override
    {
        return this->tc_sub_source == nullptr
            ? 0
            : this->tc_sub_source->text_line_width(*this);
    }

    void listview_value_for_rows(const listview_curses& lv,
                                 vis_line_t line,
                                 std::vector<attr_line_t>& rows_out) override;

    /**
     * Like listview_value_for_rows(), but with flags for
     * textview_value_for_row().
     */
    void textview_value_for_rows(vis_line_t row,
                                 std::vector<attr_line_t>& rows_out,
                                 text_sub_source::line_flags_t flags);

    /**
     * @param flags The text_sub_source flags to get the line with.  RF_FULL
     *   only applies to the first row of a message, any other row is only
     *   its own line.
     */
    void textview_value_for_row(vis_line_t line,
                                attr_line_t& value_out,
                                text_sub_source::line_flags_t flags = 0);

    /**
     * Like listview_value_for_rows(), but as if the view's display options
     * were at their defaults: no cursor, search hits, marks, or hidden
     * fields, and the sub-source's own options reset (see
     * text_sub_source::push_default_display()).  The options are restored
     * before returning.
     */
    void default_value_for_rows(vis_line_t row,
                                std::vector<attr_line_t>& rows_out,
                                text_sub_source::line_flags_t flags = 0);

    bool listview_is_row_selectable(const listview_curses& lv,
                                    vis_line_t row) override;

    void listview_selection_changed(const listview_curses& lv) override;

    size_t listview_size_for_row(const listview_curses& lv,
                                 vis_line_t row) override
    {
        return this->tc_sub_source->text_size_for_line(*this, row);
    }

    std::optional<line_info> grep_value_for_line(
        vis_line_t line, std::string& value_out) override;

    void grep_quiesce() override
    {
        if (this->tc_sub_source != nullptr) {
            this->tc_sub_source->quiesce();
        }
    }

    void grep_reset(grep_proc<vis_line_t>& gp,
                    vis_line_t start,
                    vis_line_t stop,
                    grep_pattern_mask_t patterns) override;
    void grep_begin(grep_proc<vis_line_t>& gp,
                    vis_line_t start,
                    vis_line_t stop,
                    grep_pattern_mask_t patterns) override;
    void grep_match(grep_proc<vis_line_t>& gp,
                    vis_line_t line,
                    grep_pattern_mask_t patterns) override;

    bool is_searching() const { return this->tc_searching > 0; }

    /**
     * @return True if searches have been running without a break for at
     * least the given amount of time.  The scans of newly appended lines are
     * usually over in a moment, so this separates them from searches that
     * are worth telling the user about.
     */
    bool is_searching_for(std::chrono::milliseconds min_duration) const
    {
        return this->tc_searching_since
            && std::chrono::steady_clock::now()
                - this->tc_searching_since.value()
            >= min_duration;
    }

    void set_follow_search_for(int64_t ms_to_deadline,
                               std::function<bool()> func)
    {
        struct timeval now, tv;

        tv.tv_sec = ms_to_deadline / 1000;
        tv.tv_usec = (ms_to_deadline % 1000) * 1000;
        gettimeofday(&now, nullptr);
        timeradd(&now, &tv, &this->tc_follow_deadline);
        this->tc_follow_selection = this->get_selection().value_or(-1_vl);
        this->tc_follow_func = func;
    }

    size_t get_match_count() { return this->tc_bookmarks[&BM_SEARCH].size(); }

    /**
     * The slot in the search grep_procs that is driven by execute_search().
     * The remaining slots are handed out by alloc_search_slot().
     */
    static constexpr size_t SEARCH_SLOT_INTERACTIVE = 0;

    /**
     * Reserve a pattern slot for a search that is not the interactive one.
     * The slot number is shared by both search procs so that a given search
     * matches message text and metadata under the same identity.
     */
    std::optional<size_t> alloc_search_slot();

    /**
     * Release a slot taken by alloc_search_slot().  Dropping the slot's
     * matches is left to the caller so that freeing several slots only needs
     * a single match_reset().
     */
    void free_search_slot(size_t slot);

    /** Forget the matches recorded for the given patterns. */
    void match_reset(grep_pattern_mask_t patterns);

    void match_reset() { this->match_reset(~0U); }

    /** The number of hits for the interactive search alone. */
    size_t get_interactive_match_count() const
    {
        return this->tc_search_matches[SEARCH_SLOT_INTERACTIVE].size();
    }

    const bookmark_vector<vis_line_t>& get_interactive_matches() const
    {
        return this->tc_search_matches[SEARCH_SLOT_INTERACTIVE];
    }

    /**
     * A search that has been given a name so that it persists while the
     * interactive search changes underneath it.  Its hits live in
     * tc_search_matches[ns_slot]; there is no second copy.
     */
    struct named_search {
        std::string ns_name;
        std::string ns_pattern;
        size_t ns_slot;
        /**
         * The same code that is installed in the grep procs and the
         * highlighter, kept here so that callers can re-run the pattern to
         * find out what a line matched.
         */
        std::shared_ptr<lnav::pcre2pp::code> ns_code;
        /**
         * A disabled search keeps its slot and its hits, and new data is
         * still scanned for it, so that it can be turned back on without
         * another pass over the view.  It is only dropped from the
         * highlighting, the search marks, and the places that report which
         * searches matched a message.
         */
        bool ns_enabled{true};
    };

    const std::vector<named_search>& get_named_searches() const
    {
        return this->tc_named_searches;
    }

    /**
     * Mark the text in a range of a rendered line that each named search
     * matched with the search's name (SA_SEARCH_MATCH).  The disabled ones
     * are included since nothing is drawn for the marks, the user of them can
     * tell which they want by the names.  The text can have several lines,
     * each is matched on its own, like when searching.
     */
    void mark_named_search_matches(attr_line_t& al, const line_range& lr) const;

    /**
     * Like mark_named_search_matches(), but for a line from
     * list_overlay_source::list_meta_for_row(), where only the SA_META_TEXT
     * is searched.
     */
    void mark_meta_search_matches(attr_line_t& al) const;

    /**
     * The work that is left for the search in the given slot, in both the
     * lines' text and their metadata (comments, tags, ...).
     */
    std::vector<grep_proc<vis_line_t>::request_t> unfinished_search_requests(
        size_t slot) const;

    /**
     * How many requests have been finished for the search in the given slot,
     * in both the lines' text and their metadata.
     */
    uint64_t finished_search_requests(size_t slot) const;

    /**
     * The ranges of lines whose text has yet to be searched for the pattern in
     * the given slot, sorted and without overlaps.  Outside of them,
     * search_matches_for_slot() has every match.
     */
    std::vector<std::pair<vis_line_t, vis_line_t>> unsearched_ranges(
        size_t slot) const;

    /**
     * Goes up whenever lines that have been searched are searched over again
     * because the view's lines changed, like after a filter is added, but not
     * when lines are only added at the end.
     */
    uint32_t get_search_generation() const
    {
        return this->tc_search_generation;
    }

    /** @return nullptr if there is no search with the given name. */
    const named_search* find_named_search(const std::string& name) const;

    /**
     * A name is written into the session as the argument of a
     * create-named-search command, where it is delimited by whitespace, so
     * only names that survive that trip are accepted.
     */
    static Result<void, lnav::console::user_message> validate_search_name(
        const std::string& name);

    /** What becomes of the active search when a named one is created. */
    enum class search_adoption_t {
        /** It is left alone; the caller supplied a pattern of its own. */
        keep,
        /**
         * The pattern was taken from the active search, so that search is
         * cleared and the named one takes it over.
         */
        promote,
    };

    /**
     * Turn a pattern into a named search.  When the pattern matches the active
     * search and that search has finished, its hits are reused rather than
     * being found again, whichever way the active search is being treated.
     */
    Result<void, lnav::console::user_message> create_named_search(
        const std::string& name,
        const std::string& pattern,
        search_adoption_t adoption = search_adoption_t::keep);

    /** @return false if there is no search with the given name. */
    bool delete_named_search(const std::string& name);

    /** @return false if there is no search with the given name. */
    bool set_named_search_enabled(const std::string& name, bool enabled);

    /** Remove all of the named searches in this view. */
    void clear_named_searches();

    /**
     * The slot that next_search_hit() and the horizontal shift are narrowed
     * to, if any.  An empty value means every enabled search is in play, which
     * is how the view behaves when nothing has been focused.
     */
    std::optional<size_t> get_focused_search_slot() const
    {
        return this->tc_focused_search_slot;
    }

    /** @return false if there is no enabled search with the given name. */
    bool focus_named_search(const std::string& name);

    void clear_search_focus() { this->tc_focused_search_slot = std::nullopt; }

    /**
     * Move the focus to the next (dir > 0) or previous (dir < 0) search.  The
     * cycle runs from nothing focused, through the interactive search when
     * there is one, then the enabled named searches in slot order, and back to
     * nothing, so there is always a way back to searching all of them.
     *
     * @return The slot that is now focused, or an empty value for "all".
     */
    std::optional<size_t> cycle_search_focus(int dir);

    /**
     * The name to show for a focused slot: the named search that holds it, or
     * an empty value for the interactive search, which has no name.
     */
    std::optional<std::string> get_focused_search_name() const;

    /**
     * Hold off the scan for searches created while this is alive and do a
     * single pass for all of them at the end.  Creating searches one at a
     * time, as a session restore does, would otherwise read the log once per
     * pattern instead of once for all of them.
     */
    struct search_defer_guard {
        explicit search_defer_guard(textview_curses& tc) : sdg_view(tc)
        {
            this->sdg_view.tc_defer_searches = true;
        }

        ~search_defer_guard()
        {
            this->sdg_view.tc_defer_searches = false;
            this->sdg_view.flush_deferred_searches();
        }

        search_defer_guard(const search_defer_guard&) = delete;
        search_defer_guard& operator=(const search_defer_guard&) = delete;

        textview_curses& sdg_view;
    };

    /** Scan for the searches that were held back by a search_defer_guard. */
    void flush_deferred_searches();

    /**
     * @return The mask of pattern slots whose named search matches a line in
     * the half-open range.  Callers that need the names walk
     * get_named_searches() and test grep_pattern_bit(ns_slot), which keeps
     * this off the allocation path for the common case of a line that nothing
     * matched.
     *
     * This deliberately takes a range rather than a single line: a log message
     * spanning several lines belongs to a search when *any* of its lines
     * match, and testing only the first line misses a hit that landed on a
     * continuation line.
     */
    grep_pattern_mask_t named_search_matches(vis_line_t start,
                                             vis_line_t end) const;

    /**
     * @return The lines matched by the search in the given slot.  Iterating
     * this is proportional to the number of matches, unlike testing every line
     * with named_search_matches().
     */
    const bookmark_vector<vis_line_t>& search_matches_for_slot(
        size_t slot) const
    {
        require(slot < GREP_MAX_PATTERNS);

        return this->tc_search_matches[slot];
    }

    highlight_map_t& get_highlights() { return this->tc_highlights; }

    const highlight_map_t& get_highlights() const
    {
        return this->tc_highlights;
    }

    lnav::enums::bitset<highlight_source_t>& get_disabled_highlights()
    {
        return this->tc_disabled_highlights;
    }

    bool handle_mouse(mouse_event& me) override;

    void reload_data() override;

    bool toggle_hide_fields()
    {
        bool retval = this->tc_hide_fields;

        this->tc_hide_fields = !this->tc_hide_fields;

        return retval;
    }

    bool get_hide_fields() const { return this->tc_hide_fields; }

    void set_hide_fields(bool val)
    {
        if (this->tc_hide_fields != val) {
            this->tc_hide_fields = val;
            this->set_needs_update();
        }
    }

    /**
     * Whether this view can be shown with the compact UI.  Only a view
     * that is compactable has the compact setting, which is saved in the
     * session and shown in the lnav_views table.
     */
    textview_curses& set_compactable(bool val)
    {
        this->tc_compactable = val;
        return *this;
    }

    bool is_compactable() const { return this->tc_compactable; }

    /**
     * Whether this view should be shown with the compact UI: a single
     * status bar at the bottom instead of the full set of bars.  Only
     * compactable views have this setting, the PRETTY view uses the
     * setting of the view below it.  The /ui/compact configuration option
     * is used unless the setting was overridden for this view.
     */
    bool get_compact() const;

    /**
     * Set whether this view uses the compact UI.  The view goes on following
     * the configuration if the value is the same as the configured one.
     */
    void set_compact(bool val);

    /** The setting for this view, if it does not follow the configuration. */
    std::optional<bool> get_compact_override() const
    {
        return this->tc_compact_override;
    }

    /** Make this view follow the configuration. */
    void clear_compact_override() { this->tc_compact_override = std::nullopt; }

    void execute_search(const std::string& regex_orig);

    void redo_search();

    void search_range(vis_line_t start, vis_line_t stop);

    /**
     * Scan a range again with both the content and the metadata search, and
     * start the run.
     *
     * Both searches record their hits in the same per-pattern set, so this
     * cannot be narrowed to just the metadata search: queueing a range clears
     * the results already recorded for it, and only the search that is run
     * again puts its hits back.
     */
    void rescan_range(vis_line_t start, vis_line_t stop);

    /** Scan the lines that have arrived since the last scan was queued. */
    void search_new_data();

    /**
     * Scan from the given line on, for a source that has re-indexed from that
     * point.
     */
    void search_new_data(vis_line_t start);

    /** @return The search text as it was typed. */
    std::string get_current_search() const { return this->tc_current_search; }

    /**
     * @return The pattern the active search is actually matching with.  It
     * differs from get_current_search() when what was typed would not compile
     * and was quoted to look for it literally, so this is what a caller that
     * needs to compile the same thing again should use.
     */
    std::string get_current_search_pattern() const
    {
        return this->tc_current_search_pattern;
    }

    void save_current_search()
    {
        this->tc_previous_search = this->tc_current_search;
    }

    std::string get_input_suggestion() const
    {
        std::string retval;
        if (this->tc_selected_text) {
            retval = this->tc_selected_text->sti_value;
        } else {
            retval = this->tc_current_search;
        }

        if (this->tc_sub_source != nullptr) {
            if (this->tc_sub_source->get_filters().get_filter(retval)
                != nullptr)
            {
                retval.clear();
            }
        }

        return retval;
    }

    void revert_search() { this->execute_search(this->tc_previous_search); }

    void invoke_scroll() override;

    textview_curses& set_reload_config_delegate(
        std::function<void(textview_curses&)> func)
    {
        this->tc_reload_config_delegate = std::move(func);
        if (this->tc_reload_config_delegate) {
            this->tc_reload_config_delegate(*this);
        }
        return *this;
    }

    std::optional<std::chrono::milliseconds> consume_search_duration()
    {
        return std::exchange(this->tc_search_duration, std::nullopt);
    }

    void apply_highlights(attr_line_t& al,
                          const line_range& body,
                          const line_range& orig_line);

    void update_hash_state(hasher& h) const override;

    void clear_preview();

    bool tc_interactive{false};
    std::function<void(textview_curses&)> tc_state_event_handler;

    std::optional<role_t> tc_cursor_role;
    std::optional<role_t> tc_disabled_cursor_role;

    struct selected_text_info {
        int sti_x;
        int64_t sti_line;
        line_range sti_range;
        string_attrs_t sti_attrs;
        std::string sti_value;
        std::string sti_href;
    };

    std::optional<selected_text_info> tc_selected_text;
    bool tc_text_selection_active{false};
    display_line_content_t tc_press_line;
    std::optional<vis_line_t> tc_selection_at_press;
    int tc_press_left{0};
    std::function<bool(
        textview_curses&, const attr_line_t&, int x, const mouse_event&)>
        tc_on_click;
    /**
     * Called when a named search is created or deleted.  The LOG view uses
     * these to keep a search table in step with the search.  Returning an
     * error from the create hook cancels the creation.
     */
    std::function<Result<void, lnav::console::user_message>(
        textview_curses&,
        const std::string&,
        std::shared_ptr<lnav::pcre2pp::code>)>
        tc_on_named_search_created;
    std::function<void(textview_curses&, const std::string&)>
        tc_on_named_search_deleted;
    std::optional<string_attr_pair> tc_mark_style{
        VC_STYLE.value(text_attrs::with_reverse())};

protected:
    text_sub_source* tc_sub_source{nullptr};
    /**
     * Set only when the view owns what tc_sub_source points at; most sources
     * outlive the view and are owned elsewhere.
     */
    std::unique_ptr<text_sub_source> tc_owned_sub_source;
    std::shared_ptr<text_delegate> tc_delegate;

    vis_bookmarks tc_bookmarks{vis_bookmarks_t::create_array()};

    int tc_searching{0};
    /** When tc_searching last went from zero to non-zero. */
    std::optional<std::chrono::steady_clock::time_point> tc_searching_since;
    /**
     * The line that the queued searches have reached, i.e. where a scan of
     * newly arrived lines should begin.  Both search procs are handed the same
     * ranges, so this is kept here rather than in either of them.
     */
    vis_line_t tc_searched_through{0_vl};
    uint32_t tc_search_generation{0};
    timeval tc_follow_deadline{0, 0};
    vis_line_t tc_follow_selection{-1_vl};
    std::function<bool()> tc_follow_func;
    action tc_search_action;

    highlight_map_t tc_highlights;
    lnav::enums::bitset<highlight_source_t> tc_disabled_highlights;

    std::optional<vis_line_t> tc_selection_start;
    mouse_event tc_press_event;
    bool tc_hide_fields{true};
    bool tc_compactable{false};
    std::optional<bool> tc_compact_override;
    bool tc_paused{false};
    bool tc_supports_marks{false};

    /** The search text as it was typed. */
    std::string tc_current_search;
    /** What that text compiled to; see get_current_search_pattern(). */
    std::string tc_current_search_pattern;
    std::string tc_previous_search;
    std::optional<std::string> tc_search_op_id;

    /**
     * The search procs outlive any individual pattern -- patterns are swapped
     * in and out of their slots -- so that one search can be changed without
     * disturbing the others.  tc_search_proc covers the view's lines and
     * tc_meta_search_proc covers the sub-source's metadata (comments, tags).
     * Both use the same slot number for a given search.
     */
    std::shared_ptr<grep_proc<vis_line_t>> tc_search_proc;
    std::shared_ptr<grep_proc<vis_line_t>> tc_meta_search_proc;

    /**
     * Matches recorded per pattern slot.  BM_SEARCH is the union of these; the
     * per-slot breakdown is what lets one search be cleared without dropping
     * lines that another search also matched.
     */
    std::array<vis_bm_vec, GREP_MAX_PATTERNS> tc_search_matches;
    /** Slots that alloc_search_slot() has handed out. */
    std::bitset<GREP_MAX_PATTERNS> tc_search_slots_used;
    /**
     * The slots of the disabled named searches.  These still collect matches,
     * they are just left out of the BM_SEARCH union and of the reports of
     * which searches matched a message.
     */
    grep_pattern_mask_t tc_disabled_search_slots{0};
    /** Set by search_defer_guard while searches are being created in bulk. */
    bool tc_defer_searches{false};
    /** The slots of the searches that are waiting for the deferred pass. */
    grep_pattern_mask_t tc_deferred_search_slots{0};
    std::vector<named_search> tc_named_searches;
    /** The slot that n/N and the horizontal shift are narrowed to, if any. */
    std::optional<size_t> tc_focused_search_slot;

    /** Lazily construct the search procs.  @return tc_search_proc. */
    grep_proc<vis_line_t>* ensure_search_procs();

    /** Scan the whole view for the given pattern slots. */
    void queue_search_for(grep_pattern_mask_t patterns);

    /** Give the named search its own background color in the view. */
    void add_named_search_highlight(
        const std::string& name,
        const std::shared_ptr<lnav::pcre2pp::code>& code);

    /**
     * Recompute the BM_SEARCH union over [start, stop) from tc_search_matches,
     * updating the sub-source marks to match.  Disabled slots do not
     * contribute.
     */
    void rebuild_search_marks(vis_line_t start, vis_line_t stop);
    std::optional<std::chrono::steady_clock::time_point> tc_search_start_time;
    std::optional<std::chrono::milliseconds> tc_search_duration;
    std::function<void(textview_curses&)> tc_reload_config_delegate;
};

#endif
