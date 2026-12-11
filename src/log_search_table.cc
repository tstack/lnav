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

#include <algorithm>
#include <optional>
#include <vector>

#include "log_search_table.hh"

#include "base/ansi_scrubber.hh"
#include "column_namer.hh"
#include "config.h"
#include "logfile_sub_source.hh"
#include "textview_curses.hh"
#include "sql_util.hh"

static constexpr const char MATCH_INDEX[] = "match_index";
static auto match_index_name = intern_string::lookup("match_index");

static constexpr const char MATCH_ROWID[] = "match_rowid";
static auto match_rowid_name = intern_string::lookup("match_rowid");

log_search_table::log_search_table(std::shared_ptr<lnav::pcre2pp::code> code,
                                   intern_string_t table_name)
    : log_vtab_impl(table_name), lst_regex(code),
      lst_match_data(this->lst_regex->create_match_data())
{
}

std::optional<std::string>
log_search_table::get_command() const
{
    return fmt::format(FMT_STRING(":create-search-table {} {}"),
                       this->vi_name.to_string_fragment(),
                       this->lst_regex->get_pattern());
}

void
log_search_table::get_columns_int(std::vector<vtab_column>& cols) const
{
    if (!this->lst_cols.empty()) {
        return;
    }

    column_namer cn{column_namer::language::SQL};

    if (this->lst_format != nullptr) {
        this->lst_column_metas = this->lst_format->get_value_metadata();
        this->lst_format_column_count = this->lst_column_metas.size();
        cols.resize(this->lst_column_metas.size());
        for (const auto& meta : this->lst_column_metas) {
            if (!meta.lvm_column.is<logline_value_meta::table_column>()) {
                cols.pop_back();
                continue;
            }
            auto col
                = meta.lvm_column.get<logline_value_meta::table_column>().value;
            auto type_pair = logline_value_to_sqlite_type(meta.lvm_kind);
            cols[col].vc_name = meta.lvm_name;
            cols[col].vc_type = type_pair.first;
            cols[col].vc_subtype = type_pair.second;

            ensure(!cols[col].vc_name.empty());
        }
    }

    this->lst_column_metas.emplace_back(
        match_rowid_name,
        value_kind_t::VALUE_INTEGER,
        logline_value_meta::table_column{cols.size()});
    cols.emplace_back(intern_string::lookup(MATCH_ROWID), SQLITE_INTEGER);
    cols.back().vc_comment
        = "A sequence number for the matching log messages in this result, "
          "starting at zero.  It follows the order the rows are produced in, "
          "so it is not stable across queries."_frag;
    this->lst_column_metas.emplace_back(
        match_index_name,
        value_kind_t::VALUE_INTEGER,
        logline_value_meta::table_column{cols.size()});
    cols.emplace_back(intern_string::lookup(MATCH_INDEX), SQLITE_INTEGER);
    cols.back().vc_comment
        = "The index of the match within a log message"_frag;
    cn.add_column("__all__"_frag);
    auto captures = this->lst_regex->get_captures();
    for (size_t lpc = 0; lpc < this->lst_regex->get_capture_count(); lpc++) {
        std::string collator;
        int sqlite_type = SQLITE3_TEXT;

        auto colname
            = cn.add_column(string_fragment::from_c_str(
                                this->lst_regex->get_name_for_capture(lpc + 1)))
                  .to_string();
        auto kind = value_kind_t::VALUE_TEXT;
        auto cap_re = captures[lpc].to_string();
        sqlite_type = guess_type_from_pcre(cap_re, collator);
        switch (sqlite_type) {
            case SQLITE_FLOAT:
                kind = value_kind_t::VALUE_FLOAT;
                break;
            case SQLITE_INTEGER:
                kind = value_kind_t::VALUE_INTEGER;
                break;
            default:
                break;
        }
        this->lst_column_metas.emplace_back(
            intern_string::lookup(colname),
            kind,
            logline_value_meta::table_column{cols.size()});
        cols.emplace_back(intern_string::lookup(colname),
                          sqlite_type,
                          intern_string::lookup(collator));
    }
}

void
log_search_table::get_foreign_keys(
    std::unordered_set<std::string>& keys_inout) const
{
    log_vtab_impl::get_foreign_keys(keys_inout);
    keys_inout.emplace(MATCH_ROWID);
    keys_inout.emplace(MATCH_INDEX);
}

bool
log_search_table::next(log_cursor& lc, logfile_sub_source& lss)
{
    // Later matches in a message are rows for the same message, so they keep
    // the attributes and values that were annotated for the first match.
    // The cursor can move on before the matches run out, e.g. when a
    // log_text constraint rejects the message, and then the next line is
    // searched from the start.
    if (this->lst_match_index >= 0
        && lc.lc_curr_line == this->lst_match_line)
    {
        auto match_res = this->lst_regex->capture_from(this->lst_content)
                             .at(this->lst_remaining)
                             .into(this->lst_match_data)
                             .matches(PCRE2_NO_UTF_CHECK)
                             .ignore_error();

        if (match_res) {
            this->lst_remaining = match_res->f_remaining;
            this->lst_match_index += 1;
            return true;
        }

        this->lst_attrs_cache.clear();
        this->lst_line_values_cache.lvv_values.clear();
        this->lst_remaining.clear();
        this->lst_match_index = -1;
        return false;
    }

    this->lst_attrs_cache.clear();
    this->lst_line_values_cache.lvv_values.clear();
    this->lst_match_index = -1;

    if (lc.is_eof()) {
        return true;
    }

    if (!this->is_valid(lc, lss)) {
        return false;
    }

    auto cl = lss.at(lc.lc_curr_line);
    auto* lf = lss.find_file_ptr(cl);

    auto lf_iter = lf->begin() + cl;

    if (!lf_iter->is_message()) {
        return false;
    }

    if (this->lst_mismatch_bitmap.is_bit_set(lc.lc_curr_line)) {
        return false;
    }

    auto& sbr = this->lst_line_values_cache.lvv_sbr;
    lf->read_full_message(lf_iter,
                          sbr,
                          logfile::read_message_options::erasing_ansi());

    // Annotating a structured message replaces the buffer with its rendered
    // form, and that is the text the regex has to match.  A plain text
    // message is left as-is, so the cost of annotating it is only paid for
    // the messages that match.
    auto* format = lf->get_format_ptr();
    const auto annotate_first = format->lf_file_type != log_format::file_type_t::TEXT;
    if (annotate_first) {
        format->annotate(
            lf, cl, this->lst_attrs_cache, this->lst_line_values_cache);
    }
    this->lst_content = sbr.to_string_fragment();

    auto match_res = this->lst_regex->capture_from(this->lst_content)
                         .into(this->lst_match_data)
                         .matches(PCRE2_NO_UTF_CHECK)
                         .ignore_error();

    if (!match_res) {
        this->lst_mismatch_bitmap.set_bit(lc.lc_curr_line);
        return false;
    }

    if (!annotate_first) {
        format->annotate(
            lf, cl, this->lst_attrs_cache, this->lst_line_values_cache);
    }

    this->lst_rowid += 1;
    this->lst_remaining = match_res->f_remaining;
    this->lst_match_index = 0;
    this->lst_match_line = lc.lc_curr_line;

    return true;
}

void
log_search_table::extract(const log_cursor::extract_context& ec,
                          logfile* lf,
                          uint64_t line_number,
                          string_attrs_t& sa,
                          logline_value_vector& values)
{
    auto& line = values.lvv_sbr;
    if (this->lst_format != nullptr) {
        values = this->lst_line_values_cache;
    }
    auto curr_col = this->lst_format_column_count;
    values.lvv_values.emplace_back(this->lst_column_metas[curr_col],
                                   this->lst_rowid);
    curr_col += 1;
    values.lvv_values.emplace_back(this->lst_column_metas[curr_col],
                                   this->lst_match_index);
    curr_col += 1;
    for (size_t lpc = 0; lpc < this->lst_regex->get_capture_count();
         lpc++, curr_col++)
    {
        const auto cap = this->lst_match_data[lpc + 1];
        if (cap) {
            values.lvv_values.emplace_back(this->lst_column_metas[curr_col],
                                           line,
                                           to_line_range(cap.value()));
        } else {
            values.lvv_values.emplace_back(this->lst_column_metas[curr_col]);
        }
    }
    sa = this->lst_attrs_cache;
}

bool
log_search_table::covers(const logfile& lf, const logline& ll) const
{
    if (!ll.is_message()) {
        return false;
    }
    if (this->lst_format != nullptr
        && this->lst_format->get_name() != lf.get_format_name())
    {
        return false;
    }
    if (this->lst_log_level && this->lst_log_level != ll.get_msg_level()) {
        return false;
    }
    if (!this->lst_log_path_glob.empty()) {
        const auto path_cons = log_cursor::string_constraint{
            SQLITE_INDEX_CONSTRAINT_GLOB,
            this->lst_log_path_glob,
        };
        if (!path_cons.matches(lf.get_filename_as_string())) {
            return false;
        }
    }
    return true;
}

log_search_table::message_matches
log_search_table::find_matches(string_fragment text,
                               bool valid_utf,
                               size_t max_matches) const
{
    std::vector<vtab_column> cols;
    this->get_columns(cols);

    const auto cap_count = this->lst_regex->get_capture_count();
    const auto first_cap_col = cols.size() - cap_count;
    message_matches retval;

    this->lst_regex->capture_from(text)
        .with_options(valid_utf ? PCRE2_NO_UTF_CHECK : 0)
        .for_each([&](lnav::pcre2pp::match_data& md) {
            if (retval.mm_matches.size() == max_matches) {
                retval.mm_truncated = true;
                return;
            }
            auto& caps = retval.mm_matches.emplace_back();
            for (size_t lpc = 0; lpc < cap_count; lpc++) {
                auto cap = md[lpc + 1];
                caps.emplace_back(capture{
                    cols[first_cap_col + lpc].vc_name,
                    cap ? std::make_optional(cap->to_string())
                        : std::nullopt,
                });
            }
        });

    return retval;
}

void
log_search_table::get_primary_keys(std::vector<std::string>& keys_out) const
{
    keys_out.emplace_back("log_line");
    keys_out.emplace_back("match_index");
}

void
log_search_table::filter(log_cursor& lc, logfile_sub_source& lss)
{
    if (this->lst_format != nullptr) {
        lc.lc_format_name = this->lst_format->get_name();
    }
    if (!this->lst_log_path_glob.empty()) {
        lc.lc_log_path.emplace_back(SQLITE_INDEX_CONSTRAINT_GLOB,
                                    this->lst_log_path_glob);
    }
    if (this->lst_log_level) {
        lc.lc_level_constraint = log_cursor::level_constraint{
            SQLITE_INDEX_CONSTRAINT_EQ,
            this->lst_log_level.value(),
        };
    }
    this->lst_rowid = -1;
    this->lst_match_index = -1;

    if (lss.lss_index_generation != this->lst_index_generation) {
        log_debug("%s:index generation changed from %d to %d, resetting...",
                  this->vi_name.c_str(),
                  this->lst_index_generation,
                  lss.lss_index_generation);
        this->lst_mismatch_bitmap
            = auto_buffer::alloc_bitmap(lss.text_line_count());
        this->lst_index_generation = lss.lss_index_generation;
    }

    if (this->lst_mismatch_bitmap.bitmap_size() < lss.text_line_count()) {
        this->lst_mismatch_bitmap.expand_bitmap_to(lss.text_line_count());
        this->lst_mismatch_bitmap.resize_bitmap(lss.text_line_count());
    }
    this->drive_from_named_search(lc, lss);

    if (!lc.lc_indexed_lines.empty()
        && lc.lc_indexed_lines_range.contains(lc.lc_curr_line))
    {
        lc.lc_curr_line = lc.lc_indexed_lines.back();
        lc.lc_indexed_lines.pop_back();
    }
}

void
log_search_table::drive_from_named_search(log_cursor& lc,
                                          logfile_sub_source& lss)
{
    if (this->vi_provenance != provenance_t::named_search) {
        return;
    }

    if (!lc.lc_indexed_lines.empty()) {
        // A query with an indexed column has its own set of lines to look
        // at, and that one is the more selective of the two.
        log_debug("%s: not using named search hits, indexed lines present",
                  this->vi_name.c_str());
        return;
    }

    if (lc.lc_direction <= 0) {
        log_debug("%s: not using named search hits, scan is in reverse",
                  this->vi_name.c_str());
        return;
    }

    auto* tc = lss.get_view();
    if (tc == nullptr) {
        log_debug("%s: not using named search hits, no view",
                  this->vi_name.c_str());
        return;
    }

    if (tc->is_searching()) {
        // The hits are still being collected, so falling back to the scan is
        // the only way to get a complete answer.
        log_debug("%s: not using named search hits, search in progress",
                  this->vi_name.c_str());
        return;
    }

    const auto* ns = tc->find_named_search(this->vi_name.to_string());
    if (ns == nullptr) {
        log_debug("%s: not using named search hits, no search with that name",
                  this->vi_name.c_str());
        return;
    }

    // The hits are kept in a tree, so seek to the first one in the range
    // rather than walking past the ones before it.
    const auto& matches = tc->search_matches_for_slot(ns->ns_slot);
    const auto hit_range = matches.equal_range(lc.lc_curr_line, lc.lc_end_line);

    std::vector<vis_line_t> msg_lines;
    std::optional<vis_line_t> prev_hit;
    for (auto iter = hit_range.first; iter != hit_range.second; ++iter) {
        const auto vl = *iter;

        // The hit can be on a continuation line, so walk back to the start
        // of the message that owns it.  next() only does its work on the
        // first line of a message.  The hits are in ascending order, so
        // reaching the previous hit means this one is in the same message
        // and the walk for that hit already found where it starts.
        auto msg_line = vl;
        while (msg_line > 0_vl) {
            if (prev_hit && msg_line == prev_hit.value()) {
                msg_line = msg_lines.back();
                break;
            }

            auto cl = lss.at(msg_line);
            auto* lf = lss.find_file_ptr(cl);

            if (lf == nullptr || !(lf->begin() + cl)->is_continued()) {
                break;
            }
            msg_line -= 1_vl;
        }
        if (msg_lines.empty() || msg_lines.back() != msg_line) {
            msg_lines.push_back(msg_line);
        }
        prev_hit = vl;
    }

    // The set is popped from the back, so the first line to visit has to be
    // last.  The end of the scan goes in as a sentinel: once it is popped the
    // set is empty and the cursor is at the end, which is how is_eof() knows
    // to stop instead of walking the rest of the file.
    msg_lines.push_back(lc.lc_end_line);
    std::reverse(msg_lines.begin(), msg_lines.end());

    auto range = msg_range::empty();
    range.expand_to(lc.lc_curr_line);
    range.expand_to(lc.lc_end_line);

    log_debug("%s: using %zu named search hits in [%d:%d)",
              this->vi_name.c_str(),
              msg_lines.size() - 1,
              (int) lc.lc_curr_line,
              (int) lc.lc_end_line);
    lc.lc_indexed_lines = std::move(msg_lines);
    lc.lc_indexed_lines_range = range;
}
