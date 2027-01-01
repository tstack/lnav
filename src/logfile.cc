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
 * @file logfile.cc
 */

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <filesystem>
#include <memory>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

#include "logfile.hh"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <time.h>

#include "base/ansi_scrubber.hh"
#include "base/attr_line.builder.hh"
#include "base/auto_fd.hh"
#include "base/date_time_scanner.cfg.hh"
#include "base/fs_util.hh"
#include "base/humanize.hh"
#include "base/injector.hh"
#include "base/intern_string.hh"
#include "base/is_utf8.hh"
#include "base/parallel_for.hh"
#include "base/result.h"
#include "base/snippet_highlighters.hh"
#include "base/string_util.hh"
#include "base/time_util.hh"
#include "config.h"
#include "file_collection.hh"
#include "file_options.hh"
#include "hasher.hh"
#include "lnav.exec-phase.hh"
#include "lnav_ffi.hh"
#include "lnav_util.hh"
#include "log.watch.hh"
#include "log_format.hh"
#include "logfile.cfg.hh"
#include "piper.header.hh"
#include "shared_buffer.hh"
#include "text_format.hh"
#include "yajlpp/yajlpp_def.hh"

using namespace lnav::roles::literals;
using namespace std::chrono_literals;

static auto intern_lifetime = intern_string::get_table_lifetime();

static constexpr size_t INDEX_RESERVE_INCREMENT = 1024;

static const typed_json_path_container<lnav::gzip::header>&
get_file_header_handlers()
{
    static const typed_json_path_container<lnav::gzip::header> retval = {
        yajlpp::property_handler("name").for_field(&lnav::gzip::header::h_name),
        yajlpp::property_handler("mtime").for_field(
            &lnav::gzip::header::h_mtime),
        yajlpp::property_handler("comment").for_field(
            &lnav::gzip::header::h_comment),
    };

    return retval;
}

Result<std::shared_ptr<logfile>, std::string>
logfile::open(std::filesystem::path filename,
              const logfile_open_options& loo,
              auto_fd fd,
              fd_source src)
{
    require(!filename.empty());

    auto lf = std::shared_ptr<logfile>(new logfile(std::move(filename), loo));

    memset(&lf->lf_stat, 0, sizeof(lf->lf_stat));
    std::filesystem::path resolved_path;

    if (!fd.has_value()) {
        auto rp_res = lnav::filesystem::realpath(lf->lf_filename);
        if (rp_res.isErr()) {
            return Err(fmt::format(FMT_STRING("realpath({}) failed with: {}"),
                                   lf->lf_filename,
                                   rp_res.unwrapErr()));
        }

        resolved_path = rp_res.unwrap();
        if (lnav::filesystem::statp(resolved_path, &lf->lf_stat) == -1) {
            return Err(fmt::format(FMT_STRING("stat({}) failed with: {}"),
                                   lf->lf_filename,
                                   lnav::from_errno()));
        }

        if (!S_ISREG(lf->lf_stat.st_mode)) {
            return Err(fmt::format(FMT_STRING("{} is not a regular file"),
                                   lf->lf_filename));
        }
    }

    auto_fd lf_fd;
    if (fd.has_value() && src == fd_source::of_path) {
        lf_fd = std::move(fd);
        if (fstat(lf_fd.get(), &lf->lf_stat) == -1) {
            return Err(fmt::format(FMT_STRING("stat({}) failed with: {}"),
                                   lf->lf_filename,
                                   lnav::from_errno()));
        }
        if (!S_ISREG(lf->lf_stat.st_mode)) {
            return Err(fmt::format(FMT_STRING("{} is not a regular file"),
                                   lf->lf_filename));
        }
        if (lseek(lf_fd.get(), 0, SEEK_SET) == -1) {
            return Err(fmt::format(FMT_STRING("lseek({}) failed with: {}"),
                                   lf->lf_filename,
                                   lnav::from_errno()));
        }
        lf->lf_actual_path = lf->lf_filename;
        lf->lf_valid_filename = true;
    } else if (fd.has_value()) {
        lf_fd = std::move(fd);
        fstat(lf_fd.get(), &lf->lf_stat);
    } else if ((lf_fd
                = lnav::filesystem::openp(resolved_path, O_RDONLY | O_CLOEXEC))
               == -1)
    {
        return Err(fmt::format(FMT_STRING("open({}) failed with: {}"),
                               lf->lf_filename,
                               lnav::from_errno()));
    } else {
        lf->lf_actual_path = lf->lf_filename;
        lf->lf_valid_filename = true;
    }

    lf_fd.close_on_exec();

    log_info("Creating logfile(%p): fd=%d; size=%" PRId64 "; mtime=%" PRId64
             "; filename=%s",
             lf.get(),
             (int) lf_fd,
             (long long) lf->lf_stat.st_size,
             (long long) lf->lf_stat.st_mtime,
             lf->lf_filename_as_string.c_str());
    if (lf->lf_actual_path) {
        log_info("  actual_path=%s", lf->lf_actual_path->c_str());
    }

    if (!lf->lf_options.loo_filename.empty()) {
        lf->set_filename(lf->lf_options.loo_filename);
        lf->lf_valid_filename = false;
    }

    lf->lf_line_buffer.set_fd(lf_fd);
    lf->lf_index.reserve(INDEX_RESERVE_INCREMENT);

    lf->lf_indexing = lf->lf_options.loo_is_visible;
    lf->lf_text_format = lf->lf_options.loo_text_format;
    lf->lf_format_match_messages = loo.loo_match_details;

    const auto& hdr = lf->lf_line_buffer.get_header_data();
    if (hdr.valid()) {
        log_info("%s: has header %d",
                 lf->lf_filename_as_string.c_str(),
                 hdr.valid());
        hdr.match(
            [&lf](const lnav::gzip::header& gzhdr) {
                if (!gzhdr.empty()) {
                    lf->lf_embedded_metadata["net.zlib.gzip.header"] = {
                        text_format_t::TF_JSON,
                        get_file_header_handlers()
                            .formatter_for(gzhdr)
                            .with_config(yajl_gen_beautify, 1)
                            .to_string(),
                    };
                }
            },
            [&lf](const lnav::piper::header& phdr) {
                static auto& safe_options_hier
                    = injector::get<lnav::safe_file_options_hier&>();

                lf->lf_embedded_metadata["org.lnav.piper.header"] = {
                    text_format_t::TF_JSON,
                    lnav::piper::header_handlers.formatter_for(phdr)
                        .with_config(yajl_gen_beautify, 1)
                        .to_string(),
                };
                log_info("setting file name from piper header: %s",
                         phdr.h_name.c_str());
                lf->set_filename(phdr.h_name);
                lf->lf_valid_filename = false;
                if (phdr.h_demux_output
                    == lnav::piper::demux_output_t::signal) {
                    lf->lf_text_format = text_format_t::TF_LOG;
                }

                lnav::file_options fo;
                if (!phdr.h_timezone.empty()) {
                    log_info("setting default time zone from piper header: %s",
                             phdr.h_timezone.c_str());
                    try {
                        fo.fo_default_zone.pp_value
                            = date::locate_zone(phdr.h_timezone);
                    } catch (const std::runtime_error& e) {
                        log_error("unable to get tz from piper header %s -- %s",
                                  phdr.h_timezone.c_str(),
                                  e.what());
                    }
                }
                if (!fo.empty()) {
                    safe::WriteAccess<lnav::safe_file_options_hier>
                        options_hier(safe_options_hier);

                    auto& coll = options_hier->foh_path_to_collection["/"];
                    auto iter
                        = coll.foc_pattern_to_options.find(lf->get_filename());
                    if (iter == coll.foc_pattern_to_options.end()
                        || !(iter->second == fo))
                    {
                        coll.foc_pattern_to_options[lf->get_filename()] = fo;
                        options_hier->foh_generation += 1;
                    }
                }
            });
    }

    lf->file_options_have_changed();
    lf->lf_content_id = hasher().update(lf->lf_filename_as_string).to_string();

    lf->lf_line_buffer.set_do_preloading(true);
    lf->lf_line_buffer.send_initial_load();

    ensure(lf->invariant());

    return Ok(lf);
}

logfile::logfile(std::filesystem::path filename,
                 const logfile_open_options& loo)
    : lf_filename(std::move(filename)),
      lf_filename_as_string(lf_filename.string()), lf_options(loo),
      lf_basename(lf_filename.filename())
{
    this->lf_content_time_range.invalidate();
    this->lf_line_buffer.set_decompress_extra(true);
    this->lf_opids.writeAccess()->los_opid_ranges.reserve(64);
    this->lf_thread_ids.writeAccess()->ltis_tid_ranges.reserve(64);
}

logfile::~logfile()
{
    log_info("destructing logfile(%p): %s",
             this,
             this->lf_filename_as_string.c_str());
}

bool
logfile::file_options_have_changed()
{
    static auto& safe_options_hier
        = injector::get<lnav::safe_file_options_hier&>();

    bool tz_changed = false;

    {
        safe::ReadAccess<lnav::safe_file_options_hier> options_hier(
            safe_options_hier);

        if (this->lf_file_options_generation == options_hier->foh_generation) {
            return false;
        }
        log_info("%s: checking new generation of file options: %zu -> %zu",
                 this->lf_filename_as_string.c_str(),
                 this->lf_file_options_generation,
                 options_hier->foh_generation);
        auto new_options = options_hier->match(this->get_filename());
        if (this->lf_file_options == new_options) {
            this->lf_file_options_generation = options_hier->foh_generation;
            return false;
        }

        this->lf_file_options = new_options;
        log_info("%s: file options have changed",
                 this->lf_filename_as_string.c_str());
        if (this->lf_file_options) {
            log_info(
                "  tz=%s",
                this->lf_file_options->second.fo_default_zone.pp_value->name()
                    .c_str());
            if (this->lf_file_options->second.fo_default_zone.pp_value
                    != nullptr
                && this->lf_format != nullptr
                && !(this->lf_format->lf_timestamp_flags & ETF_ZONE_SET))
            {
                log_info("  tz change affects this file");
                tz_changed = true;
            }
        } else if (this->lf_format != nullptr
                   && !(this->lf_format->lf_timestamp_flags & ETF_ZONE_SET)
                   && this->lf_time_scanner.dts_default_zone != nullptr)
        {
            tz_changed = true;
        }
        this->lf_file_options_generation = options_hier->foh_generation;
    }

    return tz_changed;
}

static_assert(logfile::MAX_LINES == lnav::logfile::MAX_LINES);

void
logfile::stmt_ids::counters::merge(const counters& rhs)
{
    this->mc_lines += rhs.mc_lines;
    this->mc_continued += rhs.mc_continued;
    this->mc_invalid_utf += rhs.mc_invalid_utf;
    this->mc_no_format += rhs.mc_no_format;
    this->mc_frames_only += rhs.mc_frames_only;
    this->mc_no_body += rhs.mc_no_body;
    this->mc_read_ns += rhs.mc_read_ns;
    this->mc_read_bytes += rhs.mc_read_bytes;
    this->mc_max_message_bytes
        = std::max(this->mc_max_message_bytes, rhs.mc_max_message_bytes);
    this->mc_annotate_ns += rhs.mc_annotate_ns;
    this->mc_frames_ns += rhs.mc_frames_ns;
    this->mc_find_calls += rhs.mc_find_calls;
    this->mc_find_ns += rhs.mc_find_ns;
    this->mc_max_find_ns = std::max(this->mc_max_find_ns, rhs.mc_max_find_ns);
    this->mc_intern_ns += rhs.mc_intern_ns;
    this->mc_shared_interns += rhs.mc_shared_interns;
    this->mc_sample_ns += rhs.mc_sample_ns;
    this->mc_samples += rhs.mc_samples;
    this->mc_sample_rematches += rhs.mc_sample_rematches;
    this->mc_statements += rhs.mc_statements;
    this->mc_stmt_levels += rhs.mc_stmt_levels;
    this->mc_src_locations += rhs.mc_src_locations;
    this->mc_messages += rhs.mc_messages;
    this->mc_parse_ns += rhs.mc_parse_ns;
    this->mc_rechecked += rhs.mc_rechecked;
    this->mc_kept_unread += rhs.mc_kept_unread;
    this->mc_kept_read += rhs.mc_kept_read;
    this->mc_recheck_ns += rhs.mc_recheck_ns;
    this->mc_worker_ns += rhs.mc_worker_ns;
}

void
logfile::stmt_ids::clear()
{
    this->si_ids.clear();
    this->si_verified = 0;
    this->si_recheck_since = 0;
    this->reset_frames();
}

void
logfile::stmt_ids::reset_frames()
{
    this->si_frame_lines.clear();
    this->si_frame_ids.clear();
    this->si_frames_verified = 0;
}

void
logfile::stmt_ids::add_frames(const std::vector<frame_id>& ids)
{
    if (!ids.empty()) {
        this->si_frame_ids.insert(
            this->si_frame_ids.end(), ids.begin(), ids.end());
        require_lt(this->si_frame_ids.size(), UINT32_MAX);
        this->si_frame_lines.emplace_back(frame_line{
            to_file_line(this->si_frames_verified),
            frame_ids_offset(static_cast<uint32_t>(this->si_frame_ids.size())),
        });
    }
    this->si_frames_verified += 1;
}

auto
logfile::stmt_ids::frames_of(file_line line) const
    -> std::pair<frame_ids_offset, frame_ids_offset>
{
    auto iter = this->first_frame_line(line);
    if (iter == this->si_frame_lines.end() || iter->fl_line != line) {
        return {};
    }
    return {this->run_start(iter), iter->fl_end};
}

void
logfile::stmt_ids::truncate(size_t size)
{
    if (size < this->si_ids.size()) {
        this->si_ids.erase(this->si_ids.cbegin_at(to_file_line(size)),
                           this->si_ids.cend());
    }
    this->si_verified = std::min(this->si_verified, size);
    if (size < this->si_frames_verified) {
        auto iter = this->first_frame_line(to_file_line(size));
        this->si_frame_ids.erase(
            this->si_frame_ids.cbegin_at(this->run_start(iter)),
            this->si_frame_ids.cend());
        this->si_frame_lines.erase(iter, this->si_frame_lines.end());
        this->si_frames_verified = size;
    }
}

void
logfile::stmt_ids::discard_front(size_t count)
{
    auto count_lines = to_file_line(count);
    auto kept = this->first_frame_line(count_lines);
    auto first_kept = this->run_start(kept);
    this->si_frame_ids.erase(
        this->si_frame_ids.cbegin(),
        this->si_frame_ids.cbegin_at(first_kept));
    this->si_frame_lines.erase(this->si_frame_lines.begin(), kept);
    for (auto& fl : this->si_frame_lines) {
        fl.fl_line -= count_lines;
        fl.fl_end -= first_kept;
    }
    this->si_frames_verified -= std::min(this->si_frames_verified, count);

    count = std::min(count, this->si_ids.size());
    this->si_ids.erase(this->si_ids.cbegin(),
                       this->si_ids.cbegin_at(to_file_line(count)));
    this->si_verified -= std::min(this->si_verified, count);
}

bool
logfile::msg_has_level(size_t line) const
{
    const auto* format = this->lf_format.get();
    if (format == nullptr) {
        return true;
    }
    return format->has_level_for_line(this->lf_pattern_locks, line);
}

bool
logfile::may_lack_levels() const
{
    const auto* format = this->lf_format.get();
    if (format == nullptr || format->lf_has_level) {
        return false;
    }
    return std::any_of(this->lf_pattern_locks.pl_lines.begin(),
                       this->lf_pattern_locks.pl_lines.end(),
                       [format](const auto& pfl) {
                           return !format->pattern_has_level(pfl.pfl_pat_index);
                       });
}

bool
logfile::apply_stmt_level(size_t line, log_level_t stmt_level)
{
    const auto* format = this->lf_format.get();
    if (format == nullptr || line >= this->lf_index.size()
        || this->msg_has_level(line))
    {
        return false;
    }

    auto& ll = this->lf_index[line];
    // Only a message's level comes from the format, an invalid line stays
    // invalid.
    if (!ll.is_message() || ll.get_msg_level() == LEVEL_INVALID) {
        return false;
    }

    const auto new_level
        = stmt_level == LEVEL_UNKNOWN ? format->lf_default_level : stmt_level;
    const auto old_level = ll.get_msg_level();
    if (old_level == new_level) {
        return false;
    }
    this->lf_level_stats.update_msg_count(old_level, -1);
    this->lf_level_stats.update_msg_count(new_level);
    ll.set_level(new_level);
    for (auto next = line + 1;
         next < this->lf_index.size() && this->lf_index[next].is_continued();
         next++)
    {
        this->lf_index[next].set_level(new_level);
    }
    return true;
}

std::vector<logfile::stmt_ids::frame_line>::const_iterator
logfile::stmt_ids::first_frame_line(file_line line) const
{
    return std::lower_bound(
        this->si_frame_lines.begin(),
        this->si_frame_lines.end(),
        line,
        [](const frame_line& fl, file_line l) { return fl.fl_line < l; });
}

logfile::stmt_ids::frame_ids_offset
logfile::stmt_ids::run_start(std::vector<frame_line>::const_iterator iter) const
{
    return iter == this->si_frame_lines.begin() ? frame_ids_offset(0)
                                                : std::prev(iter)->fl_end;
}

void
logfile::line_id_runs::truncate(size_t size)
{
    while (!this->ir_runs.empty() && this->ir_runs.back().r_start >= size) {
        this->ir_runs.pop_back();
    }
    this->ir_end = std::min(this->ir_end, static_cast<uint32_t>(size));
}

uint32_t
logfile::line_id_runs::id_for(const std::optional<string_key>& key)
{
    if (!key) {
        return 1;
    }

    // Consecutive lines mostly have the value of the last run.
    if (!this->ir_runs.empty() && this->ir_runs.back().r_id > 1) {
        const auto last
            = this->ir_values[this->ir_runs.back().r_id - 1].to_frag();
        const auto sf = key->to_frag();
        if (last.data() == sf.data() && last.length() == sf.length()) {
            return this->ir_runs.back().r_id;
        }
    }

    auto iter = this->ir_ids.find(key.value());
    if (iter != this->ir_ids.end()) {
        return iter->second;
    }
    this->ir_values.emplace_back(key.value());
    auto id = static_cast<uint32_t>(this->ir_values.size());
    this->ir_ids.emplace(key.value(), id);
    return id;
}

void
logfile::line_id_runs::push_run(uint32_t start, uint32_t id)
{
    if (!this->ir_runs.empty() && this->ir_runs.back().r_id == id) {
        return;
    }
    this->ir_runs.push_back({start, id});
}

void
logfile::line_id_runs::record(size_t from, size_t to, uint32_t id)
{
    if (this->ir_end < from) {
        this->push_run(this->ir_end, 0);
    }
    this->push_run(static_cast<uint32_t>(from), id);
    this->ir_end = static_cast<uint32_t>(to);
}

void
logfile::line_id_runs::continue_to(size_t from, size_t to)
{
    if (this->ir_end == from) {
        this->ir_end = static_cast<uint32_t>(to);
    } else {
        this->record(from, to, 0);
    }
}

const string_key*
logfile::line_id_runs::get(size_t line) const
{
    if (line >= this->ir_end || this->ir_runs.empty()) {
        return nullptr;
    }

    const auto in_run = [this, line](size_t index) {
        return this->ir_runs[index].r_start <= line
            && (index + 1 == this->ir_runs.size()
                || line < this->ir_runs[index + 1].r_start);
    };
    auto index = this->ir_hint;
    if (index >= this->ir_runs.size() || !in_run(index)) {
        // Scans go in line order, so the run is usually next to the last.
        if (index + 1 < this->ir_runs.size() && in_run(index + 1)) {
            index += 1;
        } else if (index > 0 && index - 1 < this->ir_runs.size()
                   && in_run(index - 1))
        {
            index -= 1;
        } else {
            auto iter = std::upper_bound(
                this->ir_runs.begin(),
                this->ir_runs.end(),
                line,
                [](size_t l, const run& r) { return l < r.r_start; });
            index = std::distance(this->ir_runs.begin(), iter) - 1;
        }
        this->ir_hint = index;
    }

    const auto id = this->ir_runs[index].r_id;
    if (id == 0) {
        return nullptr;
    }
    return &this->ir_values[id - 1];
}

void
logfile::reset_internal_state_for_reindex()
{
    log_debug("resetting internal state for reindex");
    this->lf_index.clear();
    this->lf_line_number_memo = {};
    this->lf_stmt_ids.clear();
    this->lf_line_ids.clear();
    this->reset_time_order();
    this->lf_index_base = 0;
    this->lf_input_lines = 0;
    this->lf_index_size = 0;
    this->lf_level_stats = {};
    this->lf_last_line_info = {};
    this->lf_longest_line = 0;
    this->lf_sort_needed = true;
    this->lf_out_of_time_order_count = 0;
    this->lf_pattern_locks.pl_lines.clear();
    this->lf_value_stats.clear();
    this->lf_metrics.clear();
    this->reset_metric_cache();
    this->lf_opids.writeAccess()->clear();
    this->lf_thread_ids.writeAccess()->clear();
    this->lf_time_rollover_info = {};
    this->lf_allocator.reset();
    this->lf_content_time_range.invalidate();
    if (this->lf_logline_observer) {
        this->lf_logline_observer->logline_clear(*this);
    }
    this->lf_anchor_time = mapbox::util::no_init{};
}

size_t
logfile::discard_index_before(size_t index)
{
    require(this->lf_options.loo_streaming);

    this->lf_line_number_memo = {};

    if (this->lf_index.size() <= RETRY_MATCH_SIZE) {
        return 0;
    }

    // The next rebuild_index() rolls back the last message and re-reads the
    // line before it, so neither can go.
    auto last_msg = this->lf_index.size() - 1;
    while (last_msg > 0
           && (this->lf_index[last_msg].is_continued()
               || this->lf_index[last_msg].is_sub_line()))
    {
        last_msg -= 1;
    }
    if (last_msg > 0) {
        last_msg -= 1;
    }

    const auto count
        = std::min({index, last_msg, this->lf_index.size() - RETRY_MATCH_SIZE});
    if (count == 0) {
        return 0;
    }

    this->lf_index.erase(this->lf_index.begin(),
                         this->lf_index.begin() + count);
    this->lf_stmt_ids.discard_front(count);
    this->lf_metrics.discard_front_lines();
    // The cache cannot drop rows from its front, so keeping it would let it
    // grow for the life of a file whose index is kept small.
    this->reset_metric_cache();
    this->lf_metric_cache.disable();
    // Its pairs point into the arena, which is reset below.
    this->lf_line_ids.clear();
    this->reset_time_order();
    this->lf_index_base += count;

    // Everything below refers to lines by their position in the index or
    // points into the arena, so it is reset the same way a reindex does.
    this->lf_opids.writeAccess()->clear();
    this->lf_thread_ids.writeAccess()->clear();
    this->lf_invalidated_opids.clear();
    this->lf_allocator.reset();
    this->lf_invalid_lines = {};
    if (!this->lf_pattern_locks.pl_lines.empty()) {
        auto last_lock = this->lf_pattern_locks.pl_lines.back();
        last_lock.pfl_line = 0;
        this->lf_pattern_locks.pl_lines.clear();
        this->lf_pattern_locks.pl_lines.emplace_back(last_lock);
    }

    return count;
}

logfile::map_entry_result
logfile::find_content_map_entry(file_off_t offset, map_read_requirement req)
{
    static constexpr auto LOOKBACK_SIZE = 32 * 1024;
    static constexpr auto MAX_LOOKBACK_SIZE = 4 * 1024 * 1024;

    auto lookback_size = this->lf_line_buffer.is_compressed()
        ? LOOKBACK_SIZE * 4
        : LOOKBACK_SIZE;

    if (offset < lookback_size) {
        return map_entry_not_found{};
    }
    auto end_range = file_range{
        offset - lookback_size,
        lookback_size,
    };

    auto full_size = this->get_content_size();
    file_size_t lower_offset = 0;
    file_size_t upper_offset = full_size;
    auto looping = true;
    std::optional<content_map_entry> best_lower_bound;
    do {
        std::optional<content_map_entry> lower_retval;
        std::optional<content_map_entry> time_found;
        log_debug(
            "    peeking range (off=%lld; size=%lld;  lower=%lld; upper=%lld)",
            end_range.fr_offset,
            end_range.fr_size,
            lower_offset,
            upper_offset);
        auto peek_res = this->lf_line_buffer.peek_range(end_range);
        if (!peek_res.isOk()) {
            log_error("    peek failed -- %s", peek_res.unwrapErr().c_str());
            return map_entry_not_found{};
        }
        auto peek_buf = peek_res.unwrap();
        auto peek_sf = to_string_fragment(peek_buf);

        if (req.is<map_read_upper_bound>()) {
            if (!peek_sf.endswith("\n")) {
                log_warning("    peek returned partial line");
                this->lf_file_size_at_map_time = full_size;
                return map_entry_not_found{};
            }
            peek_sf.pop_back();
        } else if (end_range.next_offset() < full_size) {
            // The peek can stop in the middle of a line and what is left of it
            // can still scan as a message with a cut-off timestamp, so only
            // whole lines are looked at.
            const auto last_nl = peek_sf.rfind('\n');
            if (last_nl) {
                peek_sf.sf_end = last_nl.value();
            } else {
                peek_sf = string_fragment{};
            }
        }
        auto found_line = false;
        while (!peek_sf.empty()) {
            auto rsplit_res = peek_sf.rsplit_pair(string_fragment::tag1{'\n'});
            if (!rsplit_res) {
                log_trace("    did not peek enough to find last line (off=%d)",
                          peek_sf.sf_end);
                if (!found_line && req.is<map_read_upper_bound>()) {
                    if (end_range.fr_offset < lookback_size) {
                        return map_entry_not_found{};
                    }
                    end_range.fr_offset -= lookback_size;
                    end_range.fr_size += lookback_size;
                    if (end_range.next_offset() > full_size) {
                        end_range.fr_offset = 0;
                        end_range.fr_size = full_size;
                    } else if (end_range.fr_size > MAX_LOOKBACK_SIZE) {
                        return map_entry_not_found{};
                    }
                }
                break;
            }

            found_line = true;
            auto [leading, last_line] = rsplit_res.value();
            // log_debug("leading %d", leading.length());
            // log_debug("last %.*s", last_line.length(), last_line.data());
            pattern_locks line_locks;
            date_time_scanner line_time_scanner;
            scan_batch_context sbc_tmp{
                this->lf_allocator,
                line_locks,
                line_time_scanner,
            };
            // The scratch scanner starts blank, so hand it the file's base
            // time.  Formats whose timestamps leave out the date need it to
            // land in the right year, and the line time computed here is what
            // the bound search below compares against.
            this->set_base_time_for(sbc_tmp, line_info{});
            shared_buffer tmp_sb;
            shared_buffer_ref tmp_sbr;
            tmp_sbr.share(tmp_sb, last_line.data(), last_line.length());
            auto end_lines_fr = file_range{
                end_range.fr_offset + last_line.sf_begin,
                last_line.length(),
            };
            auto utf8_res = is_utf8(last_line, '\n');
            end_lines_fr.fr_metadata.m_has_ansi = utf8_res.usr_has_ansi;
            end_lines_fr.fr_metadata.m_valid_utf = utf8_res.is_valid();
            auto end_li = line_info{
                end_lines_fr,
            };
            end_li.li_utf8_scan_result = utf8_res;
            std::vector<logline> tmp_index;
            tmp_index.emplace_back(
                end_li.li_file_range.fr_offset, 0us, LEVEL_UNKNOWN);
            auto scan_res = this->lf_format->scan(
                *this, tmp_index, end_li, tmp_sbr, sbc_tmp);
            if (scan_res.is<log_format::scan_match>() && !tmp_index.empty()) {
                auto line_time = tmp_index.back().get_time<>();

                if (req.is<map_read_lower_bound>()) {
                    auto lb = req.get<map_read_lower_bound>();
                    if (line_time >= lb.mrlb_time) {
                        log_debug("  got lower retval! %s",
                                  lnav::to_rfc3339_string(line_time).c_str());
                        lower_retval = content_map_entry{
                            end_lines_fr,
                            line_time,
                        };
                        if (!best_lower_bound
                            || line_time < best_lower_bound->cme_time)
                        {
                            best_lower_bound = lower_retval;
                        }
                    } else if (lower_retval) {
                        return map_entry_found{lower_retval.value()};
                    } else {
                        // need to move forward
                        time_found = content_map_entry{
                            end_lines_fr,
                            line_time,
                        };
                        peek_sf = string_fragment{};
                        continue;
                    }
                } else {
                    return map_entry_found{content_map_entry{
                        end_lines_fr,
                        line_time,
                    }};
                }
            }
            // log_trace("%s: no match for line, going back",
            // this->lf_filename_as_string.c_str());
            peek_sf = leading;
        }

        log_trace("    no messages found in peek, going back further");
        if (time_found && best_lower_bound
            && end_range.next_offset() >= upper_offset)
        {
            log_info("    lower bound lies in upper half");
            return map_entry_found{best_lower_bound.value()};
        }
        req.match(
            [&](map_read_upper_bound& m) {
                if (end_range.fr_offset < end_range.fr_size
                    || (full_size - end_range.fr_offset) >= MAX_LOOKBACK_SIZE)
                {
                    looping = false;
                } else {
                    // look further back
                    end_range.fr_offset = end_range.fr_offset + peek_sf.sf_end
                        + 1 - end_range.fr_size;
                }
            },
            [&](map_read_lower_bound& m) {
                if (lower_retval) {
                    upper_offset = lower_retval.value().cme_range.fr_offset;
                    log_debug("    first half %lld %s",
                              (upper_offset - lower_offset) / 2,
                              lnav::to_rfc3339_string(lower_retval->cme_time)
                                  .c_str());
                    auto amount = (upper_offset - lower_offset) / 2;
                    end_range.fr_offset = lower_offset + amount;
                    if (end_range.next_offset() > upper_offset) {
                        log_debug("    adjusting end offset");
                        if (end_range.fr_size < upper_offset) {
                            end_range.fr_offset
                                = upper_offset - end_range.fr_size;
                        } else {
                            end_range.fr_offset = 0;
                            end_range.fr_size = upper_offset;
                        }
                    }
                } else if (time_found) {
                    log_debug(
                        "    second half (%lld %lld) %s",
                        end_range.fr_offset,
                        upper_offset,
                        lnav::to_rfc3339_string(time_found.value().cme_time)
                            .c_str());
                    lower_offset = time_found->cme_range.next_offset();
                    end_range.fr_offset
                        = lower_offset + (upper_offset - lower_offset) / 2;
                } else if (end_range.next_offset() <= full_size) {
                    log_debug("    no time found (%lld %lld)",
                              end_range.fr_offset,
                              upper_offset);
                    if (end_range.next_offset() == upper_offset) {
                        upper_offset = end_range.fr_offset;
                    }
                    end_range.fr_offset = upper_offset - end_range.fr_size;
                } else {
                    looping = false;
                }
                if (end_range.next_offset() > full_size) {
                    end_range.fr_offset = full_size - end_range.fr_size;
                }
            });
    } while (looping);

    return map_entry_not_found{};
}

logfile::index_change
logfile::build_content_map()
{
    static auto op = lnav_operation{"build_content_map"};

    auto op_guard = lnav_opid_guard::internal(op);

    log_info("%s: trying to build content map",
             this->lf_filename_as_string.c_str());
    if (this->lf_line_buffer.is_compressed()) {
        auto skip_size = file_off_t{512 * 1024};
        auto read_size = file_ssize_t{64 * 1024};
        pattern_locks line_locks;
        date_time_scanner line_time_scanner;
        scan_batch_context sbc_tmp{
            this->lf_allocator,
            line_locks,
            line_time_scanner,
        };
        // @see find_content_map_entry() -- the scratch scanner needs the
        // file's base time for the date-less formats.
        this->set_base_time_for(sbc_tmp, line_info{});

        auto peek_range = file_range{
            0,
            read_size,
        };
        log_info("  file is compressed, doing scan");
        while (true) {
            auto last_peek = peek_range;
            peek_range.fr_offset += skip_size;
            log_debug("    content map peek %lld:%lld",
                      peek_range.fr_offset,
                      peek_range.fr_size);
            auto peek_res = this->lf_line_buffer.peek_range(
                peek_range,
                {
                    line_buffer::peek_options::allow_short_read,
                });
            if (peek_res.isErr()) {
                log_error("    content map peek failed -- %s",
                          peek_res.unwrapErr().c_str());
                break;
            }

            auto buf = peek_res.unwrap();
            if (buf.empty()) {
                if (this->lf_line_buffer.get_file_size() == -1) {
                    log_info("    skipped past end, reversing");
                    skip_size = peek_range.fr_size;
                    peek_range = last_peek;
                    continue;
                }
                log_info("    reached end of file %lld",
                         this->lf_line_buffer.get_file_size());
                break;
            }
            auto buf_sf = to_string_fragment(buf);
            auto split_res = buf_sf.split_pair(string_fragment::tag1{'\n'});
            if (!split_res) {
                log_warning("  cannot find start of line at %lld",
                            peek_range.fr_offset);
                continue;
            }

            auto [_junk, line_start_sf] = split_res.value();
            while (!line_start_sf.empty()) {
                auto utf8_res = is_utf8(line_start_sf, '\n');
                if (!utf8_res.usr_remaining) {
                    log_warning("    cannot find end of line at %lld",
                                peek_range.fr_offset + line_start_sf.sf_begin);
                    break;
                }
                auto line_len = utf8_res.remaining_ptr() - line_start_sf.data();
                shared_buffer tmp_sb;
                shared_buffer_ref tmp_sbr;

                tmp_sbr.share(tmp_sb, line_start_sf.data(), line_len);

                auto map_line_fr = file_range{
                    peek_range.fr_offset + line_start_sf.sf_begin,
                    line_len,
                };
                map_line_fr.fr_metadata.m_has_ansi = utf8_res.usr_has_ansi;
                map_line_fr.fr_metadata.m_valid_utf = utf8_res.is_valid();
                auto map_li = line_info{map_line_fr};
                map_li.li_utf8_scan_result = utf8_res;
                std::vector<logline> tmp_index;
                tmp_index.emplace_back(
                    map_li.li_file_range.fr_offset, 0us, LEVEL_UNKNOWN);
                auto scan_res = this->lf_format->scan(
                    *this, tmp_index, map_li, tmp_sbr, sbc_tmp);
                if (scan_res.is<log_format::scan_match>()) {
                    auto line_time = tmp_index.front().get_time<>();
                    this->lf_content_map.emplace_back(content_map_entry{
                        map_line_fr,
                        line_time,
                    });
                    log_info("  adding content map entry %lld - %s",
                             map_line_fr.fr_offset,
                             lnav::to_rfc3339_string(line_time).c_str());
                    if (skip_size < 1024 * 1024 * 1024) {
                        skip_size *= 2;
                    }
                    break;
                }
                line_start_sf = utf8_res.usr_remaining.value();
            }
        }
    }

    auto retval = index_change::none;
    auto full_size = this->get_content_size();

    this->lf_lower_bound_entry = std::nullopt;
    this->lf_upper_bound_entry = std::nullopt;

    log_info("  finding content layout (full_size=%lld)", full_size);
    if (this->lf_options.loo_time_range.has_lower_bound()
        && this->lf_options.loo_time_range.tr_begin
            > this->lf_index.front().get_time<>()
        && this->lf_options.loo_time_range.tr_begin
            <= this->lf_index.back().get_time<>())
    {
        auto ll
            = this->find_from_time(this->lf_options.loo_time_range.tr_begin);
        auto first_line_offset = ll->get_offset();
        this->lf_lower_bound_entry = content_map_entry{
            file_range{first_line_offset, full_size - first_line_offset},
            ll->get_time<>(),
        };
        log_info("  lower bound is within current index, erasing %ld lines",
                 std::distance(this->lf_index.cbegin(), ll));
        this->lf_index_size = first_line_offset;
        this->lf_index.clear();
        this->lf_stmt_ids.clear();
        this->lf_line_ids.clear();
        // Its changes are by line, and the lines are about to be re-read.
        this->lf_metrics.clear();
        this->reset_metric_cache();
        retval = index_change::reorder;
    }

    if (this->lf_index_size == full_size) {
        log_trace("  file has already been scanned, no need to peek");
        const auto& last_line = this->lf_index.back();
        auto last_line_offset = last_line.get_offset();
        this->lf_upper_bound_entry = content_map_entry{
            file_range{last_line_offset, full_size - last_line_offset},
            last_line.get_time<>(),
        };
        if (this->lf_options.loo_time_range.has_lower_bound()
            && this->lf_options.loo_time_range.tr_begin
                > this->lf_index.back().get_time<>())
        {
            log_info("  lower bound is past content");
            this->lf_index.clear();
            this->lf_stmt_ids.clear();
            this->lf_line_ids.clear();
            this->lf_metrics.clear();
            this->reset_metric_cache();
            retval = index_change::reorder;
        }
        this->lf_file_size_at_map_time = full_size;
        return retval;
    }

    auto end_entry_opt
        = this->find_content_map_entry(full_size, map_read_upper_bound{});
    if (!end_entry_opt.is<map_entry_found>()) {
        log_warning(
            "  skipping content map since the last message could not be "
            "found");
        return retval;
    }

    auto end_entry = end_entry_opt.get<map_entry_found>().mef_entry;
    log_info("  found content end: %llu %s",
             end_entry.cme_range.fr_offset,
             lnav::to_rfc3339_string(to_timeval(end_entry.cme_time)).c_str());
    this->lf_upper_bound_entry = end_entry;
    this->lf_file_size_at_map_time = full_size;

    if (this->lf_options.loo_time_range.has_lower_bound()) {
        if (this->lf_options.loo_time_range.tr_begin > end_entry.cme_time) {
            retval = index_change::reorder;
        } else if (this->lf_index.empty()
                   || this->lf_options.loo_time_range.tr_begin
                       > this->lf_index.back().get_time<>())
        {
            auto offset = full_size / 2;
            log_debug("  searching for lower bound %lld",
                      this->lf_options.loo_time_range.tr_begin.count());
            auto low_entry_opt = this->find_content_map_entry(
                offset,
                map_read_lower_bound{
                    this->lf_options.loo_time_range.tr_begin,
                });
            if (low_entry_opt.is<map_entry_found>()) {
                auto low_entry = low_entry_opt.get<map_entry_found>().mef_entry;
                log_info("  found content start: %llu %s",
                         low_entry.cme_range.fr_offset,
                         lnav::to_rfc3339_string(to_timeval(low_entry.cme_time))
                             .c_str());
                this->lf_lower_bound_entry = low_entry;
                this->lf_index_size = low_entry.cme_range.fr_offset;

                retval = index_change::reorder;
            }
        }
    }

    if (retval == index_change::reorder) {
        {
            auto los = this->lf_opids.writeAccess();

            los->los_opid_ranges.clear();
            los->los_skewed.clear();
            los->los_sub_in_use.clear();
        }
        {
            auto tids = this->lf_thread_ids.writeAccess();
            tids->ltis_tid_ranges.clear();
            tids->ltis_skewed.clear();
        }
        this->lf_pattern_locks.pl_lines.clear();
        this->lf_value_stats.clear();
        this->lf_metrics.clear();
        this->reset_metric_cache();
        this->lf_index.clear();
        this->lf_stmt_ids.clear();
        this->lf_line_ids.clear();
        this->reset_time_order();
        this->lf_upper_bound_size = std::nullopt;
    }

    return retval;
}

bool
logfile::in_range() const
{
    if (this->lf_format == nullptr) {
        return true;
    }

    return !this->lf_index.empty() || this->lf_lower_bound_entry.has_value();
}

bool
logfile::exists() const
{
    if (!this->lf_actual_path) {
        return true;
    }

    if (this->lf_options.loo_source == logfile_name_source::ARCHIVE) {
        return true;
    }

    auto stat_res = lnav::filesystem::stat_file(this->lf_actual_path.value());
    if (stat_res.isErr()) {
        log_error("%s: stat failed -- %s",
                  this->lf_actual_path.value().c_str(),
                  stat_res.unwrapErr().c_str());
        return false;
    }

    auto st = stat_res.unwrap();
    return this->lf_stat.st_dev == st.st_dev
        && this->lf_stat.st_ino == st.st_ino;
}

void
logfile::reset_time_order()
{
    this->lf_time_order.clear();
    this->lf_time_order_size = 0;
}

void
logfile::truncate_time_order(size_t line_count)
{
    if (line_count >= this->lf_time_order_size) {
        return;
    }

    this->lf_time_order.erase(std::remove_if(this->lf_time_order.begin(),
                                             this->lf_time_order.end(),
                                             [line_count](auto index) {
                                                 return index >= line_count;
                                             }),
                              this->lf_time_order.end());
    this->lf_time_order_size = line_count;
}

void
logfile::update_time_order(bool recheck)
{
    if (this->lf_format == nullptr) {
        return;
    }

    if (recheck) {
        // Lines that were already covered may have new times.
        this->reset_time_order();
    }

    const auto line_count = this->lf_index.size();
    this->truncate_time_order(line_count);

    if (!recheck && this->lf_format->lf_time_ordered
        && this->lf_time_order.empty())
    {
        // process_prefix() rewrites an out-of-order time to the time of the
        // line before it, so new lines cannot break the order.
        this->lf_time_order_size = line_count;
        return;
    }

    const auto old_size = this->lf_time_order_size;
    if (old_size == line_count) {
        return;
    }
    this->lf_time_order_size = line_count;

    if (this->lf_time_order.empty()) {
        auto in_order = true;
        for (auto index = std::max(old_size, size_t{1}); index < line_count;
             index++)
        {
            if (this->lf_index[index] < this->lf_index[index - 1]) {
                in_order = false;
                break;
            }
        }
        if (in_order) {
            return;
        }
        this->lf_time_order.resize(old_size);
        std::iota(this->lf_time_order.begin(), this->lf_time_order.end(), 0);
    }

    // A message's rendered lines share its time and offset, so ties are
    // broken by position to keep them in order.
    const auto cmp = [this](uint32_t lhs, uint32_t rhs) {
        const auto& ll_lhs = this->lf_index[lhs];
        const auto& ll_rhs = this->lf_index[rhs];
        if (ll_lhs < ll_rhs) {
            return true;
        }
        if (ll_rhs < ll_lhs) {
            return false;
        }
        return lhs < rhs;
    };
    const auto mid_off = this->lf_time_order.size();
    this->lf_time_order.resize(line_count);
    auto mid = this->lf_time_order.begin() + mid_off;
    std::iota(mid, this->lf_time_order.end(), old_size);
    std::sort(mid, this->lf_time_order.end(), cmp);
    if (mid != this->lf_time_order.begin() && cmp(*mid, *std::prev(mid))) {
        std::inplace_merge(
            this->lf_time_order.begin(), mid, this->lf_time_order.end(), cmp);
    }
}

const logline&
logfile::earliest_line_from(size_t line) const
{
    if (this->lf_time_order.empty()) {
        return this->lf_index[line];
    }

    return *std::min_element(this->lf_index.begin() + line,
                             this->lf_index.end());
}

size_t
logfile::time_order_lower_bound(std::chrono::microseconds us) const
{
    if (this->lf_time_order.empty()) {
        return std::distance(this->lf_index.begin(), this->find_from_time(us));
    }

    const auto iter = std::lower_bound(
        this->lf_time_order.begin(),
        this->lf_time_order.end(),
        us,
        [this](uint32_t index, std::chrono::microseconds rhs) {
            return this->lf_index[index] < rhs;
        });
    return std::distance(this->lf_time_order.begin(), iter);
}

auto
logfile::reset_state() -> void
{
    this->clear_time_offset();
    this->lf_indexing = this->lf_options.loo_is_visible;
}

size_t
lnav::logfile_indexing_width(size_t file_count)
{
    static const auto PREWARMED = []() {
        // The scan path reaches these through function-local statics.  The
        // magic-static guard makes the initialization itself safe, but
        // building an injected singleton for the first time from several
        // workers at once is not something to rely on, so build them here,
        // where the UI thread is still the only one running.
        injector::get<const date_time_scanner_ns::config&>();
        injector::get<lnav::safe_file_options_hier&>();
        injector::get<const lnav::logfile::config&>();
        return true;
    }();
    (void) PREWARMED;

    const auto configured
        = injector::get<const lnav::logfile::config&>().lc_indexing_threads;

    if (configured == 1 || file_count <= 1) {
        return 1;
    }
    if (configured == 0) {
        return lnav::default_worker_count(file_count);
    }

    return std::min(static_cast<size_t>(configured), file_count);
}

/** The logfile_enable_caches() calls whose workers are running. */
static std::atomic<int> CACHES_IN_FLIGHT{0};

bool
lnav::logfile_caches_in_flight()
{
    return CACHES_IN_FLIGHT.load() > 0;
}

bool
lnav::logfile_enable_caches(
    const std::vector<::logfile*>& files,
    const std::function<progress_result_t(file_off_t, file_off_t)>& on_progress)
{
    std::vector<::logfile*> work;
    auto total = file_off_t{0};
    for (auto* lf : files) {
        if (lf == nullptr || !lf->needs_cache()) {
            continue;
        }
        work.emplace_back(lf);
        total += lf->get_stat().st_size;
    }

    if (work.empty()) {
        return true;
    }

    // Written by the workers, read by the tick on this thread.  A file that
    // cannot report a position (bzip2) only counts once it is finished.
    std::vector<std::atomic<file_off_t>> done(work.size());
    std::atomic<bool> determinate{false};
    std::atomic<bool> interrupted{false};
    const auto width = logfile_indexing_width(work.size());
    auto curr_opid = lnav_current_opid();

    // Counted rather than set, and undone by a guard, so a nested or failed
    // pass doesn't leave it wrong.
    struct in_flight_guard {
        in_flight_guard() { CACHES_IN_FLIGHT.fetch_add(1); }
        ~in_flight_guard() { CACHES_IN_FLIGHT.fetch_sub(1); }
    } in_flight;

    parallel_for_each(
        work.size(),
        width,
        [&](size_t index) {
            auto op = lnav_opid_guard::resume(curr_opid);
            auto* lf = work[index];

            if (interrupted.load()) {
                return;
            }
            lf->enable_cache([&](file_off_t off, file_off_t file_total) {
                if (file_total > 0) {
                    done[index].store(off, std::memory_order_relaxed);
                    determinate.store(true, std::memory_order_relaxed);
                }
                return interrupted.load(std::memory_order_relaxed)
                    ? progress_result_t::interrupt
                    : progress_result_t::ok;
            });
            if (!interrupted.load()) {
                done[index].store(lf->get_stat().st_size);
            }
        },
        on_progress ? std::function<void()>([&]() {
            if (interrupted.load()) {
                return;
            }

            auto curr = file_off_t{0};
            for (const auto& d : done) {
                curr += d.load(std::memory_order_relaxed);
            }
            auto res = curr == 0 && !determinate.load()
                ? on_progress(0, 0)
                : on_progress(std::min(curr, total), total);
            if (res == progress_result_t::interrupt) {
                interrupted.store(true);
            }
        })
                    : std::function<void()>{},
        100ms);

    return !interrupted.load();
}

void
logfile::set_base_time_for(scan_batch_context& sbc, const line_info& li)
{
    // The piper line timestamp has already been shifted to local time by the
    // line_buffer, so convert it back to UTC to match the other sources.
    time_t file_time = li.li_timestamp.tv_sec != 0
        ? lnav::to_sys_time(
              date::local_seconds{std::chrono::seconds{li.li_timestamp.tv_sec}})
              .time_since_epoch()
              .count()
        : this->lf_line_buffer.get_file_time();
    auto anchor = anchor_time_t{embedded_file_time{}};

    if (file_time == 0) {
        file_time = this->lf_stat.st_mtime;
        anchor = file_mtime{};
    }

    auto file_time_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::seconds{file_time});

    if (!this->lf_anchor_time.is<file_line>()
        && (!this->lf_cached_base_time
            || this->lf_cached_base_time.value() != file_time_us))
    {
        tm new_base_tm;
        this->lf_cached_base_time = file_time_us;
        localtime_r(&file_time, &new_base_tm);
        this->lf_cached_base_tm = new_base_tm;
        this->lf_anchor_time = anchor;
    }
    // Stash it for seed_for(), which re-applies it after copying
    // a format's settings, and set it on the scanner directly for the case
    // where the format is already settled and so is not reseeded.
    sbc.sbc_base_time = this->lf_cached_base_time.value();
    sbc.sbc_base_tm = this->lf_cached_base_tm.value();
    sbc.sbc_time_scanner.set_base_time(this->lf_cached_base_time.value(),
                                       this->lf_cached_base_tm.value());
}

time_range
logfile::get_content_time_range() const
{
    if (this->lf_format == nullptr) {
        return {
            std::chrono::seconds{this->lf_stat.st_ctime},
            std::chrono::seconds{this->lf_stat.st_mtime},
        };
    }

    auto retval = this->lf_content_time_range;
    if (retval.tr_begin <= retval.tr_end) {
        retval.tr_begin += this->get_time_offset_us();
        retval.tr_end += this->get_time_offset_us();
    }
    return retval;
}

std::optional<metric_table::time_range>
logfile::metric_times(intern_string_t name) const
{
    auto retval = this->lf_metrics.time_range_for(name);
    if (retval) {
        retval->tr_first += this->get_time_offset_us();
        retval->tr_last += this->get_time_offset_us();
    }
    return retval;
}

void
logfile::roll_over_times(const scan_batch_context& sbc, size_t first)
{
    for (auto lpc = first; lpc < sbc.sbc_time_rollovers.size(); lpc++) {
        const auto& rollover = sbc.sbc_time_rollovers[lpc];

        this->lf_opids.writeAccess()->roll_over_times(rollover,
                                                      sbc.sbc_time_offset);
        this->lf_thread_ids.writeAccess()->roll_over_times(rollover,
                                                           sbc.sbc_time_offset);
        this->lf_content_time_range.apply(
            [&rollover](auto us) { return rollover.apply(us); });
        ID_EDITS += 1;
    }
}

bool
logfile::process_prefix(shared_buffer_ref& sbr,
                        const line_info& li,
                        scan_batch_context& sbc,
                        logfile::rebuild_result_t& rresult)
{
    static auto max_unrecognized_lines
        = injector::get<const lnav::logfile::config&>()
              .lc_max_unrecognized_lines;

    log_format::scan_result_t found = log_format::scan_no_match{};
    size_t prescan_size = this->lf_index.size();
    auto prescan_time = std::chrono::microseconds{0};
    bool retval = false;
    // Lines from here on are about to be scanned (again); only the scan below
    // can record them.
    this->lf_line_ids.truncate(prescan_size);
    // Only the locked-on format's scan records the line's thread and opid; the
    // candidates tried while detecting the format don't.
    auto record_line_ids = false;
    // The line is scanned with the times in the file and adjusted afterward,
    // so that the scan can compare them.
    const auto time_offset = sbc.sbc_time_offset;
    const auto prescan_rollovers = sbc.sbc_time_rollovers.size();

    {
        log_level_t last_level = LEVEL_UNKNOWN;
        auto last_time = this->lf_index_time;

        if (this->lf_format == nullptr && li.li_timestamp.tv_sec != 0) {
            last_time = to_us(li.li_timestamp);
            last_level = li.li_level;
        } else {
            for (auto riter = this->lf_index.rbegin();
                 riter != this->lf_index.rend();
                 ++riter)
            {
                if (riter->is_ignored()
                    || riter->get_msg_level() == LEVEL_INVALID)
                {
                    continue;
                }

                /*
                 * Assume this line is part of the previous one(s) and copy the
                 * metadata over.
                 */
                last_time = riter->get_time<>() - time_offset;
                last_level = riter->get_msg_level();
                break;
            }
        }
        this->lf_index.emplace_back(
            li.li_file_range.fr_offset, last_time, last_level);
        auto& new_line = this->lf_index.back();
        new_line.set_valid_utf(li.li_utf8_scan_result.is_valid());
        new_line.set_has_ansi(li.li_utf8_scan_result.usr_has_ansi);
    }
    auto base_ll = this->lf_index.back().clone();

    if (this->lf_options.loo_detect_format
        && (this->lf_format == nullptr
            || this->lf_index_base + this->lf_index.size() < RETRY_MATCH_SIZE))
    {
        const auto& root_formats = log_format::get_root_formats();
        std::optional<std::pair<log_format*, log_format::scan_match>>
            best_match;
        // What the best candidate so far discovered about the file.  Held
        // here rather than left in sbc_tmp because the loop keeps going and
        // later candidates would scribble over it.
        std::unique_ptr<format_scan_state> best_format_state;
        std::optional<uint32_t> best_timestamp_flags;
        // The thread id and opid that best_match's scan settled on, for
        // lf_line_ids, when the format filled them in.
        struct scanned_ids {
            std::optional<string_key> si_tid;
            std::optional<string_key> si_opid;
        };
        std::optional<scanned_ids> best_line_ids;
        const auto ids_from = [](const scan_batch_context& ctx) {
            return ctx.sbc_line_ids_set
                ? std::make_optional(
                      scanned_ids{ctx.sbc_line_tid, ctx.sbc_line_opid})
                : std::nullopt;
        };
        size_t scan_count = 0;
        size_t pruned_count = 0;

        if (prescan_size > 0) {
            prescan_time = this->lf_index[prescan_size - 1].get_time();
        }
        if (this->lf_format != nullptr) {
            best_match
                = std::make_pair(this->lf_format.get(), this->lf_format_match);
        }

        /*
         * Try each scanner until we get a match.  Fortunately, the formats
         * tend to be sufficiently different that there are few ambiguities...
         */
        log_trace("logfile[%s]: scanning line %zu (offset: %lld; size: %lld)",
                  this->lf_filename_as_string.c_str(),
                  this->lf_index.size(),
                  li.li_file_range.fr_offset,
                  li.li_file_range.fr_size);
        auto starting_index_size = this->lf_index.size();
        size_t prev_index_size = this->lf_index.size();
        pattern_locks line_locks;
        date_time_scanner line_time_scanner;
        scan_batch_context sbc_tmp{
            this->lf_allocator,
            line_locks,
            line_time_scanner,
        };
        sbc_tmp.sbc_time_offset = time_offset;
        sbc_tmp.sbc_value_stats.reserve(64);
        // The metric samples of the scan that gave the line its final form.
        // Every candidate's samples are taken back out of its context, so
        // the other candidates' do not end up in the cache.
        const auto samples_mark = sbc.sbc_metric_samples.size();
        std::vector<scanned_metric_sample> best_samples;
        const auto samples_of = [&sbc, samples_mark](
                                    const scan_batch_context& ctx) {
            const auto start = &ctx == &sbc ? samples_mark : size_t{0};
            return std::vector<scanned_metric_sample>(
                ctx.sbc_metric_samples.begin() + start,
                ctx.sbc_metric_samples.end());
        };
        for (const auto& curr : root_formats) {
            if (this->lf_input_lines
                    >= curr->lf_max_unrecognized_lines.value_or(
                        max_unrecognized_lines)
                && (this->lf_format == nullptr
                    || this->lf_format->lf_root_format != curr.get()))
            {
                continue;
            }

            if (this->lf_mismatched_formats.count(curr->get_name()) > 0) {
                continue;
            }

            // A format that works on a different shape of file than the one
            // that matched cannot be the right one.  The index has to be past
            // the point where a format that describes itself with a header
            // would have found it, since the lines before that can be matched
            // by a text format.
            if (this->lf_format != nullptr
                && this->lf_index.size() > FILE_TYPE_PRUNE_SIZE
                && !(this->lf_viable_file_types
                     & log_format::file_type_bit(curr->lf_file_type)))
            {
                pruned_count += 1;
                continue;
            }

            auto match_res = curr->match_name(this->lf_filename_as_string);
            if (match_res.is<log_format::name_mismatched>()) {
                auto nm = match_res.get<log_format::name_mismatched>();
                if (li.li_file_range.fr_offset == 0) {
                    log_debug("(%s) does not match file name: %s",
                              curr->get_name().get(),
                              this->lf_filename_as_string.c_str());
                }
                auto regex_al = attr_line_t(nm.nm_pattern);
                lnav::snippets::regex_highlighter(
                    regex_al, -1, line_range{0, (int) regex_al.length()});
                auto note = attr_line_t("pattern: ")
                                .append(regex_al)
                                .append("\n  ")
                                .append(lnav::roles::quoted_code(
                                    fmt::to_string(this->get_filename())))
                                .append("\n")
                                .append(nm.nm_partial + 2, ' ')
                                .append("^ matched up to here"_snippet_border);
                auto match_um = lnav::console::user_message::info(
                                    attr_line_t()
                                        .append(lnav::roles::identifier(
                                            curr->get_name().to_string()))
                                        .append(" file name pattern required "
                                                "by format does not match"))
                                    .with_note(note)
                                    .move();
                this->lf_format_match_messages.emplace_back(match_um);
                this->lf_mismatched_formats.insert(curr->get_name());
                continue;
            }
            if (this->lf_options.loo_format_name
                && !(curr->get_name()
                     == this->lf_options.loo_format_name.value()))
            {
                if (li.li_file_range.fr_offset == 0) {
                    log_debug("(%s) does not match file format: %s",
                              curr->get_name().get(),
                              this->lf_options.loo_format_name->c_str());
                }
                continue;
            }

            std::vector<logline> prev_subs;
            scan_count += 1;
            curr->clear();
            this->set_base_time_for(sbc_tmp, li);
            log_format::scan_result_t scan_res{mapbox::util::no_init{}};
            while (this->lf_index.back().is_sub_line()) {
                prev_subs.emplace_back(this->lf_index.back().clone());
                this->lf_index.pop_back();
            }
            auto prev_ll = this->lf_index.back().clone();
            this->lf_index.back().replace(base_ll);
            // Which context this candidate scanned with decides whether the
            // batch state below is worth copying back -- the file's own
            // format works directly on sbc, so sbc_tmp still holds whatever
            // the previous candidate left there.
            auto* scanned_with = &sbc;
            if (this->lf_format != nullptr
                && this->lf_format->lf_root_format == curr.get())
            {
                sbc.sbc_line_ids_set = false;
                scan_res = this->lf_format->scan(
                    *this, this->lf_index, li, sbr, sbc);
            } else {
                scanned_with = &sbc_tmp;
                sbc_tmp.sbc_line_ids_set = false;
                sbc_tmp.sbc_pattern_locks.pl_lines.clear();
                sbc_tmp.sbc_value_stats.clear();
                sbc_tmp.sbc_metrics.clear();
                sbc_tmp.sbc_metric_samples.clear();
                sbc_tmp.sbc_opids.los_opid_ranges.clear();
                sbc_tmp.sbc_opids.los_skewed.clear();
                sbc_tmp.sbc_opids.los_sub_in_use.clear();
                sbc_tmp.sbc_tids.clear();
                sbc_tmp.sbc_level_cache = {};
                scan_res = curr->scan(*this, this->lf_index, li, sbr, sbc_tmp);
            }
            // A match is the only evidence that this shape of file is worth
            // scanning for.  Formats that work out their columns from a
            // header are covered by FILE_TYPE_PRUNE_SIZE, since they give up
            // before the index reaches it.
            if (scan_res.is<log_format::scan_match>()) {
                this->lf_viable_file_types
                    |= log_format::file_type_bit(curr->lf_file_type);
            }
            if (!scan_res.is<log_format::scan_match>()) {
                while (this->lf_index.back().is_sub_line()) {
                    this->lf_index.pop_back();
                }
                this->lf_index.back().replace(prev_ll);
                while (!prev_subs.empty()) {
                    this->lf_index.emplace_back(prev_subs.back().clone());
                    prev_subs.pop_back();
                }
            }
            scan_res.match(
                [&](const log_format::scan_match& sm) {
                    if (best_match && this->lf_format != nullptr
                        && this->lf_format->lf_root_format == curr.get()
                        && best_match->first == this->lf_format.get())
                    {
                        log_info(
                            "  scan with format (%s) matched with quality of "
                            "%d.%d and %d strikes",
                            curr->get_name().c_str(),
                            sm.sm_quality,
                            sm.sm_precision,
                            sm.sm_strikes);
                        this->lf_format_match.merge_best(sm);
                        prev_index_size = this->lf_index.size();
                        found = best_match->second;
                        best_line_ids = ids_from(sbc);
                        best_samples = samples_of(sbc);
                        base_ll.set_time(this->lf_index.back().get_time());
                    } else if (!best_match
                               || sm.is_better_than(best_match->second))
                    {
                        log_info(
                            "  scan with format (%s) matched with quality of "
                            "%d.%d and %d strikes",
                            curr->get_name().c_str(),
                            sm.sm_quality,
                            sm.sm_precision,
                            sm.sm_strikes);
                        if (best_match) {
                            log_info(
                                "    replacing previous match with %s "
                                "(quality=%d.%d; strikes=%d)",
                                best_match->first->get_name().c_str(),
                                best_match->second.sm_quality,
                                best_match->second.sm_precision,
                                best_match->second.sm_strikes);
                        }

                        if (scanned_with == &sbc_tmp) {
                            sbc.sbc_opids = sbc_tmp.sbc_opids;
                            sbc.sbc_tids = sbc_tmp.sbc_tids;
                            sbc.sbc_value_stats = sbc_tmp.sbc_value_stats;
                            sbc.sbc_metrics = sbc_tmp.sbc_metrics;
                            sbc.sbc_metrics.set_prior(&this->lf_metrics);
                            sbc.sbc_pattern_locks = sbc_tmp.sbc_pattern_locks;
                            // Carry over what this candidate worked out about
                            // the timestamp, so the file keeps the format lock
                            // instead of rediscovering it on the next line.
                            sbc.sbc_time_scanner = sbc_tmp.sbc_time_scanner;
                            sbc.sbc_format_owner = sbc_tmp.sbc_format_owner;
                            // Take the scratch away from sbc_tmp so the next
                            // candidate is handed a fresh one by seed_for().
                            best_format_state
                                = std::move(sbc_tmp.sbc_format_state);
                            // Only meaningful if this candidate actually
                            // seeded the batch; a format that parses no
                            // timestamps (piper) never does, and sets its
                            // own flags in specialized().
                            best_timestamp_flags
                                = sbc_tmp.sbc_format_owner == curr.get()
                                ? std::make_optional(
                                      sbc_tmp.sbc_timestamp_flags)
                                : std::nullopt;
                            sbc_tmp.sbc_format_owner = nullptr;
                        }
                        auto match_um
                            = lnav::console::user_message::info(
                                  attr_line_t()
                                      .append(lnav::roles::identifier(
                                          curr->get_name().to_string()))
                                      .append(" matched line ")
                                      .append(lnav::roles::number(
                                          fmt::to_string(starting_index_size))))
                                  .with_note(
                                      attr_line_t("match quality is ")
                                          .append(lnav::roles::number(
                                              fmt::format(FMT_STRING("{}.{}"),
                                                          sm.sm_quality,
                                                          sm.sm_precision)))
                                          .append(" with ")
                                          .append(lnav::roles::number(
                                              fmt::to_string(sm.sm_strikes)))
                                          .append(" strikes"))
                                  .move();
                        this->lf_format_match_messages.emplace_back(match_um);
                        best_match = std::make_pair(curr.get(), sm);
                        best_line_ids = ids_from(*scanned_with);
                        best_samples = samples_of(*scanned_with);
                        prev_index_size = this->lf_index.size();
                        base_ll.set_time(this->lf_index.back().get_time());
                    } else {
                        log_trace(
                            "  scan with format (%s) matched, but "
                            "is lower quality (%d.%d < %d.%d) or more strikes "
                            "(%d vs. %d)",
                            curr->get_name().c_str(),
                            sm.sm_quality,
                            sm.sm_precision,
                            best_match->second.sm_quality,
                            best_match->second.sm_precision,
                            sm.sm_strikes,
                            best_match->second.sm_strikes);
                        while (this->lf_index.back().is_sub_line()) {
                            this->lf_index.pop_back();
                        }
                        this->lf_index.back().replace(prev_ll);
                        while (!prev_subs.empty()) {
                            this->lf_index.emplace_back(
                                prev_subs.back().clone());
                            prev_subs.pop_back();
                        }
                    }
                },
                [curr](const log_format::scan_incomplete& si) {
                    log_trace(
                        "  scan with format (%s) is incomplete, "
                        "more data required",
                        curr->get_name().c_str());
                },
                [this, curr](const log_format::scan_error& se) {
                    if (this->lf_format == nullptr) {
                        return;
                    }
                    this->lf_invalid_lines.ili_total += 1;
                    if (this->lf_invalid_lines.ili_lines.size()
                        >= invalid_line_info::MAX_INVALID_LINES)
                    {
                        return;
                    }
                    log_error("  scan with format (%s) failed: %s",
                              curr->get_name().c_str(),
                              se.se_message.c_str());
                    this->lf_invalid_lines.ili_lines.emplace_back(
                        this->lf_index.size());
                    this->lf_format_match_messages.emplace_back(
                        lnav::console::user_message::error(
                            attr_line_t()
                                .append(lnav::roles::identifier(
                                    curr->get_name().to_string()))
                                .append(" failed to scan line ")
                                .append(lnav::roles::number(
                                    fmt::to_string(this->lf_index.size())))
                                .append(": ")
                                .append(se.se_message)));
                },
                [this, curr, prescan_size](
                    const log_format::scan_no_match& snm) {
                    if (this->lf_format == nullptr && prescan_size < 5) {
                        log_trace(
                            "  scan with format (%s) does not match -- %s",
                            curr->get_name().c_str(),
                            snm.snm_reason);
                    }
                });
            if (scanned_with == &sbc) {
                sbc.sbc_metric_samples.resize(samples_mark);
            }
        }

        if (pruned_count > 0 && !this->lf_pruned_formats_logged) {
            this->lf_pruned_formats_logged = true;
            log_debug(
                "%s: skipping %zu format(s) with a file type that is "
                "not viable for this file (types: 0x%x)",
                this->lf_filename_as_string.c_str(),
                pruned_count,
                this->lf_viable_file_types);
        }

        if (!scan_count) {
            log_info("%s: no formats available to scan, no longer detecting",
                     this->lf_filename_as_string.c_str());
            this->lf_options.loo_detect_format = false;
        }

        if (best_match
            && (this->lf_format == nullptr
                || ((this->lf_format->lf_root_format
                     != best_match->first->lf_root_format)
                    && best_match->second.is_better_than(
                        this->lf_format_match))))
        {
            auto winner = best_match.value();
            auto* curr = winner.first;
            auto format_changed = this->lf_format.get() != nullptr;
            log_info("%s:%zu:log format found -- %s",
                     this->lf_filename_as_string.c_str(),
                     this->lf_index.size(),
                     curr->get_name().get());

            auto match_um = lnav::console::user_message::ok(
                attr_line_t()
                    .append(lnav::roles::identifier(
                        winner.first->get_name().to_string()))
                    .append(" is the best match for line ")
                    .append(lnav::roles::number(
                        fmt::to_string(starting_index_size))));
            this->lf_format_match_messages.emplace_back(match_um);
            this->lf_text_format = text_format_t::TF_LOG;
            if (this->lf_format == nullptr
                || this->lf_format->get_name() != curr->get_name())
            {
                rresult.rr_format_changed = true;
            }
            this->lf_format = curr->specialized(sbc);
            if (best_format_state != nullptr) {
                this->lf_format->adopt_scan_state(*best_format_state);
            }
            if (best_timestamp_flags) {
                // specialized() copied the root's pristine flags; what the
                // candidate worked out about this file's timestamps is in
                // the batch.
                this->lf_format->lf_timestamp_flags
                    = best_timestamp_flags.value();
            }
            // The line that matched is counted below, like every other
            // match, and the lines before it become headers or invalid
            // lines, which aren't counted.
            this->lf_level_stats = {};
            this->lf_format_match = winner.second;
            this->set_base_time_for(sbc, li);
            if (this->lf_time_scanner.dts_fmt_lock != -1) {
                this->lf_content_id
                    = hasher().update(sbr.get_data(), sbr.length()).to_string();
            }

            this->lf_applicable_taggers.clear();
            for (auto& td_pair : this->lf_format->lf_tag_defs) {
                bool matches = td_pair.second->ftd_paths.empty();
                for (const auto& pr : td_pair.second->ftd_paths) {
                    if (pr.matches(this->lf_filename_as_string.c_str())) {
                        matches = true;
                        break;
                    }
                }
                if (!matches) {
                    continue;
                }

                log_info("%s: found applicable tag definition /%s/tags/%s",
                         this->lf_filename_as_string.c_str(),
                         this->lf_format->get_name().get(),
                         td_pair.second->ftd_name.c_str());
                this->lf_applicable_taggers.emplace_back(td_pair.second);
            }

            this->lf_applicable_partitioners.clear();
            for (auto& pd_pair : this->lf_format->lf_partition_defs) {
                bool matches = pd_pair.second->fpd_paths.empty();
                for (const auto& pr : pd_pair.second->fpd_paths) {
                    if (pr.matches(this->lf_filename_as_string.c_str())) {
                        matches = true;
                        break;
                    }
                }
                if (!matches) {
                    continue;
                }

                log_info(
                    "%s: found applicable partition definition "
                    "/%s/partitions/%s",
                    this->lf_filename_as_string.c_str(),
                    this->lf_format->get_name().get(),
                    pd_pair.second->fpd_name.c_str());
                this->lf_applicable_partitioners.emplace_back(pd_pair.second);
            }

            if (format_changed) {
                this->reset_internal_state_for_reindex();
                sbc.sbc_pattern_locks.pl_lines.clear();
                // They were for the lines scanned with the old format.
                sbc.sbc_time_rollovers.clear();
                sbc.sbc_opids.clear();
                sbc.sbc_tids.clear();
                sbc.sbc_value_stats.clear();
                sbc.sbc_metrics.clear();
                sbc.sbc_metric_samples.clear();
                // Its keys pointed into the arena that was just reset.
                best_line_ids = std::nullopt;
                best_samples.clear();
                retval = true;
            } else {
                /*
                 * We'll go ahead and assume that any previous lines were
                 * written out at the same time as the last one, so we need to
                 * go back and update everything.
                 */
                const auto& last_line = this->lf_index.back();

                for (size_t lpc = 0; lpc < starting_index_size - 1; lpc++) {
                    this->lf_index[lpc].set_time(last_line.get_time<>()
                                                 + time_offset);
                    if (this->lf_format->lf_structured) {
                        this->lf_index[lpc].set_ignore(true);
                        this->lf_index[lpc].set_level(LEVEL_HEADER);
                    } else if (this->lf_format->lf_multiline) {
                        this->lf_index[lpc].set_level(LEVEL_HEADER);
                    } else {
                        this->lf_index[lpc].set_level(LEVEL_INVALID);
                    }
                    retval = true;
                }
            }

            found = best_match->second;
        }

        // The ids are only what annotate() gives for the line when they came
        // from the format the file is using.
        if (best_line_ids && found.is<log_format::scan_match>()
            && this->lf_format != nullptr
            && best_match->first->lf_root_format
                == this->lf_format->lf_root_format)
        {
            sbc.set_line_ids(best_line_ids->si_tid, best_line_ids->si_opid);
            record_line_ids = true;
        }
        // Likewise, the samples are only what the file's format finds.
        if (found.is<log_format::scan_match>() && this->lf_format != nullptr
            && best_match
            && best_match->first->lf_root_format
                == this->lf_format->lf_root_format)
        {
            std::move(best_samples.begin(),
                      best_samples.end(),
                      std::back_inserter(sbc.sbc_metric_samples));
        } else if (this->lf_format != nullptr
                   && prescan_size < this->lf_index.size())
        {
            // annotate() may still find samples on a line that did not
            // match, so it has to be read.
            auto& sample = sbc.sbc_metric_samples.emplace_back();
            sample.sms_line = prescan_size;
            sample.sms_value = scanned_metric_sample::unknown_value{};
        }

        // The scanner holds what the winning candidate worked out, but a
        // candidate that lost may have left its own format on the context.
        // Point it at the format that will actually be scanning from here on
        // so the next line does not reseed the scanner and throw away the
        // format lock and the default zone.
        sbc.sbc_format_owner = this->lf_format.get();
    } else if (this->lf_format.get() != nullptr) {
        if (prescan_size > 0) {
            prescan_time = this->lf_index[prescan_size - 1].get_time<>();
        }
        /* We've locked onto a format, just use that scanner. */
        sbc.sbc_line_ids_set = false;
        found = this->lf_format->scan(*this, this->lf_index, li, sbr, sbc);
        record_line_ids
            = found.is<log_format::scan_match>() && sbc.sbc_line_ids_set;
    }

    if (time_offset != 0us) {
        for (size_t lpc = prescan_size; lpc < this->lf_index.size(); lpc++) {
            auto& ll = this->lf_index[lpc];

            ll.set_time(ll.get_time<>() + time_offset);
        }
    }
    this->roll_over_times(sbc, prescan_rollovers);

    if (found.is<log_format::scan_match>()) {
        if (!this->lf_index.empty()) {
            auto& last_line = this->lf_index.back();

            this->lf_level_stats.update_msg_count(last_line.get_msg_level());
            last_line.set_valid_utf(last_line.is_valid_utf()
                                    && li.li_utf8_scan_result.is_valid());
            last_line.set_has_ansi(last_line.has_ansi()
                                   || li.li_utf8_scan_result.usr_has_ansi);
            if (last_line.get_msg_level() == LEVEL_INVALID) {
                if (this->lf_invalid_lines.ili_lines.size()
                    < invalid_line_info::MAX_INVALID_LINES)
                {
                    log_debug("%s:%zu:invalid line for format %s: %.*s",
                              this->lf_filename_as_string.c_str(),
                              this->lf_index.size() - 1,
                              this->lf_format->get_name().c_str(),
                              (int) sbr.length(),
                              sbr.get_data());
                    this->lf_invalid_lines.ili_lines.push_back(
                        this->lf_index.size() - 1);
                }
                this->lf_invalid_lines.ili_total += 1;
            }
        }
        if (prescan_size > 0 && prescan_size < this->lf_index.size()
            && !this->lf_format->lf_structured
            && this->lf_index[prescan_size - 1].get_msg_level() == LEVEL_HEADER
            && std::all_of(this->lf_index.begin(),
                           this->lf_index.begin() + prescan_size,
                           [](const auto& ll) {
                               return ll.get_msg_level() == LEVEL_HEADER;
                           }))
        {
            // This is the first message in the file, assume that the lines
            // before it were written out at the same time.
            const auto first_time = this->lf_index[prescan_size].get_time<>();
            for (size_t lpc = 0; lpc < prescan_size; lpc++) {
                this->lf_index[lpc].set_time(first_time);
            }
        }
        if (prescan_size > 0 && this->lf_index.size() >= prescan_size
            && prescan_time != this->lf_index[prescan_size - 1].get_time<>())
        {
            retval = true;
        }
        if (prescan_size > 0 && prescan_size < this->lf_index.size()) {
            auto& second_to_last = this->lf_index[prescan_size - 1];
            auto& latest = this->lf_index[prescan_size];

            if (!second_to_last.is_ignored() && latest < second_to_last) {
                if (this->lf_format->lf_time_ordered) {
                    this->lf_out_of_time_order_count += 1;
                    for (size_t lpc = prescan_size; lpc < this->lf_index.size();
                         lpc++)
                    {
                        auto& line_to_update = this->lf_index[lpc];

                        line_to_update.set_time_skew(true);
                        line_to_update.set_time(second_to_last.get_time<>());
                    }
                }
            }
        }
    } else if (found.is<log_format::scan_no_match>()) {
        if (this->lf_format.get() != nullptr) {
            auto& ll = this->lf_index.back();
            if (this->lf_format->lf_multiline) {
                if (this->lf_index.size() == 1) {
                    // There is no message for this line to be a part of.  The
                    // level is copied to any unmatched lines that follow and
                    // their times are set when the first message is found.
                    ll.set_level(LEVEL_HEADER);
                } else {
                    auto& prev_ll = this->lf_index[this->lf_index.size() - 2];
                    if (prev_ll.is_continued() || !prev_ll.is_ignored()) {
                        ll.set_continued(true);
                    }
                }
            } else {
                ll.set_level(LEVEL_INVALID);
            }
        }
    }

    if (prescan_size < this->lf_index.size()) {
        // The line's time can have been changed above, after its sample was
        // recorded with the time it was scanned with.
        sbc.sbc_metrics.retime_sample(
            prescan_size,
            this->lf_index[prescan_size].get_time<std::chrono::microseconds>()
                - time_offset);

        // Likewise, the ranges of its ids have the time it was scanned with.
        const auto& ll = this->lf_index[prescan_size];
        if (record_line_ids && ll.is_time_skewed()) {
            const auto shown_us
                = ll.get_time<std::chrono::microseconds>() - time_offset;
            if (sbc.sbc_line_opid) {
                sbc.sbc_opids.los_skewed.add(sbc.sbc_line_opid->hash(),
                                             shown_us);
            }
            if (sbc.sbc_line_tid) {
                sbc.sbc_tids.ltis_skewed.add(sbc.sbc_line_tid->hash(),
                                             shown_us);
            }
        }
    }

    if (this->lf_format != nullptr && prescan_size < this->lf_index.size()
        && this->lf_index.back().get_time<>()
            > this->lf_options.loo_time_range.tr_end)
    {
        if (!this->lf_upper_bound_size) {
            this->lf_upper_bound_size
                = this->lf_index[prescan_size].get_offset();
            log_debug("%s:%zu: upper found in file found %llu",
                      this->lf_filename_as_string.c_str(),
                      prescan_size,
                      this->lf_upper_bound_size.value());
        }
        // A JSON message can add several entries, so drop all of them.
        while (this->lf_index.size() > prescan_size) {
            this->lf_index.pop_back();
        }
        // And the message's sample.
        sbc.sbc_metrics.drop_samples_from(this->lf_index.size());
        sbc.drop_metric_samples_from(this->lf_index.size());
    }

    if (this->lf_format != nullptr && prescan_size < this->lf_index.size()
        && !this->lf_index.back().is_ignored())
    {
        this->lf_content_time_range.extend_to(
            this->lf_index.back().get_time<>() - time_offset);
    }

    if (prescan_size < this->lf_index.size()) {
        if (record_line_ids && this->lf_index[prescan_size].is_continued()) {
            // A line of a tabular row whose quoted cell spans lines.  The ids
            // can be in a cell after the one that spans, so they belong to
            // the row from its first line.
            if (sbc.sbc_line_tid || sbc.sbc_line_opid) {
                auto row_start = prescan_size;
                while (row_start > 0
                       && this->lf_index[row_start].is_continued())
                {
                    row_start -= 1;
                }
                // The thread id and opid can be on different lines of the
                // row, so the one this line doesn't have is kept.
                const auto row_id
                    = [row_start](const line_id_runs& runs,
                                  const std::optional<string_key>& line_id) {
                          if (line_id) {
                              return line_id;
                          }
                          const auto* prev = runs.get(row_start);
                          return prev != nullptr && prev->is_valid()
                              ? std::make_optional(*prev)
                              : std::optional<string_key>{};
                      };
                const auto tid
                    = row_id(this->lf_line_ids.li_tids, sbc.sbc_line_tid);
                const auto opid
                    = row_id(this->lf_line_ids.li_opids, sbc.sbc_line_opid);
                this->lf_line_ids.truncate(row_start);
                this->lf_line_ids.record(
                    row_start, this->lf_index.size(), tid, opid);
            } else {
                this->lf_line_ids.continue_to(prescan_size,
                                              this->lf_index.size());
            }
        } else if (record_line_ids) {
            // Every entry the message added (a JSON message's rendered
            // lines) belongs to it.
            this->lf_line_ids.record(prescan_size,
                                     this->lf_index.size(),
                                     sbc.sbc_line_tid,
                                     sbc.sbc_line_opid);
        } else if (found.is<log_format::scan_no_match>()
                   && this->lf_index.back().is_continued())
        {
            this->lf_line_ids.continue_to(prescan_size, this->lf_index.size());
        } else {
            this->lf_line_ids.record_unknown(prescan_size,
                                             this->lf_index.size());
        }
    }

    return retval;
}
bool
logfile::needs_line_text(const line_info& li, bool observer_wants_text) const
{
    // Both of these can change part-way through a pass -- a format may
    // still be found, and detection may give up -- so they are read per
    // line rather than hoisted with the observer's answer.
    if (this->lf_format != nullptr || this->lf_options.loo_detect_format) {
        return true;
    }
    if (!li.li_utf8_scan_result.is_valid()) {
        // The not-utf note and the TRACE-level warning both hexdump the
        // offending line.
        return true;
    }

    return observer_wants_text;
}

logfile::rebuild_result_t
logfile::rebuild_index(std::optional<ui_clock::time_point> deadline)
{
    static const auto& dts_cfg
        = injector::get<const date_time_scanner_ns::config&>();
    static auto& exec_phase = injector::get<lnav::exec_phase&>();

    static auto op = lnav_operation{"rebuild_file_index"};
    auto op_guard = lnav_opid_guard::internal(op);

    // Indexing can pop lines and push others in their place.
    this->lf_line_number_memo = {};
    this->lf_time_rollovers.clear();

    rebuild_result_t retval;

    if (!this->lf_invalidated_opids.empty()) {
        auto writeOpids = this->lf_opids.writeAccess();

        for (auto bm_pair : this->lf_bookmark_metadata) {
            if (bm_pair.second.bm_opid.empty()) {
                continue;
            }

            auto inv_iter
                = this->lf_invalidated_opids.find(bm_pair.second.bm_opid);
            if (inv_iter == this->lf_invalidated_opids.end()) {
                continue;
            }

            if (bm_pair.first >= this->lf_index.size()) {
                log_warning("stale bookmark: %d", bm_pair.first);
                continue;
            }

            const auto& ll = this->lf_index[bm_pair.first];
            const auto log_us = ll.get_time<>();
            auto opid_iter
                = writeOpids->los_opid_ranges.find(bm_pair.second.bm_opid);
            if (opid_iter == writeOpids->los_opid_ranges.end()) {
                opid_iter
                    = writeOpids->los_opid_ranges
                          .emplace(*inv_iter,
                                   opid_time_range{time_range{log_us, log_us}})
                          .first;
            }

            opid_iter->second.otr_range.extend_to(log_us);
            opid_iter->second.otr_level_stats.update_msg_count(
                ll.get_msg_level());
        }
        this->lf_invalidated_opids.clear();
    }

    if (!this->lf_indexing) {
        if (this->lf_sort_needed) {
            this->lf_sort_needed = false;
            retval.rr_change = index_change::reorder;
        }
        return retval;
    }

    if (this->file_options_have_changed()
        || (this->lf_format != nullptr
            && (this->lf_zoned_to_local_state != dts_cfg.c_zoned_to_local
                || this->lf_format->format_changed())))
    {
        log_info("%s: format has changed, rebuilding",
                 this->lf_filename_as_string.c_str());
        this->reset_internal_state_for_reindex();
    }
    this->lf_zoned_to_local_state = dts_cfg.c_zoned_to_local;

    struct stat st;

    this->lf_activity.la_polls += 1;

    if (fstat(this->lf_line_buffer.get_fd(), &st) == -1) {
        if (errno == EINTR) {
            return retval;
        }
        retval.rr_valid = false;
        return retval;
    }

    const auto is_truncated = st.st_size < this->lf_stat.st_size;
    const auto is_user_provided_and_rewritten = (
        // files from other sources can have their mtimes monkeyed with
        this->lf_options.loo_source == logfile_name_source::USER
        && this->lf_stat.st_size == st.st_size
        && this->lf_stat.st_mtime != st.st_mtime);

    // Check the previous stat against the last to see if things are wonky.
    if (this->lf_named_file && (is_truncated || is_user_provided_and_rewritten))
    {
        auto is_overwritten = true;
        if (this->lf_format != nullptr) {
            const auto first_line = this->lf_index.begin();
            const auto first_line_range
                = this->get_file_range(first_line, false);
            auto read_res = this->read_range(first_line_range);
            if (read_res.isOk()) {
                auto sbr = read_res.unwrap();
                if (first_line->has_ansi()) {
                    sbr.erase_ansi();
                }
                auto curr_content_id
                    = hasher().update(sbr.get_data(), sbr.length()).to_string();

                log_info(
                    "%s: overwrite content_id double check: old:%s; now:%s",
                    this->lf_filename_as_string.c_str(),
                    this->lf_content_id.c_str(),
                    curr_content_id.c_str());
                if (this->lf_content_id == curr_content_id) {
                    is_overwritten = false;
                }
            } else {
                auto errmsg = read_res.unwrapErr();
                log_error("unable to read first line for overwrite check: %s",
                          errmsg.c_str());
            }
        }

        if (is_truncated || is_overwritten) {
            log_info("overwritten file detected, closing -- %s  new: %" PRId64
                     "/%" PRId64 "  old: %" PRId64 "/%" PRId64,
                     this->lf_filename_as_string.c_str(),
                     st.st_size,
                     st.st_mtime,
                     this->lf_stat.st_size,
                     this->lf_stat.st_mtime);
            this->close();
            return retval;
        }
    }

    if (this->lf_text_format == text_format_t::TF_BINARY) {
        this->lf_index_size = st.st_size;
        this->lf_stat = st;
    } else if (this->lf_upper_bound_size) {
        this->lf_index_size = this->get_content_size();
        this->lf_stat = st;
    } else if (this->lf_line_buffer.is_data_available(this->lf_index_size,
                                                      st.st_size))
    {
        this->lf_activity.la_reads += 1;

        // We haven't reached the end of the file.  Note that we use the
        // line buffer's notion of the file size since it may be compressed.
        bool has_format = this->lf_format.get() != nullptr;
        file_off_t off;
        size_t begin_size = this->lf_index.size();
        off_t begin_index_size = this->lf_index_size;
        size_t rollback_size = 0, rollback_index_start = 0;
        std::vector<std::pair<std::chrono::microseconds, log_level_t>>
            rolled_back_lines;

        // Bracket the read+scan loop with a wall and a thread-CPU
        // clock; the post-loop block at end-of-this-branch folds
        // their deltas into la_index_{wall,cpu}_us if any new index
        // entries actually landed.
        const auto wall_begin = std::chrono::steady_clock::now();
        struct timespec cpu_begin{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu_begin);

        if (begin_size == 0 && !has_format) {
            log_debug("scanning file... fd(%d) %s",
                      this->lf_line_buffer.get_fd(),
                      this->lf_filename_as_string.c_str());
        }

        if (!this->lf_index.empty()) {
            /*
             * Drop the last line we read since it might have been a partial
             * read.
             */
            const auto first_dropped = this->rollback_start();
            if (this->lf_format != nullptr
                && this->lf_format->lf_file_type
                    == log_format::file_type_t::TABULAR)
            {
                this->lf_format->restart_at_message();
                // The rescan can give these lines a different time or level,
                // and they may already be in the LOG view's index.
                for (auto index = first_dropped; index < this->lf_index.size();
                     ++index)
                {
                    const auto& ll = this->lf_index[index];
                    rolled_back_lines.emplace_back(ll.get_time<>(),
                                                   ll.get_msg_level());
                }
            }
            // A message that's scanned again gets the format's level, so
            // the level it got from its statement is taken out of the
            // level stats first, which are kept for the rescan (or the
            // line wasn't counted, if it was partial).  The map gives it
            // its statement's level again.
            if (!this->lf_index[first_dropped].is_continued()) {
                this->apply_stmt_level(first_dropped, LEVEL_UNKNOWN);
            }
            off = this->lf_index[first_dropped].get_offset();
            rollback_size += this->lf_index.size() - first_dropped;
            this->lf_index.erase(this->lf_index.begin() + first_dropped,
                                 this->lf_index.end());
            rollback_index_start = this->lf_index.size();
            this->truncate_time_order(rollback_index_start);
            this->rollback_metric_cache(rollback_index_start);
            // The re-read message may have more text or lines than before,
            // so its first line is matched again too.
            auto stmt_msg_start = rollback_index_start;
            while (stmt_msg_start > 0
                   && this->lf_index[stmt_msg_start - 1].is_continued())
            {
                stmt_msg_start -= 1;
            }
            if (stmt_msg_start > 0) {
                stmt_msg_start -= 1;
            }
            this->lf_stmt_ids.truncate(stmt_msg_start);
            this->lf_line_ids.truncate(rollback_index_start);

            if (!this->lf_index.empty()) {
                auto last_line = std::prev(this->lf_index.end());
                if (last_line != this->lf_index.begin()) {
                    auto prev_line = std::prev(last_line);
                    this->lf_line_buffer.flush_at(prev_line->get_offset());
                    auto prev_len_res
                        = this->message_byte_length(prev_line, false);

                    auto read_result = this->lf_line_buffer.read_range({
                        prev_line->get_offset(),
                        std::min(prev_len_res.mlr_length + 1,
                                 line_buffer::MAX_LINE_BUFFER_SIZE),
                    });
                    if (read_result.isErr()) {
                        log_info(
                            "overwritten file detected, closing -- %s (%s)",
                            this->lf_filename_as_string.c_str(),
                            read_result.unwrapErr().c_str());
                        this->close();
                        retval.rr_valid = false;
                        return retval;
                    }

                    auto sbr = read_result.unwrap();
                    if (!sbr.to_string_fragment().endswith("\n")) {
                        log_info("overwritten file detected, closing -- %s",
                                 this->lf_filename_as_string.c_str());
                        this->close();
                        retval.rr_valid = false;
                        return retval;
                    }
                } else {
                    this->lf_line_buffer.flush_at(last_line->get_offset());
                }
                auto last_length_res
                    = this->message_byte_length(last_line, false);

                auto read_result = this->lf_line_buffer.read_range({
                    last_line->get_offset(),
                    last_length_res.mlr_length,
                });

                if (read_result.isErr()) {
                    log_info("overwritten file detected, closing -- %s (%s)",
                             this->lf_filename_as_string.c_str(),
                             read_result.unwrapErr().c_str());
                    this->close();
                    retval.rr_valid = false;
                    return retval;
                }
            } else {
                this->lf_line_buffer.flush_at(0);
            }
        } else {
            this->lf_line_buffer.flush_at(0);
            off = this->lf_index_size;
        }
        if (this->lf_logline_observer != nullptr) {
            this->lf_logline_observer->logline_restart(*this, rollback_size);
        }

        bool sort_needed = std::exchange(this->lf_sort_needed, false);
        size_t limit = SIZE_MAX;
        const auto max_lines = std::min(
            MAX_LINES,
            injector::get<const lnav::logfile::config&>().lc_max_lines);

        if (deadline) {
            if (ui_clock::now() > deadline.value()) {
                if (has_format) {
                    log_warning("with format ran past deadline! -- %s",
                                this->lf_filename_as_string.c_str());
                    limit = 1000;
                } else {
                    limit = 100;
                }
            } else if (this->lf_options.loo_detect_format
                       && (!has_format
                           || (this->lf_options.loo_time_range.has_bounds()
                               && this->lf_file_size_at_map_time == 0)))
            {
                limit = 1000;
            } else {
                limit = 1000 * 1000;
            }
        }
        if (this->lf_options.loo_streaming) {
            limit = std::min(limit, this->lf_options.loo_stream_batch_lines);
        }
        if (!has_format || exec_phase.spinning_up()) {
            log_debug("loading file... %s:%zu",
                      this->lf_filename_as_string.c_str(),
                      begin_size);
        }
        scan_batch_context sbc{
            this->lf_allocator,
            this->lf_pattern_locks,
            this->lf_time_scanner,
        };
        sbc.sbc_time_offset = this->get_time_offset_us();
        sbc.sbc_metrics.set_prior(&this->lf_metrics);
        if (this->lf_format != nullptr) {
            // The scanner outlives this context -- it belongs to the file --
            // and already holds what earlier batches worked out.  Say which
            // format it is set up for so that it is not seeded over again and
            // handed back its format lock and base time.
            sbc.sbc_format_owner = this->lf_format.get();
        }
        if (this->lf_cached_base_time) {
            sbc.sbc_base_time = this->lf_cached_base_time;
            sbc.sbc_base_tm = this->lf_cached_base_tm.value();
        }
        sbc.sbc_opids.los_opid_ranges.reserve(32);
        sbc.sbc_tids.ltis_tid_ranges.reserve(8);
        // Asked once for the pass rather than once per line: it is a virtual
        // call that answers for the filter stack, which belongs to the UI
        // thread and cannot change while this scan is running.  A filter
        // added in the meantime re-reads the file through reobserve_from()
        // anyway, so a stale answer here costs nothing.
        const auto observer_wants_text = this->lf_logline_observer != nullptr
            && this->lf_logline_observer->logline_wants_text();
        auto prev_range = file_range{off};
        while (limit > 0) {
            auto load_result = this->lf_line_buffer.load_next_line(prev_range);
            if (load_result.isErr()) {
                log_error("%s: load next line failure -- %s",
                          this->lf_filename_as_string.c_str(),
                          load_result.unwrapErr().c_str());
                this->close();
                retval.rr_valid = false;
                return retval;
            }

            auto li = load_result.unwrap();
            if (li.li_file_range.empty()) {
                break;
            }
            prev_range = li.li_file_range;

            this->lf_input_lines += 1;

            // Nothing downstream looks at the bytes of a line in a file that
            // has no format and is no longer being scanned for one, and
            // getting a reference to them is not free: registering one walks
            // the owning buffer's ref list, as does letting it go, and
            // erase_ansi() below would copy the line to rewrite it.  Empty
            // from here down in that case -- see needs_line_text() for who
            // would have read it.
            shared_buffer_ref sbr;
            if (this->needs_line_text(li, observer_wants_text)) {
                auto read_result
                    = this->lf_line_buffer.read_range(li.li_file_range);
                if (read_result.isErr()) {
                    log_error("%s:read failure -- %s",
                              this->lf_filename_as_string.c_str(),
                              read_result.unwrapErr().c_str());
                    this->close();
                    retval.rr_valid = false;
                    return retval;
                }
                sbr = read_result.unwrap();
            }

            if (this->lf_format == nullptr
                && !this->lf_options.loo_non_utf_is_visible
                && !li.li_utf8_scan_result.is_valid())
            {
                log_info("file is not utf, hiding: %s",
                         this->lf_filename_as_string.c_str());
                this->lf_indexing = false;
                this->lf_options.loo_is_visible = false;
                attr_line_t hex;
                attr_line_builder alb(hex);
                alb.append_as_hexdump(sbr.to_string_fragment());
                auto snip = lnav::console::snippet::from(
                    source_location{
                        intern_string::lookup(this->lf_filename),
                        (int) this->lf_index.size() + 1,
                    },
                    hex);
                auto note_um
                    = lnav::console::user_message::warning(
                          attr_line_t("skipping indexing for ")
                              .append_quoted(this->lf_filename))
                          .with_reason("File contains invalid UTF-8")
                          .with_note(
                              attr_line_t(li.li_utf8_scan_result.usr_message)
                                  .append(" at line ")
                                  .append(lnav::roles::number(fmt::to_string(
                                      this->lf_index.size() + 1)))
                                  .append(" column ")
                                  .append(lnav::roles::number(fmt::to_string(
                                      li.li_utf8_scan_result.usr_valid_frag
                                          .sf_end))))
                          .with_snippet(snip)
                          .move();
                this->lf_notes.writeAccess()->insert(note_type::not_utf,
                                                     note_um);
                // Equal values are what the UI treats as "nothing to
                // report", which clears the loading bar.
                this->lf_index_progress.ip_offset.store(
                    0, std::memory_order_relaxed);
                this->lf_index_progress.ip_total.store(
                    0, std::memory_order_relaxed);
                break;
            }
            size_t old_size = this->lf_index.size();

            if (old_size == 0 && !this->lf_text_format) {
                auto fr = this->lf_line_buffer.get_available();
                auto avail_data = this->lf_line_buffer.read_range(fr);

                this->lf_text_format
                    = avail_data
                          .map([path = this->get_path(),
                                this](const shared_buffer_ref& avail_sbr)
                                   -> std::optional<text_format_t> {
                              constexpr auto DETECT_LIMIT = 16 * 1024;
                              auto sbr_str = to_string(avail_sbr);
                              if (sbr_str.size() > DETECT_LIMIT) {
                                  sbr_str.resize(DETECT_LIMIT);
                              }

                              if (this->lf_line_buffer.is_piper()) {
                                  auto lines
                                      = string_fragment::from_str(sbr_str)
                                            .split_lines();
                                  for (auto line_iter = lines.rbegin();
                                       // XXX rejigger read_range() for
                                       // multi-line reads
                                       std::next(line_iter) != lines.rend();
                                       ++line_iter)
                                  {
                                      sbr_str.erase(line_iter->sf_begin, 22);
                                  }
                              }
                              auto utf8_res = is_utf8(sbr_str);
                              if (utf8_res.is_valid()
                                  && utf8_res.usr_has_ansi) {
                                  auto new_size = erase_ansi_escapes(sbr_str);
                                  sbr_str.resize(new_size);
                              }
                              return detect_text_format(sbr_str, path);
                          })
                          .unwrapOr(std::nullopt);
                if (this->lf_text_format) {
                    log_debug(
                        "setting text format to %s",
                        fmt::to_string(this->lf_text_format.value()).c_str());
                    switch (this->lf_text_format.value()) {
                        case text_format_t::TF_DIFF:
                        case text_format_t::TF_MAN:
                        case text_format_t::TF_MARKDOWN:
                            log_debug(
                                "  file is text, disabling log format "
                                "detection");
                            this->lf_options.loo_detect_format = false;
                            break;
                        default:
                            break;
                    }
                }
            }

            if (!li.li_utf8_scan_result.is_valid()) {
                log_warning(
                    "%s: invalid UTF-8 detected at L%zu:C%d/%lld (O:%lld) -- "
                    "%s",
                    this->lf_filename_as_string.c_str(),
                    this->lf_index.size() + 1,
                    li.li_utf8_scan_result.usr_valid_frag.sf_end,
                    li.li_file_range.fr_size,
                    li.li_file_range.fr_offset,
                    li.li_utf8_scan_result.usr_message);
                if (lnav_log_level <= lnav_log_level_t::TRACE) {
                    attr_line_t al;
                    attr_line_builder alb(al);
                    alb.append_as_hexdump(
                        sbr.to_string_fragment().sub_range(0, 256));
                    log_warning("  dump: %s", al.al_string.c_str());
                }
            }

            sbr.rtrim(is_line_ending);

            if (li.li_utf8_scan_result.is_valid()
                && li.li_utf8_scan_result.usr_has_ansi)
            {
                sbr.erase_ansi();
            }

            this->lf_longest_line
                = std::max(this->lf_longest_line,
                           li.li_utf8_scan_result.usr_column_width_guess);
            const auto prev_line_partial = this->lf_last_line_info.li_partial;
            this->lf_last_line_info = li;

            // A line's counts in the stats are only kept once the line is
            // complete, since the value stats cannot have a line taken back
            // out.  The line that is rolled back at the start of each pass
            // was already counted if it was complete then, so its rescan is
            // not counted again.  A line that was partial then was not
            // counted, so its rescan is.  Lines that are not counted go into
            // a scratch copy of the value stats that is thrown away, and the
            // other counts are put back the way they were.  If the scan
            // picks a different format, everything was reset and what it
            // counted is kept.
            const auto is_rescan = this->lf_index.size() < begin_size;
            const auto* uncounted_format
                = (li.li_partial || (is_rescan && !prev_line_partial))
                ? this->lf_format.get()
                : nullptr;
            std::vector<logline_value_stats> kept_value_stats;
            metric_table kept_metrics;
            std::optional<log_level_stats> kept_level_stats;
            size_t kept_invalid_total = 0;
            size_t kept_invalid_count = 0;
            std::optional<log_opid_state> kept_opids;
            std::optional<log_thread_id_state> kept_tids;
            const auto kept_rollovers = sbc.sbc_time_rollovers.size();
            if (uncounted_format != nullptr) {
                kept_value_stats.resize(sbc.sbc_value_stats.size());
                kept_value_stats.swap(sbc.sbc_value_stats);
                std::swap(kept_metrics, sbc.sbc_metrics);
                kept_level_stats = this->lf_level_stats;
                kept_invalid_total = this->lf_invalid_lines.ili_total;
                kept_invalid_count = this->lf_invalid_lines.ili_lines.size();
                kept_opids = sbc.sbc_opids;
                kept_tids = sbc.sbc_tids;
            }
            sort_needed = this->process_prefix(sbr, li, sbc, retval)
                || sort_needed;
            if (uncounted_format != nullptr) {
                if (this->lf_format.get() == uncounted_format) {
                    sbc.sbc_value_stats.swap(kept_value_stats);
                    std::swap(sbc.sbc_metrics, kept_metrics);
                    sbc.sbc_opids = std::move(kept_opids.value());
                    sbc.sbc_tids = std::move(kept_tids.value());
                    for (auto lpc = kept_rollovers;
                         lpc < sbc.sbc_time_rollovers.size();
                         lpc++)
                    {
                        const auto& rollover = sbc.sbc_time_rollovers[lpc];

                        sbc.sbc_opids.roll_over_times(rollover, 0us);
                        sbc.sbc_tids.roll_over_times(rollover, 0us);
                    }
                    this->lf_level_stats = std::move(kept_level_stats.value());
                    this->lf_invalid_lines.ili_total = kept_invalid_total;
                    this->lf_invalid_lines.ili_lines.resize(
                        std::min(this->lf_invalid_lines.ili_lines.size(),
                                 kept_invalid_count));
                } else {
                    log_info("%s: format changed while scanning line %zu",
                             this->lf_filename_as_string.c_str(),
                             this->lf_index.size());
                }
            }
            if (sort_needed && this->lf_index.empty()) {
                if (limit < 1000) {
                    limit = 1000;
                }
                prev_range = file_range{0};
                continue;
            }

            // The limit comes from how the log view numbers lines, and a
            // file being streamed never goes into the log view.
            const auto over_line_limit = !this->lf_options.loo_streaming
                && this->lf_index.size() > max_lines;
            // A logline can only hold offsets up to MAX_OFFSET.
            const auto over_offset_limit
                = li.li_file_range.fr_offset > logline::MAX_OFFSET;
            if (over_line_limit || over_offset_limit) {
                attr_line_t reason;
                if (over_line_limit) {
                    log_warning(
                        "%s: reached the maximum of %llu lines, "
                        "stopping indexing",
                        this->lf_filename_as_string.c_str(),
                        (unsigned long long) max_lines);
                    reason.append("file has more than ")
                        .append(lnav::roles::number(fmt::to_string(max_lines)))
                        .append(
                            " lines, the maximum that can be indexed for a "
                            "single file");
                } else {
                    log_warning(
                        "%s: line at offset %lld is past the maximum of "
                        "%lld, stopping indexing",
                        this->lf_filename_as_string.c_str(),
                        (long long) li.li_file_range.fr_offset,
                        (long long) logline::MAX_OFFSET);
                    reason.append("file is larger than ")
                        .append(lnav::roles::number(
                            humanize::file_size(logline::MAX_OFFSET + 1,
                                                humanize::alignment::none)))
                        .append(
                            ", the maximum that can be indexed for a single "
                            "file");
                }
                // A single line can add several entries, so drop all of
                // them rather than keep part of the message.
                while (this->lf_index.size() > old_size) {
                    this->lf_index.pop_back();
                }
                // And the samples on the lines dropped.
                sbc.sbc_metrics.drop_samples_from(this->lf_index.size());
                sbc.drop_metric_samples_from(this->lf_index.size());
                prev_range = file_range{li.li_file_range.fr_offset};
                this->lf_indexing = false;
                auto note_um
                    = lnav::console::user_message::warning(
                          attr_line_t("stopped indexing ")
                              .append_quoted(this->lf_filename))
                          .with_reason(reason)
                          .with_help("split the file into smaller pieces")
                          .move();
                this->lf_notes.writeAccess()->insert(note_type::line_limit,
                                                     note_um);
                this->lf_index_progress.ip_offset.store(
                    0, std::memory_order_relaxed);
                this->lf_index_progress.ip_total.store(
                    0, std::memory_order_relaxed);
                break;
            }

            // Update this early so that line_length() works
            this->lf_index_size = li.li_file_range.next_offset();
            if (old_size > this->lf_index.size()) {
                old_size = 0;
            }

            if (this->lf_logline_observer != nullptr) {
                auto nl_rc = this->lf_logline_observer->logline_new_lines(
                    *this, this->begin() + old_size, this->end(), sbr);
                if (rollback_size > 0 && old_size == rollback_index_start
                    && nl_rc)
                {
                    log_debug(
                        "%s: rollbacked line %zu matched filter, forcing "
                        "full sort",
                        this->lf_filename_as_string.c_str(),
                        rollback_index_start);
                    sort_needed = true;
                }
            }

            {
                // A single coordinate space; the old pairing put a compressed
                // offset against get_content_size(), which reports the
                // compressed size until the stream hits EOF and the
                // decompressed one after.
                auto prog = this->get_index_progress();
                // Some streams cannot say how much is left -- a multi-member
                // gzip, whose ISIZE trailer describes only its last member,
                // is the one to reach for.  A total of 0 is what the file
                // list reads as "no denominator" and draws a "working" icon
                // for; the offset still says how far the read has got, so the
                // size column keeps counting up.  Reporting the two as equal
                // instead would claim the file was finished on every tick.
                const auto done = prog ? prog->first : this->lf_index_size;
                const auto total = prog ? prog->second : 0;

                // The total goes first so a reader that catches the pair
                // mid-update sees a denominator at least as large as the
                // numerator.
                this->lf_index_progress.ip_total.store(
                    total, std::memory_order_relaxed);
                this->lf_index_progress.ip_offset.store(
                    done, std::memory_order_relaxed);

                if (this->lf_index_progress.ip_abort.load(
                        std::memory_order_relaxed))
                {
                    log_debug("indexing interrupted");
                    break;
                }
            }

            if (!has_format && this->lf_format != nullptr) {
                break;
            }
            if (begin_size == 0 && !has_format
                && li.li_file_range.fr_offset > 16 * 1024)
            {
                break;
            }
#if 0
            if (this->lf_line_buffer.is_likely_to_flush(prev_range)
                && this->lf_index.size() - begin_size > 1)
            {
                log_debug("likely to flush, breaking");
                break;
            }
#endif
            // Tags, partitions, and watch expressions are keyed by line number
            // and have side effects, neither of which fits a streaming read.
            if (this->lf_format && li.li_utf8_scan_result.is_valid()
                && !this->lf_options.loo_streaming)
            {
                auto sf = sbr.to_string_fragment();

                if (this->lf_format->lf_timestamp_flags & ETF_ELAPSED_TIME
                    && this->lf_format->lf_timestamp_anchor_pattern.pp_value
                    && !this->lf_anchor_time.is<file_line>())
                {
                    if (this->check_for_timestamp_anchor(sbc, sf)) {
                        sort_needed = true;
                    }
                }

                for (const auto& td : this->lf_applicable_taggers) {
                    thread_local auto tag_md
                        = lnav::pcre2pp::match_data::unitialized();
                    auto curr_ll = this->end() - 1;

                    if (td->ftd_level != LEVEL_UNKNOWN
                        && td->ftd_level != curr_ll->get_msg_level())
                    {
                        continue;
                    }

                    auto match_res = td->ftd_pattern.pp_value->capture_from(sf)
                                         .into(tag_md)
                                         .matches(PCRE2_NO_UTF_CHECK)
                                         .ignore_error();
                    if (match_res) {
                        while (curr_ll->is_continued()) {
                            --curr_ll;
                        }
                        curr_ll->set_meta_mark(true);
                        auto line_number = static_cast<uint32_t>(
                            std::distance(this->begin(), curr_ll));

                        this->lf_bookmark_metadata[line_number].add_tag(
                            tag_md.get_count() > 1
                                ? td->ftd_name + tag_md.to_string()
                                : td->ftd_name,
                            bookmark_metadata::meta_source::format);
                    }
                }

                for (const auto& pd : this->lf_applicable_partitioners) {
                    thread_local auto part_md
                        = lnav::pcre2pp::match_data::unitialized();

                    auto curr_ll = this->end() - 1;

                    if (pd->fpd_level != LEVEL_UNKNOWN
                        && pd->fpd_level != curr_ll->get_msg_level())
                    {
                        continue;
                    }

                    auto match_res = pd->fpd_pattern.pp_value->capture_from(sf)
                                         .into(part_md)
                                         .matches(PCRE2_NO_UTF_CHECK)
                                         .ignore_error();
                    if (match_res) {
                        while (curr_ll->is_continued()) {
                            --curr_ll;
                        }
                        curr_ll->set_meta_mark(true);
                        auto line_number = static_cast<uint32_t>(
                            std::distance(this->begin(), curr_ll));

                        this->lf_bookmark_metadata[line_number].bm_name
                            = part_md.to_string();
                        this->lf_bookmark_metadata[line_number].bm_name_source
                            = bookmark_metadata::meta_source::format;
                    }
                }

                if (!this->back().is_continued()) {
                    lnav::log::watch::eval_for(*this, this->end() - 1);
                }
            }

            if (li.li_partial) {
                // The last read was at the end of the file, so break.  We'll
                // need to cycle back around to pop off this partial line in
                // order to continue reading correctly.
                break;
            }

            if (this->lf_upper_bound_size) {
                break;
            }

            limit -= 1;
        }

        if (this->lf_format == nullptr
            && this->lf_options.loo_visible_size_limit > 0
            && prev_range.fr_offset > 256 * 1024
            && st.st_size >= this->lf_options.loo_visible_size_limit)
        {
            log_info("file has unknown format and is too large: %s",
                     this->lf_filename_as_string.c_str());
            this->lf_indexing = false;
            auto note_um
                = lnav::console::user_message::warning(
                      "skipping indexing for file")
                      .with_reason(
                          "file is large and has no discernible log format")
                      .move();
            this->lf_notes.writeAccess()->insert(note_type::indexing_disabled,
                                                 note_um);
            this->lf_index_progress.ip_offset.store(0,
                                                    std::memory_order_relaxed);
            this->lf_index_progress.ip_total.store(0,
                                                   std::memory_order_relaxed);
        }

        if (this->lf_logline_observer != nullptr) {
            this->lf_logline_observer->logline_eof(*this);
        }

        if (this->lf_index.size() > begin_size) {
            struct timespec cpu_end{};
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu_end);
            const auto wall_end = std::chrono::steady_clock::now();

            this->lf_activity.la_index.is_wall_us
                += std::chrono::duration_cast<std::chrono::microseconds>(
                    wall_end - wall_begin);
            this->lf_activity.la_index.is_cpu_us
                += to_us(cpu_end) - to_us(cpu_begin);
        }

        /*
         * The file can still grow between the above fstat and when we're
         * doing the scanning, so use the line buffer's notion of the file
         * size.
         */
        this->lf_index_size = prev_range.next_offset();
        this->lf_stat = st;
        this->lf_time_rollovers = std::move(sbc.sbc_time_rollovers);
        for (const auto& rollover : this->lf_time_rollovers) {
            auto& tri = this->lf_time_rollover_info;

            tri.tri_total += 1;
            if (tri.tri_entries.size() >= time_rollover_info::MAX_ROLLOVERS) {
                continue;
            }
            auto& entry = tri.tri_entries.emplace_back();
            entry.e_rollover = rollover;
            auto line_iter = this->line_for_offset(rollover.tr_offset);
            if (line_iter && line_iter.value() != this->cend()
                && line_iter.value()->get_offset() == rollover.tr_offset)
            {
                entry.e_line = this->lf_index_base
                    + std::distance(this->cbegin(), line_iter.value());
            }
        }

        if (this->lf_value_stats.size() < sbc.sbc_value_stats.size()) {
            this->lf_value_stats.resize(sbc.sbc_value_stats.size());
        }
        for (size_t lpc = 0; lpc < sbc.sbc_value_stats.size(); lpc++) {
            this->lf_value_stats[lpc].merge(sbc.sbc_value_stats[lpc]);
        }
        this->lf_metrics.merge(sbc.sbc_metrics);
        this->update_metric_cache(sbc);
        if (sbc.sbc_time_offset != 0us) {
            sbc.sbc_opids.shift_times(sbc.sbc_time_offset);
            sbc.sbc_tids.shift_times(sbc.sbc_time_offset);
        }
        {
            safe::WriteAccess<safe_opid_state> writable_opid_map(
                this->lf_opids);

            for (const auto& opid_pair : sbc.sbc_opids.los_opid_ranges) {
                auto opid_iter
                    = writable_opid_map->los_opid_ranges.find(opid_pair.first);

                if (opid_iter == writable_opid_map->los_opid_ranges.end()) {
                    writable_opid_map->los_opid_ranges.emplace(opid_pair);
                } else {
                    opid_iter->second |= opid_pair.second;
                }
            }
            writable_opid_map->los_skewed.merge(sbc.sbc_opids.los_skewed);
            log_debug(
                "%s: opid_map size: count=%zu; sizeof(otr)=%zu; alloc=%zu",
                this->lf_filename_as_string.c_str(),
                writable_opid_map->los_opid_ranges.size(),
                sizeof(opid_time_range),
                this->lf_allocator.getNumBytesAllocated());
        }
        {
            auto tids = this->lf_thread_ids.writeAccess();

            sbc.sbc_tids.flush_no_tid(sbc.sbc_allocator);
            for (const auto& tid_pair : sbc.sbc_tids.ltis_tid_ranges) {
                auto tid_iter = tids->ltis_tid_ranges.find(tid_pair.first);
                if (tid_iter == tids->ltis_tid_ranges.end()) {
                    tids->ltis_tid_ranges.emplace(tid_pair);
                } else {
                    tid_iter->second |= tid_pair.second;
                }
            }
            tids->ltis_skewed.merge(sbc.sbc_tids.ltis_skewed);
            log_debug("%s: tid_map size: count=%zu; sizeof(otr)=%zu; alloc=%zu",
                      this->lf_filename_as_string.c_str(),
                      tids->ltis_tid_ranges.size(),
                      sizeof(opid_time_range),
                      this->lf_allocator.getNumBytesAllocated());
        }

        if (begin_size > this->lf_index.size()) {
            log_info("overwritten file detected, closing -- %s",
                     this->lf_filename_as_string.c_str());
            this->close();
            retval.rr_valid = false;
            return retval;
        }

        for (size_t lpc = 0; lpc < rolled_back_lines.size()
             && rollback_index_start + lpc < this->lf_index.size();
             lpc++)
        {
            const auto& ll = this->lf_index[rollback_index_start + lpc];
            if (ll.get_time<>() != rolled_back_lines[lpc].first
                || ll.get_msg_level() != rolled_back_lines[lpc].second)
            {
                log_debug("%s: rescanned line %zu changed, forcing full sort",
                          this->lf_filename_as_string.c_str(),
                          rollback_index_start + lpc);
                sort_needed = true;
                break;
            }
        }

        if (sort_needed || begin_size > this->lf_index.size()) {
            retval.rr_change = index_change::reorder;
        } else {
            retval.rr_change = index_change::append;
        }

        if (!this->lf_options.loo_streaming) {
            auto est_rem = this->estimated_remaining_lines();
            if (est_rem > 0) {
                this->lf_index.reserve(this->lf_index.size() + est_rem);
            }
        }

        if (this->lf_format != nullptr
            && this->lf_options.loo_time_range.has_bounds()
            && (this->lf_index.size() >= RETRY_MATCH_SIZE
                || this->lf_index_size == this->get_content_size())
            && this->lf_file_size_at_map_time != this->get_content_size())
        {
            switch (this->build_content_map()) {
                case index_change::reorder:
                    // The index was dropped, so the state the observer kept
                    // for those lines doesn't apply to the ones read next.
                    if (this->lf_logline_observer != nullptr) {
                        this->lf_logline_observer->logline_clear(*this);
                    }
                    retval.rr_change = index_change::reorder;
                    break;
                default:
                    break;
            }
        }

        for (auto& lvs : this->lf_value_stats) {
            lvs.finalize();
        }
    } else {
        this->lf_stat = st;
        if (this->lf_sort_needed) {
            retval.rr_change = index_change::reorder;
            this->lf_sort_needed = false;
        }
    }

    this->update_time_order(retval.rr_change == index_change::reorder);

    this->lf_index_time
        = std::chrono::seconds{this->lf_line_buffer.get_file_time()};
    if (this->lf_index_time.count() == 0) {
        this->lf_index_time = std::chrono::seconds{st.st_mtime};
    }

    if (this->lf_out_of_time_order_count) {
        log_info("Detected %d out-of-time-order lines in file: %s",
                 this->lf_out_of_time_order_count,
                 this->lf_filename_as_string.c_str());
        this->lf_out_of_time_order_count = 0;
    }

    this->lf_activity.la_index.is_memory_bytes
        = (this->lf_index.capacity() * sizeof(logline))
        + (this->lf_time_order.capacity() * sizeof(uint32_t))
        + (this->lf_value_stats.capacity() * sizeof(logline_value_stats))
        + this->lf_plain_msg_buffer.capacity()
        + this->lf_allocator.getNumBytesAllocated();
    this->lf_activity.la_line_buffer_memory_bytes
        = this->lf_line_buffer.get_byte_size();
    this->lf_activity.la_metric_cache_memory_bytes
        = this->lf_metric_cache.memory_bytes()
        + (this->lf_staged_metric_samples.capacity()
           * sizeof(scanned_metric_sample))
        + (this->lf_metric_cache_metas.capacity()
           * sizeof(logline_value_meta))
        + (this->lf_metric_cache_name_metas.size()
           * (sizeof(intern_string_t) + sizeof(cached_metric_meta)));

    // Whatever eval_for() batched during the loop above is this file's, and
    // this is the last chance to send it before the caller moves on.
    lnav::log::watch::flush_pending();

    return retval;
}

std::pair<logfile::iterator, logfile::iterator>
logfile::message_lines(iterator ll)
{
    auto starting_ll = ll;
    while (starting_ll != this->begin()) {
        if (!starting_ll->is_continued()) {
            break;
        }
        --starting_ll;
    }
    auto ending_ll = starting_ll;
    while (ending_ll != this->end()) {
        if (ending_ll->is_sub_line()) {
            break;
        }
        if (!ending_ll->is_continued()) {
            break;
        }
        ++ending_ll;
    }
    return std::make_pair(starting_ll, ending_ll);
}

size_t
logfile::message_line_count(const_iterator ll) const
{
    size_t retval = 1;
    for (auto next = std::next(ll); next != this->end() && next->is_continued();
         ++next)
    {
        retval += 1;
    }
    return retval;
}

Result<shared_buffer_ref, std::string>
logfile::read_line(iterator ll, subline_options opts)
{
    try {
        const auto sub_line = this->sub_line_index(ll);

        if (this->lf_format && this->lf_format->lf_formatted_lines) {
            // The other lines of a multi-line rendering are served from the
            // format's cache, so the raw message does not need to be read.
            if (this->lf_format->has_cached_subline(*ll, opts)) {
                shared_buffer_ref sbr;

                this->lf_format->get_subline(
                    this->get_format_file_state(), *ll, sub_line, sbr, opts);
                return Ok(std::move(sbr));
            }

            auto raw_read_res = this->read_raw_message(this->message_start(ll));
            if (raw_read_res.isErr()) {
                return Err(raw_read_res.unwrapErr());
            }
            auto sbr = raw_read_res.unwrap();
            sbr.rtrim(is_line_ending);
            auto& sbr_meta = sbr.get_metadata();
            if (opts.scrub_invalid_utf8 && !sbr_meta.m_valid_utf) {
                scrub_to_utf8(sbr.get_writable_data(), sbr.length());
                sbr_meta.m_valid_utf = true;
            }
            this->lf_format->get_subline(
                this->get_format_file_state(), *ll, sub_line, sbr, opts);
            return Ok(std::move(sbr));
        }

        auto get_range_res = this->get_file_range(ll, false);
        return this->lf_line_buffer.read_range(get_range_res)
            .map([&ll, &get_range_res, &opts, sub_line, this](auto sbr) {
                sbr.rtrim(is_line_ending);
                if (opts.scrub_invalid_utf8
                    && !get_range_res.fr_metadata.m_valid_utf)
                {
                    scrub_to_utf8(sbr.get_writable_data(), sbr.length());
                    sbr.get_metadata().m_valid_utf = true;
                }

                if (this->lf_format != nullptr) {
                    this->lf_format->get_subline(this->get_format_file_state(),
                                                 *ll,
                                                 sub_line,
                                                 sbr,
                                                 opts);
                }
                return sbr;
            });
    } catch (const line_buffer::error& e) {
        return Err(std::error_code{e.e_err, std::generic_category()}.message());
    }
}

Result<logfile::read_file_result, std::string>
logfile::read_file(read_format_t format)
{
    if (this->lf_stat.st_size > line_buffer::MAX_LINE_BUFFER_SIZE) {
        return Err(std::string("file is too large to read"));
    }

    auto retval = read_file_result{};
    retval.rfr_content.reserve(this->lf_stat.st_size);

    if (format == read_format_t::with_framing) {
        retval.rfr_content.append(this->lf_line_buffer.get_piper_header_size(),
                                  '\x16');
    }
    for (auto iter = this->begin(); iter != this->end(); ++iter) {
        const auto fr = this->get_file_range(iter);
        retval.rfr_range.fr_metadata |= fr.fr_metadata;
        retval.rfr_range.fr_size = fr.next_offset();
        auto sbr = TRY(this->lf_line_buffer.read_range(fr));

        if (format == read_format_t::with_framing
            && this->lf_line_buffer.is_piper())
        {
            retval.rfr_content.append(22, '\x16');
        }
        retval.rfr_content.append(sbr.get_data(), sbr.length());
        if ((file_ssize_t) retval.rfr_content.size() < this->lf_stat.st_size) {
            retval.rfr_content.push_back('\n');
        }
    }

    return Ok(std::move(retval));
}

Result<shared_buffer_ref, std::string>
logfile::read_range(const file_range& fr)
{
    try {
        return this->lf_line_buffer.read_range(fr);
    } catch (const line_buffer::error& e) {
        return Err(std::error_code{e.e_err, std::generic_category()}.message());
    }
}

size_t
logfile::get_line_number(const_iterator ll) const
{
    const auto index = (size_t) std::distance(this->begin(), ll);

    if (this->lf_format == nullptr || !this->lf_format->lf_formatted_lines) {
        return index + 1;
    }

    // Counting from the last answer makes a scan in either direction cost a
    // step per line instead of a walk from the start.
    auto memo = this->lf_line_number_memo;
    if (memo.lnm_index > this->lf_index.size()
        || (index < memo.lnm_index && index < memo.lnm_index - index))
    {
        memo = {};
    }

    auto retval = memo.lnm_line_number;
    if (index >= memo.lnm_index) {
        for (auto lpc = memo.lnm_index; lpc < index; ++lpc) {
            if (!this->lf_index[lpc].is_sub_line()) {
                retval += 1;
            }
        }
    } else {
        for (auto lpc = index; lpc < memo.lnm_index; ++lpc) {
            if (!this->lf_index[lpc].is_sub_line()) {
                retval -= 1;
            }
        }
    }
    this->lf_line_number_memo = {index, retval};

    return retval;
}

logfile::const_iterator
logfile::find_line_number(size_t line_number) const
{
    if (line_number <= 1) {
        return this->begin();
    }

    if (this->lf_format == nullptr || !this->lf_format->lf_formatted_lines) {
        return this->begin() + std::min(line_number - 1, this->lf_index.size());
    }

    // The same counting as get_line_number(), forward from the last answer
    // when it is at or before the line, otherwise from the start.  The lines a
    // message is rendered into share the number of the message after them, so
    // the first line with the number may be one of those, but a message that
    // starts on the line is never before it.
    auto memo = this->lf_line_number_memo;
    if (memo.lnm_index > this->lf_index.size()
        || line_number < memo.lnm_line_number)
    {
        memo = {};
    }

    auto index = memo.lnm_index;
    auto retval = memo.lnm_line_number;
    while (index < this->lf_index.size() && retval < line_number) {
        if (!this->lf_index[index].is_sub_line()) {
            retval += 1;
        }
        index += 1;
    }
    if (retval < line_number) {
        return this->end();
    }
    // A sub-line before the line shares its number, so the first line with
    // the number is the one after the last non-sub-line.
    while (index > 0 && this->lf_index[index - 1].is_sub_line()) {
        index -= 1;
    }
    this->lf_line_number_memo = {index, retval};

    return this->begin() + index;
}

void
logfile::read_full_message(const_iterator ll,
                           shared_buffer_ref& msg_out,
                           read_message_options opts)
{
    require(!ll->is_sub_line());

#if 0
    log_debug(
        "%s: reading msg at %d", this->lf_filename_as_string.c_str(), ll->get_offset());
#endif

    msg_out.disown();
    auto mlr = this->message_byte_length(ll);
    auto range_for_line
        = file_range{ll->get_offset(), mlr.mlr_length, mlr.mlr_metadata};
    try {
        const auto truncated
            = range_for_line.fr_size > line_buffer::MAX_LINE_BUFFER_SIZE;
        if (truncated) {
            range_for_line.fr_size = line_buffer::MAX_LINE_BUFFER_SIZE;
        }
        if (opts.rmo_format == read_format_t::plain && mlr.mlr_line_count > 1
            && this->lf_line_buffer.is_piper())
        {
            this->lf_plain_msg_shared.invalidate_refs();
            this->lf_plain_msg_buffer.expand_to(mlr.mlr_length);
            this->lf_plain_msg_buffer.clear();
            auto curr_ll = ll;
            do {
                const auto curr_range = this->get_file_range(curr_ll, false);
                auto read_result
                    = this->lf_line_buffer.read_range(
                        curr_range, opts.rmo_direction, opts.rmo_read_ahead);

                if (curr_ll != ll) {
                    this->lf_plain_msg_buffer.push_back('\n');
                }
                if (read_result.isErr()) {
                    auto errmsg = read_result.unwrapErr();
                    log_error("%s:%zu:unable to read range %lld:%lld -- %s",
                              this->get_unique_path().c_str(),
                              std::distance(this->cbegin(), ll),
                              range_for_line.fr_offset,
                              range_for_line.fr_size,
                              errmsg.c_str());
                    return;
                }

                auto curr_buf = read_result.unwrap();
                this->lf_plain_msg_buffer.append(curr_buf.to_string_view());

                ++curr_ll;
            } while (curr_ll != this->end() && curr_ll->is_continued()
                     && !curr_ll->is_sub_line());
            msg_out.share(this->lf_plain_msg_shared,
                          this->lf_plain_msg_buffer.data(),
                          this->lf_plain_msg_buffer.size());
            // The lines' metadata, as the single read below gets: share()
            // leaves the defaults disown() set (valid UTF-8, no ANSI), so
            // erase_ansi() skipped these messages and invalid UTF-8 was
            // taken as valid.  The '\n's joining the lines change neither.
            msg_out.get_metadata() = range_for_line.fr_metadata;
        } else {
            auto read_result
                = this->lf_line_buffer.read_range(range_for_line,
                                                 opts.rmo_direction,
                                                 opts.rmo_read_ahead);

            if (read_result.isErr()) {
                auto errmsg = read_result.unwrapErr();
                log_error("%s:%zu:unable to read range %lld:%lld -- %s",
                          this->get_unique_path().c_str(),
                          std::distance(this->cbegin(), ll),
                          range_for_line.fr_offset,
                          range_for_line.fr_size,
                          errmsg.c_str());
                return;
            }
            msg_out = read_result.unwrap();
            msg_out.get_metadata() = range_for_line.fr_metadata;
            if (truncated && msg_out.get_metadata().m_valid_utf) {
                // The cut can fall inside a character, and the lines'
                // metadata says the bytes are valid UTF-8, which the readers
                // trust (erase_ansi(), PCRE without its own check).  So the
                // message ends at the last whole character instead.
                msg_out.narrow(0,
                               msg_out.to_string_fragment()
                                   .without_partial_codepoint()
                                   .length());
            }
        }
        if (this->lf_format.get() != nullptr) {
            subline_options sub_opts;
            sub_opts.full_message = true;
            sub_opts.erase_ansi = opts.rmo_erase_ansi;
            this->lf_format->get_subline(
                this->get_format_file_state(), *ll, 0, msg_out, sub_opts);
        }
        // A rendering format erased them along with its attrs, which leaves
        // m_has_ansi unset, so this is for the text formats.
        if (opts.rmo_erase_ansi) {
            msg_out.erase_ansi();
        }
    } catch (const line_buffer::error& e) {
        log_error("failed to read line");
    }
}

void
logfile::set_logline_observer(logline_observer* llo)
{
    if (llo != this->lf_logline_observer) {
        // The filter results in the lines are for the old observer's filters.
        for (auto& ll : this->lf_index) {
            ll.keep_filter_bits(0);
        }
    }
    this->lf_logline_observer = llo;
    if (llo != nullptr) {
        this->reobserve_from(this->begin());
    }
}

void
logfile::reobserve_from(iterator iter)
{
    if (this->lf_logline_observer == nullptr) {
        // Every line below is read only so the observer can be told about it,
        // so with no observer there is nothing to do.
        return;
    }

    // This is work starting, so it owns the flag from here.  An interrupted
    // indexing pass leaves it set, and only begin_indexing_progress() clears
    // it -- which runs from the pre-scan, not from here -- so without this a
    // filter change between the interrupt and the next pre-scan would break
    // out on the first line and leave the filter state unbuilt.
    this->lf_index_progress.ip_abort.store(false, std::memory_order_relaxed);
    // In bytes, like the indexing pass, since the file list draws the
    // offset as a size.
    this->lf_index_progress.ip_total.store(this->lf_index_size,
                                           std::memory_order_relaxed);
    // Asked once, since the filter stack it answers for can't change while
    // this runs.
    const auto observer_wants_text
        = this->lf_logline_observer->logline_wants_text();

    for (; iter != this->end(); ++iter) {
        if (iter->is_sub_line()) {
            continue;
        }

        this->lf_index_progress.ip_offset.store(iter->get_offset(),
                                                std::memory_order_relaxed);
        if (this->lf_index_progress.ip_abort.load(std::memory_order_relaxed)) {
            break;
        }

        // As in the indexing pass, the line is only read if the observer is
        // going to look at it, but the observer is still told about the line.
        shared_buffer_ref sbr;
        if (observer_wants_text) {
            auto read_res = this->read_range(this->get_file_range(iter, false));
            if (read_res.isErr()) {
                continue;
            }
            sbr = read_res.unwrap();
            sbr.rtrim(is_line_ending);
            sbr.erase_ansi();
        }

        auto iter_end = iter + 1;
        while (iter_end != this->end() && iter_end->is_sub_line()) {
            ++iter_end;
        }
        this->lf_logline_observer->logline_new_lines(
            *this, iter, iter_end, sbr);
    }
    this->lf_index_progress.ip_offset.store(this->lf_index_size,
                                            std::memory_order_relaxed);
    this->lf_logline_observer->logline_eof(*this);
}

void
logfile::begin_indexing_progress()
{
    auto prog = this->get_index_progress();

    this->lf_index_progress.ip_offset.store(0, std::memory_order_relaxed);
    this->lf_index_progress.ip_start.store(prog ? prog->first : 0,
                                           std::memory_order_relaxed);
    this->lf_index_progress.ip_total.store(prog ? prog->second : 0,
                                           std::memory_order_relaxed);
    this->lf_index_progress.ip_done.store(false, std::memory_order_relaxed);
    this->lf_index_progress.ip_abort.store(false, std::memory_order_relaxed);
}

void
logfile::begin_reobserve_progress(iterator iter)
{
    const auto start = iter == this->end() ? this->lf_index_size
                                           : iter->get_offset();

    this->lf_index_progress.ip_offset.store(start, std::memory_order_relaxed);
    // The lines before the start keep their filter state, so only they count
    // as done; ip_start otherwise holds whatever the last indexing pass left,
    // which is the whole file once it has been indexed.
    this->lf_index_progress.ip_start.store(start, std::memory_order_relaxed);
    this->lf_index_progress.ip_total.store(this->lf_index_size,
                                           std::memory_order_relaxed);
    this->lf_index_progress.ip_done.store(false, std::memory_order_relaxed);
    this->lf_index_progress.ip_abort.store(false, std::memory_order_relaxed);
}

std::filesystem::path
logfile::get_path() const
{
    return this->lf_filename;
}

const logline_value_stats*
logfile::stats_for_value(intern_string_t name) const
{
    const logline_value_stats* retval = nullptr;
    if (this->lf_format != nullptr) {
        auto index_opt = this->lf_format->stats_index_for_value(name);
        if (index_opt.has_value()) {
            retval = &this->lf_value_stats[index_opt.value()];
        }
    }

    return retval;
}

size_t
logfile::rollback_start() const
{
    if (this->lf_index.empty()) {
        return 0;
    }

    auto retval = this->lf_index.size() - 1;
    while (retval > 0 && this->lf_index[retval].is_sub_line()) {
        retval -= 1;
    }
    if (this->lf_format != nullptr
        && this->lf_format->lf_file_type == log_format::file_type_t::TABULAR)
    {
        // The lines of a row whose quoted cell spans lines are scanned
        // together, and a later line can give the earlier ones their time,
        // so the whole row is scanned again.
        while (retval > 0 && this->lf_index[retval].is_continued()) {
            retval -= 1;
        }
    }

    return retval;
}

void
logfile::reset_metric_cache()
{
    this->lf_metric_cache.reset();
    this->lf_staged_metric_samples.clear();
    this->lf_metric_cache_metas.clear();
    this->lf_metric_cache_metas_visibility = std::nullopt;
    this->lf_metric_cache_name_metas.clear();
}

void
logfile::rollback_metric_cache(size_t line_count)
{
    auto& staged = this->lf_staged_metric_samples;
    while (!staged.empty() && staged.back().sms_line >= line_count) {
        staged.pop_back();
    }
    if (this->lf_metric_cache.row_count() > this->lf_index_base + line_count) {
        // Only lines that were staged are expected to be rolled back.
        log_warning("%s: metric cache has rows past the rollback, disabling",
                    this->lf_filename_as_string.c_str());
        this->lf_metric_cache.disable();
        staged.clear();
    }
}

void
logfile::update_metric_cache(scan_batch_context& sbc)
{
    auto& staged = this->lf_staged_metric_samples;
    auto& batch = sbc.sbc_metric_samples;
    auto& cache = this->lf_metric_cache;
    if (cache.get_layout() == metric_cache::layout_t::disabled) {
        staged.clear();
        batch.clear();
        return;
    }
    if (cache.get_layout() == metric_cache::layout_t::none) {
        if (this->lf_format == nullptr) {
            // The samples wait until the format is known.
            staged.insert(staged.end(),
                          std::make_move_iterator(batch.begin()),
                          std::make_move_iterator(batch.end()));
            batch.clear();
            return;
        }
        if (!this->lf_format->scans_metric_samples()
            || this->lf_index_base != 0)
        {
            cache.disable();
            staged.clear();
            batch.clear();
            return;
        }
        if (this->lf_format->metrics_are_columns()) {
            this->lf_metric_cache_metas = this->lf_format->get_value_metadata();
            cache.set_columns(this->lf_metric_cache_metas.size());
        } else {
            cache.set_name_value();
        }
        if (!cache.is_active()) {
            staged.clear();
            batch.clear();
            return;
        }
        log_info("%s: caching metric samples (%s)",
                 this->lf_filename_as_string.c_str(),
                 this->lf_format->metrics_are_columns() ? "columns"
                                                        : "name/value");
    }

    // The samples of a line that a format found while working out the
    // file's format can come after those of later lines.
    const auto by_line = [](const auto& lhs, const auto& rhs) {
        return lhs.sms_line < rhs.sms_line;
    };
    if (!std::is_sorted(staged.begin(), staged.end(), by_line)) {
        std::stable_sort(staged.begin(), staged.end(), by_line);
    }
    if (!std::is_sorted(batch.begin(), batch.end(), by_line)) {
        std::stable_sort(batch.begin(), batch.end(), by_line);
    }
    // The staged samples are of the lines before the batch's, so they are
    // read first and then the batch, without copying the batch.  When the
    // two overlap, they are merged into the batch.
    if (!staged.empty() && !batch.empty()
        && batch.front().sms_line <= staged.back().sms_line)
    {
        batch.insert(batch.begin(),
                     std::make_move_iterator(staged.begin()),
                     std::make_move_iterator(staged.end()));
        staged.clear();
        std::stable_sort(batch.begin(), batch.end(), by_line);
    }

    // The last message is rolled back by the next rebuild, so its samples
    // stay staged.
    const auto end_line = this->rollback_start();
    auto line = cache.row_count() - this->lf_index_base;
    size_t staged_pos = 0;
    size_t batch_pos = 0;
    while (staged_pos < staged.size() && staged[staged_pos].sms_line < line) {
        ++staged_pos;
    }
    while (batch_pos < batch.size() && batch[batch_pos].sms_line < line) {
        ++batch_pos;
    }
    // Pushes the row for `line` from `samples`, if they have its samples.
    const auto push_from = [&cache, &line](
                               const std::vector<scanned_metric_sample>& samples,
                               size_t& pos) {
        if (pos >= samples.size() || samples[pos].sms_line != line) {
            return false;
        }
        auto row_end = pos;
        while (row_end < samples.size() && samples[row_end].sms_line == line)
        {
            ++row_end;
        }
        cache.push_row(samples.data() + pos, samples.data() + row_end);
        pos = row_end;
        return true;
    };
    for (; line < end_line; ++line) {
        if (!push_from(staged, staged_pos) && !push_from(batch, batch_pos)) {
            const auto* none = batch.data() + batch_pos;
            cache.push_row(none, none);
        }
    }
    staged.erase(staged.begin(), staged.begin() + staged_pos);
    staged.insert(staged.end(),
                  std::make_move_iterator(batch.begin() + batch_pos),
                  std::make_move_iterator(batch.end()));
    batch.clear();
}

bool
logfile::get_cached_metric_values(size_t line_number,
                                  std::vector<logline_value>& out) const
{
    const auto& cache = this->lf_metric_cache;
    const auto row = this->lf_index_base + line_number;
    if (!cache.is_active() || this->lf_format == nullptr
        || row >= cache.row_count() || !cache.is_known(row))
    {
        return false;
    }

    out.clear();
    const auto columns = this->lf_format->metrics_are_columns();
    if (this->lf_metric_cache_names_format != this->lf_format.get()) {
        this->lf_metric_cache_name_metas.clear();
        this->lf_metric_cache_names_format = this->lf_format.get();
    }
    const auto visibility = log_format::get_field_visibility_generation();
    if (columns && this->lf_metric_cache_metas_visibility != visibility) {
        // The user can hide a column at any time, and the format's field
        // states include the hides made through its other instances.
        const auto states = this->lf_format->get_field_states();
        for (auto& meta : this->lf_metric_cache_metas) {
            auto state_iter = states.find(meta.lvm_name);
            if (state_iter == states.end()) {
                continue;
            }
            meta.lvm_hidden = state_iter->second.lvm_hidden;
            meta.lvm_user_hidden = state_iter->second.lvm_user_hidden;
        }
        this->lf_metric_cache_metas_visibility = visibility;
    }
    cache.for_each_sample(row, [this, &out, columns](
                                    size_t column,
                                    intern_string_t name,
                                    const lnav::cell_container::cursor& value) {
        auto meta = [&]() -> logline_value_meta {
            if (columns) {
                return this->lf_metric_cache_metas[column];
            }
            auto iter = this->lf_metric_cache_name_metas.find(name);
            if (iter == this->lf_metric_cache_name_metas.end()) {
                auto lvm = this->lf_format->get_metric_meta(name);
                if (!lvm) {
                    lvm = logline_value_meta(name,
                                             value_kind_t::VALUE_FLOAT);
                }
                iter = this->lf_metric_cache_name_metas
                           .emplace(name,
                                    cached_metric_meta{
                                        std::move(lvm.value()),
                                        this->lf_format->get_metric_hidden_source(
                                            name),
                                    })
                           .first;
            }
            auto retval = iter->second.cmm_meta;
            // The user can hide the field the samples come from at any time.
            if (iter->second.cmm_hidden_source != nullptr) {
                retval.lvm_hidden = iter->second.cmm_hidden_source->lvm_hidden;
                retval.lvm_user_hidden
                    = iter->second.cmm_hidden_source->lvm_user_hidden;
            }
            return retval;
        }();
        switch (value.get_type()) {
            case lnav::cell_type::CT_NULL:
                out.emplace_back(meta);
                break;
            case lnav::cell_type::CT_INTEGER:
                out.emplace_back(meta, value.get_int());
                break;
            case lnav::cell_type::CT_FLOAT:
                if (value.has_float_text()) {
                    meta.lvm_unit_suffix
                        = intern_string::lookup(value.get_float_as_text());
                }
                out.emplace_back(meta, value.get_float());
                break;
            case lnav::cell_type::CT_TEXT:
                out.emplace_back(meta, value.get_text().to_string());
                out.back().lv_meta.lvm_kind = value_kind_t::VALUE_TEXT;
                break;
        }
    });

    return true;
}

const logline_value_stats*
logfile::stats_for_metric(intern_string_t name) const
{
    if (this->lf_format == nullptr) {
        return nullptr;
    }
    if (this->lf_format->metrics_are_columns()) {
        return this->stats_for_value(name);
    }

    return this->lf_metrics.stats_for(name);
}

const logfile::metric_display_widths&
logfile::widths_for_display(const metric_display_def& mdd) const
{
    static constexpr size_t MIN_COLUMN_WIDTH = 10;

    auto& [generation, widths] = this->lf_metric_display_widths;
    if (generation != this->lf_metrics.get_generation()) {
        generation = this->lf_metrics.get_generation();
        widths.clear();
    }
    // Keyed by the label too, since it is part of the line's width.
    auto key = mdd.mdd_name;
    key.push_back('\0');
    key.append(mdd.get_label());
    auto iter = widths.find(key);
    if (iter != widths.end()) {
        return iter->second;
    }

    struct series_times {
        intern_string_t st_name;
        std::optional<metric_table::time_range> st_times;
    };
    size_t value_width = MIN_COLUMN_WIDTH;
    std::vector<series_times> series;
    for (const auto& name : this->lf_metrics.get_names()) {
        if (!mdd.matches(name.to_string_fragment())) {
            continue;
        }
        series.emplace_back(
            series_times{name, this->lf_metrics.time_range_for(name)});
        const auto* stats = this->lf_metrics.stats_for(name);
        if (stats != nullptr) {
            value_width
                = std::max(value_width, static_cast<size_t>(stats->lvs_width));
        }
    }

    // Each series goes in the first column whose series were all sampled
    // before it was, taking them by when they were first sampled, which
    // uses as few columns as the overlaps allow.  The sort is stable, so
    // series sampled at the same times keep the order they were seen in.
    std::stable_sort(series.begin(),
                     series.end(),
                     [](const series_times& lhs, const series_times& rhs) {
                         if (!lhs.st_times || !rhs.st_times) {
                             return lhs.st_times.has_value()
                                 && !rhs.st_times.has_value();
                         }
                         return lhs.st_times->tr_first < rhs.st_times->tr_first;
                     });
    std::vector<metric_display_column> columns;
    std::vector<std::optional<std::chrono::microseconds>> columns_last;
    for (const auto& st : series) {
        auto col = columns.size();
        if (st.st_times) {
            for (size_t lpc = 0; lpc < columns.size(); lpc++) {
                if (columns_last[lpc]
                    && columns_last[lpc].value() < st.st_times->tr_first)
                {
                    col = lpc;
                    break;
                }
            }
        }
        if (col == columns.size()) {
            columns.emplace_back();
            columns_last.emplace_back();
        }
        columns[col].mdc_series.emplace_back(st.st_name);
        columns_last[col] = st.st_times
            ? std::make_optional(st.st_times->tr_last)
            : std::nullopt;
    }

    // The series' labels tell columns apart, so they are only needed when
    // there is more than one.
    size_t line_width = 0;
    for (auto& column : columns) {
        column.mdc_label = mdd.get_label();
        if (columns.size() > 1 && column.mdc_series.size() == 1) {
            const auto name = column.mdc_series.front().to_string_fragment();
            column.mdc_label.append(name.data() + mdd.mdd_name.size(),
                                    name.length() - mdd.mdd_name.size());
        }
        // Each cell is "  " + label + '=' + the padded value.
        line_width += 3 + column.mdc_label.size() + value_width;
    }
    if (columns.empty()) {
        line_width = 3 + mdd.get_label().size() + value_width;
    }

    return widths
        .emplace(
            key,
            metric_display_widths{value_width, line_width, std::move(columns)})
        .first->second;
}

size_t
logfile::metric_display_width(const metric_display_def& mdd) const
{
    return this->widths_for_display(mdd).mdw_value;
}

size_t
logfile::metric_display_line_width(const metric_display_def& mdd) const
{
    return this->widths_for_display(mdd).mdw_line;
}

const std::vector<logfile::metric_display_column>&
logfile::metric_display_columns(const metric_display_def& mdd) const
{
    return this->widths_for_display(mdd).mdw_columns;
}

bool
logfile::is_metric_on_line(intern_string_t name) const
{
    auto* format = this->lf_format.get();
    if (format == nullptr) {
        return false;
    }

    if (format->metrics_are_columns()) {
        // A column the user hid is in the field states, as :hide-fields
        // left it.
        const auto states = format->get_field_states();
        const auto iter = states.find(name);
        return iter == states.end() || !iter->second.is_hidden();
    }

    const auto meta = format->get_metric_meta(name);
    if (meta && meta->is_hidden()) {
        return false;
    }

    const auto* display = format->get_metric_display();
    if (display != nullptr) {
        for (const auto& mdd : *display) {
            for (const auto& column : this->metric_display_columns(mdd)) {
                if (std::find(column.mdc_series.begin(),
                              column.mdc_series.end(),
                              name)
                    != column.mdc_series.end())
                {
                    return true;
                }
            }
        }
        return false;
    }

    const auto* stats = this->stats_for_metric(name);
    if (stats == nullptr || stats->lvs_count == 0) {
        return false;
    }
    const auto sf = name.to_string_fragment();
    if (format->is_metric_shown(sf)) {
        return true;
    }
    return stats->lvs_min_value < stats->lvs_max_value
        && !format->is_metric_hidden(sf);
}

std::optional<double>
logfile::metric_sample_number(const logline_value& lv)
{
    switch (lv.lv_meta.lvm_kind) {
        case value_kind_t::VALUE_INTEGER:
            return static_cast<double>(lv.lv_value.i);
        case value_kind_t::VALUE_FLOAT:
            return lv.lv_value.d;
        default:
            return std::nullopt;
    }
}

std::optional<logline_value>
logfile::metric_sample_as_shown(uint64_t line_number,
                                const logline_value& sample)
{
    if (this->lf_format == nullptr || this->lf_format->metrics_are_columns()
        || !this->lf_metrics.is_counter(sample.lv_meta.lvm_name))
    {
        return sample;
    }

    if (line_number >= this->lf_index.size()) {
        return std::nullopt;
    }

    const auto time
        = this->lf_index[line_number].get_time<std::chrono::microseconds>();
    const auto generation = this->lf_metrics.get_generation();
    if (!this->lf_metric_prev_totals
        || this->lf_metric_prev_totals->mpt_time != time
        || this->lf_metric_prev_totals->mpt_generation != generation)
    {
        auto& mpt = this->lf_metric_prev_totals.emplace();
        mpt.mpt_time = time;
        mpt.mpt_generation = generation;

        const auto line_at = [this](size_t pos) -> size_t {
            return this->lf_time_order.empty() ? pos : this->lf_time_order[pos];
        };
        auto pos = this->time_order_lower_bound(time);
        if (pos > 0) {
            const auto prev_time = this->lf_index[line_at(pos - 1)]
                                       .get_time<std::chrono::microseconds>();
            // The lines at prev_time, each with its distance back from pos.
            // When a name repeats, the line nearest the start of the time
            // order wins, i.e. the one with the largest distance.
            struct prev_sample {
                size_t ps_line;
                size_t ps_distance;
            };
            std::vector<prev_sample> prev_samples;
            for (size_t distance = 1; distance <= pos; distance++) {
                const auto prev_line = line_at(pos - distance);
                const auto& ll = this->lf_index[prev_line];
                if (ll.get_time<std::chrono::microseconds>() != prev_time) {
                    break;
                }
                if (ll.is_continued() || ll.is_ignored()) {
                    continue;
                }
                prev_samples.push_back({prev_line, distance});
            }
            // Read them in file order: going backwards through a file costs
            // the line buffer a reload for every line, and for a compressed
            // file each reload inflates from an earlier sync point.
            std::sort(prev_samples.begin(),
                      prev_samples.end(),
                      [](const auto& lhs, const auto& rhs) {
                          return lhs.ps_line < rhs.ps_line;
                      });

            std::unordered_map<intern_string_t, size_t, intern_hasher>
                total_distances;
            string_attrs_t sa;
            logline_value_vector values;
            std::vector<logline_value> scratch;
            std::vector<logline_value> cached;
            for (const auto& ps : prev_samples) {
                const std::vector<logline_value>* samples = &cached;
                if (!this->get_cached_metric_values(ps.ps_line, cached)) {
                    auto read_res
                        = this->read_line(this->begin() + ps.ps_line);
                    if (read_res.isErr()) {
                        continue;
                    }
                    sa.clear();
                    values.clear();
                    values.lvv_sbr = read_res.unwrap();
                    this->lf_format->annotate(this, ps.ps_line, sa, values);
                    samples
                        = &this->lf_format->get_metric_values(values, scratch);
                }
                for (const auto& lv : *samples) {
                    auto total = metric_sample_number(lv);
                    if (!total) {
                        continue;
                    }
                    auto [iter, inserted] = total_distances.try_emplace(
                        lv.lv_meta.lvm_name, ps.ps_distance);
                    if (!inserted && iter->second > ps.ps_distance) {
                        continue;
                    }
                    iter->second = ps.ps_distance;
                    mpt.mpt_totals[lv.lv_meta.lvm_name] = total.value();
                }
            }
        }
    }

    std::optional<double> prev;
    const auto& totals = this->lf_metric_prev_totals->mpt_totals;
    auto iter = totals.find(sample.lv_meta.lvm_name);
    if (iter != totals.end()) {
        prev = iter->second;
    }

    return this->metric_sample_as_shown(sample, prev);
}

std::optional<logline_value>
logfile::metric_sample_as_shown(const logline_value& sample,
                                std::optional<double> prev_total) const
{
    if (this->lf_format == nullptr || this->lf_format->metrics_are_columns()
        || !this->lf_metrics.is_counter(sample.lv_meta.lvm_name))
    {
        return sample;
    }

    const auto total = metric_sample_number(sample);
    if (!total || !prev_total) {
        return std::nullopt;
    }

    // A total that went down was reset, e.g. by a restart, so the new value
    // is all that was counted since.
    auto retval = sample;
    retval.lv_meta.lvm_kind = value_kind_t::VALUE_FLOAT;
    retval.lv_value.d = total.value() < prev_total.value()
        ? total.value()
        : total.value() - prev_total.value();
    // The text in the file is the total, not the change.
    retval.lv_origin = line_range{};

    return retval;
}

std::vector<intern_string_t>
logfile::get_metric_names() const
{
    std::vector<intern_string_t> retval;

    if (this->lf_format == nullptr || !this->lf_format->lf_is_metric) {
        return retval;
    }
    if (!this->lf_format->metrics_are_columns()) {
        return this->lf_metrics.get_names();
    }
    for (const auto& meta : this->lf_format->get_value_metadata()) {
        retval.emplace_back(meta.lvm_name);
    }

    return retval;
}

logfile::message_length_result
logfile::message_byte_length(const_iterator ll, bool include_continues)
{
    auto next_line = ll;
    file_range::metadata meta;
    file_ssize_t retval;
    size_t line_count = 0;

    if (!include_continues && this->lf_next_line_cache) {
        if (ll->get_offset() == (*this->lf_next_line_cache).first) {
            return {
                (file_ssize_t) this->lf_next_line_cache->second,
                1,
                {ll->is_valid_utf(), ll->has_ansi()},
            };
        }
    }

    do {
        line_count += 1;
        meta.m_valid_utf = meta.m_valid_utf && next_line->is_valid_utf();
        meta.m_has_ansi = meta.m_has_ansi || next_line->has_ansi();
        ++next_line;
    } while ((next_line != this->end())
             && ((ll->get_offset() == next_line->get_offset())
                 || (include_continues && next_line->is_continued())));
    if (next_line == this->end()) {
        if (this->lf_upper_bound_size) {
            retval = this->lf_upper_bound_size.value() - ll->get_offset();
        } else if (this->lf_index_size > ll->get_offset()) {
            retval = this->lf_index_size - ll->get_offset();
        } else if (ll->get_offset()
                   == this->lf_last_line_info.li_file_range.fr_offset)
        {
            retval = this->lf_last_line_info.li_file_range.fr_size;
        } else {
            retval = 0;
        }
        if (retval > line_buffer::MAX_LINE_BUFFER_SIZE) {
            retval = line_buffer::MAX_LINE_BUFFER_SIZE;
        }
        if (retval > 0 && !this->lf_last_line_info.li_partial) {
            retval -= 1;
        }
        require_ge(retval, 0);
    } else {
        retval = next_line->get_offset() - ll->get_offset() - 1;
        if (!include_continues) {
            this->lf_next_line_cache
                = std::make_optional(std::make_pair(ll->get_offset(), retval));
        }
        require_ge(retval, 0);
    }

    return {retval, line_count, meta};
}

Result<shared_buffer_ref, std::string>
logfile::read_raw_message(const_iterator ll)
{
    require(!ll->is_sub_line());

    auto ending_ll = std::next(ll);
    while (ending_ll != this->end()) {
        if (!ending_ll->is_continued()) {
            // hit the next log message
            break;
        }
        if (ending_ll->is_sub_line()) {
            // hit a synthesized line
            break;
        }
        ++ending_ll;
    }

    auto line_count = std::distance(ll, ending_ll);
    if (line_count == 1) {
        const auto curr_range = this->get_file_range(ll, false);
        auto read_res = this->lf_line_buffer.read_range(
            curr_range, line_buffer::scan_direction::forward);
        if (read_res.isErr()) {
            return Err(read_res.unwrapErr());
        }
        auto sbr = read_res.unwrap();
        sbr.rtrim(is_line_ending);
        return Ok(std::move(sbr));
    }

    this->lf_plain_msg_shared.invalidate_refs();
    this->lf_plain_msg_buffer.clear();

    auto curr_ll = ll;
    while (curr_ll != ending_ll) {
        const auto curr_range = this->get_file_range(curr_ll, false);
        auto read_res = this->lf_line_buffer.read_range(
            curr_range, line_buffer::scan_direction::forward);
        if (read_res.isErr()) {
            return Err(read_res.unwrapErr());
        }
        auto sbr = read_res.unwrap();

        if (this->lf_plain_msg_buffer.size() + sbr.length()
            > line_buffer::MAX_LINE_BUFFER_SIZE)
        {
            break;
        }

        this->lf_plain_msg_buffer.append(sbr.to_string_view());
        ++curr_ll;
        if (curr_ll != ending_ll) {
            this->lf_plain_msg_buffer.push_back('\n');
        }
    }

    shared_buffer_ref retval;
    retval.share(this->lf_plain_msg_shared,
                 this->lf_plain_msg_buffer.data(),
                 this->lf_plain_msg_buffer.size());
    return Ok(std::move(retval));
}

intern_string_t
logfile::get_format_name() const
{
    if (this->lf_format) {
        return this->lf_format->get_name();
    }

    return {};
}

logfile::const_iterator
logfile::find_from_time(const std::chrono::microseconds us) const
{
    return std::lower_bound(this->lf_index.begin(), this->lf_index.end(), us);
}

bool
logfile::mark_as_duplicate(const std::string& name)
{
    safe::WriteAccess<safe_notes> notes(this->lf_notes);

    if (notes->contains(note_type::duplicate)) {
        return false;
    }

    this->lf_indexing = false;
    this->lf_options.loo_is_visible = false;
    auto note_um
        = lnav::console::user_message::warning("hiding duplicate file")
              .with_reason(
                  attr_line_t("this file appears to have the same content as ")
                      .append(lnav::roles::file(name)))
              .move();
    notes->insert(note_type::duplicate, note_um);
    return true;
}

void
logfile::adjust_content_time(int line, const timeval& tv, bool abs_offset)
{
    if (this->lf_time_offset == tv) {
        return;
    }

    auto old_time = this->lf_time_offset;

    this->lf_time_offset_line = line;
    if (abs_offset) {
        this->lf_time_offset = tv;
    } else {
        timeradd(&old_time, &tv, &this->lf_time_offset);
    }
    for (auto& iter : *this) {
        timeval curr, diff, new_time;

        curr = iter.get_timeval();
        timersub(&curr, &old_time, &diff);
        timeradd(&diff, &this->lf_time_offset, &new_time);
        iter.set_time(new_time);
    }
    // The ids' time ranges are used to find their messages, so they have to
    // move with them.
    const auto delta_us = to_us(this->lf_time_offset) - to_us(old_time);
    this->lf_opids.writeAccess()->shift_times(delta_us);
    this->lf_thread_ids.writeAccess()->shift_times(delta_us);
    ID_EDITS += 1;
    this->reset_time_order();
    this->lf_sort_needed = true;
    this->lf_index_generation += 1;
}

std::filesystem::path
logfile::get_path_for_key() const
{
    if (this->lf_options.loo_temp_dev == 0 && this->lf_options.loo_temp_ino == 0
        && this->lf_line_buffer.is_piper())
    {
        return this->lf_actual_path.value_or(this->lf_filename);
    }
    return this->lf_filename;
}

std::string
logfile::get_stub_key() const
{
    if (!this->lf_options.loo_scan_key.empty()) {
        return this->lf_options.loo_scan_key;
    }

    return this->lf_actual_path.value_or(this->lf_filename).string();
}

void
logfile::set_filename(const std::string& filename)
{
    if (this->lf_filename != filename) {
        this->lf_filename = filename;
        this->lf_filename_as_string = this->lf_filename.string();
        std::filesystem::path p(filename);
        this->lf_basename = p.filename();
    }
}

logfile::details
logfile::get_details() const
{
    details retval;

    retval.d_path = this->lf_filename;
    retval.d_actual_path = this->lf_actual_path;
    retval.d_glob_pattern = this->lf_options.loo_glob_pattern;
    if (this->lf_options.loo_child_poller) {
        const auto& cp = *this->lf_options.loo_child_poller;
        retval.d_child_command = details::child_command{
            cp.get_description(),
            cp.is_alive(),
            cp.get_exit_status(),
        };
    }
    retval.d_text_format = this->get_text_format();
    retval.d_mtime = this->lf_stat.st_mtime;
    retval.d_size = this->lf_index_size;
    if (this->is_compressed()) {
        retval.d_compressed_size = this->lf_stat.st_size;
    }
    retval.d_lines = this->size();
    retval.d_activity = this->lf_activity;
    if (this->lf_format != nullptr && this->size() > 0) {
        retval.d_times = details::times{
            this->get_content_time_range(),
            this->lf_options.loo_time_range,
            this->lf_time_scanner.dts_base_time,
            this->lf_anchor_time,
        };
    }
    if (this->lf_file_options) {
        const auto& [path, file_options] = this->lf_file_options.value();

        retval.d_options_path = path;
        if (file_options.fo_default_zone.pp_value != nullptr) {
            retval.d_timezone = file_options.fo_default_zone.pp_value->name();
        }
    }
    retval.d_provenance = this->lf_options.loo_source;
    retval.d_include_in_session = this->lf_options.loo_include_in_session;
    retval.d_detect_format = this->lf_options.loo_detect_format;
    retval.d_init_location = this->lf_options.loo_init_location;
    if (this->lf_format != nullptr) {
        retval.d_format_name = this->lf_format->get_name();
    }
    retval.d_format_match_messages = this->lf_format_match_messages;
    retval.d_decompress_error = this->get_decompress_error();
    retval.d_notes = this->get_notes();
    retval.d_invalid_lines = this->lf_invalid_lines;
    retval.d_time_rollovers = this->lf_time_rollover_info;

    return retval;
}

time_t
logfile::get_origin_mtime() const
{
    if (!this->is_valid_filename()) {
        struct stat st;
        if (lnav::filesystem::statp(this->lf_filename, &st) == 0) {
            return st.st_mtime;
        }
    }

    return this->lf_stat.st_mtime;
}

struct timeval
logfile::original_line_time(iterator ll)
{
    if (this->is_time_adjusted()) {
        auto line_time = ll->get_timeval();
        timeval retval;

        timersub(&line_time, &this->lf_time_offset, &retval);
        return retval;
    }

    return ll->get_timeval();
}

std::optional<std::pair<file_off_t, file_ssize_t>>
logfile::get_index_progress() const
{
    const auto lb_size = this->lf_line_buffer.get_file_size();
    if (lb_size != -1) {
        return std::make_pair(this->lf_index_size, lb_size);
    }

    if (this->is_compressed()) {
        const auto isize_opt = this->lf_line_buffer.uncompressed_size();

        if (isize_opt && isize_opt.value() > 0
            && this->lf_index_size <= isize_opt.value())
        {
            return std::make_pair(this->lf_index_size, isize_opt.value());
        }
        return std::nullopt;
    }

    return std::make_pair(this->lf_index_size,
                          static_cast<file_ssize_t>(this->lf_stat.st_size));
}

std::optional<logfile::const_iterator>
logfile::line_for_offset(file_off_t off) const
{
    struct cmper {
        bool operator()(const file_off_t& lhs, const logline& rhs) const
        {
            return lhs < rhs.get_offset();
        }

        bool operator()(const logline& lhs, const file_off_t& rhs) const
        {
            return lhs.get_offset() < rhs;
        }
    };

    if (this->lf_index.empty()) {
        return std::nullopt;
    }

    auto iter = std::lower_bound(
        this->lf_index.begin(), this->lf_index.end(), off, cmper{});
    if (iter == this->lf_index.end()) {
        if (this->lf_index.back().get_offset() <= off
            && off < this->lf_index_size)
        {
            return std::make_optional(iter);
        }
        return std::nullopt;
    }

    if (off < iter->get_offset() && iter != this->lf_index.begin()) {
        --iter;
    }

    return std::make_optional(iter);
}

void
logfile::dump_stats()
{
    const auto buf_stats = this->lf_line_buffer.consume_stats();

    if (buf_stats.empty()) {
        return;
    }
    log_info("memory usage:");
    log_info("  index=%zu", this->lf_index.capacity() * sizeof(logline));
    log_info("  value_stats=%zu",
             this->lf_value_stats.capacity() * sizeof(logline_value_stats));
    log_info("  plain_msg_buffer=%zu", this->lf_plain_msg_buffer.capacity());
    log_info("  allocator=%zu", this->lf_allocator.getNumBytesAllocated());
    log_info("  line_buffer=%zu", this->lf_line_buffer.get_byte_size());
    log_info("line buffer stats for file: %s",
             this->lf_filename_as_string.c_str());
    log_info("  file_size=%lld", this->lf_line_buffer.get_file_size());
    log_info("  buffer_size=%zu", this->lf_line_buffer.get_buffer_size());
    log_info("  buffer_capacity=%zu",
             this->lf_line_buffer.get_buffer_capacity());
    const auto buf_res = this->lf_line_buffer.get_buffer_residency();
    log_info("  buffer addr=%p capacity=%zu resident=%zu paged_out=%zu",
             buf_res.br_addr,
             buf_res.br_capacity,
             buf_res.br_resident,
             buf_res.br_paged_out);
    const auto alt_res = this->lf_line_buffer.get_alt_buffer_residency();
    if (alt_res) {
        log_info("  alt_buffer addr=%p capacity=%zu resident=%zu paged_out=%zu",
                 alt_res->br_addr,
                 alt_res->br_capacity,
                 alt_res->br_resident,
                 alt_res->br_paged_out);
    }
    log_info("  read_hist=[%4u %4u %4u %4u %4u %4u %4u %4u %4u %4u]",
             buf_stats.s_hist[0],
             buf_stats.s_hist[1],
             buf_stats.s_hist[2],
             buf_stats.s_hist[3],
             buf_stats.s_hist[4],
             buf_stats.s_hist[5],
             buf_stats.s_hist[6],
             buf_stats.s_hist[7],
             buf_stats.s_hist[8],
             buf_stats.s_hist[9]);
    log_info("  decompressions=%u", buf_stats.s_decompressions);
    log_info("  preads=%u", buf_stats.s_preads);
    log_info("  pread_bytes=%" PRIu64, buf_stats.s_pread_bytes);
    log_info("  preload_wait_time=%lld", buf_stats.s_preload_wait_time.count());
    log_info("  requested_preloads=%u", buf_stats.s_requested_preloads);
    log_info("  used_preloads=%u", buf_stats.s_used_preloads);
    log_info("  preload_bytes=%" PRIu64, buf_stats.s_preload_bytes);
    log_info("  dropped_preloads=%u", buf_stats.s_dropped_preloads);
    log_info("  hint_jumps=%u", buf_stats.s_hint_jumps);
    log_info("  hint_skipped_bytes=%" PRIu64, buf_stats.s_hint_skipped_bytes);
}

std::atomic<uint64_t> logfile::ID_EDITS{0};

void
logfile::set_logline_opid(uint32_t line_number, string_fragment opid)
{
    ID_EDITS += 1;
    if (line_number >= this->lf_index.size()) {
        log_error("invalid line number: %u", line_number);
        return;
    }

    auto bm_iter = this->lf_bookmark_metadata.find(line_number);
    if (bm_iter != this->lf_bookmark_metadata.end()) {
        if (bm_iter->second.bm_opid == opid) {
            return;
        }
    }

    auto write_opids = this->lf_opids.writeAccess();

    if (bm_iter != this->lf_bookmark_metadata.end()
        && !bm_iter->second.bm_opid.empty())
    {
        // The range to invalidate is the one for the opid being replaced.
        auto old_opid_iter = write_opids->los_opid_ranges.find(
            string_fragment::from_str(bm_iter->second.bm_opid));
        if (old_opid_iter != write_opids->los_opid_ranges.end()) {
            this->lf_invalidated_opids.insert(old_opid_iter->first);
        }
    }

    auto& ll = this->lf_index[line_number];
    auto log_us = ll.get_time<>();
    const auto opid_hf = string_key::from(opid);
    auto opid_iter
        = write_opids->insert_op(this->lf_allocator,
                                 opid_hf,
                                 log_us,
                                 timestamp_point_of_reference_t::end);
    auto& otr = opid_iter->second;

    otr.otr_level_stats.update_msg_count(ll.get_msg_level());
    this->lf_bookmark_metadata[line_number].bm_opid = opid.to_string();
    this->lf_may_have_user_opids = true;
}

void
logfile::clear_logline_opid(uint32_t line_number)
{
    ID_EDITS += 1;
    if (line_number >= this->lf_index.size()) {
        return;
    }

    auto iter = this->lf_bookmark_metadata.find(line_number);
    if (iter == this->lf_bookmark_metadata.end()) {
        return;
    }

    if (iter->second.bm_opid.empty()) {
        return;
    }

    auto& ll = this->lf_index[line_number];
    auto opid = std::move(iter->second.bm_opid);
    auto opid_sf = string_fragment::from_str(opid);

    if (iter->second.empty(bookmark_metadata::categories::any)) {
        this->lf_bookmark_metadata.erase(iter);
    }
    {
        auto writeOpids = this->lf_opids.writeAccess();

        auto otr_iter = writeOpids->los_opid_ranges.find(opid_sf);
        if (otr_iter == writeOpids->los_opid_ranges.end()) {
            return;
        }

        if (otr_iter->second.otr_range.tr_begin != ll.get_time<>()
            && otr_iter->second.otr_range.tr_end != ll.get_time<>())
        {
            otr_iter->second.otr_level_stats.update_msg_count(
                ll.get_msg_level(), -1);
            return;
        }

        this->lf_invalidated_opids.insert(otr_iter->first);
        writeOpids->los_opid_ranges.erase(otr_iter);
    }
}

size_t
logfile::estimated_remaining_lines() const
{
    if (this->lf_index.empty() || this->is_compressed()) {
        return 10;
    }

    const auto bytes_per_line = this->lf_index_size / this->lf_index.size();
    if (this->lf_index_size > this->lf_stat.st_size) {
        return 0;
    }
    const auto remaining_bytes = this->lf_stat.st_size - this->lf_index_size;

    return remaining_bytes / bytes_per_line;
}

bool
logfile::check_for_timestamp_anchor(scan_batch_context& sbc, string_fragment sf)
{
    thread_local auto anchor_md = lnav::pcre2pp::match_data::unitialized();

    auto retval = false;
    auto match_res = this->lf_format->lf_timestamp_anchor_pattern.pp_value
                         ->capture_from(sf)
                         .into(anchor_md)
                         .matches(PCRE2_NO_UTF_CHECK)
                         .ignore_error();
    if (!match_res) {
        return retval;
    }
    log_info("found anchor time for %s: %.*s",
             this->lf_filename_as_string.c_str(),
             sf.length(),
             sf.data());
    this->lf_anchor_time = to_file_line(this->lf_index.size() - 1);

    auto ts_sf = anchor_md[1];
    if (!ts_sf) {
        log_error("timestamp anchor pattern did not capture a value %s",
                  this->lf_filename_as_string.c_str());
        return retval;
    }

    date_time_scanner dts;
    exttm anchor_tm;
    timeval anchor_tv;
    const char* const anchor_time_fmts[] = {
        this->lf_format->lf_timestamp_anchor_format.c_str(),
        nullptr,
    };

    const auto* time_end = dts.scan(
        ts_sf->data(),
        ts_sf->length(),
        !this->lf_format->lf_timestamp_anchor_format.empty() ? anchor_time_fmts
                                                             : nullptr,
        &anchor_tm,
        anchor_tv,
        false);
    if (time_end == nullptr) {
        log_error("unable to parse anchor time for %s: %.*s",
                  this->lf_filename_as_string.c_str(),
                  ts_sf->length(),
                  ts_sf->data());
        return retval;
    }
    if (anchor_tm.et_flags & ETF_ZONE_SET) {
        // The scanner already applied the offset to anchor_tv, so it is UTC.
        log_info("anchor time for %s has timezone with offset: %ld",
                 this->lf_filename_as_string.c_str(),
                 anchor_tm.et_gmtoff);
        secs2tm(anchor_tv.tv_sec, &anchor_tm.et_tm);
    } else if (!(anchor_tm.et_flags & ETF_MACHINE_ORIENTED)) {
        // The anchor time is local without a zone, so we need to convert it
        // to UTC.
        auto anchor_s = std::chrono::seconds{anchor_tv.tv_sec};
        auto info = lnav::local_time_to_info(date::local_seconds{anchor_s});
        log_info(
            "anchor time for %s is not machine-oriented, so using local "
            "timezone: %lld %lld",
            this->lf_filename_as_string.c_str(),
            info.first.offset.count(),
            info.second.offset.count());
        anchor_tv.tv_sec -= info.first.offset.count();
        anchor_tm = {};
        secs2tm(anchor_tv.tv_sec, &anchor_tm.et_tm);
    }
    auto anchor_us_utc = to_us(anchor_tv);

    auto old_first_line_time_us = this->lf_index.front().get_time();
    // The last line contains the anchor.  Convert its time from local to UTC
    // and then find the difference.
    const auto time_offset = sbc.sbc_time_offset;
    auto last_line_time_local
        = this->lf_index.back().get_time<>() - time_offset;
    auto last_line_local_info = lnav::local_time_to_info(date::local_seconds{
        std::chrono::round<std::chrono::seconds>(last_line_time_local)});
    auto last_line_time_utc
        = last_line_time_local - last_line_local_info.first.offset;
    auto delta_us = last_line_time_utc - anchor_us_utc;
    // Based on the delta, find the new base time.
    auto old_base_utc = this->lf_time_scanner.dts_base_time;
    auto new_base_utc = old_base_utc - delta_us;
    // We need to process each line since its time might cross a zone boundary.
    for (auto& ll : this->lf_index) {
        // Work backwards from the line's local time to UTC and then the
        // elapsed before going forward to UTC and then local time.
        auto line_time_local = ll.get_time();
        auto line_local_info = lnav::local_time_to_info(date::local_seconds{
            std::chrono::round<std::chrono::seconds>(line_time_local)});
        auto line_time_utc = line_time_local - line_local_info.first.offset;
        auto line_elapsed = line_time_utc - old_base_utc;
        auto new_line_time_utc = new_base_utc + line_elapsed;
        auto line_sys_info = lnav::sys_time_to_info(date::sys_seconds{
            std::chrono::round<std::chrono::seconds>(new_line_time_utc)});
        auto new_line_time_local = new_line_time_utc + line_sys_info.offset;

        ll.set_time(new_line_time_local);
    }

    this->lf_content_time_range.invalidate();
    this->lf_content_time_range.extend_to(this->lf_index.front().get_time<>()
                                          - time_offset);
    this->lf_content_time_range.extend_to(this->lf_index.back().get_time<>()
                                          - time_offset);

    auto first_line_delta_us
        = this->lf_index.front().get_time() - old_first_line_time_us;
    sbc.sbc_opids.shift_times(first_line_delta_us);
    sbc.sbc_tids.shift_times(first_line_delta_us);
    this->lf_opids.writeAccess()->shift_times(first_line_delta_us);
    this->lf_thread_ids.writeAccess()->shift_times(first_line_delta_us);
    sbc.sbc_metrics.shift_times(first_line_delta_us);
    this->lf_metrics.shift_times(first_line_delta_us);
    ID_EDITS += 1;

    time_t new_base_utc_t
        = std::chrono::floor<std::chrono::seconds>(new_base_utc).count();
    tm new_base_tm_local;
    localtime_r(&new_base_utc_t, &new_base_tm_local);
    this->lf_time_scanner.set_base_time(new_base_utc, new_base_tm_local);
    this->lf_cached_base_time = new_base_utc;
    this->lf_cached_base_tm = new_base_tm_local;
    sbc.sbc_time_scanner.set_base_time(new_base_utc, new_base_tm_local);
    sbc.sbc_base_time = new_base_utc;
    sbc.sbc_base_tm = new_base_tm_local;
    retval = true;

    return retval;
}
