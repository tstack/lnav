/**
 * Copyright (c) 2013, Timothy Stack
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
 * @file session_data.hh
 */

#ifndef lnav_session_data_hh
#define lnav_session_data_hh

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/intern_string.hh"
#include "mapbox/variant.hpp"
#include "view_helpers.hh"

struct file_state {
    bool fs_is_visible{true};
};

struct view_state {
    int64_t vs_top{0};
    std::optional<int64_t> vs_selection;
    std::optional<std::string> vs_anchor;
    std::optional<int64_t> vs_anchor_offset;
    std::string vs_search;
    bool vs_word_wrap{false};
    /** Only set if the view does not follow the /ui/compact option. */
    std::optional<bool> vs_compact;
    bool vs_filtering{true};
    std::vector<std::string> vs_commands;
    std::optional<log_level_t> vs_min_log_level;
};

/**
 * What the user has set for an operation or a thread, by its ID.  It's kept
 * apart from the files so that it outlives their indexes and covers files
 * opened later.
 *
 * An empty string is a value that the user cleared.  It's kept so that loading
 * a session doesn't bring back the value saved there.
 */
struct id_state {
    std::optional<std::string> is_nickname;
    /** Used instead of the log format's description; only for operations. */
    std::optional<std::string> is_description;

    bool has_nickname() const
    {
        return this->is_nickname && !this->is_nickname->empty();
    }

    bool has_description() const
    {
        return this->is_description && !this->is_description->empty();
    }

    /** Whether there is nothing to save. */
    bool empty() const
    {
        return !this->has_nickname() && !this->has_description();
    }
};

using id_state_map = std::map<std::string, id_state>;

struct session_data_t {
    uint64_t sd_save_time{0};
    bool sd_time_offset{false};
    std::map<std::string, file_state> sd_file_states;
    view_state sd_view_states[LNV__MAX];
    id_state_map sd_opid_states;
    id_state_map sd_thread_states;
};

struct recent_refs_t {
    std::set<std::string> rr_netlocs;
};

extern session_data_t session_data;
extern recent_refs_t recent_refs;

void init_session();
void load_session();
void load_time_bookmarks();
void save_session();
void reset_session();

namespace lnav::session {

/**
 * Changes whenever a nickname or description of an operation or thread does,
 * so what was built from them can be refreshed.
 */
extern uint64_t id_states_seq;

/** The user's value for [field] of the operation or thread [id], if any. */
std::optional<std::string> get_id_field(
    const id_state_map& states,
    const string_fragment& id,
    std::optional<std::string> id_state::*field);

/** Sets [field] for the operation or thread [id]; an empty value clears it. */
void set_id_field(id_state_map& states,
                  const string_fragment& id,
                  std::optional<std::string> id_state::*field,
                  const std::optional<string_fragment>& value);

void apply_view_commands();
void restore_view_states();

namespace regex101 {

struct entry {
    std::string re_format_name;
    std::string re_regex_name;
    std::string re_permalink;
    std::string re_delete_code;
};

void insert_entry(const entry& ei);

struct no_entry {};

struct error {
    std::string e_msg;
};

using get_result_t = mapbox::util::variant<entry, no_entry, error>;

get_result_t get_entry(const std::string& format_name,
                       const std::string& regex_name);
void delete_entry(const std::string& format_name,
                  const std::string& regex_name);
Result<std::vector<entry>, std::string> get_entries();

}  // namespace regex101
}  // namespace lnav::session

#endif
