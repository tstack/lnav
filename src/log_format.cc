/**
 * Copyright (c) 2007-2015, Timothy Stack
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
#include <chrono>
#include <memory>
#include <vector>

#include <fnmatch.h>
#include <stdio.h>
#include <string.h>

#include "base/fs_util.hh"
#include "base/humanize.hh"
#include "base/ansi_scrubber.hh"
#include "base/humanize.time.hh"
#include "base/intern_string.hh"
#include "base/is_utf8.hh"
#include "base/itertools.enumerate.hh"
#include "base/itertools.hh"
#include "base/map_util.hh"
#include "base/opt_util.hh"
#include "base/separated_string.hh"
#include "base/snippet_highlighters.hh"
#include "base/string_attr_type.hh"
#include "base/string_util.hh"
#include "base/time_util.hh"
#include "bookmarks.hh"
#include "command_executor.hh"
#include "config.h"
#include "fast_float/single_include/fast_float/fast_float.h"
#include "fmt/format.h"
#include "lnav_util.hh"
#include "log_format_ext.hh"
#include "log_search_table.hh"
#include "log_vtab_impl.hh"
#include "logfile_sub_source.hh"
#include "ptimec.hh"
#include "readline_highlighters.hh"
#include "scn/scan.h"
#include "sql_util.hh"
#include "sqlite-extension-func.hh"
#include "sqlitepp.hh"
#include "yajlpp/yajlpp.hh"
#include "yajlpp/yajlpp_def.hh"

using namespace lnav::roles::literals;
using namespace std::chrono_literals;
using std::string_literals::operator""s;

static auto intern_lifetime = intern_string::get_table_lifetime();

constexpr string_attr_type<void> L_PREFIX("prefix");
constexpr string_attr_type<void> L_TIMESTAMP("timestamp");
constexpr string_attr_type<void> L_LEVEL("level");
constexpr string_attr_type<std::shared_ptr<logfile>> L_FILE("file");
constexpr string_attr_type<bookmark_metadata*> L_PARTITION("partition");
constexpr string_attr_type<void> L_OPID("opid");
constexpr string_attr_type<bookmark_metadata*> L_META("meta");
constexpr string_attr_type<logfile*> L_METRIC_SOURCE("metric_source");

std::vector<std::shared_ptr<external_log_format>>
    external_log_format::GRAPH_ORDERED_FORMATS;

const intern_string_t log_format::LOG_TIME_STR
    = intern_string::lookup("log_time");
const intern_string_t log_format::LOG_LEVEL_STR
    = intern_string::lookup("log_level");
const intern_string_t log_format::LOG_OPID_STR
    = intern_string::lookup("log_opid");
const intern_string_t log_format::LOG_THREAD_ID_STR
    = intern_string::lookup("log_thread_id");
const intern_string_t log_format::LOG_RAW_TEXT_STR
    = intern_string::lookup("log_raw_text");
const intern_string_t log_format::LOG_EXTRA_FIELDS_STR
    = intern_string::lookup("log_extra_fields");

static constexpr uint32_t DATE_TIME_SET_FLAGS = ETF_YEAR_SET | ETF_MONTH_SET
    | ETF_DAY_SET | ETF_HOUR_SET | ETF_MINUTE_SET | ETF_ELAPSED_TIME;

log_level_stats&
log_level_stats::operator|=(const log_level_stats& rhs)
{
    this->lls_error_count += rhs.lls_error_count;
    this->lls_warning_count += rhs.lls_warning_count;
    this->lls_total_count += rhs.lls_total_count;

    return *this;
}

log_op_description&
log_op_description::operator|=(const log_op_description& rhs)
{
    if (!this->lod_index && rhs.lod_index) {
        this->lod_index = rhs.lod_index;
    }
    if (this->lod_elements.size() < rhs.lod_elements.size()) {
        this->lod_elements = rhs.lod_elements;
    }

    return *this;
}

void
opid_time_range::clear()
{
    this->otr_range.invalidate();
    this->otr_sub_ops.clear();
    this->otr_level_stats = {};
}

opid_time_range&
opid_time_range::operator|=(const opid_time_range& rhs)
{
    if (rhs.otr_range.tr_begin < this->otr_range.tr_begin) {
        this->otr_description = rhs.otr_description;
    } else {
        this->otr_description |= rhs.otr_description;
    }
    this->otr_range |= rhs.otr_range;
    this->otr_level_stats |= rhs.otr_level_stats;
    for (const auto& rhs_sub : rhs.otr_sub_ops) {
        bool found = false;

        for (auto& sub : this->otr_sub_ops) {
            if (sub.ostr_subid == rhs_sub.ostr_subid) {
                sub.ostr_range |= rhs_sub.ostr_range;
                found = true;
            }
        }
        if (!found) {
            this->otr_sub_ops.emplace_back(rhs_sub);
        }
    }
    std::stable_sort(this->otr_sub_ops.begin(), this->otr_sub_ops.end());

    return *this;
}

void
thread_id_time_range::clear()
{
    this->titr_range.invalidate();
    this->titr_level_stats = {};
}

thread_id_time_range&
thread_id_time_range::operator|=(const thread_id_time_range& rhs)
{
    this->titr_range |= rhs.titr_range;
    this->titr_level_stats |= rhs.titr_level_stats;

    return *this;
}

void
log_level_stats::update_msg_count(log_level_t lvl, int32_t amount)
{
    switch (lvl) {
        case LEVEL_FATAL:
        case LEVEL_CRITICAL:
        case LEVEL_ERROR:
            this->lls_error_count += amount;
            break;
        case LEVEL_WARNING:
            this->lls_warning_count += amount;
            break;
        default:
            break;
    }
    this->lls_total_count += amount;
}

void
opid_time_range::close_sub_ops(const string_fragment& subid)
{
    for (auto& other_sub : this->otr_sub_ops) {
        if (other_sub.ostr_subid == subid) {
            other_sub.ostr_open = false;
        }
    }
}

void
scan_batch_context::seed_for(const log_format* format)
{
    if (this->sbc_format_owner == format) {
        return;
    }

    // Take the format's configuration but none of its scan state, so that the
    // format lock this builds up is discovered against the lines actually
    // being read here.
    this->sbc_time_scanner = format->lf_date_time.unlocked_copy();
    if (this->sbc_base_time) {
        // Re-apply after the copy, which would otherwise have brought the
        // format's idea of the base time along with the rest of its settings.
        this->sbc_time_scanner.set_base_time(this->sbc_base_time.value(),
                                             this->sbc_base_tm);
    }
    this->sbc_format_state = format->make_scan_state();
    this->sbc_timestamp_flags = format->lf_timestamp_flags;
    this->sbc_format_owner = format;
}

template<typename F>
static void
update_id_times(log_thread_id_state& tids, F&& func)
{
    for (auto& titr_pair : tids.ltis_tid_ranges) {
        titr_pair.second.titr_range.apply(func);
    }
    if (tids.ltis_no_tid) {
        tids.ltis_no_tid->titr_range.apply(func);
    }
    for (auto& end_pair : tids.ltis_skewed.sit_ends) {
        end_pair.second = func(end_pair.second);
    }
}

template<typename F>
static void
update_id_times(log_opid_state& opids, F&& func)
{
    for (auto& otr_pair : opids.los_opid_ranges) {
        otr_pair.second.otr_range.apply(func);
        for (auto& sub : otr_pair.second.otr_sub_ops) {
            sub.ostr_range.apply(func);
        }
    }
    for (auto& end_pair : opids.los_skewed.sit_ends) {
        end_pair.second = func(end_pair.second);
    }
}

void
log_thread_id_state::shift_times(std::chrono::microseconds delta)
{
    update_id_times(*this, [delta](auto us) { return us + delta; });
}

void
log_thread_id_state::roll_over_times(const time_rollover& rollover,
                                     std::chrono::microseconds offset)
{
    update_id_times(*this, [&rollover, offset](auto us) {
        return rollover.apply(us, offset);
    });
}

void
log_opid_state::shift_times(std::chrono::microseconds delta)
{
    update_id_times(*this, [delta](auto us) { return us + delta; });
}

void
log_opid_state::roll_over_times(const time_rollover& rollover,
                                std::chrono::microseconds offset)
{
    update_id_times(*this, [&rollover, offset](auto us) {
        return rollover.apply(us, offset);
    });
}

log_thread_id_map::iterator
log_thread_id_state::insert_tid(ArenaAlloc::Alloc<char>& alloc,
                                const string_key& tid,
                                const std::chrono::microseconds& us)
{
    auto retval = this->ltis_tid_ranges.find(tid);
    if (retval == this->ltis_tid_ranges.end()) {
        auto tid_copy = tid.to_owned(alloc);
        auto titr = thread_id_time_range{time_range{us, us}};
        auto emplace_res = this->ltis_tid_ranges.emplace(tid_copy, titr);
        retval = emplace_res.first;
    } else {
        retval->second.titr_range.extend_to(us);
    }

    return retval;
}

void
log_thread_id_state::flush_no_tid(ArenaAlloc::Alloc<char>& alloc)
{
    if (!this->ltis_no_tid) {
        return;
    }

    auto tid_iter = this->insert_tid(alloc,
                                     string_key::from(string_fragment{}),
                                     this->ltis_no_tid->titr_range.tr_begin);
    tid_iter->second |= this->ltis_no_tid.value();
    this->ltis_no_tid.reset();
}

log_opid_map::iterator
log_opid_state::insert_op(ArenaAlloc::Alloc<char>& alloc,
                          const string_key& opid,
                          const std::chrono::microseconds& us,
                          timestamp_point_of_reference_t poref,
                          std::chrono::microseconds duration)
{
    auto retval = this->los_opid_ranges.find(opid);
    if (retval == this->los_opid_ranges.end()) {
        auto opid_copy = opid.to_owned(alloc);
        auto otr = opid_time_range{time_range{us, us}};
        auto emplace_res = this->los_opid_ranges.emplace(opid_copy, otr);
        retval = emplace_res.first;
    } else {
        retval->second.otr_range.extend_to(us);
    }
    if (duration > 0us) {
        auto other_us = us;
        switch (poref) {
            case timestamp_point_of_reference_t::end:
                other_us -= duration;
                break;
            case timestamp_point_of_reference_t::start:
                other_us += duration;
                break;
        }
        retval->second.otr_range.extend_to(other_us);
    }

    return retval;
}

opid_sub_time_range*
log_opid_state::sub_op_in_use(ArenaAlloc::Alloc<char>& alloc,
                              log_opid_map::iterator& op_iter,
                              const string_fragment& subid,
                              const std::chrono::microseconds& us,
                              log_level_t level)
{
    const auto& opid = op_iter->first;
    auto sub_iter = this->los_sub_in_use.find(subid);
    if (sub_iter == this->los_sub_in_use.end()) {
        auto emp_res
            = this->los_sub_in_use.emplace(subid.to_owned(alloc), opid);

        sub_iter = emp_res.first;
    }

    auto retval = sub_iter->first;
    if (sub_iter->second != opid) {
        auto other_otr
            = lnav::map::find(this->los_opid_ranges, sub_iter->second);
        if (other_otr) {
            other_otr->get().close_sub_ops(retval);
        }
    }
    sub_iter->second = opid;

    auto& otr = op_iter->second;
    auto sub_op_iter = otr.otr_sub_ops.rbegin();
    for (; sub_op_iter != otr.otr_sub_ops.rend(); ++sub_op_iter) {
        if (sub_op_iter->ostr_open && sub_op_iter->ostr_subid == retval) {
            break;
        }
    }
    if (sub_op_iter == otr.otr_sub_ops.rend()) {
        otr.otr_sub_ops.emplace_back(opid_sub_time_range{
            retval,
            time_range{us, us},
        });
        otr.otr_sub_ops.back().ostr_level_stats.update_msg_count(level);

        return &otr.otr_sub_ops.back();
    } else {
        sub_op_iter->ostr_range.extend_to(us);
        sub_op_iter->ostr_level_stats.update_msg_count(level);
        return &(*sub_op_iter);
    }
}

std::optional<std::string>
log_format::opid_descriptor::matches(const string_fragment& sf) const
{
    if (this->od_extractor.pp_value) {
        thread_local auto desc_md = lnav::pcre2pp::match_data::unitialized();

        auto desc_match_res = this->od_extractor.pp_value->capture_from(sf)
                                  .into(desc_md)
                                  .matches(PCRE2_NO_UTF_CHECK | PCRE2_ANCHORED)
                                  .ignore_error();
        if (desc_match_res) {
            return desc_md.to_string();
        }

        return std::nullopt;
    }
    return sf.to_string();
}

std::string
log_format::opid_descriptors::to_string(
    const lnav::map::small<size_t, std::string>& lod) const
{
    std::string retval;

    for (size_t lpc = 0; lpc < this->od_descriptors->size(); lpc++) {
        if (this->od_descriptors->at(lpc).od_prefix) {
            retval.append(this->od_descriptors->at(lpc).od_prefix.value());
        } else if (lpc > 0) {
            retval.append(" ");
        }
        auto val = lod.value_for(lpc);
        if (val) {
            retval.append(*val.value());
        }
        retval.append(this->od_descriptors->at(lpc).od_suffix);
    }

    return retval;
}

bool
logline_value_meta::is_numeric() const
{
    if (this->lvm_identifier || this->lvm_foreign_key) {
        return false;
    }
    switch (this->lvm_kind) {
        case value_kind_t::VALUE_FLOAT:
        case value_kind_t::VALUE_INTEGER:
            return true;
        default:
            return false;
    }
}

chart_type_t
logline_value_meta::to_chart_type() const
{
    auto retval = chart_type_t::hist;
    switch (this->lvm_kind) {
        case value_kind_t::VALUE_NULL:
            retval = chart_type_t::none;
            break;
        case value_kind_t::VALUE_INTEGER:
            if (!this->lvm_identifier && !this->lvm_foreign_key) {
                retval = chart_type_t::spectro;
            }
            break;
        case value_kind_t::VALUE_FLOAT:
            retval = chart_type_t::spectro;
            break;
        case value_kind_t::VALUE_ANY:
        case value_kind_t::VALUE_XML:
        case value_kind_t::VALUE_JSON:
        case value_kind_t::VALUE_BOOLEAN:
        case value_kind_t::VALUE_TIMESTAMP:
            retval = chart_type_t::none;
            break;
        default:
            break;
    }

    return retval;
}

std::string
logline_value_meta::to_humanized_value(int64_t i) const
{
    if (!this->lvm_unit_suffix.empty()
        || (this->lvm_unit_divisor != 0.0 && this->lvm_unit_divisor != 1.0))
    {
        double d = i;
        if (this->lvm_unit_divisor != 0.0 && this->lvm_unit_divisor != 1.0) {
            d /= this->lvm_unit_divisor;
        }
        return humanize::format(d, this->lvm_unit_suffix.to_string_fragment());
    }
    return fmt::to_string(i);
}

std::string
logline_value_meta::to_humanized_value(double d, humanize::alignment align) const
{
    if (this->lvm_unit_divisor != 0.0 && this->lvm_unit_divisor != 1.0) {
        d /= this->lvm_unit_divisor;
    }
    return humanize::format(
        d, this->lvm_unit_suffix.to_string_fragment(), align);
}

struct line_range
logline_value::origin_in_full_msg(const char* msg, ssize_t len) const
{
    if (this->lv_sub_offset == 0) {
        return this->lv_origin;
    }

    if (len == -1) {
        len = strlen(msg);
    }

    struct line_range retval = this->lv_origin;
    const char *last = msg, *msg_end = msg + len;

    for (int lpc = 0; lpc < this->lv_sub_offset; lpc++) {
        const auto* next = (const char*) memchr(last, '\n', msg_end - last);
        require(next != nullptr);

        next += 1;
        int amount = (next - last);

        retval.lr_start += amount;
        if (retval.lr_end != -1) {
            retval.lr_end += amount;
        }

        last = next + 1;
    }

    if (retval.lr_end == -1) {
        const auto* eol = (const char*) memchr(last, '\n', msg_end - last);

        if (eol == nullptr) {
            retval.lr_end = len;
        } else {
            retval.lr_end = eol - msg;
        }
    }

    return retval;
}

logline_value::logline_value(logline_value_meta lvm,
                             shared_buffer_ref& sbr,
                             struct line_range origin)
    : lv_meta(std::move(lvm)), lv_origin(origin)
{
    if (sbr.get_data() == nullptr) {
        this->lv_meta.lvm_kind = value_kind_t::VALUE_NULL;
    }

    switch (this->lv_meta.lvm_kind) {
        case value_kind_t::VALUE_ANY:
        case value_kind_t::VALUE_JSON:
        case value_kind_t::VALUE_XML:
        case value_kind_t::VALUE_STRUCT:
        case value_kind_t::VALUE_TEXT:
        case value_kind_t::VALUE_QUOTED:
        case value_kind_t::VALUE_W3C_QUOTED:
        case value_kind_t::VALUE_TIMESTAMP:
            require(origin.lr_end != -1);
            this->lv_frag = string_fragment::from_byte_range(
                sbr.get_data(), origin.lr_start, origin.lr_end);
            break;

        case value_kind_t::VALUE_NULL:
            break;

        case value_kind_t::VALUE_INTEGER: {
            auto scan_res
                = scn::scan_value<int64_t>(sbr.to_string_view(origin));
            if (scan_res) {
                this->lv_value.i = scan_res->value();
            } else {
                this->lv_value.i = 0;
            }
            break;
        }

        case value_kind_t::VALUE_FLOAT: {
            auto scan_res = scn::scan_value<double>(sbr.to_string_view(origin));
            if (scan_res) {
                this->lv_value.d = scan_res->value();
            } else {
                this->lv_value.d = 0;
            }
            break;
        }

        case value_kind_t::VALUE_BOOLEAN:
            if (strncmp(
                    sbr.get_data_at(origin.lr_start), "true", origin.length())
                    == 0
                || strncmp(
                       sbr.get_data_at(origin.lr_start), "yes", origin.length())
                    == 0)
            {
                this->lv_value.i = 1;
            } else {
                this->lv_value.i = 0;
            }
            break;

        case value_kind_t::VALUE_UNKNOWN:
        case value_kind_t::VALUE__MAX:
            ensure(0);
            break;
    }
}

void
logline_value::apply_scaling(const scaling_factor* sf)
{
    if (sf != nullptr) {
        switch (this->lv_meta.lvm_kind) {
            case value_kind_t::VALUE_INTEGER:
                sf->scale(this->lv_value.i);
                break;
            case value_kind_t::VALUE_FLOAT:
                sf->scale(this->lv_value.d);
                break;
            default:
                break;
        }
    }
}

std::string
logline_value::to_string() const
{
    char buffer[128];

    switch (this->lv_meta.lvm_kind) {
        case value_kind_t::VALUE_NULL:
            return "null";

        case value_kind_t::VALUE_ANY:
        case value_kind_t::VALUE_JSON:
        case value_kind_t::VALUE_XML:
        case value_kind_t::VALUE_STRUCT:
        case value_kind_t::VALUE_TEXT:
        case value_kind_t::VALUE_TIMESTAMP:
            if (this->lv_str) {
                return this->lv_str.value();
            }
            if (this->lv_frag.empty()) {
                return this->lv_permanent_frag.pf_frag.to_string();
            }
            return this->lv_frag.to_string();

        case value_kind_t::VALUE_QUOTED:
        case value_kind_t::VALUE_W3C_QUOTED:
            if (this->lv_frag.empty()) {
                return "";
            } else {
                switch (this->lv_frag.data()[0]) {
                    case '\'':
                    case '"': {
                        auto unquote_func = this->lv_meta.lvm_kind
                                == value_kind_t::VALUE_W3C_QUOTED
                            ? unquote_w3c
                            : unquote;
                        stack_buf allocator;
                        auto* unquoted_str
                            = allocator.allocate(this->lv_frag.length());
                        size_t unquoted_len;

                        unquoted_len = unquote_func(unquoted_str,
                                                    this->lv_frag.data(),
                                                    this->lv_frag.length());
                        return {unquoted_str, unquoted_len};
                    }
                    default:
                        return this->lv_frag.to_string();
                }
            }
            break;

        case value_kind_t::VALUE_INTEGER:
            snprintf(buffer, sizeof(buffer), "%" PRId64, this->lv_value.i);
            break;

        case value_kind_t::VALUE_FLOAT:
            snprintf(buffer, sizeof(buffer), "%lf", this->lv_value.d);
            break;

        case value_kind_t::VALUE_BOOLEAN:
            if (this->lv_value.i) {
                return "true";
            } else {
                return "false";
            }
            break;
        case value_kind_t::VALUE_UNKNOWN:
        case value_kind_t::VALUE__MAX:
            ensure(0);
            break;
    }

    return {buffer};
}

std::string
logline_value::to_humanized_string() const
{
    switch (this->lv_meta.lvm_kind) {
        case value_kind_t::VALUE_INTEGER:
            return this->lv_meta.to_humanized_value(this->lv_value.i);
        case value_kind_t::VALUE_FLOAT:
            if (this->lv_meta.lvm_unit_suffix.empty()
                && (this->lv_meta.lvm_unit_divisor == 0.0
                    || this->lv_meta.lvm_unit_divisor == 1.0))
            {
                // Without a unit, there is nothing to scale to, so keep all
                // of the digits a double can hold without showing rounding
                // noise, like 0.30000000000000004.
                return fmt::format(FMT_STRING("{:.15g}"), this->lv_value.d);
            }
            return this->lv_meta.to_humanized_value(this->lv_value.d);
        default:
            return this->to_string();
    }
}

string_fragment
logline_value::to_string_fragment(ArenaAlloc::Alloc<char>& alloc) const
{
    char buffer[128];

    switch (this->lv_meta.lvm_kind) {
        case value_kind_t::VALUE_NULL:
            return "null"_frag;

        case value_kind_t::VALUE_ANY:
        case value_kind_t::VALUE_JSON:
        case value_kind_t::VALUE_XML:
        case value_kind_t::VALUE_STRUCT:
        case value_kind_t::VALUE_TEXT:
        case value_kind_t::VALUE_TIMESTAMP:
            if (this->lv_str) {
                return string_fragment::from_str(this->lv_str.value())
                    .to_owned(alloc);
            }
            if (this->lv_frag.empty()) {
                return this->lv_permanent_frag.pf_frag.to_owned(alloc);
            }
            return this->lv_frag.to_owned(alloc);

        case value_kind_t::VALUE_QUOTED:
        case value_kind_t::VALUE_W3C_QUOTED:
            if (this->lv_frag.empty()) {
                return string_fragment{};
            } else {
                switch (this->lv_frag.data()[0]) {
                    case '\'':
                    case '"': {
                        auto unquote_func = this->lv_meta.lvm_kind
                                == value_kind_t::VALUE_W3C_QUOTED
                            ? unquote_w3c
                            : unquote;
                        stack_buf allocator;
                        auto* unquoted_str
                            = allocator.allocate(this->lv_frag.length());
                        size_t unquoted_len;

                        unquoted_len = unquote_func(unquoted_str,
                                                    this->lv_frag.data(),
                                                    this->lv_frag.length());
                        return string_fragment::from_bytes(unquoted_str,
                                                           unquoted_len)
                            .to_owned(alloc);
                    }
                    default:
                        return this->lv_frag.to_owned(alloc);
                }
            }
            break;

        case value_kind_t::VALUE_INTEGER:
            snprintf(buffer, sizeof(buffer), "%" PRId64, this->lv_value.i);
            break;

        case value_kind_t::VALUE_FLOAT:
            snprintf(buffer, sizeof(buffer), "%lf", this->lv_value.d);
            break;

        case value_kind_t::VALUE_BOOLEAN:
            if (this->lv_value.i) {
                return "true"_frag;
            }
            return "false"_frag;
            break;
        case value_kind_t::VALUE_UNKNOWN:
        case value_kind_t::VALUE__MAX:
            ensure(0);
            break;
    }

    return string_fragment::from_c_str(buffer).to_owned(alloc);
}

const char*
logline_value::text_value() const
{
    if (this->lv_str) {
        return this->lv_str->c_str();
    }
    if (this->lv_frag.empty()) {
        if (this->lv_permanent_frag.pf_frag.empty()) {
            return "";
        }
        return this->lv_permanent_frag.pf_frag.data();
    }
    return this->lv_frag.data();
}

size_t
logline_value::text_length() const
{
    if (this->lv_str) {
        return this->lv_str->size();
    }
    if (this->lv_frag.empty()) {
        return this->lv_permanent_frag.pf_frag.length();
    }
    return this->lv_frag.length();
}

string_fragment
logline_value::text_value_fragment() const
{
    return string_fragment::from_bytes(this->text_value(), this->text_length());
}

void
logline_value_vector::shift_origins_by(const line_range& cover, int32_t amount)
{
    for (auto& lv : this->lvv_values) {
        if (!lv.lv_origin.is_valid()) {
            continue;
        }
        lv.lv_origin.shift_range(cover, amount);
    }
}

void
logline_value_vector::clear()
{
    this->lvv_allocator.reset();
    this->lvv_values.clear();
    this->lvv_sbr.disown();
    this->lvv_time_value = std::nullopt;
    this->lvv_time_exttm = std::nullopt;
    this->lvv_opid_value = std::nullopt;
    this->lvv_opid_provenance = opid_provenance::none;
    this->lvv_thread_id_value = std::nullopt;
    this->lvv_src_file_value = std::nullopt;
    this->lvv_src_line_value = std::nullopt;
    this->lvv_duration_value = std::nullopt;
}

/**
 * Copies the values' fragments that are in the other vector's arena into
 * this one's, so they last as long as this vector instead of the other's.
 */
static void
own_arena_frags(std::vector<logline_value>& values,
                const ArenaAlloc::Alloc<char>& from,
                ArenaAlloc::Alloc<char>& to)
{
    for (auto& lv : values) {
        if (!lv.lv_frag.empty() && from.contains(lv.lv_frag.data())) {
            lv.lv_frag = lv.lv_frag.to_owned(to);
        }
    }
}

logline_value_vector::logline_value_vector(const logline_value_vector& other)
    : lvv_sbr(other.lvv_sbr.clone()), lvv_values(other.lvv_values),
      lvv_time_value(to_owned(other.lvv_time_value, this->lvv_allocator)),
      lvv_time_exttm(other.lvv_time_exttm),
      lvv_opid_value(to_owned(other.lvv_opid_value, this->lvv_allocator)),
      lvv_opid_provenance(other.lvv_opid_provenance),
      lvv_thread_id_value(
          to_owned(other.lvv_thread_id_value, this->lvv_allocator)),
      lvv_src_file_value(
          to_owned(other.lvv_src_file_value, this->lvv_allocator)),
      lvv_src_line_value(
          to_owned(other.lvv_src_line_value, this->lvv_allocator)),
      lvv_duration_value(other.lvv_duration_value)
{
    own_arena_frags(this->lvv_values, other.lvv_allocator, this->lvv_allocator);
}

logline_value_vector&
logline_value_vector::operator=(const logline_value_vector& other)
{
    this->lvv_sbr = other.lvv_sbr.clone();
    this->lvv_values = other.lvv_values;
    this->lvv_time_value = to_owned(other.lvv_time_value, this->lvv_allocator);
    this->lvv_time_exttm = other.lvv_time_exttm;
    this->lvv_opid_value = to_owned(other.lvv_opid_value, this->lvv_allocator);
    this->lvv_opid_provenance = other.lvv_opid_provenance;
    this->lvv_thread_id_value
        = to_owned(other.lvv_thread_id_value, this->lvv_allocator);
    this->lvv_src_file_value
        = to_owned(other.lvv_src_file_value, this->lvv_allocator);
    this->lvv_src_line_value
        = to_owned(other.lvv_src_line_value, this->lvv_allocator);
    this->lvv_duration_value = other.lvv_duration_value;
    own_arena_frags(this->lvv_values, other.lvv_allocator, this->lvv_allocator);

    return *this;
}

std::vector<std::shared_ptr<log_format>> log_format::lf_root_formats;
size_t log_format::lf_field_visibility_generation = 0;

date_time_scanner
log_format::build_time_scanner(const date_time_scanner& file_dts) const
{
    date_time_scanner retval;

    retval.set_base_time(file_dts.dts_base_time, file_dts.dts_base_tm.et_tm);
    if (file_dts.dts_default_zone != nullptr) {
        retval.dts_default_zone = file_dts.dts_default_zone;
    }
    retval.dts_zoned_to_local = file_dts.dts_zoned_to_local;

    return retval;
}

std::vector<std::shared_ptr<log_format>>&
log_format::get_root_formats()
{
    return lf_root_formats;
}

void
external_log_format::update_op_description(
    const std::vector<opid_descriptors*>& desc_defs_vec,
    log_op_description& lod,
    const pattern* fpat,
    const lnav::pcre2pp::match_data& md)
{
    std::optional<std::string> desc_elem_str;
    if (!lod.lod_index) {
        for (const auto& desc_defs : desc_defs_vec) {
            if (lod.lod_index) {
                break;
            }
            for (const auto& desc_def : *desc_defs->od_descriptors) {
                auto desc_field_index_iter = fpat->p_value_name_to_index.find(
                    desc_def.od_field.pp_value);

                if (desc_field_index_iter == fpat->p_value_name_to_index.end())
                {
                    continue;
                }

                auto desc_cap_opt = md[desc_field_index_iter->second];
                if (!desc_cap_opt) {
                    continue;
                }

                desc_elem_str = desc_def.matches(desc_cap_opt.value());
                if (desc_elem_str) {
                    lod.lod_index = desc_defs->od_index;
                    break;
                }
            }
        }
    }
    if (lod.lod_index) {
        const auto& desc_def_v
            = *desc_defs_vec[lod.lod_index.value()]->od_descriptors;
        auto& desc_v = lod.lod_elements;

        if (desc_def_v.size() == desc_v.size()
            || (this->elf_opid_field.empty() && !desc_v.empty()))
        {
            return;
        }
        for (size_t desc_def_index = 0; desc_def_index < desc_def_v.size();
             desc_def_index++)
        {
            const auto& desc_def = desc_def_v[desc_def_index];
            auto found_desc = desc_v.value_for(desc_def_index);
            auto desc_field_index_iter
                = fpat->p_value_name_to_index.find(desc_def.od_field.pp_value);

            if (desc_field_index_iter == fpat->p_value_name_to_index.end()) {
                continue;
            }
            auto desc_cap_opt = md[desc_field_index_iter->second];
            if (!desc_cap_opt) {
                continue;
            }

            if (!desc_elem_str) {
                desc_elem_str = desc_def.matches(desc_cap_opt.value());
            }
            if (desc_elem_str) {
                if (!found_desc) {
                    desc_v.insert(desc_def_index, desc_elem_str.value());
                } else if (!desc_elem_str->empty()) {
                    found_desc.value()->append(desc_def.od_joiner);
                    found_desc.value()->append(desc_elem_str.value());
                }
            }
            desc_elem_str = std::nullopt;
        }
    }
}

void
external_log_format::update_op_description(
    const std::vector<opid_descriptors*>& desc_defs_vec,
    log_op_description& lod,
    const desc_cap_map& desc_caps)
{
    std::optional<std::string> desc_elem_str;
    if (!lod.lod_index) {
        for (const auto& desc_defs : desc_defs_vec) {
            if (lod.lod_index) {
                break;
            }
            for (const auto& desc_def : *desc_defs->od_descriptors) {
                auto desc_cap_iter = desc_caps.find(desc_def.od_field.pp_value);

                if (desc_cap_iter == desc_caps.end()) {
                    continue;
                }
                desc_elem_str = desc_def.matches(desc_cap_iter->second);
                if (desc_elem_str) {
                    lod.lod_index = desc_defs->od_index;
                    break;
                }
            }
        }
    }
    if (lod.lod_index) {
        const auto& desc_def_v
            = *desc_defs_vec[lod.lod_index.value()]->od_descriptors;
        auto& desc_v = lod.lod_elements;

        if (desc_def_v.size() == desc_v.size()
            || (this->elf_opid_field.empty() && !desc_v.empty()))
        {
            return;
        }
        for (size_t desc_def_index = 0; desc_def_index < desc_def_v.size();
             desc_def_index++)
        {
            const auto& desc_def = desc_def_v[desc_def_index];
            auto found_desc = desc_v.value_for(desc_def_index);
            auto desc_cap_iter = desc_caps.find(desc_def.od_field.pp_value);
            if (desc_cap_iter == desc_caps.end()) {
                continue;
            }

            if (!desc_elem_str) {
                desc_elem_str = desc_def.matches(desc_cap_iter->second);
            }
            if (desc_elem_str) {
                if (!found_desc) {
                    desc_v.insert(desc_def_index, desc_elem_str.value());
                } else if (!desc_elem_str->empty()) {
                    found_desc.value()->append(desc_def.od_joiner);
                    found_desc.value()->append(desc_elem_str.value());
                }
            }
            desc_elem_str = std::nullopt;
        }
    }
}

static bool
next_format(
    const std::vector<std::shared_ptr<external_log_format::pattern>>& patterns,
    int& index,
    int& locked_index)
{
    bool retval = true;

    if (locked_index == -1) {
        index += 1;
        if (index >= (int) patterns.size()) {
            retval = false;
        }
    } else if (index == locked_index) {
        retval = false;
    } else {
        index = locked_index;
    }

    return retval;
}

bool
log_format::next_format(const pcre_format* fmt, int& index, int& locked_index)
{
    bool retval = true;

    if (locked_index == -1) {
        index += 1;
        if (fmt[index].name == nullptr) {
            retval = false;
        }
    } else if (index == locked_index) {
        retval = false;
    } else {
        index = locked_index;
    }

    return retval;
}

const char*
log_format::log_scanf(scan_batch_context& sbc,
                      uint32_t line_number,
                      string_fragment line,
                      const pcre_format* fmt,
                      const char* time_fmt[],
                      exttm* tm_out,
                      timeval* tv_out,

                      string_fragment* ts_out,
                      std::optional<string_fragment>* level_out)
{
    int curr_fmt = -1;
    const char* retval = nullptr;
    bool done = false;
    int pat_index = sbc.sbc_pattern_locks.last_pattern_index();

    while (!done && next_format(fmt, curr_fmt, pat_index)) {
        thread_local auto md = lnav::pcre2pp::match_data::unitialized();

        auto match_res = fmt[curr_fmt]
                             .pcre->capture_from(line)
                             .into(md)
                             .matches(PCRE2_NO_UTF_CHECK)
                             .ignore_error();
        if (!match_res) {
            retval = nullptr;
        } else {
            auto ts = md[fmt[curr_fmt].pf_timestamp_index];

            retval = sbc.sbc_time_scanner.scan(
                ts->data(), ts->length(), nullptr, tm_out, *tv_out);

            if (retval == nullptr) {
                auto ls = sbc.sbc_time_scanner.unlock();
                retval = sbc.sbc_time_scanner.scan(
                    ts->data(), ts->length(), nullptr, tm_out, *tv_out);
                if (retval != nullptr) {
                    auto old_flags
                        = this->timestamp_flags_for(sbc) & DATE_TIME_SET_FLAGS;
                    auto new_flags = tm_out->et_flags & DATE_TIME_SET_FLAGS;

                    // It is unlikely a valid timestamp would lose much
                    // precision.
                    if (new_flags != old_flags) {
                        retval = nullptr;
                    }
                }
                if (retval == nullptr) {
                    sbc.sbc_time_scanner.relock(ls);
                } else {
                    log_debug(
                        "%d: changed time format to '%s' due to %.*s",
                        line_number,
                        PTIMEC_FORMAT_STR[sbc.sbc_time_scanner.dts_fmt_lock],
                        ts->length(),
                        ts->data());
                }
            }

            if (retval) {
                ts->sf_end = ts->sf_begin + sbc.sbc_time_scanner.dts_fmt_len;
                *ts_out = ts.value();
                if (md[2]) {
                    *level_out = md[2];
                } else {
                    *level_out = line.substr(md[0]->sf_end);
                }
                if (curr_fmt != pat_index) {
                    uint32_t lock_line;

                    if (sbc.sbc_pattern_locks.empty()) {
                        lock_line = 0;
                    } else {
                        lock_line = line_number;
                    }

                    sbc.sbc_pattern_locks.pl_lines.emplace_back(lock_line,
                                                                curr_fmt);
                    sbc.sbc_pattern_locks.pl_lines.back().pfl_timestamp_flags
                        = tm_out->et_flags;
                }
                this->timestamp_flags_for(sbc) = tm_out->et_flags;
                done = true;
            }
        }
    }

    return retval;
}

void
log_format::annotate(logfile* lf,
                     uint64_t line_number,
                     string_attrs_t& sa,
                     logline_value_vector& values) const
{
    if (lf != nullptr && !values.lvv_opid_value) {
        const auto& bm = lf->get_bookmark_metadata();
        auto bm_iter = bm.find(line_number);
        if (bm_iter != bm.end() && !bm_iter->second.bm_opid.empty()) {
            values.lvv_opid_value
                = string_fragment::from_str(bm_iter->second.bm_opid)
                      .to_owned(values.lvv_allocator);
            values.lvv_opid_provenance
                = logline_value_vector::opid_provenance::user;
        }
    }
}

std::chrono::microseconds
time_rollover::apply(std::chrono::microseconds adjusted,
                     std::chrono::microseconds offset) const
{
    const auto t = adjusted - offset;
    const auto ot = static_cast<time_t>(
        std::chrono::duration_cast<std::chrono::seconds>(t).count());
    tm otm;

    gmtime_r(&ot, &otm);
    otm.tm_yday = -1;
    if (otm.tm_year < this->tr_off_year) {
        otm.tm_year = 0;
    } else {
        otm.tm_year -= this->tr_off_year;
    }
    otm.tm_mon -= this->tr_off_month;
    if (otm.tm_mon < 0) {
        otm.tm_mon += 12;
    }
    auto new_time = tm2sec(&otm);
    if (new_time == -1) {
        return adjusted;
    }
    new_time
        -= (this->tr_off_day * 24 * 60 * 60) + (this->tr_off_hour * 60 * 60);

    return std::chrono::seconds{new_time} + t % std::chrono::seconds{1}
        + offset;
}

bool
log_format::count_metric_line(const std::vector<logline>& dst,
                              std::optional<string_fragment> tid)
{
    if (!this->lf_is_metric) {
        return true;
    }

    const auto same_tid = this->lf_metric_tid_line_count == dst.size() - 1
        && this->lf_metric_tid.has_value() == tid.has_value()
        && (!tid || tid.value() == this->lf_metric_tid.value());
    const auto retval = dst.size() < 2 || !same_tid
        || !is_metric_sibling(dst[dst.size() - 2], dst.back());

    this->lf_metric_tid_line_count = dst.size();
    if (tid) {
        this->lf_metric_tid = tid->to_string();
    } else {
        this->lf_metric_tid.reset();
    }

    return retval;
}


void
log_format::check_for_new_year(std::vector<logline>& dst,
                               exttm etm,
                               timeval log_tv,
                               scan_batch_context& sbc) const
{
    if (dst.empty()) {
        return;
    }

    time_t diff
        = dst.back().get_time<std::chrono::seconds>().count() - log_tv.tv_sec;
    int off_year = 0, off_month = 0, off_day = 0, off_hour = 0;
    bool do_change = true;

    if (diff <= 0) {
        return;
    }
    if ((etm.et_flags & ETF_MONTH_SET) && diff >= (24 * 60 * 60)) {
        off_year = 1;
    } else if (diff >= (24 * 60 * 60)) {
        off_month = 1;
    } else if (!(etm.et_flags & ETF_DAY_SET) && (diff >= (60 * 60))) {
        off_day = 1;
    } else if (!(etm.et_flags & ETF_HOUR_SET) && (diff >= 60)) {
        off_hour = 1;
    } else {
        do_change = false;
    }

    if (!do_change) {
        return;
    }
    log_debug("%zu:detected time rollover; offsets=%d %d %d %d",
              dst.size(),
              off_year,
              off_month,
              off_day,
              off_hour);
    // The last one is the line being scanned, which hasn't been adjusted.
    auto& scanned_line = dst.back();
    const auto rollover = time_rollover{
        off_year,
        off_month,
        off_day,
        off_hour,
        scanned_line.get_offset(),
    };
    for (auto& ll : dst) {
        ll.set_time(rollover.apply(
            ll.get_time<>(), &ll == &scanned_line ? 0us : sbc.sbc_time_offset));
    }
    // Without an earlier message, the time compared against was only the file's
    // and there was no rollover.  That includes the first message being scanned
    // again, whose ids may already be in the file's.
    const auto has_earlier_msg
        = std::any_of(dst.begin(), std::prev(dst.end()), [](const auto& ll) {
              return !ll.is_ignored() && ll.get_msg_level() != LEVEL_INVALID;
          });
    if (!has_earlier_msg) {
        return;
    }
    // The line's own ids are added after this, with the time it has.  The ids
    // from earlier passes are up to logfile::process_prefix().
    sbc.sbc_opids.roll_over_times(rollover, 0us);
    sbc.sbc_tids.roll_over_times(rollover, 0us);
    sbc.sbc_time_rollovers.emplace_back(rollover);
}

/*
 * XXX This needs some cleanup.
 */
struct json_log_userdata {
    json_log_userdata(
        shared_buffer_ref& sbr,
        scan_batch_context* sbc,
        date_time_scanner& dts,
        logline_value_vector& lvv,
        log_format::desc_cap_map& desc_caps,
        ArenaAlloc::Alloc<char>& desc_alloc,
        std::vector<std::pair<string_fragment,
                              external_log_format::value_def*>>& read_order,
        ArenaAlloc::Alloc<char>& field_alloc)
        : jlu_shared_buffer(sbr), jlu_batch_context(sbc), jlu_time_scanner(dts),
          jlu_line_values(lvv), jlu_desc_captures(desc_caps),
          jlu_desc_allocator(desc_alloc), jlu_read_order(read_order),
          jlu_field_allocator(field_alloc)
    {
    }

    const external_log_format::value_def* get_field_def(
        yajlpp_parse_context* ypc)
    {
        const auto field_frag = ypc->get_path_as_string_fragment();
        auto* format = this->jlu_format;
        auto& read_order = this->jlu_read_order;

        if (this->jlu_read_order_index < read_order.size()
            && read_order[this->jlu_read_order_index].first == field_frag)
        {
            auto retval = read_order[this->jlu_read_order_index].second;
            if (retval != nullptr) {
                this->jlu_precision += 1;
            }
            this->jlu_read_order_index += 1;
            return retval;
        }

        read_order.resize(this->jlu_read_order_index);
        auto vd_iter = format->elf_value_def_frag_map.find(field_frag);
        if (vd_iter != format->elf_value_def_frag_map.end()) {
            read_order.emplace_back(vd_iter->first, vd_iter->second);
            this->jlu_read_order_index += 1;
            if (vd_iter->second != nullptr) {
                this->jlu_precision += 1;
            }
            return vd_iter->second;
        }

        // A field the format does not declare.  A specialized copy memoizes
        // it so the map lookup above catches it next time; a candidate root
        // cannot -- the map and the arena behind it are shared with every
        // other file being probed -- so it just records the name, which
        // read_order memoizes positionally anyway.
        auto owned_frag = field_frag.to_owned(this->jlu_field_allocator);
        if (format->lf_specialized) {
            format->elf_value_def_frag_map[owned_frag] = nullptr;
        }
        read_order.emplace_back(owned_frag, nullptr);
        this->jlu_read_order_index += 1;
        return nullptr;
    }

    void add_sub_lines_for(const external_log_format::value_def* vd,
                           bool top_level,
                           std::optional<double> val,
                           const unsigned char* str,
                           ssize_t len,
                           yajl_string_props_t* props)
    {
        auto res = this->jlu_format->value_line_count(
            *this->jlu_batch_context, vd, top_level, val, str, len, props);
        this->jlu_has_ansi |= res.vlcr_has_ansi;
        if (!res.vlcr_valid_utf) {
            this->jlu_valid_utf = false;
        }
        this->jlu_sub_line_count += res.vlcr_count;
        this->jlu_quality += res.vlcr_line_format_count;
        if (res.vlcr_line_format_index) {
            this->jlu_format_hits[res.vlcr_line_format_index.value()] = true;
        }
    }

    external_log_format* jlu_format{nullptr};
    const logline* jlu_line{nullptr};
    logline* jlu_base_line{nullptr};
    int jlu_sub_line_count{1};
    bool jlu_has_ansi{false};
    bool jlu_valid_utf{true};
    yajl_handle jlu_handle{nullptr};
    const char* jlu_line_value{nullptr};
    size_t jlu_line_size{0};
    std::stack<size_t, std::vector<size_t>> jlu_sub_start;
    uint32_t jlu_quality{0};
    uint32_t jlu_strikes{0};
    uint32_t jlu_precision{0};
    std::vector<bool> jlu_format_hits;
    shared_buffer_ref& jlu_shared_buffer;
    scan_batch_context* jlu_batch_context;
    /**
     * The scanner belonging to the file being read.  Both the scan and the
     * subline pass have one, unlike jlu_batch_context.
     */
    date_time_scanner& jlu_time_scanner;
    /**
     * Where the values pulled out of the line go.  On the subline pass this
     * is the format's own buffer, which annotate() reads back afterwards.
     * On the scan pass a candidate root cannot use that -- every file is
     * probed against the same root -- so it gets a throwaway.
     */
    logline_value_vector& jlu_line_values;
    /** @see jlu_line_values -- same split, for the opid-description captures.
     */
    log_format::desc_cap_map& jlu_desc_captures;
    ArenaAlloc::Alloc<char>& jlu_desc_allocator;
    /** @see jlu_line_values -- same split, for the field read order. */
    std::vector<std::pair<string_fragment, external_log_format::value_def*>>&
        jlu_read_order;
    ArenaAlloc::Alloc<char>& jlu_field_allocator;
    std::optional<string_key> jlu_opid_frag;
    std::optional<string_fragment> jlu_opid_desc_frag;
    std::optional<string_key> jlu_tid_frag;
    std::optional<int64_t> jlu_tid_number;
    std::optional<std::string> jlu_subid;
    std::optional<log_format::scan_error> jlu_scan_error;
    hasher jlu_opid_hasher;
    std::optional<std::chrono::microseconds> jlu_duration;
    std::optional<std::chrono::microseconds> jlu_start_time;
    std::optional<std::chrono::microseconds> jlu_end_time;
    /** The line's metric name and value, for a format with a metric. */
    /**
     * The line's metric name.  It is interned as soon as it is read once the
     * format is the file's, since the line is then almost always a sample.
     * While the format is only being tried, it is copied instead, so that
     * the lines of other files do not fill the intern table.
     */
    intern_string_t jlu_metric_name;
    std::optional<std::string> jlu_metric_name_copy;
    std::optional<double> jlu_metric_value;
    /** The value, when it is written as an integer. */
    std::optional<int64_t> jlu_metric_int;
    /** Whether the line's metric kind is one of the format's counter kinds. */
    bool jlu_metric_counter{false};
    exttm jlu_exttm;
    size_t jlu_read_order_index{0};
    subline_options jlu_subline_opts;
};

static int read_json_field(yajlpp_parse_context* ypc,
                           const unsigned char* str,
                           size_t len,
                           yajl_string_props_t*);

static int
read_json_null(yajlpp_parse_context* ypc)
{
    json_log_userdata* jlu = (json_log_userdata*) ypc->ypc_userdata;
    const auto* vd = jlu->get_field_def(ypc);

    jlu->add_sub_lines_for(
        vd, ypc->is_level(1), std::nullopt, nullptr, -1, nullptr);

    return 1;
}

static int
read_json_bool(yajlpp_parse_context* ypc, int val)
{
    json_log_userdata* jlu = (json_log_userdata*) ypc->ypc_userdata;
    const auto* vd = jlu->get_field_def(ypc);

    jlu->add_sub_lines_for(
        vd, ypc->is_level(1), std::nullopt, nullptr, -1, nullptr);

    return 1;
}

static int
read_json_number(yajlpp_parse_context* ypc,
                 const char* numberVal,
                 size_t numberLen)
{
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;
    auto number_frag = string_fragment::from_bytes(numberVal, numberLen);
    std::optional<double> val;

    intern_string_t field_name;
    const auto* vd = jlu->get_field_def(ypc);
    if (vd != nullptr) {
        field_name = vd->vd_meta.lvm_name;
    }

    if (field_name.empty()) {
    } else if (jlu->jlu_format->lf_timestamp_field == field_name) {
        long long divisor = jlu->jlu_format->elf_timestamp_divisor;
        auto scan_res = scn::scan_value<double>(number_frag.to_string_view());
        if (!scan_res) {
            log_error("invalid number %.*s", (int) numberLen, numberVal);
            return 0;
        }
        auto ts_val = scan_res.value().value();
        timeval tv;
        tv.tv_sec = ts_val / divisor;
        tv.tv_usec = fmod(ts_val, divisor) * (1000000.0 / divisor);
        jlu->jlu_end_time = to_us(tv);
        jlu->jlu_time_scanner.to_localtime(tv.tv_sec, jlu->jlu_exttm);
        tv.tv_sec = tm2sec(&jlu->jlu_exttm.et_tm);
        jlu->jlu_exttm.et_gmtoff = jlu->jlu_time_scanner.dts_local_offset_cache;
        jlu->jlu_exttm.et_flags
            |= ETF_MACHINE_ORIENTED | ETF_SUB_NOT_IN_FORMAT | ETF_ZONE_SET;
        if (divisor == 1000) {
            jlu->jlu_exttm.et_flags |= ETF_MILLIS_SET;
        } else {
            jlu->jlu_exttm.et_flags |= ETF_MICROS_SET;
        }
        jlu->jlu_exttm.et_nsec = tv.tv_usec * 1000;
        if (tv.tv_sec < 0) {
            jlu->jlu_scan_error = log_format::scan_error{
                fmt::format(FMT_STRING("invalid numeric timestamp: {} / {} "
                                       "(timestamp-divisor) = {}"),
                            number_frag,
                            divisor,
                            tv.tv_sec),
            };
            return 1;
        }
        jlu->jlu_base_line->set_time(tv);
    } else if (!jlu->jlu_format->lf_start_timestamp_field.empty()
               && jlu->jlu_format->lf_start_timestamp_field == field_name)
    {
        long long divisor = jlu->jlu_format->elf_timestamp_divisor;
        auto scan_res = scn::scan_value<double>(number_frag.to_string_view());
        if (!scan_res) {
            log_error("invalid number %.*s", (int) numberLen, numberVal);
            return 0;
        }
        auto ts_val = scan_res.value().value();
        if (ts_val < 0) {
            jlu->jlu_scan_error = log_format::scan_error{
                fmt::format(
                    FMT_STRING("invalid numeric start-timestamp: {} / {} "
                               "(timestamp-divisor) = {}"),
                    number_frag,
                    divisor,
                    ts_val),
            };
            return 1;
        }
        jlu->jlu_start_time = std::chrono::microseconds(
            static_cast<int64_t>(ts_val * 1000000.0 / divisor));
    } else if (jlu->jlu_format->lf_subsecond_field == field_name) {
        auto scan_res = scn::scan_value<double>(number_frag.to_string_view());
        if (!scan_res) {
            log_error("invalid number %.*s", (int) numberLen, numberVal);
            return 0;
        }
        auto ts_val = scan_res.value().value();

        uint64_t millis = 0;
        jlu->jlu_exttm.et_flags &= ~(ETF_MICROS_SET | ETF_MILLIS_SET);
        switch (jlu->jlu_format->lf_subsecond_unit.value()) {
            case log_format::subsecond_unit::milli:
                millis = ts_val;
                jlu->jlu_exttm.et_nsec = ts_val * 1000000;
                jlu->jlu_exttm.et_flags |= ETF_MILLIS_SET;
                break;
            case log_format::subsecond_unit::micro:
                millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::microseconds((int64_t) ts_val))
                             .count();
                jlu->jlu_exttm.et_nsec = ts_val * 1000;
                jlu->jlu_exttm.et_flags |= ETF_MICROS_SET;
                break;
            case log_format::subsecond_unit::nano:
                millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::nanoseconds((int64_t) ts_val))
                             .count();
                jlu->jlu_exttm.et_nsec = ts_val;
                jlu->jlu_exttm.et_flags |= ETF_NANOS_SET;
                break;
        }
        jlu->jlu_exttm.et_flags |= ETF_SUB_NOT_IN_FORMAT;
        jlu->jlu_base_line->set_subsecond_time(
            std::chrono::milliseconds(millis));
    } else if (jlu->jlu_format->elf_level_field == field_name) {
        if (jlu->jlu_format->elf_level_pairs.empty()) {
            auto new_level = jlu->jlu_format->convert_level(
                number_frag, jlu->jlu_batch_context);
            if (new_level != LEVEL_UNKNOWN) {
                jlu->jlu_base_line->set_level(new_level);
            }
        } else {
            auto scan_res
                = scn::scan_int<int64_t>(number_frag.to_string_view());
            if (!scan_res) {
                log_error("invalid number %.*s", (int) numberLen, numberVal);
                return 0;
            }
            auto level_int = scan_res.value().value();

            for (const auto& pair : jlu->jlu_format->elf_level_pairs) {
                if (pair.first == level_int) {
                    jlu->jlu_base_line->set_level(pair.second);
                    break;
                }
            }
        }
    } else if (vd != nullptr) {
        if (jlu->jlu_format->elf_thread_id_field == field_name) {
            auto& sbc = *jlu->jlu_batch_context;
            auto tid_sk = string_key::from(number_frag);
            auto tid_iter = sbc.sbc_tids.ltis_tid_ranges.find(tid_sk);
            tid_sk = tid_iter == sbc.sbc_tids.ltis_tid_ranges.end()
                ? tid_sk.to_owned(sbc.sbc_allocator)
                : tid_iter->first;
            jlu->jlu_tid_frag = tid_sk;
        }
        if ((vd->vd_meta.lvm_kind == value_kind_t::VALUE_INTEGER
             || vd->vd_meta.lvm_kind == value_kind_t::VALUE_FLOAT)
            && !vd->vd_meta.lvm_foreign_key && !vd->vd_meta.lvm_identifier)
        {
            auto scan_res
                = scn::scan_value<double>(number_frag.to_string_view());
            if (!scan_res) {
                log_error("invalid number %.*s", (int) numberLen, numberVal);
                return 0;
            }
            val = scan_res.value().value();
            if (jlu->jlu_format->elf_duration_field == field_name) {
                auto dur_secs
                    = val.value() / jlu->jlu_format->elf_duration_divisor;
                auto us = std::chrono::microseconds(
                    static_cast<int64_t>(dur_secs * 1000000));
                jlu->jlu_duration = std::max(us, 1us);
            }
            if (jlu->jlu_format->elf_metric.md_value_field == field_name) {
                jlu->jlu_metric_value = val;
                // annotate() gets an integer for a number written without
                // a fraction or an exponent, whatever the field's kind.
                jlu->jlu_metric_int = std::nullopt;
                if (!std::any_of(
                        number_frag.begin(), number_frag.end(), [](char ch) {
                            return ch == '.' || ch == 'e' || ch == 'E';
                        }))
                {
                    auto int_res = scn::scan_value<int64_t>(
                        number_frag.to_string_view());
                    if (int_res && int_res->range().empty()) {
                        jlu->jlu_metric_int = int_res->value();
                    }
                }
            }
        }
    }

    jlu->add_sub_lines_for(vd,
                           ypc->is_level(1),
                           val,
                           (const unsigned char*) numberVal,
                           numberLen,
                           nullptr);

    return 1;
}

static int
json_array_start(void* ctx)
{
    auto* ypc = (yajlpp_parse_context*) ctx;
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;

    jlu->jlu_sub_start.push(yajl_get_bytes_consumed(jlu->jlu_handle) - 1);
    if (ypc->ypc_path_index_stack.size() == 2) {
        const auto* vd = jlu->get_field_def(ypc);

        jlu->add_sub_lines_for(vd, true, std::nullopt, nullptr, -1, nullptr);
    }

    return 1;
}

static int
json_array_start_const(void* ctx)
{
    auto* ypc = (yajlpp_parse_context*) ctx;
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;

    jlu->jlu_sub_start.push(yajl_get_bytes_consumed(jlu->jlu_handle) - 1);

    return 1;
}

static int
json_array_end(void* ctx)
{
    auto* ypc = (yajlpp_parse_context*) ctx;
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;
    const auto* vd = ypc->ypc_path_index_stack.size() > 1
        ? jlu->get_field_def(ypc)
        : nullptr;

    if (ypc->ypc_path_index_stack.size() == 1 || vd != nullptr) {
        intern_string_t field_name;
        if (vd != nullptr) {
            field_name = vd->vd_meta.lvm_name;
        } else {
            field_name = ypc->get_path();
        }
        auto sub_start = jlu->jlu_sub_start.top();
        size_t sub_end = yajl_get_bytes_consumed(jlu->jlu_handle);
        auto json_frag = string_fragment::from_byte_range(
            jlu->jlu_shared_buffer.get_data(), sub_start, sub_end);
        jlu->jlu_line_values.lvv_values.emplace_back(
            jlu->jlu_format->get_value_meta(field_name,
                                            value_kind_t::VALUE_JSON),
            json_frag);
        if (field_name == jlu->jlu_format->elf_opid_field) {
            jlu->jlu_opid_desc_frag = json_frag;
        }
    }
    jlu->jlu_sub_start.pop();

    return 1;
}

static int
read_array_end(void* ctx)
{
    auto* ypc = (yajlpp_parse_context*) ctx;
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;
    const auto* vd = ypc->ypc_path_index_stack.size() > 1
        ? jlu->get_field_def(ypc)
        : nullptr;

    if (ypc->ypc_path_index_stack.size() == 1 || vd != nullptr) {
        const intern_string_t field_name = ypc->get_path_fragment_i(0);
        auto sub_start = jlu->jlu_sub_start.top();
        jlu->jlu_sub_start.pop();
        size_t sub_end = yajl_get_bytes_consumed(jlu->jlu_handle);
        auto json_frag = string_fragment::from_byte_range(
            jlu->jlu_shared_buffer.get_data(), sub_start, sub_end);
        if (field_name == jlu->jlu_format->elf_opid_field) {
            jlu->jlu_opid_desc_frag = json_frag;
        }
        if (ypc->ypc_path_index_stack.size() > 1 && vd != nullptr) {
            jlu->add_sub_lines_for(
                vd, false, std::nullopt, nullptr, -1, nullptr);
        }
    }

    return 1;
}

static const json_path_container json_log_handlers = {
    yajlpp::pattern_property_handler("\\w+")
        .add_cb(read_json_null)
        .add_cb(read_json_bool)
        .add_cb(read_json_number)
        .add_cb(read_json_field),
};

static int rewrite_json_field(yajlpp_parse_context* ypc,
                              const unsigned char* str,
                              size_t len,
                              yajl_string_props_t*);

static int
rewrite_json_null(yajlpp_parse_context* ypc)
{
    auto jlu = (json_log_userdata*) ypc->ypc_userdata;
    const auto* vd = jlu->get_field_def(ypc);

    if (!ypc->is_level(1) && vd == nullptr) {
        return 1;
    }
    jlu->jlu_line_values.lvv_values.emplace_back(
        jlu->jlu_format->get_value_meta(ypc, vd, value_kind_t::VALUE_NULL));

    return 1;
}

static int
rewrite_json_bool(yajlpp_parse_context* ypc, int val)
{
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;
    const auto* vd = jlu->get_field_def(ypc);

    if (!ypc->is_level(1) && vd == nullptr) {
        return 1;
    }
    jlu->jlu_line_values.lvv_values.emplace_back(
        jlu->jlu_format->get_value_meta(ypc, vd, value_kind_t::VALUE_BOOLEAN),
        (bool) val);
    return 1;
}

static int
rewrite_json_int(yajlpp_parse_context* ypc, long long val)
{
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;
    const auto* vd = jlu->get_field_def(ypc);

    if (vd != nullptr) {
        const intern_string_t field_name = vd->vd_meta.lvm_name;
        if (jlu->jlu_format->lf_timestamp_field == field_name) {
            long long divisor = jlu->jlu_format->elf_timestamp_divisor;
            timeval tv;

            tv.tv_sec = val / divisor;
            tv.tv_usec = fmod(val, divisor) * (1000000.0 / divisor);
            jlu->jlu_end_time = to_us(tv);
            jlu->jlu_time_scanner.to_localtime(tv.tv_sec, jlu->jlu_exttm);
            jlu->jlu_exttm.et_gmtoff
                = jlu->jlu_time_scanner.dts_local_offset_cache;
            jlu->jlu_exttm.et_flags |= ETF_MACHINE_ORIENTED
                | ETF_SUB_NOT_IN_FORMAT | ETF_ZONE_SET | ETF_Z_FOR_UTC;
            if (divisor == 1) {
                jlu->jlu_exttm.et_flags |= ETF_MICROS_SET;
            } else {
                jlu->jlu_exttm.et_flags |= ETF_MILLIS_SET;
            }
            jlu->jlu_exttm.et_nsec = tv.tv_usec * 1000;
        } else if (!jlu->jlu_format->lf_start_timestamp_field.empty()
                   && jlu->jlu_format->lf_start_timestamp_field == field_name)
        {
            long long divisor = jlu->jlu_format->elf_timestamp_divisor;
            jlu->jlu_start_time = std::chrono::microseconds(
                static_cast<int64_t>(val * 1000000.0 / divisor));
        } else if (jlu->jlu_format->lf_subsecond_field == field_name) {
            jlu->jlu_exttm.et_flags &= ~(ETF_MICROS_SET | ETF_MILLIS_SET);
            switch (jlu->jlu_format->lf_subsecond_unit.value()) {
                case log_format::subsecond_unit::milli:
                    jlu->jlu_exttm.et_nsec = val * 1000000;
                    jlu->jlu_exttm.et_flags |= ETF_MILLIS_SET;
                    break;
                case log_format::subsecond_unit::micro:
                    jlu->jlu_exttm.et_nsec = val * 1000;
                    jlu->jlu_exttm.et_flags |= ETF_MICROS_SET;
                    break;
                case log_format::subsecond_unit::nano:
                    jlu->jlu_exttm.et_nsec = val;
                    jlu->jlu_exttm.et_flags |= ETF_NANOS_SET;
                    break;
            }
            jlu->jlu_exttm.et_flags |= ETF_SUB_NOT_IN_FORMAT;
        } else if (jlu->jlu_format->elf_duration_field == field_name) {
            auto dur_secs = val / jlu->jlu_format->elf_duration_divisor;
            jlu->jlu_duration
                = std::max(1us,
                           std::chrono::microseconds(
                               static_cast<int64_t>(dur_secs * 1000000.0)));
        }
    }

    if (!ypc->is_level(1) && vd == nullptr) {
        return 1;
    }
    if (vd != nullptr
        && vd->vd_meta.lvm_name == jlu->jlu_format->elf_thread_id_field)
    {
        jlu->jlu_tid_number = val;
    }
    jlu->jlu_line_values.lvv_values.emplace_back(
        jlu->jlu_format->get_value_meta(ypc, vd, value_kind_t::VALUE_INTEGER),
        (int64_t) val);
    return 1;
}

static int
rewrite_json_double(yajlpp_parse_context* ypc, double val)
{
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;
    const auto* vd = jlu->get_field_def(ypc);

    if (vd != nullptr) {
        const intern_string_t field_name = vd->vd_meta.lvm_name;
        if (jlu->jlu_format->lf_timestamp_field == field_name) {
            long long divisor = jlu->jlu_format->elf_timestamp_divisor;
            timeval tv;

            tv.tv_sec = val / divisor;
            tv.tv_usec = fmod(val, divisor) * (1000000.0 / divisor);
            jlu->jlu_end_time = to_us(tv);
            jlu->jlu_time_scanner.to_localtime(tv.tv_sec, jlu->jlu_exttm);
            jlu->jlu_exttm.et_gmtoff
                = jlu->jlu_time_scanner.dts_local_offset_cache;
            jlu->jlu_exttm.et_flags |= ETF_MACHINE_ORIENTED
                | ETF_SUB_NOT_IN_FORMAT | ETF_ZONE_SET | ETF_Z_FOR_UTC;
            if (divisor == 1) {
                jlu->jlu_exttm.et_flags |= ETF_MICROS_SET;
            } else {
                jlu->jlu_exttm.et_flags |= ETF_MILLIS_SET;
            }
            jlu->jlu_exttm.et_nsec = tv.tv_usec * 1000;
        } else if (!jlu->jlu_format->lf_start_timestamp_field.empty()
                   && jlu->jlu_format->lf_start_timestamp_field == field_name)
        {
            long long divisor = jlu->jlu_format->elf_timestamp_divisor;
            jlu->jlu_start_time = std::chrono::microseconds(
                static_cast<int64_t>(val * 1000000.0 / divisor));
        } else if (jlu->jlu_format->lf_subsecond_field == field_name) {
            jlu->jlu_exttm.et_flags &= ~(ETF_MICROS_SET | ETF_MILLIS_SET);
            switch (jlu->jlu_format->lf_subsecond_unit.value()) {
                case log_format::subsecond_unit::milli:
                    jlu->jlu_exttm.et_nsec = val * 1000000;
                    jlu->jlu_exttm.et_flags |= ETF_MILLIS_SET;
                    break;
                case log_format::subsecond_unit::micro:
                    jlu->jlu_exttm.et_nsec = val * 1000;
                    jlu->jlu_exttm.et_flags |= ETF_MICROS_SET;
                    break;
                case log_format::subsecond_unit::nano:
                    jlu->jlu_exttm.et_nsec = val;
                    jlu->jlu_exttm.et_flags |= ETF_NANOS_SET;
                    break;
            }
            jlu->jlu_exttm.et_flags |= ETF_SUB_NOT_IN_FORMAT;
        } else if (jlu->jlu_format->elf_duration_field == field_name) {
            auto dur_secs = val / jlu->jlu_format->elf_duration_divisor;
            jlu->jlu_duration
                = std::max(1us,
                           std::chrono::microseconds(
                               static_cast<int64_t>(dur_secs * 1000000.0)));
        }
    }

    if (!ypc->is_level(1) && vd == nullptr) {
        return 1;
    }
    jlu->jlu_line_values.lvv_values.emplace_back(
        jlu->jlu_format->get_value_meta(ypc, vd, value_kind_t::VALUE_FLOAT),
        val);

    return 1;
}

static int
rewrite_json_metric_number(yajlpp_parse_context* ypc,
                           const char* number,
                           size_t length)
{
    const auto token = std::string_view{number, length};
    if (token.find_first_of(".eE") == std::string_view::npos) {
        auto integer = scn::scan_value<int64_t>(token);
        if (integer && integer->range().empty()) {
            return rewrite_json_int(ypc, integer->value());
        }

        const auto* jlu = static_cast<json_log_userdata*>(ypc->ypc_userdata);
        const auto& defs = jlu->jlu_format->elf_value_def_frag_map;
        const auto def = defs.find(ypc->get_path_as_string_fragment());
        if (def == defs.end() || def->second == nullptr
            || def->second->vd_meta.lvm_name
                != jlu->jlu_format->elf_metric.md_value_field)
        {
            return 0;
        }
        // The metric scan stores integers outside int64_t as doubles.
    }
    auto real = scn::scan_value<double>(token);
    if (real && real->range().empty()) {
        return rewrite_json_double(ypc, real->value());
    }
    return 0;
}

static json_path_container
make_json_log_rewrite_handlers(bool metrics)
{
    auto handler = yajlpp::pattern_property_handler("\\w+");
    handler
        .add_cb(rewrite_json_null)
        .add_cb(rewrite_json_bool)
        .add_cb(rewrite_json_int)
        .add_cb(rewrite_json_double)
        .add_cb(rewrite_json_field);
    if (metrics) {
        handler.add_cb(rewrite_json_metric_number);
    }
    return {std::move(handler)};
}

static const auto json_log_rewrite_handlers
    = make_json_log_rewrite_handlers(false);
static const auto json_metric_log_rewrite_handlers
    = make_json_log_rewrite_handlers(true);

bool
external_log_format::scan_for_partial(const log_format_file_state& lffs,
                                      shared_buffer_ref& sbr,
                                      size_t& len_out) const
{
    if (this->lf_file_type != file_type_t::TEXT) {
        return false;
    }

    const auto& pat
        = this->elf_pattern_order[lffs.lffs_pattern_locks.last_pattern_index()];
    if (!this->lf_multiline) {
        len_out = pat->p_pcre.pp_value->match_partial(sbr.to_string_fragment());
        return true;
    }

    if (pat->p_timestamp_end == -1 || pat->p_timestamp_end > (int) sbr.length())
    {
        len_out = 0;
        return false;
    }

    len_out = pat->p_pcre.pp_value->match_partial(sbr.to_string_fragment());
    return (int) len_out > pat->p_timestamp_end;
}

std::vector<lnav::console::snippet>
external_log_format::get_snippets() const
{
    std::vector<lnav::console::snippet> retval;

    for (const auto& src_pair : this->elf_format_sources) {
        retval.emplace_back(lnav::console::snippet::from(src_pair.first, "")
                                .with_line(src_pair.second));
    }

    return retval;
}

log_format::scan_result_t
external_log_format::scan_json(std::vector<logline>& dst,
                               const line_info& li,
                               shared_buffer_ref& sbr,
                               scan_batch_context& sbc)
{
    auto line_frag = sbr.to_string_fragment();
    auto& ll = dst.back();
    const auto line_index = dst.size() - 1;

    if (!line_frag.startswith("{")) {
        if (!this->lf_specialized) {
            return scan_no_match{"line is not a JSON object"};
        }

        ll.set_level(LEVEL_INVALID);
        return scan_match{0};
    }

    sbc.sbc_value_stats.resize(this->elf_value_defs.size());

    // A specialized copy belongs to one file and parks the values it parses
    // for the render pass to pick up.  A root is shared by every file being
    // probed against it, so a candidate parses into a per-thread throwaway
    // that nothing reads back.
    thread_local json_scan_scratch probe_scratch;

    const auto is_probe = !this->lf_specialized;
    if (is_probe) {
        probe_scratch.ensure_parser();
        probe_scratch.jss_line_values.clear();
        // The read order is a positional memo keyed on nothing but the field
        // name, and two formats routinely share names ("ts", "msg"), so it
        // cannot be carried from one candidate to the next -- doing so hands
        // back the other format's value_def.  Detection is a few hundred
        // lines, so rebuilding it per probed line costs little.
        probe_scratch.jss_read_order.clear();
        probe_scratch.jss_field_allocator.reset();
    } else {
        // Start each line with empty values, so the arena doesn't keep every
        // line's copies until the next render.  That overwrites what the
        // render pass parked, so its cached subline has to be parsed again.
        this->jlf_line_values.clear();
        this->jlf_cached_offset = -1;
    }
    auto& line_values = is_probe ? probe_scratch.jss_line_values
                                 : this->jlf_line_values;
    auto& desc_captures = is_probe ? probe_scratch.jss_desc_captures
                                   : this->lf_desc_captures;
    auto& desc_allocator = is_probe ? probe_scratch.jss_desc_allocator
                                    : this->lf_desc_allocator;

    auto& ypc = is_probe ? *probe_scratch.jss_parse_context
                         : *this->jlf_parse_context;
    yajl_handle handle = is_probe ? probe_scratch.jss_yajl_handle.get()
                                  : this->jlf_yajl_handle.get();
    auto& read_order = is_probe ? probe_scratch.jss_read_order
                                : this->elf_value_def_read_order;
    auto& field_allocator = is_probe ? probe_scratch.jss_field_allocator
                                     : this->elf_allocator;
    json_log_userdata jlu(sbr,
                          &sbc,
                          sbc.sbc_time_scanner,
                          line_values,
                          desc_captures,
                          desc_allocator,
                          read_order,
                          field_allocator);

    if (li.li_partial) {
        log_debug("skipping partial line at offset %lld",
                  li.li_file_range.fr_offset);
        if (this->lf_specialized) {
            ll.set_level(LEVEL_INVALID);
        }
        return scan_incomplete{};
    }

    const auto* line_data = (const unsigned char*) sbr.get_data();

    desc_captures.clear();
    desc_allocator.reset();

    ll.set_time(0us);
    yajl_reset(handle);
    ypc.set_static_handler(json_log_handlers.jpc_children[0]);
    ypc.ypc_userdata = &jlu;
    ypc.ypc_ignore_unused = true;
    ypc.ypc_alt_callbacks.yajl_start_array = json_array_start;
    ypc.ypc_alt_callbacks.yajl_start_map = json_array_start;
    ypc.ypc_alt_callbacks.yajl_end_array = read_array_end;
    ypc.ypc_alt_callbacks.yajl_end_map = read_array_end;
    jlu.jlu_format = this;
    jlu.jlu_base_line = &ll;
    jlu.jlu_line_value = sbr.get_data();
    jlu.jlu_line_size = sbr.length();
    jlu.jlu_handle = handle;
    jlu.jlu_format_hits.resize(this->jlf_line_format.size());
    if (yajl_parse(handle, line_data, sbr.length()) == yajl_status_ok
        && yajl_complete_parse(handle) == yajl_status_ok)
    {
        if (jlu.jlu_scan_error) {
            if (this->lf_specialized) {
                ll.set_level(LEVEL_INVALID);
                return scan_match{};
            }
            return jlu.jlu_scan_error.value();
        }
        if (ll.get_time() == 0us) {
            ll.set_ignore(true);
            if (this->lf_specialized) {
                return scan_match{};
            }

            return scan_no_match{
                "JSON message does not have expected timestamp property"};
        }

        const auto has_metric_name = !jlu.jlu_metric_name.empty()
            || (jlu.jlu_metric_name_copy
                && !jlu.jlu_metric_name_copy->empty());
        if (this->elf_metric.is_defined() && !this->lf_specialized
            && (!has_metric_name || !jlu.jlu_metric_value))
        {
            // Any JSON log with the timestamp field would match otherwise,
            // and a line of a metrics log is a sample.
            ll.set_ignore(true);
            return scan_no_match{
                "JSON message does not have a metric name and value"};
        }

        if (has_metric_name && jlu.jlu_metric_value) {
            const auto counter = jlu.jlu_metric_counter;
            const intern_string_t metric_name = jlu.jlu_metric_name.empty()
                ? intern_string::lookup(jlu.jlu_metric_name_copy.value())
                : jlu.jlu_metric_name;
            auto unit_suffix = string_fragment{};
            auto unit_divisor = 1.0;
            auto vd_iter
                = this->elf_value_defs.find(this->elf_metric.md_value_field);
            if (vd_iter != this->elf_value_defs.end()) {
                unit_suffix = vd_iter->second->vd_meta.lvm_unit_suffix
                                  .to_string_fragment();
                unit_divisor = vd_iter->second->vd_meta.lvm_unit_divisor;
            }
            const auto settings
                = this->elf_metric.display_settings_for(metric_name);
            if (!settings.ds_unit_suffix.empty()) {
                unit_suffix = settings.ds_unit_suffix.to_string_fragment();
            }
            if (settings.ds_unit_divisor) {
                unit_divisor = settings.ds_unit_divisor.value();
            }
            sbc.sbc_metrics.add_sample(metric_name,
                                       jlu.jlu_metric_value.value(),
                                       counter,
                                       line_index,
                                       ll.get_time<std::chrono::microseconds>(),
                                       unit_suffix,
                                       unit_divisor);

            auto& sample = sbc.sbc_metric_samples.emplace_back();
            sample.sms_line = line_index;
            sample.sms_name = metric_name;
            if (jlu.jlu_metric_int) {
                sample.sms_value = jlu.jlu_metric_int.value();
            } else {
                sample.sms_value = scanned_metric_sample::float_value{
                    jlu.jlu_metric_value.value(),
                    intern_string_t{},
                };
            }
        }

        // A metrics log's samples at the same time are one message.
        const auto counted = this->count_metric_line(
            dst,
            jlu.jlu_tid_frag
                ? std::make_optional(jlu.jlu_tid_frag->to_frag())
                : std::nullopt);
        if (jlu.jlu_tid_frag) {
            line_values.lvv_thread_id_value
                = jlu.jlu_tid_frag->to_frag().to_owned(
                    line_values.lvv_allocator);
            auto tid_iter = sbc.sbc_tids.insert_tid(
                sbc.sbc_allocator, jlu.jlu_tid_frag.value(), ll.get_time<>());
            if (counted) {
                tid_iter->second.titr_level_stats.update_msg_count(
                    ll.get_msg_level());
            }
        } else if (counted) {
            sbc.sbc_tids.add_no_tid(ll.get_time<>(), ll.get_msg_level());
        }

        if (jlu.jlu_start_time && jlu.jlu_end_time && !jlu.jlu_duration) {
            if (jlu.jlu_end_time.value() > jlu.jlu_start_time.value()) {
                jlu.jlu_duration
                    = jlu.jlu_end_time.value() - jlu.jlu_start_time.value();
            }
        }

        auto found_opid_desc = false;
        if (this->elf_opid_field.empty()
            && this->lf_opid_source.value_or(opid_source_t::from_description)
                == opid_source_t::from_description
            && this->lf_opid_description_def->size() == 1)
        {
            const auto& od = this->lf_opid_description_def->begin()->second;
            for (const auto& desc : *od.od_descriptors) {
                auto desc_iter = desc_captures.find(desc.od_field.pp_value);
                if (desc_iter == desc_captures.end()) {
                    continue;
                }
                jlu.jlu_opid_hasher.update(desc_iter->second);
                found_opid_desc = true;
            }

        } else if (!jlu.jlu_opid_desc_frag && !jlu.jlu_opid_frag
                   && jlu.jlu_duration)
        {
            jlu.jlu_opid_hasher.update(sbr.to_string_fragment());
        }

        // Only synthesize an opid when the line did not have one of its
        // own, the way the text path does in finalize_line().
        if (!jlu.jlu_opid_frag
            && (jlu.jlu_opid_desc_frag || jlu.jlu_duration
                || (found_opid_desc
                    && this->lf_opid_description_def->size() == 1)))
        {
            char buf[hasher::STRING_SIZE];
            jlu.jlu_opid_hasher.to_string(buf);
            auto opid_sk = string_key::from(buf, sizeof(buf) - 1);
            auto opid_iter = sbc.sbc_opids.los_opid_ranges.find(opid_sk);
            opid_sk = opid_iter == sbc.sbc_opids.los_opid_ranges.end()
                ? opid_sk.to_owned(sbc.sbc_allocator)
                : opid_iter->first;
            jlu.jlu_opid_frag = opid_sk;
        }

        if (jlu.jlu_opid_frag) {
            line_values.lvv_opid_value = jlu.jlu_opid_frag->to_frag().to_owned(
                line_values.lvv_allocator);
            line_values.lvv_opid_provenance
                = logline_value_vector::opid_provenance::file;
            auto opid_iter = this->record_opid(jlu.jlu_opid_frag.value(),
                                               jlu.jlu_duration.value_or(1us),
                                               ll.get_time<>(),
                                               ll.get_msg_level(),
                                               sbc);
            auto& elems = opid_iter->second.otr_description.lod_elements;
            if (jlu.jlu_opid_desc_frag && elems.empty()) {
                elems.insert(0,
                             fmt::format(FMT_STRING(" {}"),
                                         jlu.jlu_opid_desc_frag.value()));
            }

            if (jlu.jlu_subid) {
                auto subid_frag
                    = string_fragment::from_str(jlu.jlu_subid.value());

                auto* ostr = sbc.sbc_opids.sub_op_in_use(sbc.sbc_allocator,
                                                         opid_iter,
                                                         subid_frag,
                                                         ll.get_time<>(),
                                                         ll.get_msg_level());
                if (ostr != nullptr && ostr->ostr_description.empty()) {
                    log_op_description sub_desc;
                    this->update_op_description(
                        *this->lf_subid_description_def_vec,
                        sub_desc,
                        desc_captures);
                    if (!sub_desc.lod_elements.empty()) {
                        auto& sub_desc_def
                            = this->lf_subid_description_def_vec->at(
                                sub_desc.lod_index.value());
                        ostr->ostr_description
                            = sub_desc_def->to_string(sub_desc.lod_elements);
                    }
                }
            }

            auto& otr = opid_iter->second;
            this->update_op_description(*this->lf_opid_description_def_vec,
                                        otr.otr_description,
                                        desc_captures);
        } else {
            line_values.lvv_opid_value = std::nullopt;
        }

        // What annotate() gives for the line, for the file's per-line cache.
        sbc.sbc_line_ids_set = true;
        sbc.sbc_line_tid = jlu.jlu_tid_frag;
        sbc.sbc_line_opid = jlu.jlu_opid_frag;

        jlu.jlu_sub_line_count += this->jlf_line_format_init_count;
        if (this->elf_metric.is_defined()) {
            // A metric's lines are shown as samples, not rendered by the
            // format, so they never have more than one line.
            jlu.jlu_sub_line_count = 1;
        }
        ll.set_has_ansi(jlu.jlu_has_ansi);
        // The parser doesn't validate strings (yajl_dont_validate_strings),
        // so the values drawn on every sub-line are only as valid as the raw
        // line: the clones below don't get the check the file does for the
        // last line of a scan.
        ll.set_valid_utf(jlu.jlu_valid_utf
                         && li.li_utf8_scan_result.is_valid());
        auto sub_ll = ll.clone();
        sub_ll.set_continued(true);
        for (int lpc = 1; lpc < jlu.jlu_sub_line_count; lpc++) {
            sub_ll.set_sub_line(lpc);
            dst.emplace_back(std::move(sub_ll));
        }
        this->timestamp_flags_for(sbc) = jlu.jlu_exttm.et_flags;

        if (!this->lf_specialized) {
            static const intern_string_t ts_field
                = intern_string::lookup("__timestamp__", -1);
            static const intern_string_t level_field
                = intern_string::lookup("__level__");
            static const intern_string_t duration_field
                = intern_string::lookup("__duration__");
            for (const auto& [index, jfe] :
                 lnav::itertools::enumerate(this->jlf_line_format))
            {
                if (jfe.jfe_type != json_log_field::VARIABLE
                    || jfe.jfe_value.pp_value == ts_field
                    || jfe.jfe_value.pp_value == level_field
                    || jfe.jfe_value.pp_value == duration_field
                    || jfe.jfe_default_value != "-")
                {
                    continue;
                }
                if (!jlu.jlu_format_hits[index]) {
                    jlu.jlu_strikes += 1;
                }
            }
        }
    } else {
        unsigned char* msg;
        int line_count = 2;

        msg = yajl_get_error(
            handle, 1, (const unsigned char*) sbr.get_data(), sbr.length());
        if (msg != nullptr) {
            auto msg_frag = string_fragment::from_c_str(msg);
            log_debug("Unable to parse line at offset %lld: %.*s",
                      li.li_file_range.fr_offset,
                      msg_frag.length(),
                      msg_frag.data());
            line_count = msg_frag.count('\n') + 1;
            yajl_free_error(handle, msg);
        }
        if (!this->lf_specialized || dst.empty()) {
            return scan_no_match{"JSON parsing failed"};
        }
        ll.set_has_ansi(jlu.jlu_has_ansi);
        ll.set_valid_utf(jlu.jlu_valid_utf
                         && li.li_utf8_scan_result.is_valid());
        ll.set_level(LEVEL_INVALID);
        auto sub_ll = ll.clone();
        sub_ll.set_continued(true);
        for (int lpc = 1; lpc < line_count; lpc++) {
            sub_ll.set_sub_line(lpc);
            dst.emplace_back(std::move(sub_ll));
        }
    }

    if (jlu.jlu_quality > 0) {
        jlu.jlu_quality += 3000;
    }
    return scan_match{jlu.jlu_quality, jlu.jlu_strikes, jlu.jlu_precision};
}

static void
ingest_numeric_value(const external_log_format::value_def& vd,
                     string_fragment field_sf,
                     std::optional<string_fragment> unit_sf,
                     scan_batch_context& sbc)
{
    if (vd.vd_meta.lvm_identifier || vd.vd_meta.lvm_foreign_key) {
        return;
    }
    if (!field_sf.is_valid()) {
        return;
    }

    std::optional<double> dvalue_opt;
    switch (vd.vd_meta.lvm_kind) {
        case value_kind_t::VALUE_INTEGER: {
            int64_t ivalue;
            auto from_res = fast_float::from_chars(
                field_sf.begin(), field_sf.end(), ivalue);
            if (from_res.ec == std::errc()) {
                dvalue_opt = ivalue;
            }
            break;
        }
        case value_kind_t::VALUE_FLOAT: {
            auto scan_res = scn::scan_value<double>(field_sf.to_string_view());
            if (scan_res) {
                dvalue_opt = scan_res->value();
            }
            break;
        }
        default:
            break;
    }
    if (!dvalue_opt) {
        return;
    }

    auto dvalue = dvalue_opt.value();
    if (unit_sf && unit_sf->is_valid()) {
        auto unit_iter
            = vd.vd_unit_scaling.find(intern_string::lookup(unit_sf.value()));
        if (unit_iter != vd.vd_unit_scaling.end()) {
            unit_iter->second.scale(dvalue);
        }
    }
    sbc.sbc_value_stats[vd.vd_meta.lvm_values_index.value()].add_value(dvalue);
}

log_opid_map::iterator
external_log_format::record_opid(const string_key& opid_cap,
                                 std::chrono::microseconds duration,
                                 std::chrono::microseconds log_us,
                                 log_level_t level,
                                 scan_batch_context& sbc)
{
    auto iter = sbc.sbc_opids.insert_op(sbc.sbc_allocator,
                                        opid_cap,
                                        log_us,
                                        this->lf_timestamp_point_of_reference,
                                        duration);
    iter->second.otr_level_stats.update_msg_count(level);
    return iter;
}

std::optional<log_opid_map::iterator>
external_log_format::finalize_line(logline& new_line,
                                   line_finalize_inputs& in,
                                   scan_batch_context& sbc)
{
    const auto log_us = new_line.get_time();
    const auto level = new_line.get_msg_level();

    if (!in.lfi_opid_cap && this->elf_opid_field.empty()
        && in.lfi_has_opid_desc)
    {
        in.lfi_opid_desc_hash.to_string(in.lfi_synth_opid_buf);
        in.lfi_opid_cap = string_fragment::from_bytes(
            in.lfi_synth_opid_buf, sizeof(in.lfi_synth_opid_buf) - 1);
    }
    if (!in.lfi_opid_cap && (in.lfi_duration_cap || in.lfi_start_ts_cap)) {
        hasher h;
        h.update(in.lfi_line_sf);
        h.to_string(in.lfi_synth_opid_buf);
        in.lfi_opid_cap = string_fragment::from_bytes(
            in.lfi_synth_opid_buf, sizeof(in.lfi_synth_opid_buf) - 1);
    }

    std::optional<log_opid_map::iterator> opid_iter;
    std::optional<string_key> line_opid;
    if (in.lfi_opid_cap && !in.lfi_opid_cap->empty()) {
        auto duration = std::chrono::microseconds::zero();
        if (in.lfi_duration_cap) {
            auto from_res
                = humanize::try_from<double>(in.lfi_duration_cap.value());
            if (from_res) {
                auto dur_secs = from_res->value / this->elf_duration_divisor;
                duration = std::chrono::microseconds(
                    static_cast<int64_t>(dur_secs * 1000000));
            }
        } else if (in.lfi_start_ts_cap) {
            exttm start_tm;
            timeval start_tv;
            auto dts = this->build_time_scanner(sbc.sbc_time_scanner);
            if (dts.scan(in.lfi_start_ts_cap->data(),
                         in.lfi_start_ts_cap->length(),
                         this->get_timestamp_formats(),
                         &start_tm,
                         start_tv))
            {
                auto start_us = to_us(start_tv);
                if (log_us > start_us) {
                    duration = log_us - start_us;
                }
            }
        }

        const auto opid_hf = string_key::from(in.lfi_opid_cap.value());
        opid_iter = this->record_opid(opid_hf, duration, log_us, level, sbc);
        line_opid = opid_iter.value()->first;
    }

    // What annotate() gives for the line, for the file's per-line cache: the
    // keys the line was filed under, whose text the batch's allocator owns
    // (the captures and a synthesized opid's buffer don't outlive the scan).
    sbc.sbc_line_ids_set = true;
    sbc.sbc_line_tid = std::nullopt;
    sbc.sbc_line_opid = line_opid;
    if (this->elf_thread_id_field.empty()) {
        if (in.lfi_terminated && in.lfi_counted) {
            sbc.sbc_tids.add_no_tid(log_us, level);
        }
    } else if (in.lfi_tid_cap) {
        const auto tid_hf = string_key::from(in.lfi_tid_cap.value());
        auto tid_iter
            = sbc.sbc_tids.insert_tid(sbc.sbc_allocator, tid_hf, log_us);
        if (in.lfi_counted) {
            tid_iter->second.titr_level_stats.update_msg_count(level);
        }
        sbc.sbc_line_tid = tid_iter->first;
    }

    return opid_iter;
}

external_log_format::timestamp_outcome
external_log_format::ingest_timestamp(string_fragment ts_sf,
                                      const logfile* lf,
                                      std::vector<logline>& dst,
                                      exttm& log_time_tm,
                                      timeval& log_tv,
                                      scan_batch_context& sbc)
{
    const char* last = sbc.sbc_time_scanner.scan(ts_sf.data(),
                                                 ts_sf.length(),
                                                 this->get_timestamp_formats(),
                                                 &log_time_tm,
                                                 log_tv);
    if (last == nullptr || last != ts_sf.end()) {
        const auto ls = sbc.sbc_time_scanner.unlock();
        last = sbc.sbc_time_scanner.scan(ts_sf.data(),
                                         ts_sf.length(),
                                         this->get_timestamp_formats(),
                                         &log_time_tm,
                                         log_tv);
        if (last == nullptr) {
            sbc.sbc_time_scanner.relock(ls);
            return timestamp_outcome::no_parse;
        }
        auto old_flags = this->timestamp_flags_for(sbc) & DATE_TIME_SET_FLAGS;
        auto new_flags = log_time_tm.et_flags & DATE_TIME_SET_FLAGS;
        if (new_flags != old_flags) {
            // The line is rejected, so the lines after it should still be
            // scanned with the format that was working.
            sbc.sbc_time_scanner.relock(ls);
            return timestamp_outcome::relock_mismatch;
        }
        if (lf != nullptr) {
            log_debug(
                "%s:%zu: date-time lock changed from %d(0x%x) to %d(0x%x)",
                lf->get_unique_path().c_str(),
                dst.size(),
                ls.ls_fmt_index,
                this->timestamp_flags_for(sbc),
                sbc.sbc_time_scanner.dts_fmt_lock,
                log_time_tm.et_flags);
        }
    }

    this->timestamp_flags_for(sbc) = log_time_tm.et_flags;
    if (!sbc.sbc_pattern_locks.pl_lines.empty()) {
        sbc.sbc_pattern_locks.pl_lines.back().pfl_timestamp_flags
            = log_time_tm.et_flags;
    }

    if (!(this->timestamp_flags_for(sbc)
          & (ETF_MILLIS_SET | ETF_MICROS_SET | ETF_NANOS_SET))
        && !dst.empty()
        && dst.back().get_time<std::chrono::seconds>().count() == log_tv.tv_sec
        && dst.back().get_subsecond_time<std::chrono::milliseconds>().count()
            != 0)
    {
        auto log_ms
            = dst.back().get_subsecond_time<std::chrono::microseconds>();
        log_time_tm.et_nsec
            = std::chrono::duration_cast<std::chrono::nanoseconds>(log_ms)
                  .count();
        log_tv.tv_usec
            = std::chrono::duration_cast<std::chrono::microseconds>(log_ms)
                  .count();
    }

    if (!((log_time_tm.et_flags & ETF_DAY_SET)
          && (log_time_tm.et_flags & ETF_MONTH_SET)
          && (log_time_tm.et_flags & ETF_YEAR_SET)))
    {
        this->check_for_new_year(dst, log_time_tm, log_tv, sbc);
    }

    return timestamp_outcome::ok;
}

// Returns the canonical text of a CSV cell.  separated_string's
// iterator preserves embedded `""` escape pairs verbatim; this
// collapses them back to a single `"` when present.  The fast path
// returns `field_sf` unchanged so cells without an embedded quote
// stay zero-copy; only cells that actually need unescaping get
// allocated out of `alloc`.
template<typename A>
static string_fragment
unescape_csv_cell(string_fragment field_sf, A alloc)
{
    if (!field_sf.find('"').has_value()) {
        return field_sf;
    }
    return string_fragment::from_str(
               separated_string::unescape_quoted(field_sf))
        .to_owned(alloc);
}

log_format::scan_result_t
external_log_format::scan_tabular(logfile& lf,
                                  std::vector<logline>& dst,
                                  const line_info& li,
                                  shared_buffer_ref& sbr,
                                  scan_batch_context& sbc)
{
    auto sf = sbr.to_string_fragment();
    if (this->lf_specialized) {
        auto& ll = dst.back();
        if (li.li_file_range.fr_offset < this->tlf_header_end) {
            // ignore header
            ll.set_ignore(true);
            return scan_match{1000};
        }

        sbc.sbc_value_stats.resize(this->elf_value_defs.size());
        auto ss = separated_string(sf);
        ss.ss_resume = std::exchange(this->tlf_suspended_state, std::nullopt);
        if (ss.ss_resume.has_value()) {
            ll.set_continued(true);
            ll.set_ignore(!this->jlf_line_format.empty());
            if (sf.empty()) {
                // An empty line in a quoted cell, like the blank lines in
                // the message of a Windows event.  It has no cells, so the
                // loop below would not carry the open quote to the next line.
                this->tlf_suspended_state = ss.ss_resume;
                this->tlf_sub_lines += 1;
                return scan_match{1000};
            }
        } else {
            this->tlf_sub_lines = 1 + this->jlf_line_format_init_count;
        }
        ss.ss_separator = this->tlf_separator;
        ss.ss_expected_count = this->elf_value_def_read_order.size();
        line_finalize_inputs lfi;
        lfi.lfi_line_sf = sf;
        // A quoted cell can span lines, so the time and level of a row can
        // be on a line after its first.  They belong to the whole row, so
        // they are given to the lines of the row that were already scanned.
        const auto for_row = [&dst, resumed = ss.ss_resume.has_value()](
                                 auto&& func) {
            auto index = dst.size() - 1;
            func(dst[index]);
            while (resumed && index > 0 && dst[index].is_continued()) {
                index -= 1;
                func(dst[index]);
            }
        };
        // Reused across rows, the way scan_json() reuses it, so the map
        // keeps its buckets instead of reallocating per line.
        this->lf_desc_captures.clear();
        size_t last_value_index = 0;
        for (auto ss_iter = ss.begin(); ss_iter != ss.end(); ++ss_iter) {
            auto field_sf = *ss_iter;
            if (ss_iter.unterminated_quote()) {
                this->tlf_suspended_state = ss_iter.suspend();
                lfi.lfi_terminated = false;
            }
            const auto value_index = ss_iter.index();
            last_value_index = value_index;
            if (value_index >= this->elf_value_def_read_order.size()) {
                break;
            }
            const auto* vd = this->elf_value_def_read_order[value_index].second;
            if (vd == nullptr) {
                continue;
            }

            if (vd->vd_meta.lvm_values_index) {
                auto& lvs
                    = sbc.sbc_value_stats[vd->vd_meta.lvm_values_index.value()];
                if (field_sf.length() > lvs.lvs_width) {
                    lvs.lvs_width = field_sf.length();
                }
                if (vd->vd_meta.lvm_identifier && !field_sf.empty()) {
                    lvs.add_text(field_sf);
                }
            }
            // CSV cells may carry a `""`-escaped double-quote literal;
            // collapse those before any downstream comparison or
            // conversion so e.g. a level field of `"WARN"` matches and
            // an opid of `"a""b"` becomes the canonical `a"b`.
            auto canon_sf = unescape_csv_cell(field_sf, sbc.sbc_allocator);
            if (vd->vd_meta.lvm_name == this->lf_timestamp_field) {
                exttm log_time_tm;
                timeval log_tv;
                if (this->ingest_timestamp(
                        canon_sf, &lf, dst, log_time_tm, log_tv, sbc)
                    == timestamp_outcome::ok)
                {
                    for_row([&ll, &sbc, log_us = to_us(log_tv)](
                                logline& row_ll) {
                        row_ll.set_time(&row_ll == &ll
                                            ? log_us
                                            : log_us + sbc.sbc_time_offset);
                    });
                } else {
                    ll.set_level(LEVEL_INVALID);
                }
            } else if (vd->vd_meta.lvm_name == this->elf_level_field) {
                const auto level = this->convert_level(canon_sf, &sbc);
                for_row([level](logline& row_ll) { row_ll.set_level(level); });
            } else if (vd->vd_meta.lvm_name == this->elf_opid_field) {
                if (!canon_sf.empty() && !canon_sf.is_one_of("-", "--")) {
                    lfi.lfi_opid_cap = canon_sf;
                }
            } else if (vd->vd_meta.lvm_name == this->elf_thread_id_field) {
                if (!canon_sf.empty() && !canon_sf.is_one_of("-", "--")) {
                    lfi.lfi_tid_cap = canon_sf;
                }
            } else if (vd->vd_meta.lvm_name == this->elf_duration_field) {
                if (!canon_sf.empty()) {
                    lfi.lfi_duration_cap = canon_sf;
                }
            } else if (vd->vd_meta.lvm_name == this->lf_start_timestamp_field) {
                if (!canon_sf.empty()) {
                    lfi.lfi_start_ts_cap = canon_sf;
                }
            } else if (vd->vd_meta.lvm_name == this->elf_src_file_field) {
                if (!canon_sf.empty()) {
                    lfi.lfi_src_file_cap = canon_sf;
                }
            } else if (vd->vd_meta.lvm_name == this->elf_src_line_field) {
                if (!canon_sf.empty()) {
                    lfi.lfi_src_line_cap = canon_sf;
                }
            } else {
                ingest_numeric_value(*vd, canon_sf, std::nullopt, sbc);
            }
            if (!canon_sf.empty() && vd->vd_is_opid_desc_field) {
                lfi.lfi_opid_desc_hash.update(canon_sf);
                lfi.lfi_has_opid_desc = true;
            }
            if (vd->vd_is_desc_field) {
                // No copy: canon_sf points either into the line's buffer or
                // into the batch arena, and the description is built from it
                // below, before this row is done with.
                this->lf_desc_captures.emplace(vd->vd_meta.lvm_name, canon_sf);
            }
        }
        if (this->tlf_suspended_state) {
            this->tlf_sub_lines += 1;
        } else {
            last_value_index += 1;
        }
        if (last_value_index >= this->elf_value_def_read_order.size()
            || this->tlf_suspended_state.has_value())
        {
            lfi.lfi_counted = this->count_metric_line(dst, lfi.lfi_tid_cap);
            auto opid_iter_opt = this->finalize_line(dst.back(), lfi, sbc);

            if (opid_iter_opt) {
                // What log_opid_definition reads back, and what names the op
                // in the all_opids view.
                this->update_op_description(
                    *this->lf_opid_description_def_vec,
                    opid_iter_opt.value()->second.otr_description,
                    this->lf_desc_captures);
            }
        } else if (sf.startswith("#")) {
            ll.set_ignore(true);
        } else {
            ll.set_level(LEVEL_INVALID);
        }

        if (!this->jlf_line_format.empty()) {
            static const intern_string_t body_name
                = intern_string::lookup("body", -1);
            size_t lpc = 0;
            if (ss.ss_resume) {
                lpc = ss.ss_resume->rs_index;
            }
            for (; lpc < this->elf_value_def_read_order.size()
                 && lpc < last_value_index;
                 lpc++)
            {
                const auto* vd = this->elf_value_def_read_order[lpc].second;
                if (vd == nullptr) {
                    if (!this->jlf_hide_extra) {
                        this->tlf_sub_lines += 1;
                    }
                    continue;
                }
                if (!vd->vd_meta.is_hidden() && !vd->vd_line_format_index
                    && vd->vd_meta.lvm_name != body_name)
                {
                    this->tlf_sub_lines += 1;
                }
            }
            if (!this->tlf_suspended_state) {
                auto sub_ll = ll.clone();
                sub_ll.set_continued(true);
                sub_ll.set_ignore(false);
                for (int lpc = 1; lpc < this->tlf_sub_lines; lpc++) {
                    sub_ll.set_sub_line(lpc);
                    dst.emplace_back(std::move(sub_ll));
                }
            }
        }

        return scan_match{1000};
    }
    if (dst.size() > 20) {
        return scan_no_match{"no tabular header found"};
    }

    enum class tabular_header_state : uint8_t {
        reading_metadata,
        have_column_header,
    };

    auto header_state = tabular_header_state::reading_metadata;
    std::optional<char> sep;
    for (auto ll_iter = lf.begin(); ll_iter != lf.end(); ++ll_iter) {
        if (ll_iter->is_sub_line()) {
            continue;
        }
        auto read_res = lf.read_raw_message(ll_iter);
        if (read_res.isErr()) {
            return scan_no_match{"cannot read header"};
        }

        auto hdr_sbr = read_res.unwrap();
        auto hdr_sf = hdr_sbr.to_string_fragment();
        if (header_state == tabular_header_state::reading_metadata) {
            // Excel-flavor CSVs sometimes start with `sep=<ch>` to
            // hint the delimiter.  Consume that as metadata and wait
            // for the real header on the next line.
            if (hdr_sf.startswith("sep=")) {
                const auto sep_sf = hdr_sf.substr(4);
                if (sep_sf.empty()) {
                    return scan_error{"sep= hint missing separator character"};
                }
                sep = sep_sf.data()[0];
                log_info("  %ld:found 'sep=' header: %x",
                         std::distance(lf.begin(), ll_iter),
                         sep.value());
            } else if (hdr_sf.startswith("#")) {
                log_info("  %ld:comment header -- %.*s",
                         std::distance(lf.begin(), ll_iter),
                         hdr_sf.length(),
                         hdr_sf.data());
            } else {
                if (!sep) {
                    sep = separated_string::detect_separator(sf);
                }
                if (!sep) {
                    return scan_no_match{"no separator found"};
                }

                auto ss = separated_string(sf);
                ss.ss_separator = sep.value();
                uint32_t hits = 0, misses = 0;

                // The header is this file's, not the format's, so it is
                // worked out into the batch and the names are owned by the
                // batch's arena.  adopt_scan_state() re-owns them into the
                // specialized copy that ends up reading the file.
                auto& st = sbc.format_state<external_scan_state>();

                st.ess_value_def_read_order.clear();
                for (auto hdr_name : ss) {
                    // Header cells may be CSV-quoted (e.g. an export
                    // wrapping a name that contains the separator or
                    // doubled quotes); collapse `""` back to `"` so the
                    // lookup matches what the format declares.
                    auto canon_hdr
                        = unescape_csv_cell(hdr_name, sbc.sbc_allocator);
                    auto value_iter
                        = this->elf_value_def_frag_map.find(canon_hdr);
                    if (value_iter != this->elf_value_def_frag_map.end()) {
                        hits += 1;
                        st.ess_value_def_read_order.emplace_back(
                            value_iter->first, value_iter->second);
                    } else {
                        misses += 1;
                        auto owned_name = canon_hdr.to_owned(sbc.sbc_allocator);
                        st.ess_value_def_read_order.emplace_back(owned_name,
                                                                 nullptr);
                    }
                }
                if (hits <= 2) {
                    return scan_no_match{"not enough columns matched"};
                }

                sbc.sbc_value_stats.resize(this->elf_value_defs.size());

                for (auto prev_iter = lf.begin(); prev_iter != ll_iter;
                     ++prev_iter)
                {
                    prev_iter->set_time(std::chrono::microseconds::zero());
                    prev_iter->set_level(LEVEL_UNKNOWN);
                    prev_iter->set_ignore(true);
                }

                log_info("  %ld:found column header -- %.*s",
                         std::distance(lf.begin(), ll_iter),
                         hdr_sf.length(),
                         hdr_sf.data());

                header_state = tabular_header_state::have_column_header;
                ll_iter->set_ignore(true);
                ll_iter->set_level(LEVEL_INVALID);
                st.ess_separator = sep.value();
                st.ess_header_end = li.li_file_range.next_offset();
                st.ess_extra_count = misses;
                return scan_match{1000, misses, hits};
            }
        }
    }

    return scan_no_match{"no tabular header found"};
}

log_format::scan_result_t
external_log_format::scan(logfile& lf,
                          std::vector<logline>& dst,
                          const line_info& li,
                          shared_buffer_ref& sbr,
                          scan_batch_context& sbc)
{
    // While probing, the batch context is shared with the other candidates
    // and so is reseeded on nearly every line.  Only do that once this format
    // has a chance of matching.
    auto seed = [&]() {
        sbc.seed_for(this);

        if (dst.size() == 1) {
            auto file_options = lf.get_file_options();

            if (file_options) {
                sbc.sbc_time_scanner.dts_default_zone
                    = file_options->second.fo_default_zone.pp_value;
            } else {
                sbc.sbc_time_scanner.dts_default_zone = nullptr;
            }
        }
    };

    if (this->lf_file_type == file_type_t::TABULAR) {
        seed();
        return this->scan_tabular(lf, dst, li, sbr, sbc);
    }

    if (this->lf_file_type == file_type_t::JSON) {
        if (!this->lf_specialized && !sbr.to_string_fragment().startswith("{"))
        {
            return scan_no_match{"line is not a JSON object"};
        }
        seed();
        return this->scan_json(dst, li, sbr, sbc);
    }

    int curr_fmt = -1, orig_lock = sbc.sbc_pattern_locks.last_pattern_index();
    int pat_index = orig_lock;
    auto line_sf = sbr.to_string_fragment();
    thread_local auto md = lnav::pcre2pp::match_data::unitialized();

    while (::next_format(this->elf_pattern_order, curr_fmt, pat_index)) {
        auto* fpat = this->elf_pattern_order[curr_fmt].get();
        auto* pat = fpat->p_pcre.pp_value.get();

        auto found_match
            = pat->capture_from(line_sf).into(md).found_p(PCRE2_NO_UTF_CHECK);
        if (!found_match) {
            if (!sbc.sbc_pattern_locks.empty() && pat_index != -1) {
                curr_fmt = -1;
                pat_index = -1;
            }
            continue;
        }
        fpat->coalesce_dups(md);

        seed();
        sbc.sbc_value_stats.resize(this->elf_value_defs.size());

        auto pushed_pattern_lock = false;
        if (orig_lock != curr_fmt) {
            uint32_t lock_line;

            if (!this->lf_specialized && orig_lock != -1) {
                log_debug("%s:%zu: changing pattern lock %d -> (%d)%s",
                          lf.get_unique_path().c_str(),
                          dst.size() - 1,
                          orig_lock,
                          curr_fmt,
                          this->elf_pattern_order[curr_fmt]->p_name.c_str());
            }
            if (sbc.sbc_pattern_locks.empty()) {
                lock_line = 0;
            } else {
                lock_line = dst.size() - 1;
            }
            sbc.sbc_pattern_locks.pl_lines.emplace_back(lock_line, curr_fmt);
            pushed_pattern_lock = true;
        }

        auto ts = md[fpat->p_timestamp_field_index];
        auto level_cap = md[fpat->p_level_field_index];
        auto opid_cap = md[fpat->p_opid_field_index];
        exttm log_time_tm;
        timeval log_tv;
        char combined_datetime_buf[512];

        if (fpat->p_time_field_index != -1) {
            auto time_cap = md[fpat->p_time_field_index];
            if (ts && time_cap) {
                auto ts_str_len = snprintf(combined_datetime_buf,
                                           sizeof(combined_datetime_buf),
                                           "%.*sT%.*s",
                                           ts->length(),
                                           ts->data(),
                                           time_cap->length(),
                                           time_cap->data());
                ts = string_fragment::from_bytes(combined_datetime_buf,
                                                 ts_str_len);
            }
        }

        auto level = this->convert_level(
            level_cap.value_or(string_fragment::invalid()), &sbc);

        if (!ts) {
            level = log_level_t::LEVEL_INVALID;
        } else {
            auto outcome = this->ingest_timestamp(
                *ts, &lf, dst, log_time_tm, log_tv, sbc);
            if (outcome != timestamp_outcome::ok) {
                if (pushed_pattern_lock) {
                    sbc.sbc_pattern_locks.pl_lines.pop_back();
                }
                continue;
            }
        }

        auto log_us = to_us(log_tv);
        for (const auto& ivd : fpat->p_value_by_index) {
            if (!ivd.ivd_value_def->vd_meta.lvm_values_index) {
                continue;
            }

            ssize_t cap_size = md.capture_size(ivd.ivd_index);
            auto& lvs = sbc.sbc_value_stats[ivd.ivd_value_def->vd_meta
                                                .lvm_values_index.value()];

            if (cap_size > lvs.lvs_width) {
                lvs.lvs_width = cap_size;
            }
            // Identifier fields are explicitly excluded from numeric
            // ingest in `ingest_numeric_value`; route them to the
            // distinct-count estimator instead so columns like opid,
            // hostname, request_id surface a useful cardinality.
            if (ivd.ivd_value_def->vd_meta.lvm_identifier) {
                if (auto cap = md[ivd.ivd_index]) {
                    lvs.add_text(*cap);
                }
            }
        }

        for (auto value_index : fpat->p_numeric_value_indexes) {
            const indexed_value_def& ivd = fpat->p_value_by_index[value_index];
            auto num_cap = md[ivd.ivd_index];
            if (!num_cap) {
                continue;
            }
            auto unit_cap = ivd.ivd_unit_field_index >= 0
                ? md[ivd.ivd_unit_field_index]
                : std::nullopt;
            ingest_numeric_value(*ivd.ivd_value_def, *num_cap, unit_cap, sbc);
        }

        auto& new_line = dst.back();
        new_line.set_time(log_us);
        new_line.set_level(level);

        line_finalize_inputs lfi;
        lfi.lfi_opid_cap = opid_cap;
        lfi.lfi_tid_cap = md[fpat->p_thread_id_field_index];
        lfi.lfi_duration_cap = md[fpat->p_duration_field_index];
        lfi.lfi_start_ts_cap = md[fpat->p_start_timestamp_field_index];
        lfi.lfi_src_file_cap = md[fpat->p_src_file_field_index];
        lfi.lfi_src_line_cap = md[fpat->p_src_line_field_index];
        lfi.lfi_line_sf = line_sf;
        for (const auto& fidx : fpat->p_opid_description_field_indexes) {
            auto desc_cap = md[fidx];
            if (desc_cap) {
                lfi.lfi_opid_desc_hash.update(desc_cap.value());
                lfi.lfi_has_opid_desc = true;
            }
        }
        lfi.lfi_counted = this->count_metric_line(dst, lfi.lfi_tid_cap);
        auto opid_iter_opt = this->finalize_line(new_line, lfi, sbc);
        if (opid_iter_opt) {
            auto opid_iter = *opid_iter_opt;
            auto& otr = opid_iter->second;
            if (fpat->p_subid_field_index != -1) {
                auto subid_cap = md[fpat->p_subid_field_index];
                if (subid_cap && !subid_cap->empty()) {
                    auto* ostr = sbc.sbc_opids.sub_op_in_use(sbc.sbc_allocator,
                                                             opid_iter,
                                                             subid_cap.value(),
                                                             log_us,
                                                             level);
                    if (ostr != nullptr && ostr->ostr_description.empty()) {
                        log_op_description sub_desc;
                        this->update_op_description(
                            *this->lf_subid_description_def_vec,
                            sub_desc,
                            fpat,
                            md);
                        if (!sub_desc.lod_elements.empty()) {
                            auto& sub_desc_def
                                = this->lf_subid_description_def_vec->at(
                                    sub_desc.lod_index.value());
                            ostr->ostr_description = sub_desc_def->to_string(
                                sub_desc.lod_elements);
                        }
                    }
                }
            }
            this->update_op_description(*this->lf_opid_description_def_vec,
                                        otr.otr_description,
                                        fpat,
                                        md);
        }
        return scan_match{1000};
    }

    if (this->lf_specialized && !this->lf_multiline) {
        return scan_error{"line does not match any patterns"};
    }

    return scan_no_match{"no patterns matched"};
}

void
external_log_format::annotate(logfile* lf,
                              uint64_t line_number,
                              string_attrs_t& sa,
                              logline_value_vector& values) const
{
    thread_local auto md = lnav::pcre2pp::match_data::unitialized();

    auto& line = values.lvv_sbr;

    line.erase_ansi();
    if (this->lf_file_type == file_type_t::TABULAR
        && this->jlf_line_format.empty())
    {
        auto ll_iter = std::next(lf->begin(), line_number);

        if (ll_iter->is_continued()) {
            // XXX read previous lines so we can do a proper annotation
            return;
        }
        // Tabular format without line-format: get_subline left the row
        // raw, so parse it here directly.
        auto sf = line.to_string_fragment();
        auto ss = separated_string(sf);
        ss.ss_separator = this->tlf_separator;
        // Same column count the scan locked in, because a space separator
        // needs it to know which cell is the last one: every earlier cell
        // ends at a run of spaces, the last one absorbs them.  Without it
        // the last column comes back cut at its first double space, and the
        // opid synthesized below no longer matches the one keying all_opids.
        ss.ss_expected_count = this->elf_value_def_read_order.size();
        opid_desc_accum opid_desc;
        for (auto it = ss.begin(); it != ss.end(); ++it) {
            if (it.index() >= this->elf_value_def_read_order.size()) {
                break;
            }
            this->process_csv_cell(values, &sa, it, line, &opid_desc);
        }
        this->synthesize_tabular_opid(values, opid_desc, sf);

        return;
    }

    if (this->lf_file_type != file_type_t::TEXT) {
        if (this->jlf_cached_opts.full_message) {
            values = this->jlf_line_values;
            sa = this->jlf_attr_line.al_attrs;
        } else {
            values.lvv_sbr = this->jlf_line_values.lvv_sbr.clone();
            for (const auto& llv : this->jlf_line_values.lvv_values) {
                if (this->jlf_cached_sub_range.contains(llv.lv_origin)) {
                    values.lvv_values.emplace_back(llv);
                    values.lvv_values.back().lv_origin.shift(
                        this->jlf_cached_sub_range.lr_start,
                        -this->jlf_cached_sub_range.lr_start);
                }
            }
            for (const auto& attr : this->jlf_attr_line.al_attrs) {
                if (this->jlf_cached_sub_range.contains(attr.sa_range)) {
                    sa.emplace_back(attr);
                    sa.back().sa_range.shift(
                        this->jlf_cached_sub_range.lr_start,
                        -this->jlf_cached_sub_range.lr_start);
                }
            }
            values.lvv_opid_value = to_owned(
                this->jlf_line_values.lvv_opid_value, values.lvv_allocator);
            values.lvv_opid_provenance
                = this->jlf_line_values.lvv_opid_provenance;
            values.lvv_thread_id_value
                = to_owned(this->jlf_line_values.lvv_thread_id_value,
                           values.lvv_allocator);
            values.lvv_src_file_value = to_owned(
                this->jlf_line_values.lvv_src_file_value, values.lvv_allocator);
            values.lvv_src_line_value = to_owned(
                this->jlf_line_values.lvv_src_line_value, values.lvv_allocator);
            values.lvv_duration_value
                = this->jlf_line_values.lvv_duration_value;
        }
        log_format::annotate(lf, line_number, sa, values);
        return;
    }

    if (line.empty()) {
        return;
    }

    values.lvv_values.reserve(this->elf_value_defs.size());

    auto lffs = lf->get_format_file_state();
    int pat_index = lffs.lffs_pattern_locks.pattern_index_for_line(line_number);
    const auto& pat = *this->elf_pattern_order[pat_index];
    char tmp_opid_buf[hasher::STRING_SIZE];

    sa.reserve(pat.p_pcre.pp_value->get_capture_count());
    auto match_res
        = pat.p_pcre.pp_value->capture_from(line.to_string_fragment())
              .into(md)
              .matches(PCRE2_NO_UTF_CHECK)
              .ignore_error();
    if (!match_res) {
        // A continued line still needs a body.
        auto lr = line_range{0, (int) line.length()};
        sa.emplace_back(lr, SA_BODY.value());
        if (!this->lf_multiline) {
            auto len
                = pat.p_pcre.pp_value->match_partial(line.to_string_fragment());
            sa.emplace_back(
                line_range{(int) len, -1},
                SA_INVALID.value("Log line does not match any pattern"));
        }
        return;
    }
    pat.coalesce_dups(md);

    auto duration_cap = md[pat.p_duration_field_index];

    auto ts_cap = md[pat.p_timestamp_field_index];
    if (ts_cap) {
        sa.emplace_back(to_line_range(ts_cap.value()), L_TIMESTAMP.value());
        values.lvv_time_value = ts_cap;
    }

    auto opid_cap = md[pat.p_opid_field_index];
    // A synthesized opid, a hash of the description or of the line, is not
    // text in the line, so it gets no L_OPID range.
    auto opid_in_line = true;

    if (this->elf_opid_field.empty()
        && !pat.p_opid_description_field_indexes.empty())
    {
        auto empty_desc = true;
        hasher h;
        for (const auto& fidx : pat.p_opid_description_field_indexes) {
            auto desc_cap = md[fidx];
            if (desc_cap) {
                h.update(desc_cap.value());
                empty_desc = false;
            }
        }
        if (!empty_desc) {
            h.to_string(tmp_opid_buf);
            opid_cap = string_fragment::from_bytes(tmp_opid_buf,
                                                   sizeof(tmp_opid_buf) - 1);
            opid_in_line = false;
        }
    } else if (duration_cap && !opid_cap) {
        hasher h;
        h.update(line.to_string_fragment());
        h.to_string(tmp_opid_buf);
        opid_cap = string_fragment::from_bytes(tmp_opid_buf,
                                               sizeof(tmp_opid_buf) - 1);
        opid_in_line = false;
    }
    if (opid_cap && !opid_cap->empty()) {
        if (opid_in_line) {
            sa.emplace_back(to_line_range(opid_cap.value()), L_OPID.value());
        }
        values.lvv_opid_value = opid_cap->to_owned(values.lvv_allocator);
        values.lvv_opid_provenance
            = logline_value_vector::opid_provenance::file;
    }

    auto body_cap = md[pat.p_body_field_index];
    auto level_cap = md[pat.p_level_field_index];
    auto src_file_cap = md[pat.p_src_file_field_index];
    auto src_line_cap = md[pat.p_src_line_field_index];
    auto thread_id_cap = md[pat.p_thread_id_field_index];

    if (level_cap
        && (!body_cap
            || (body_cap && level_cap->sf_begin != body_cap->sf_begin)))
    {
        sa.emplace_back(to_line_range(level_cap.value()), L_LEVEL.value());
    }

    if (src_file_cap) {
        sa.emplace_back(to_line_range(src_file_cap.value()),
                        SA_SRC_FILE.value());
        values.lvv_src_file_value
            = src_file_cap->to_owned(values.lvv_allocator);
    }
    if (src_line_cap) {
        sa.emplace_back(to_line_range(src_line_cap.value()),
                        SA_SRC_LINE.value());
        values.lvv_src_line_value
            = src_line_cap->to_owned(values.lvv_allocator);
    }
    if (thread_id_cap) {
        sa.emplace_back(to_line_range(thread_id_cap.value()),
                        SA_THREAD_ID.value());
        values.lvv_thread_id_value
            = thread_id_cap->to_owned(values.lvv_allocator);
    }
    if (duration_cap) {
        sa.emplace_back(to_line_range(duration_cap.value()),
                        SA_DURATION.value());
        auto from_res = humanize::try_from<double>(duration_cap.value());
        if (from_res) {
            auto dur_secs = from_res->value / this->elf_duration_divisor;
            auto duration = std::chrono::microseconds(
                static_cast<int64_t>(dur_secs * 1000000));
            values.lvv_duration_value = duration;
        }
    }
    if (!values.lvv_duration_value) {
        auto start_ts_cap = md[pat.p_start_timestamp_field_index];
        if (start_ts_cap) {
            exttm start_tm;
            timeval start_tv;
            auto dts = this->build_time_scanner(lf->get_time_scanner());
            if (dts.scan(start_ts_cap->data(),
                         start_ts_cap->length(),
                         this->get_timestamp_formats(),
                         &start_tm,
                         start_tv))
            {
                auto start_us = to_us(start_tv);
                auto end_us = (*lf)[line_number].get_time<>();
                if (end_us > start_us) {
                    values.lvv_duration_value = end_us - start_us;
                }
            }
        }
    }

    for (size_t lpc = 0; lpc < pat.p_value_by_index.size(); lpc++) {
        const auto& ivd = pat.p_value_by_index[lpc];
        const scaling_factor* scaling = nullptr;
        auto cap = md[ivd.ivd_index];
        const auto& vd = *ivd.ivd_value_def;

        if (ivd.ivd_unit_field_index >= 0) {
            auto unit_cap = md[ivd.ivd_unit_field_index];

            if (unit_cap) {
                intern_string_t unit_val
                    = intern_string::lookup(unit_cap.value());
                auto unit_iter = vd.vd_unit_scaling.find(unit_val);
                if (unit_iter != vd.vd_unit_scaling.end()) {
                    const auto& sf = unit_iter->second;

                    scaling = &sf;
                }
            }
        }

        if (cap) {
            if (vd.vd_meta.lvm_kind == value_kind_t::VALUE_TIMESTAMP) {
                auto dts = this->build_time_scanner(lf->get_time_scanner());
                exttm tm;
                timeval tv;
                auto val_sf = cap.value();

                if (dts.scan(val_sf.data(),
                             val_sf.length(),
                             this->get_timestamp_formats(),
                             &tm,
                             tv,
                             true))
                {
                    char ts[64];
                    tm.et_gmtoff = tm.et_orig_gmtoff;
                    auto len = dts.ftime(
                        ts, sizeof(ts), this->get_timestamp_formats(), tm);
                    ts[len] = '\0';
                    values.lvv_values.emplace_back(vd.vd_meta,
                                                   std::string{ts, len});
                    values.lvv_values.back().lv_origin
                        = to_line_range(cap.value());
                } else {
                    values.lvv_values.emplace_back(
                        vd.vd_meta, line, to_line_range(cap.value()));
                }
            } else {
                values.lvv_values.emplace_back(
                    vd.vd_meta, line, to_line_range(cap.value()));
                values.lvv_values.back().apply_scaling(scaling);
            }
        } else {
            values.lvv_values.emplace_back(vd.vd_meta);
        }
    }

    line_range lr;
    if (body_cap && body_cap->is_valid()) {
        lr = to_line_range(body_cap.value());
    } else {
        lr.lr_start = line.length();
        lr.lr_end = line.length();
    }
    sa.emplace_back(lr, SA_BODY.value());

    log_format::annotate(lf, line_number, sa, values);
}

void
external_log_format::rewrite(exec_context& ec,
                             shared_buffer_ref& line,
                             string_attrs_t& sa,
                             std::string& value_out)
{
    auto pg = ec.with_provenance(exec_context::format_rewrite{});
    auto& values = *ec.ec_line_values;

    value_out.assign(line.get_data(), line.length());

    for (auto iter = values.lvv_values.begin(); iter != values.lvv_values.end();
         ++iter)
    {
        if (!iter->lv_origin.is_valid()) {
            log_debug("%d: not rewriting value with invalid origin -- %s",
                      (int) ec.ec_top_line,
                      iter->lv_meta.lvm_name.get());
            continue;
        }

        auto vd_iter = this->elf_value_defs.find(iter->lv_meta.lvm_name);
        if (vd_iter == this->elf_value_defs.end()) {
            log_debug("%d: not rewriting undefined value -- %s",
                      (int) ec.ec_top_line,
                      iter->lv_meta.lvm_name.get());
            continue;
        }

        const auto& vd = *vd_iter->second;

        if (vd.vd_rewriter.empty()) {
            continue;
        }

        auto _sg = ec.enter_source(
            vd_iter->second->vd_rewrite_src_name, 1, vd.vd_rewriter);
        std::string field_value;

        auto_mem<FILE> tmpout(fclose);

        tmpout = std::tmpfile();
        if (!tmpout) {
            log_error("unable to create temporary file");
            return;
        }
        fcntl(fileno(tmpout), F_SETFD, FD_CLOEXEC);
        auto fd_copy = auto_fd::dup_of(fileno(tmpout));
        fd_copy.close_on_exec();
        auto ec_out = std::make_pair(tmpout.release(), fclose);
        {
            exec_context::output_guard og(ec, "tmp", ec_out);

            auto exec_res = execute_any(ec, vd.vd_rewriter);
            if (exec_res.isOk()) {
                field_value = exec_res.unwrap();
            } else {
                field_value = exec_res.unwrapErr().to_attr_line().get_string();
            }
        }
        struct stat st;
        fstat(fd_copy.get(), &st);
        if (st.st_size > 0) {
            auto buf = auto_buffer::alloc(st.st_size);

            buf.resize(st.st_size);
            pread(fd_copy.get(), buf.in(), st.st_size, 0);
            field_value = buf.to_string();
        }
        value_out.erase(iter->lv_origin.lr_start, iter->lv_origin.length());

        int32_t shift_amount
            = ((int32_t) field_value.length()) - iter->lv_origin.length();
        auto orig_lr = iter->lv_origin;
        value_out.insert(iter->lv_origin.lr_start, field_value);
        for (auto shift_iter = values.lvv_values.begin();
             shift_iter != values.lvv_values.end();
             ++shift_iter)
        {
            shift_iter->lv_origin.shift_range(orig_lr, shift_amount);
        }
        shift_string_attrs(sa, orig_lr, shift_amount);
    }
}

static int
read_json_field(yajlpp_parse_context* ypc,
                const unsigned char* str,
                size_t len,
                yajl_string_props_t* props)
{
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;
    timeval tv_out;
    const auto frag = string_fragment::from_bytes(str, len);
    intern_string_t field_name;
    const auto* vd = jlu->get_field_def(ypc);

    if (vd != nullptr) {
        field_name = vd->vd_meta.lvm_name;
    }

    if (field_name.empty()) {
        if (!jlu->jlu_format->elf_opid_field.empty()) {
            auto path_sf = ypc->get_path_as_string_fragment();
            if (path_sf.startswith(jlu->jlu_format->elf_opid_field.c_str())) {
                jlu->jlu_opid_hasher.update(path_sf);
                jlu->jlu_opid_hasher.update(frag);
            }
        }
    } else if (jlu->jlu_format->lf_timestamp_field == field_name) {
        const auto* last = jlu->jlu_time_scanner.scan(
            (const char*) str,
            len,
            jlu->jlu_format->get_timestamp_formats(),
            &jlu->jlu_exttm,
            tv_out);
        if (last == nullptr) {
            auto ls = jlu->jlu_time_scanner.unlock();
            if ((last = jlu->jlu_time_scanner.scan(
                     (const char*) str,
                     len,
                     jlu->jlu_format->get_timestamp_formats(),
                     &jlu->jlu_exttm,
                     tv_out))
                == nullptr)
            {
                jlu->jlu_time_scanner.relock(ls);
            }
            if (last != nullptr) {
                auto old_flags = jlu->jlu_format->timestamp_flags_for(
                                     *jlu->jlu_batch_context)
                    & DATE_TIME_SET_FLAGS;
                auto new_flags = jlu->jlu_exttm.et_flags & DATE_TIME_SET_FLAGS;

                // It is unlikely a valid timestamp would lose much
                // precision.
                if (new_flags != old_flags) {
                    last = nullptr;
                }
            }
        }
        if (last != nullptr) {
            jlu->jlu_format->timestamp_flags_for(*jlu->jlu_batch_context)
                = jlu->jlu_exttm.et_flags;
            jlu->jlu_base_line->set_time(tv_out);
        } else {
            jlu->jlu_scan_error = log_format::scan_error{fmt::format(
                FMT_STRING(
                    "failed to parse timestamp '{}' in string property '{}'"),
                frag,
                field_name)};
        }
    } else if (!jlu->jlu_format->lf_start_timestamp_field.empty()
               && jlu->jlu_format->lf_start_timestamp_field == field_name)
    {
        exttm start_tm;
        timeval start_tv;
        const auto* last = jlu->jlu_time_scanner.scan(
            (const char*) str,
            len,
            jlu->jlu_format->get_timestamp_formats(),
            &start_tm,
            start_tv);
        if (last != nullptr) {
            jlu->jlu_start_time = to_us(start_tv);
        }
    } else if (jlu->jlu_format->elf_level_pointer.pp_value != nullptr) {
        if (jlu->jlu_format->elf_level_pointer.pp_value
                ->find_in(field_name.to_string_fragment(), PCRE2_NO_UTF_CHECK)
                .ignore_error()
                .has_value())
        {
            jlu->jlu_base_line->set_level(
                jlu->jlu_format->convert_level(frag, jlu->jlu_batch_context));
        }
    }
    if (!field_name.empty() && jlu->jlu_format->elf_level_field == field_name) {
        jlu->jlu_base_line->set_level(
            jlu->jlu_format->convert_level(frag, jlu->jlu_batch_context));
    }
    if (!field_name.empty() && jlu->jlu_format->elf_opid_field == field_name) {
        auto& sbc = *jlu->jlu_batch_context;
        auto opid_sk = string_key::from(frag);
        auto opid_iter = sbc.sbc_opids.los_opid_ranges.find(opid_sk);
        opid_sk = opid_iter == sbc.sbc_opids.los_opid_ranges.end()
            ? opid_sk.to_owned(sbc.sbc_allocator)
            : opid_iter->first;
        jlu->jlu_opid_frag = opid_sk;
    }
    if (!field_name.empty()
        && jlu->jlu_format->elf_thread_id_field == field_name)
    {
        auto& sbc = *jlu->jlu_batch_context;
        auto tid_sk = string_key::from(frag);
        auto tid_iter = sbc.sbc_tids.ltis_tid_ranges.find(tid_sk);
        tid_sk = tid_iter == sbc.sbc_tids.ltis_tid_ranges.end()
            ? tid_sk.to_owned(sbc.sbc_allocator)
            : tid_iter->first;
        jlu->jlu_tid_frag = tid_sk;
    }
    if (!jlu->jlu_format->elf_subid_field.empty()
        && jlu->jlu_format->elf_subid_field == field_name)
    {
        jlu->jlu_subid = frag.to_string();
    }
    if (!field_name.empty()
        && jlu->jlu_format->elf_metric.md_name_field == field_name)
    {
        if (jlu->jlu_format->lf_specialized) {
            jlu->jlu_metric_name = intern_string::lookup(frag);
        } else {
            // yajl may hand over a decode buffer that a later string reuses.
            jlu->jlu_metric_name_copy = frag.to_string();
        }
    }
    if (!field_name.empty()
        && jlu->jlu_format->elf_metric.md_kind_field == field_name)
    {
        jlu->jlu_metric_counter
            = jlu->jlu_format->elf_metric.is_counter_kind(frag);
    }
    if (!field_name.empty()
        && jlu->jlu_format->elf_duration_field == field_name)
    {
        auto from_res = humanize::try_from<double>(frag);
        if (from_res) {
            auto dur_secs
                = from_res->value / jlu->jlu_format->elf_duration_divisor;
            jlu->jlu_duration
                = std::max(1us,
                           std::chrono::microseconds(
                               static_cast<int64_t>(dur_secs * 1000000)));
        }
    }

    if (vd != nullptr && vd->vd_is_desc_field) {
        auto frag_copy = frag.to_owned(jlu->jlu_desc_allocator);

        jlu->jlu_desc_captures.emplace(field_name, frag_copy);
    }

    jlu->add_sub_lines_for(vd, ypc->is_level(1), std::nullopt, str, len, props);

    return 1;
}

static int
rewrite_json_field(yajlpp_parse_context* ypc,
                   const unsigned char* str,
                   size_t len,
                   yajl_string_props_t* props)
{
    static const intern_string_t body_name = intern_string::lookup("body", -1);
    auto* jlu = (json_log_userdata*) ypc->ypc_userdata;
    intern_string_t field_name;
    const auto* vd = jlu->get_field_def(ypc);
    auto frag = string_fragment::from_bytes(str, len);

    if (!ypc->is_level(1) && vd == nullptr) {
        if (!jlu->jlu_format->elf_opid_field.empty()) {
            auto path_sf = ypc->get_path_as_string_fragment();
            if (path_sf.startswith(jlu->jlu_format->elf_opid_field.c_str())) {
                jlu->jlu_opid_hasher.update(path_sf);
                jlu->jlu_opid_hasher.update(frag);
            }
        }
        return 1;
    }
    if (vd != nullptr) {
        field_name = vd->vd_meta.lvm_name;
    } else {
        field_name = ypc->get_path();
    }

    if (jlu->jlu_format->elf_opid_field == field_name) {
        jlu->jlu_line_values.lvv_opid_value
            = frag.to_owned(jlu->jlu_line_values.lvv_allocator);
        jlu->jlu_line_values.lvv_opid_provenance
            = logline_value_vector::opid_provenance::file;
    }
    if (jlu->jlu_format->elf_thread_id_field == field_name) {
        jlu->jlu_line_values.lvv_thread_id_value
            = frag.to_owned(jlu->jlu_line_values.lvv_allocator);
    }
    if (jlu->jlu_format->lf_timestamp_field == field_name) {
        char time_buf[64];

        // TODO add a timeval kind to logline_value
        if (jlu->jlu_line->is_time_skewed()
            || jlu->jlu_line->get_msg_level() == LEVEL_INVALID
            || (jlu->jlu_format->lf_timestamp_flags
                & (ETF_MICROS_SET | ETF_NANOS_SET | ETF_ZONE_SET)))
        {
            timeval tv;

            const auto* last = jlu->jlu_time_scanner.scan_relocking(
                (const char*) str,
                len,
                jlu->jlu_format->get_timestamp_formats(),
                &jlu->jlu_exttm,
                tv);
            if (last == nullptr) {
                jlu->jlu_scan_error = log_format::scan_error{
                    fmt::format(FMT_STRING("failed to parse timestamp "
                                           "'{}' in string property '{}'"),
                                frag,
                                field_name)};
            }
            if (!jlu->jlu_subline_opts.hash_hack) {
                if (jlu->jlu_exttm.et_flags & ETF_ZONE_SET
                    && jlu->jlu_time_scanner.dts_zoned_to_local)
                {
                    jlu->jlu_exttm.et_flags &= ~ETF_Z_IS_UTC;
                }
                jlu->jlu_exttm.et_gmtoff
                    = jlu->jlu_time_scanner.dts_local_offset_cache;
            }
            jlu->jlu_time_scanner.ftime(
                time_buf,
                sizeof(time_buf),
                jlu->jlu_format->get_timestamp_formats(),
                jlu->jlu_exttm);
        } else {
            sql_strftime(
                time_buf, sizeof(time_buf), jlu->jlu_line->get_timeval(), 'T');
        }
        jlu->jlu_line_values.lvv_time_value
            = frag.to_owned(jlu->jlu_line_values.lvv_allocator);
        jlu->jlu_line_values.lvv_values.emplace_back(
            jlu->jlu_format->get_value_meta(field_name,
                                            value_kind_t::VALUE_TEXT),
            std::string{time_buf});
    } else if (!jlu->jlu_format->lf_start_timestamp_field.empty()
               && jlu->jlu_format->lf_start_timestamp_field == field_name)
    {
        exttm start_tm;
        timeval start_tv;
        const auto* last = jlu->jlu_time_scanner.scan(
            (const char*) str,
            len,
            jlu->jlu_format->get_timestamp_formats(),
            &start_tm,
            start_tv);
        if (last != nullptr) {
            jlu->jlu_start_time = to_us(start_tv);
        }
    } else if (vd != nullptr
               && vd->vd_meta.lvm_kind == value_kind_t::VALUE_TIMESTAMP)
    {
        auto dts = jlu->jlu_format->build_time_scanner(jlu->jlu_time_scanner);
        exttm tm;
        timeval tv;

        if (dts.scan((const char*) str,
                     len,
                     jlu->jlu_format->get_timestamp_formats(),
                     &tm,
                     tv,
                     true))
        {
            char ts[64];
            tm.et_gmtoff = tm.et_orig_gmtoff;
            auto tslen = dts.ftime(
                ts, sizeof(ts), jlu->jlu_format->get_timestamp_formats(), tm);
            ts[tslen] = '\0';
            jlu->jlu_line_values.lvv_values.emplace_back(
                jlu->jlu_format->get_value_meta(
                    ypc, vd, value_kind_t::VALUE_TIMESTAMP),
                std::string{(const char*) ts, tslen});
        } else {
            jlu->jlu_line_values.lvv_values.emplace_back(
                jlu->jlu_format->get_value_meta(
                    ypc, vd, value_kind_t::VALUE_TEXT),
                std::string{(const char*) str, len});
        }
    } else if (jlu->jlu_shared_buffer.contains((const char*) str)) {
        auto str_offset = (int) ((const char*) str - jlu->jlu_line_value);
        if (field_name == jlu->jlu_format->elf_body_field) {
            jlu->jlu_line_values.lvv_values.emplace_back(
                logline_value_meta(body_name,
                                   value_kind_t::VALUE_TEXT,
                                   logline_value_meta::internal_column{},
                                   jlu->jlu_format),
                string_fragment::from_byte_range(
                    jlu->jlu_shared_buffer.get_data(),
                    str_offset,
                    str_offset + len));
        }

        jlu->jlu_line_values.lvv_values.emplace_back(
            jlu->jlu_format->get_value_meta(ypc, vd, value_kind_t::VALUE_TEXT),
            string_fragment::from_byte_range(jlu->jlu_shared_buffer.get_data(),
                                             str_offset,
                                             str_offset + len));
    } else {
        if (field_name == jlu->jlu_format->elf_body_field) {
            jlu->jlu_line_values.lvv_values.emplace_back(
                logline_value_meta(body_name,
                                   value_kind_t::VALUE_TEXT,
                                   logline_value_meta::internal_column{},
                                   jlu->jlu_format),
                std::string{(const char*) str, len});
        }

        jlu->jlu_line_values.lvv_values.emplace_back(
            jlu->jlu_format->get_value_meta(ypc, vd, value_kind_t::VALUE_TEXT),
            std::string{(const char*) str, len});
    }
    if (vd != nullptr && vd->vd_is_desc_field
        && jlu->jlu_format->elf_opid_field.empty())
    {
        auto frag_copy = frag.to_owned(jlu->jlu_desc_allocator);

        jlu->jlu_desc_captures.emplace(field_name, frag_copy);
    }

    return 1;
}

static value_kind_t
csv_cell_kind_to_value_kind(separated_string::cell_kind k)
{
    switch (k) {
        case separated_string::cell_kind::empty:
            return value_kind_t::VALUE_NULL;
        case separated_string::cell_kind::integer:
            return value_kind_t::VALUE_INTEGER;
        case separated_string::cell_kind::floating:
            return value_kind_t::VALUE_FLOAT;
        case separated_string::cell_kind::number_with_suffix:
        case separated_string::cell_kind::other:
            return value_kind_t::VALUE_TEXT;
    }
    return value_kind_t::VALUE_TEXT;
}

void
external_log_format::process_csv_cell(logline_value_vector& values,
                                      string_attrs_t* sa,
                                      const separated_string::iterator& it,
                                      shared_buffer_ref& sbr,
                                      opid_desc_accum* opid_desc) const
{
    const auto& [col_name, vd] = this->elf_value_def_read_order[it.index()];
    auto field_sf = *it;
    auto lr = to_line_range(field_sf);
    // separated_string preserves CSV `""` escapes verbatim in the
    // returned fragment; collapse them so renderers, SQL queries,
    // and downstream caps see the canonical text.  No-op when the
    // cell has no embedded quote.
    const bool needs_unescape = field_sf.find('"').has_value();

    if (vd == nullptr) {
        auto lvm = this->get_value_meta(intern_string::lookup(col_name),
                                        csv_cell_kind_to_value_kind(it.kind()))
                       .with_struct_name(LOG_EXTRA_FIELDS_STR);
        values.lvv_values.emplace_back(lvm, sbr, lr);
        if (needs_unescape) {
            values.lvv_values.back().lv_str
                = separated_string::unescape_quoted(field_sf);
        }
        return;
    }

    values.lvv_values.emplace_back(vd->vd_meta, sbr, lr);
    if (needs_unescape) {
        values.lvv_values.back().lv_str
            = separated_string::unescape_quoted(field_sf);
    }

    const auto& name = vd->vd_meta.lvm_name;

    if (sa != nullptr) {
        if (name == this->lf_timestamp_field) {
            sa->emplace_back(lr, L_TIMESTAMP.value());
        } else if (name == this->elf_level_field) {
            sa->emplace_back(lr, L_LEVEL.value());
        } else if (name == this->elf_body_field) {
            sa->emplace_back(lr, SA_BODY.value());
        }
    }

    auto canon_sf = needs_unescape
        ? unescape_csv_cell(field_sf, values.lvv_allocator)
        : field_sf;

    if (name == this->lf_timestamp_field && !canon_sf.empty()) {
        values.lvv_time_value = canon_sf.to_owned(values.lvv_allocator);
    }

    if (name == this->elf_opid_field) {
        if (!canon_sf.empty() && !canon_sf.is_one_of("-", "--")) {
            values.lvv_opid_value = canon_sf.to_owned(values.lvv_allocator);
            values.lvv_opid_provenance
                = logline_value_vector::opid_provenance::file;
            if (sa != nullptr) {
                sa->emplace_back(lr, L_OPID.value());
            }
        }
    } else if (name == this->elf_duration_field) {
        if (!canon_sf.empty()) {
            auto from_res = humanize::try_from<double>(canon_sf);
            if (from_res) {
                auto dur_secs = from_res->value / this->elf_duration_divisor;
                values.lvv_duration_value = std::chrono::microseconds(
                    static_cast<int64_t>(dur_secs * 1000000));
                if (sa != nullptr) {
                    sa->emplace_back(lr, SA_DURATION.value());
                }
            }
        }
    } else if (name == this->elf_thread_id_field) {
        if (!canon_sf.empty() && !canon_sf.is_one_of("-", "--")) {
            values.lvv_thread_id_value
                = canon_sf.to_owned(values.lvv_allocator);
            if (sa != nullptr) {
                sa->emplace_back(lr, SA_THREAD_ID.value());
            }
        }
    } else if (name == this->elf_src_file_field) {
        if (!canon_sf.empty()) {
            values.lvv_src_file_value = canon_sf.to_owned(values.lvv_allocator);
            if (sa != nullptr) {
                sa->emplace_back(lr, SA_SRC_FILE.value());
            }
        }
    } else if (name == this->elf_src_line_field) {
        if (!canon_sf.empty()) {
            values.lvv_src_line_value = canon_sf.to_owned(values.lvv_allocator);
            if (sa != nullptr) {
                sa->emplace_back(lr, SA_SRC_LINE.value());
            }
        }
    }

    if (opid_desc != nullptr) {
        // Gathered outside the chain above, and on canon_sf, because that is
        // how scan_tabular() feeds the same cells to line_finalize_inputs.
        // The two ids have to match byte for byte.
        if (!canon_sf.empty() && vd->vd_is_opid_desc_field) {
            opid_desc->oda_hash.update(canon_sf);
            opid_desc->oda_any = true;
        }
        if (!canon_sf.empty() && name == this->elf_duration_field) {
            opid_desc->oda_has_duration = true;
        }
        if (!canon_sf.empty() && name == this->lf_start_timestamp_field) {
            opid_desc->oda_has_start_ts = true;
        }
    }
}

void
external_log_format::synthesize_tabular_opid(logline_value_vector& values,
                                             opid_desc_accum& opid_desc,
                                             string_fragment row_sf) const
{
    char buf[hasher::STRING_SIZE];

    // Both branches, and their order, mirror finalize_line() -- the scan side
    // that keys all_opids.
    if (!values.lvv_opid_value && this->elf_opid_field.empty()
        && opid_desc.oda_any)
    {
        opid_desc.oda_hash.to_string(buf);
        values.lvv_opid_value
            = string_fragment::from_bytes(buf, sizeof(buf) - 1)
                  .to_owned(values.lvv_allocator);
        values.lvv_opid_provenance
            = logline_value_vector::opid_provenance::file;
    }
    if (!values.lvv_opid_value
        && (opid_desc.oda_has_duration || opid_desc.oda_has_start_ts))
    {
        // Hashed over the ANSI-erased row, which is what finalize_line()
        // hashes too: the scan erases the escapes before process_prefix()
        // hands the line to scan_tabular().
        hasher h;

        h.update(row_sf);
        h.to_string(buf);
        values.lvv_opid_value
            = string_fragment::from_bytes(buf, sizeof(buf) - 1)
                  .to_owned(values.lvv_allocator);
        values.lvv_opid_provenance
            = logline_value_vector::opid_provenance::file;
    }
}

void
external_log_format::rewrite_tabular_subline(const log_format_file_state& lffs,
                                             const logline& ll,
                                             shared_buffer_ref& sbr,
                                             subline_options opts)
{
    auto line_frag = sbr.to_string_fragment();
    // The row as read: a CSV row can go on over several lines, so not just
    // the first line's flags.
    const auto valid_utf = sbr.get_metadata().m_valid_utf && ll.is_valid_utf();
    const auto has_ansi = sbr.get_metadata().m_has_ansi || ll.has_ansi();

    this->jlf_share_manager.invalidate_refs();
    this->jlf_attr_line.clear();
    this->jlf_line_values.clear();
    this->jlf_line_offsets.clear();

    // Parse the row using the locked separator and column order from
    // the header detected in scan_tabular.
    auto ss = separated_string(line_frag);
    ss.ss_separator = this->tlf_separator;
    ss.ss_expected_count = this->elf_value_def_read_order.size();

    opid_desc_accum opid_desc;
    for (auto it = ss.begin(); it != ss.end(); ++it) {
        if (it.index() >= this->elf_value_def_read_order.size()) {
            break;
        }
        this->process_csv_cell(
            this->jlf_line_values, nullptr, it, sbr, &opid_desc);
        // Hidden values' lv_origin would otherwise point at the
        // original CSV byte range, but lvv_sbr is about to be
        // re-pointed at the rewritten line where those offsets are
        // meaningless.  Invalidate the origin so text_attrs_for_line
        // skips emplacing SA_HIDDEN — apply_hide() would otherwise
        // smear a U+22EE icon over whatever happened to land at
        // those byte positions in the rewritten line.  The value
        // itself still appears in annotate's output for SQL.
        if (this->jlf_line_values.lvv_values.back().lv_meta.is_hidden()) {
            this->jlf_line_values.lvv_values.back().lv_origin.clear();
        }
    }
    this->synthesize_tabular_opid(this->jlf_line_values, opid_desc, line_frag);

    this->jlf_used_values.assign(this->jlf_line_values.lvv_values.size(),
                                 false);
    int sub_offset = 0;

    this->render_line_format(
        lffs, ll, opts, nullptr, this->jlf_used_values, sub_offset);

    this->json_append_to_cache("\n", 1);
    sub_offset += 1;

    this->emit_detail_block(this->jlf_used_values, sub_offset);

    // The escapes are only matched in valid UTF-8, as erase_ansi() does.
    this->jlf_cached_has_ansi = has_ansi;
    if (opts.erase_ansi && has_ansi && valid_utf) {
        this->erase_rendered_ansi();
        this->jlf_cached_has_ansi = false;
    }
    this->compute_subline_offsets();
}

void
external_log_format::compute_subline_offsets()
{
    const auto* str = this->jlf_attr_line.al_string.data();
    const auto len = this->jlf_attr_line.al_string.size();
    const auto* curr = str;
    const auto* end = str + len;

    this->jlf_line_offsets.push_back(0);
    while (curr < end) {
        const auto* nl = (const char*) memchr(curr, '\n', end - curr);
        if (nl == nullptr) {
            break;
        }
        this->jlf_line_offsets.push_back(nl - str + 1);
        curr = nl + 1;
    }
    this->jlf_line_offsets.push_back(len);
}

void
external_log_format::erase_rendered_ansi()
{
    auto& al = this->jlf_attr_line;
    auto& erasures = this->jlf_ansi_erasures;
    erasures.clear();
    const auto new_len = erase_ansi_escapes(
        string_fragment::from_bytes(al.al_string.data(), al.al_string.size()),
        &erasures);
    al.al_string.resize(new_len);
    erasures.map(al.al_attrs);
    if (erasures.empty()) {
        return;
    }
    for (auto& lv : this->jlf_line_values.lvv_values) {
        if (lv.lv_origin.lr_start < 0) {
            continue;
        }
        erasures.map(lv.lv_origin);
    }
}

void
external_log_format::share_rewritten_subline(const logline& ll,
                                             size_t sub_line,
                                             shared_buffer_ref& sbr,
                                             subline_options opts)
{
    off_t this_off = 0, next_off = 0;

    if (!this->jlf_line_offsets.empty()
        && sub_line < this->jlf_line_offsets.size())
    {
        this_off = this->jlf_line_offsets[sub_line];
        if ((sub_line + 1) < this->jlf_line_offsets.size()) {
            next_off = this->jlf_line_offsets[sub_line + 1];
        } else {
            next_off = this->jlf_attr_line.al_string.size();
        }
        if (next_off > 0 && this->jlf_attr_line.al_string[next_off - 1] == '\n'
            && this_off != next_off)
        {
            next_off -= 1;
        }
    }

    if (opts.full_message) {
        sbr.share(this->jlf_share_manager,
                  this->jlf_attr_line.al_string.data(),
                  this->jlf_attr_line.al_string.size());
    } else {
        sbr.share(this->jlf_share_manager,
                  this->jlf_attr_line.al_string.data() + this_off,
                  next_off - this_off);
    }
    // share() reset the metadata.  Not ll.is_valid_utf(): that's the
    // message's first line, and a CSV row can go on over several.
    sbr.get_metadata().m_valid_utf = this->jlf_cached_valid_utf;
    sbr.get_metadata().m_has_ansi = this->jlf_cached_has_ansi;
    this->jlf_cached_sub_range.lr_start = this_off;
    this->jlf_cached_sub_range.lr_end = next_off;
    this->jlf_line_values.lvv_sbr = sbr.clone();
}

void
external_log_format::apply_text_transform(
    size_t begin_size, json_format_element::transform_t transform)
{
    auto& s = this->jlf_attr_line.al_string;
    switch (transform) {
        case json_format_element::transform_t::NONE:
        // The value is humanized when it is converted to a string, so that
        // the width options apply to the humanized text.
        case json_format_element::transform_t::HUMANIZE:
            break;
        case json_format_element::transform_t::UPPERCASE:
            for (size_t cindex = begin_size; cindex < s.size(); cindex++) {
                s[cindex] = ascii_upper(s[cindex]);
            }
            break;
        case json_format_element::transform_t::LOWERCASE:
            for (size_t cindex = begin_size; cindex < s.size(); cindex++) {
                s[cindex] = ascii_lower(s[cindex]);
            }
            break;
        case json_format_element::transform_t::CAPITALIZE:
            if (begin_size < s.size()) {
                s[begin_size] = ascii_upper(s[begin_size]);
            }
            for (size_t cindex = begin_size + 1; cindex < s.size(); cindex++) {
                s[cindex] = ascii_lower(s[cindex]);
            }
            break;
    }
}

bool
external_log_format::emit_overflow(const log_format_file_state& lffs,
                                   const json_format_element& jfe,
                                   const value_def* vd,
                                   std::string& str)
{
    const auto str_sf = string_fragment::from_str(str);
    const auto str_width = str_sf.column_width();
    if ((int) str_width <= jfe.jfe_max_width) {
        return false;
    }
    // The byte length of the longest prefix that fits in the given number of
    // columns, so a cut never splits a character or overruns the width with
    // a wide one.
    const auto prefix_within = [&str_sf](size_t cols) {
        auto retval = str_sf.column_to_byte_index(cols);
        if (retval > 0 && str_sf.sub_range(0, retval).column_width() > cols) {
            retval = str_sf.start_of_codepoint(retval - 1);
        }
        return retval;
    };
    switch (jfe.jfe_overflow) {
        case json_format_element::overflow_t::ABBREV: {
            size_t new_size
                = abbreviate_str(&str[0], str.size(), jfe.jfe_max_width);
            str.resize(new_size);
            this->json_append(lffs, jfe, vd, str);
            break;
        }
        case json_format_element::overflow_t::TRUNCATE:
            this->json_append_to_cache(str.c_str(),
                                       prefix_within(jfe.jfe_max_width));
            break;
        case json_format_element::overflow_t::DOTDOT: {
            size_t middle = (jfe.jfe_max_width / 2) - 1;
            this->json_append_to_cache(str.c_str(), prefix_within(middle));
            this->json_append_to_cache("..", 2);
            size_t rest = (jfe.jfe_max_width - middle - 2);
            // The tail starts at the first character that leaves no more
            // than rest columns after it.
            const auto tail_start
                = str_sf.column_to_byte_index(str_width - rest);
            this->json_append_to_cache(str.c_str() + tail_start,
                                       str.size() - tail_start);
            break;
        }
        case json_format_element::overflow_t::LASTWORD: {
            size_t new_size
                = last_word_str(&str[0], str.size(), jfe.jfe_max_width);
            str.resize(new_size);
            this->json_append(lffs, jfe, vd, str);
            break;
        }
    }
    return true;
}

void
external_log_format::render_line_format(const log_format_file_state& lffs,
                                        const logline& ll,
                                        subline_options opts,
                                        const exttm* ts_extra_bits,
                                        std::vector<bool>& used_values,
                                        int& sub_offset)
{
    static const intern_string_t ts_field
        = intern_string::lookup("__timestamp__", -1);
    static const intern_string_t level_field
        = intern_string::lookup("__level__");
    static const intern_string_t duration_field
        = intern_string::lookup("__duration__");

    line_range lr;

    for (const auto& jfe : this->jlf_line_format) {
        size_t begin_size = this->jlf_attr_line.al_string.size();

        switch (jfe.jfe_type) {
            case json_log_field::CONSTANT:
                this->json_append_to_cache(jfe.jfe_default_value.c_str(),
                                           jfe.jfe_default_value.size());
                sub_offset += jfe.jfe_default_value_line_feeds;
                break;
            case json_log_field::VARIABLE: {
                auto lv_iter = std::find_if(
                    this->jlf_line_values.lvv_values.begin(),
                    this->jlf_line_values.lvv_values.end(),
                    logline_value_name_cmp(&jfe.jfe_value.pp_value));
                std::string str;
                logline_value* defaulted_lv = nullptr;
                if (lv_iter != this->jlf_line_values.lvv_values.end()) {
                    if (lv_iter->lv_meta.lvm_kind != value_kind_t::VALUE_NULL) {
                        str = jfe.jfe_text_transform
                                == json_format_element::transform_t::HUMANIZE
                            ? lv_iter->to_humanized_string()
                            : lv_iter->to_string();
                        while (endswith(str, "\n")) {
                            str.pop_back();
                        }
                    }
                    if (lv_iter->lv_meta.lvm_kind == value_kind_t::VALUE_NULL
                        || (str.empty() && jfe.jfe_use_default_for_empty))
                    {
                        // Render this position as if the field were missing.
                        used_values[std::distance(
                            this->jlf_line_values.lvv_values.begin(), lv_iter)]
                            = true;
                        defaulted_lv = &(*lv_iter);
                        lr = line_range::empty_at(
                            this->jlf_attr_line.al_string.size());
                        lv_iter = this->jlf_line_values.lvv_values.end();
                    }
                }
                if (lv_iter != this->jlf_line_values.lvv_values.end()) {
                    value_def* vd = nullptr;
                    if (lv_iter->lv_meta.lvm_values_index) {
                        vd = this->elf_value_def_order
                                 [lv_iter->lv_meta.lvm_values_index.value()]
                                     .get();
                    }
                    size_t nl_pos = str.find('\n');

                    if (!jfe.jfe_prefix.empty()) {
                        this->json_append_to_cache(jfe.jfe_prefix);
                        sub_offset += jfe.jfe_prefix_line_feeds;
                    }
                    lr.lr_start = this->jlf_attr_line.al_string.size();

                    // The decimal point in a humanized number is not a word
                    // separator, so these algorithms would drop digits.
                    const auto keep_whole = jfe.jfe_text_transform
                            == json_format_element::transform_t::HUMANIZE
                        && (lv_iter->lv_meta.lvm_kind
                                == value_kind_t::VALUE_INTEGER
                            || lv_iter->lv_meta.lvm_kind
                                == value_kind_t::VALUE_FLOAT)
                        && (jfe.jfe_overflow
                                == json_format_element::overflow_t::ABBREV
                            || jfe.jfe_overflow
                                == json_format_element::overflow_t::LASTWORD);

                    if (keep_whole || !this->emit_overflow(lffs, jfe, vd, str))
                    {
                        sub_offset += std::count(str.begin(), str.end(), '\n');
                        if (vd != nullptr
                            && vd->vd_meta.lvm_kind == value_kind_t::VALUE_JSON)
                        {
                            auto json_al = attr_line_t();
                            json_al.append(str);
                            highlight_syntax(
                                text_format_t::TF_JSON, json_al, std::nullopt);
                            this->jlf_attr_line.append(json_al);
                        } else {
                            this->json_append(lffs, jfe, vd, str);
                        }
                    }

                    if (nl_pos == std::string::npos || opts.full_message) {
                        lr.lr_end = this->jlf_attr_line.al_string.size();
                    } else {
                        lr.lr_end = lr.lr_start + nl_pos;
                    }

                    const auto& name = lv_iter->lv_meta.lvm_name;
                    if (name == this->lf_timestamp_field) {
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, L_TIMESTAMP.value());
                    } else if (name == this->elf_body_field) {
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, SA_BODY.value());
                    } else if (name == this->elf_src_loc_field) {
                        size_t digits = 0;
                        for (auto str_iter = str.rbegin();
                             str_iter != str.rend();
                             ++str_iter)
                        {
                            if (isdigit(*str_iter)) {
                                digits += 1;
                            } else {
                                break;
                            }
                        }
                        auto diff = str.size() - digits;
                        auto file_lr = lr;
                        file_lr.lr_end -= digits;
                        auto line_lr = lr;
                        line_lr.lr_start += diff;
                        if (digits > 0) {
                            file_lr.lr_end -= 1;
                        }
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, SA_SRC_LOC.value());
                        this->jlf_attr_line.al_attrs.emplace_back(
                            file_lr, SA_SRC_FILE.value());
                        this->jlf_line_values.lvv_src_file_value
                            = this->jlf_attr_line
                                  .to_string_fragment(
                                      this->jlf_attr_line.al_attrs.back())
                                  .to_owned(
                                      this->jlf_line_values.lvv_allocator);
                        this->jlf_attr_line.al_attrs.emplace_back(
                            line_lr, SA_SRC_LINE.value());
                        this->jlf_line_values.lvv_src_line_value
                            = this->jlf_attr_line
                                  .to_string_fragment(
                                      this->jlf_attr_line.al_attrs.back())
                                  .to_owned(
                                      this->jlf_line_values.lvv_allocator);
                    } else if (name == this->elf_src_file_field) {
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, SA_SRC_FILE.value());
                        this->jlf_line_values.lvv_src_file_value
                            = this->jlf_attr_line
                                  .to_string_fragment(
                                      this->jlf_attr_line.al_attrs.back())
                                  .to_owned(
                                      this->jlf_line_values.lvv_allocator);
                    } else if (name == this->elf_src_line_field) {
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, SA_SRC_LINE.value());
                        this->jlf_line_values.lvv_src_line_value
                            = this->jlf_attr_line
                                  .to_string_fragment(
                                      this->jlf_attr_line.al_attrs.back())
                                  .to_owned(
                                      this->jlf_line_values.lvv_allocator);
                    } else if (name == this->elf_thread_id_field) {
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, SA_THREAD_ID.value());
                    } else if (name == this->elf_duration_field) {
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, SA_DURATION.value());
                    } else if (name == this->elf_level_field) {
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, L_LEVEL.value());
                    } else if (name == this->elf_opid_field && !lr.empty()) {
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, L_OPID.value());
                    }
                    lv_iter->lv_origin = lr;
                    lv_iter->lv_sub_offset = sub_offset;
                    used_values[std::distance(
                        this->jlf_line_values.lvv_values.begin(), lv_iter)]
                        = true;

                    if (!jfe.jfe_suffix.empty()) {
                        this->json_append_to_cache(jfe.jfe_suffix);
                        sub_offset += jfe.jfe_suffix_line_feeds;
                    }
                } else if (jfe.jfe_value.pp_value == ts_field) {
                    char ts[64];
                    exttm et;

                    ll.to_exttm(et);
                    et.et_flags |= this->lf_timestamp_flags;
                    if (ts_extra_bits != nullptr) {
                        et.et_nsec += ts_extra_bits->et_nsec % 1000;
                        et.et_gmtoff = ts_extra_bits->et_gmtoff;
                        et.et_flags |= ts_extra_bits->et_flags;
                    }
                    if (!jfe.jfe_prefix.empty()) {
                        this->json_append_to_cache(jfe.jfe_prefix);
                        sub_offset += jfe.jfe_prefix_line_feeds;
                    }
                    ssize_t ts_len;
                    if (jfe.jfe_ts_format.empty()) {
                        ts_len = lffs.lffs_time_scanner.ftime(
                            ts, sizeof(ts), this->get_timestamp_formats(), et);
                    } else {
                        ts_len = ftime_fmt(
                            ts, sizeof(ts), jfe.jfe_ts_format.c_str(), et);
                    }
                    lr.lr_start = this->jlf_attr_line.al_string.size();
                    this->json_append_to_cache(ts, ts_len);
                    lr.lr_end = this->jlf_attr_line.al_string.size();
                    this->jlf_attr_line.al_attrs.emplace_back(
                        lr, L_TIMESTAMP.value());
                    if (!jfe.jfe_suffix.empty()) {
                        this->json_append_to_cache(jfe.jfe_suffix);
                        sub_offset += jfe.jfe_suffix_line_feeds;
                    }
                    auto ts_iter = std::find_if(
                        this->jlf_line_values.lvv_values.begin(),
                        this->jlf_line_values.lvv_values.end(),
                        logline_value_name_cmp(&this->lf_timestamp_field));
                    if (ts_iter != this->jlf_line_values.lvv_values.end()) {
                        used_values[std::distance(
                            this->jlf_line_values.lvv_values.begin(), ts_iter)]
                            = true;
                    }
                } else if (jfe.jfe_value.pp_value == level_field
                           || jfe.jfe_value.pp_value == this->elf_level_field)
                {
                    auto level_name = ll.get_level_name();
                    if (!jfe.jfe_prefix.empty()) {
                        this->json_append_to_cache(jfe.jfe_prefix);
                        sub_offset += jfe.jfe_prefix_line_feeds;
                    }
                    lr.lr_start = this->jlf_attr_line.al_string.size();
                    this->json_append(lffs, jfe, nullptr, level_name);
                    if (jfe.jfe_auto_width
                        && level_name.length() < MAX_LEVEL_NAME_LEN)
                    {
                        this->json_append_to_cache(MAX_LEVEL_NAME_LEN
                                                   - level_name.length());
                    }
                    lr.lr_end = this->jlf_attr_line.al_string.size();
                    this->jlf_attr_line.al_attrs.emplace_back(lr,
                                                              L_LEVEL.value());
                    if (!jfe.jfe_suffix.empty()) {
                        this->json_append_to_cache(jfe.jfe_suffix);
                        sub_offset += jfe.jfe_suffix_line_feeds;
                    }
                    if (jfe.jfe_value.pp_value == this->elf_level_field) {
                        auto lvl_iter = std::find_if(
                            this->jlf_line_values.lvv_values.begin(),
                            this->jlf_line_values.lvv_values.end(),
                            logline_value_name_cmp(&this->elf_level_field));
                        if (lvl_iter != this->jlf_line_values.lvv_values.end())
                        {
                            used_values[std::distance(
                                this->jlf_line_values.lvv_values.begin(),
                                lvl_iter)] = true;
                        }
                    }
                } else if (jfe.jfe_value.pp_value == duration_field) {
                    if (this->jlf_line_values.lvv_duration_value) {
                        if (!jfe.jfe_prefix.empty()) {
                            this->json_append_to_cache(jfe.jfe_prefix);
                            sub_offset += jfe.jfe_prefix_line_feeds;
                        }
                        lr.lr_start = this->jlf_attr_line.al_string.size();
                        auto dur_str = humanize::time::duration::from(
                                           this->jlf_line_values
                                               .lvv_duration_value.value())
                                           .with_compact(false)
                                           .to_string();
                        this->json_append(lffs, jfe, nullptr, dur_str);
                        lr.lr_end = this->jlf_attr_line.al_string.size();
                        this->jlf_attr_line.al_attrs.emplace_back(
                            lr, SA_DURATION.value());
                        if (!jfe.jfe_suffix.empty()) {
                            this->json_append_to_cache(jfe.jfe_suffix);
                            sub_offset += jfe.jfe_suffix_line_feeds;
                        }
                    } else if (!jfe.jfe_default_value.empty()) {
                        if (!jfe.jfe_prefix.empty()) {
                            this->json_append_to_cache(jfe.jfe_prefix);
                            sub_offset += jfe.jfe_prefix_line_feeds;
                        }
                        this->json_append(
                            lffs, jfe, nullptr, jfe.jfe_default_value);
                        if (!jfe.jfe_suffix.empty()) {
                            this->json_append_to_cache(jfe.jfe_suffix);
                            sub_offset += jfe.jfe_suffix_line_feeds;
                        }
                    }
                    if (!this->elf_duration_field.empty()) {
                        auto dur_iter = std::find_if(
                            this->jlf_line_values.lvv_values.begin(),
                            this->jlf_line_values.lvv_values.end(),
                            logline_value_name_cmp(&this->elf_duration_field));
                        if (dur_iter != this->jlf_line_values.lvv_values.end())
                        {
                            used_values[std::distance(
                                this->jlf_line_values.lvv_values.begin(),
                                dur_iter)] = true;
                        }
                    }
                } else if (!jfe.jfe_default_value.empty()) {
                    if (!jfe.jfe_prefix.empty()) {
                        this->json_append_to_cache(jfe.jfe_prefix);
                        sub_offset += jfe.jfe_prefix_line_feeds;
                    }
                    lr.lr_start = this->jlf_attr_line.al_string.size();
                    this->json_append(
                        lffs, jfe, nullptr, jfe.jfe_default_value);
                    lr.lr_end = this->jlf_attr_line.al_string.size();
                    if (defaulted_lv != nullptr) {
                        defaulted_lv->lv_sub_offset = sub_offset;
                    }
                    if (!jfe.jfe_suffix.empty()) {
                        this->json_append_to_cache(jfe.jfe_suffix);
                        sub_offset += jfe.jfe_suffix_line_feeds;
                    }
                } else if (defaulted_lv != nullptr) {
                    defaulted_lv->lv_sub_offset = sub_offset;
                }

                if (defaulted_lv != nullptr) {
                    // Point the value at the text rendered in its place so
                    // it stays attached to this line.
                    defaulted_lv->lv_origin = lr;
                }

                this->apply_text_transform(begin_size, jfe.jfe_text_transform);
                break;
            }
            default:
                break;
        }
    }
}

void
external_log_format::emit_detail_block(const std::vector<bool>& used_values,
                                       int& sub_offset)
{
    static const intern_string_t body_name = intern_string::lookup("body", -1);

    for (size_t lpc = 0; lpc < this->jlf_line_values.lvv_values.size(); lpc++) {
        auto& lv = this->jlf_line_values.lvv_values[lpc];

        if (lv.lv_meta.is_hidden() || used_values[lpc]
            || body_name == lv.lv_meta.lvm_name)
        {
            continue;
        }

        auto str = lv.to_string();
        while (endswith(str, "\n")) {
            str.pop_back();
        }

        lv.lv_sub_offset = sub_offset;
        lv.lv_origin.lr_start = this->jlf_attr_line.al_string.size() + 2
            + lv.lv_meta.lvm_name.size() + 2;
        auto frag = string_fragment::from_str(str);
        line_range lr;
        while (true) {
            auto utf_scan_res = is_utf8(frag, '\n');

            this->json_append_to_cache("  ", 2);
            this->json_append_to_cache(
                lv.lv_meta.lvm_name.to_string_fragment());
            this->json_append_to_cache(": ", 2);
            lr.lr_start = this->jlf_attr_line.al_string.size();
            // The valid prefix stops at the first bad byte, so on invalid
            // input take the whole line instead of dropping the rest of it.
            // Rendering scrubs the bad bytes further down.
            this->json_append_to_cache(
                utf_scan_res.is_valid()
                    ? utf_scan_res.usr_valid_frag
                    : frag.sub_range(0,
                                     utf_scan_res.usr_remaining
                                         ? utf_scan_res.usr_remaining->sf_begin
                                             - frag.sf_begin - 1
                                         : frag.length()));
            lr.lr_end = this->jlf_attr_line.al_string.size();
            if (lv.lv_meta.lvm_name == this->elf_body_field) {
                this->jlf_attr_line.al_attrs.emplace_back(lr, SA_BODY.value());
            } else {
                this->jlf_attr_line.al_attrs.emplace_back(
                    lr, SA_EXTRA_CONTENT.value());
            }
            this->json_append_to_cache("\n", 1);
            sub_offset += 1;
            if (utf_scan_res.usr_remaining) {
                frag = utf_scan_res.usr_remaining.value();
            } else {
                break;
            }
        }
        lv.lv_origin.lr_end = this->jlf_attr_line.al_string.size() - 1;
        if (lv.lv_meta.lvm_name == this->elf_opid_field
            && !lv.lv_origin.empty())
        {
            this->jlf_attr_line.al_attrs.emplace_back(lv.lv_origin,
                                                      L_OPID.value());
        }
    }
}

bool
external_log_format::has_cached_subline(const logline& ll,
                                        subline_options opts) const
{
    switch (this->lf_file_type) {
        case file_type_t::TEXT:
            return false;
        case file_type_t::TABULAR:
            if (this->jlf_line_format.empty()) {
                return false;
            }
            break;
        default:
            break;
    }

    return this->jlf_cached_offset == ll.get_offset()
        && this->jlf_cached_opts == opts;
}

void
external_log_format::get_subline(const log_format_file_state& lffs,
                                 const logline& ll,
                                 size_t sub_line,
                                 shared_buffer_ref& sbr,
                                 subline_options opts)
{
    if (this->lf_file_type == file_type_t::TEXT) {
        return;
    }

    if (this->lf_file_type == file_type_t::TABULAR) {
        // Without a line-format, leave the raw row in place — formats
        // that haven't opted into rewriting keep their pre-existing
        // display.
        if (this->jlf_line_format.empty()) {
            return;
        }
        if (this->jlf_cached_offset != ll.get_offset()
            || this->jlf_cached_opts != opts)
        {
            // The whole row as read (read_full_message() combines its
            // lines'), before the rewrite replaces the buffer.
            const auto valid_utf
                = sbr.get_metadata().m_valid_utf && ll.is_valid_utf();
            this->rewrite_tabular_subline(lffs, ll, sbr, opts);
            this->jlf_cached_offset = ll.get_offset();
            this->jlf_cached_opts = opts;
            this->jlf_cached_valid_utf = valid_utf;
        }
        this->share_rewritten_subline(ll, sub_line, sbr, opts);
        return;
    }

    if (this->jlf_cached_offset != ll.get_offset()
        || this->jlf_cached_opts != opts)
    {
        auto& ypc = *(this->jlf_parse_context);
        yajl_handle handle = this->jlf_yajl_handle.get();
        // The subline pass only ever runs on a specialized copy, which is
        // this file's alone, so it parses into the format's own buffers.
        json_log_userdata jlu(sbr,
                              nullptr,
                              lffs.lffs_time_scanner,
                              this->jlf_line_values,
                              this->lf_desc_captures,
                              this->lf_desc_allocator,
                              this->elf_value_def_read_order,
                              this->elf_allocator);

        jlu.jlu_subline_opts = opts;

        this->lf_desc_captures.clear();
        this->lf_desc_allocator.reset();
        this->jlf_share_manager.invalidate_refs();
        this->jlf_attr_line.clear();
        this->jlf_line_values.clear();
        this->jlf_line_offsets.clear();

        auto line_frag = sbr.to_string_fragment();
        // As read, before the rendering replaces the buffer.
        const auto valid_utf
            = sbr.get_metadata().m_valid_utf && ll.is_valid_utf();

        if (!line_frag.startswith("{")) {
            auto in_meta = sbr.get_metadata();
            this->jlf_attr_line.al_string.assign(line_frag.data(),
                                                 line_frag.length());
            this->jlf_line_values.clear();
            if (opts.erase_ansi && in_meta.m_has_ansi && in_meta.m_valid_utf)
            {
                this->erase_rendered_ansi();
                in_meta.m_has_ansi = false;
            }
            sbr.share(this->jlf_share_manager,
                      this->jlf_attr_line.al_string.data(),
                      this->jlf_attr_line.al_string.size());
            // The line's own bytes: share() reset the metadata to "valid
            // UTF-8, no ANSI", whatever they are.
            sbr.get_metadata() = in_meta;
            this->jlf_line_values.lvv_sbr = sbr.clone();
            this->jlf_attr_line.al_attrs.emplace_back(
                line_range{0, -1},
                SA_INVALID.value(fmt::format(
                    FMT_STRING("line at offset {} is not a JSON-line"),
                    ll.get_offset())));
            return;
        }

        yajl_reset(handle);
        const auto& handlers = this->elf_metric.is_defined()
            ? json_metric_log_rewrite_handlers
            : json_log_rewrite_handlers;
        ypc.set_static_handler(handlers.jpc_children[0]);
        ypc.ypc_userdata = &jlu;
        ypc.ypc_ignore_unused = true;
        ypc.ypc_alt_callbacks.yajl_start_array = json_array_start_const;
        ypc.ypc_alt_callbacks.yajl_end_array = json_array_end;
        ypc.ypc_alt_callbacks.yajl_start_map = json_array_start_const;
        ypc.ypc_alt_callbacks.yajl_end_map = json_array_end;
        jlu.jlu_format = this;
        jlu.jlu_line = &ll;
        jlu.jlu_handle = handle;
        jlu.jlu_line_value = sbr.get_data();
        jlu.jlu_format_hits.resize(this->jlf_line_format.size());

        yajl_status parse_status = yajl_parse(
            handle, (const unsigned char*) sbr.get_data(), sbr.length());
        if (parse_status != yajl_status_ok
            || yajl_complete_parse(handle) != yajl_status_ok
            || jlu.jlu_scan_error)
        {
            unsigned char* msg;
            std::string full_msg;

            msg = yajl_get_error(
                handle, 1, (const unsigned char*) sbr.get_data(), sbr.length());
            if (msg != nullptr) {
                full_msg = fmt::format(
                    FMT_STRING("[offset: {}] {}\n{}"),
                    ll.get_offset(),
                    fmt::string_view{sbr.get_data(), sbr.length()},
                    reinterpret_cast<char*>(msg));
                yajl_free_error(handle, msg);
            }

            this->jlf_attr_line.al_string.assign(full_msg.data(),
                                                 full_msg.size());
            this->jlf_line_values.clear();
            this->jlf_attr_line.al_attrs.emplace_back(
                line_range{0, -1},
                SA_INVALID.value(jlu.jlu_scan_error
                                     ? jlu.jlu_scan_error->se_message
                                     : "JSON line failed to parse"));
        } else {
            this->jlf_used_values.assign(
                this->jlf_line_values.lvv_values.size(), false);
            for (auto lv_iter = this->jlf_line_values.lvv_values.begin();
                 lv_iter != this->jlf_line_values.lvv_values.end();
                 ++lv_iter)
            {
                lv_iter->lv_meta.lvm_format = this;
            }
            if (!this->jlf_line_values.lvv_time_value) {
                this->jlf_line_values.lvv_time_exttm = jlu.jlu_exttm;
            }

            if (jlu.jlu_tid_number) {
                char tid_buf[128];
                auto to_n_res = fmt::format_to_n(tid_buf,
                                                 sizeof(tid_buf) - 1,
                                                 FMT_STRING("{}"),
                                                 jlu.jlu_tid_number.value());
                *to_n_res.out = '\0';
                this->jlf_line_values.lvv_thread_id_value
                    = string_fragment::from_c_str(tid_buf).to_owned(
                        this->jlf_line_values.lvv_allocator);
            } else if (jlu.jlu_tid_frag) {
                this->jlf_line_values.lvv_thread_id_value
                    = jlu.jlu_tid_frag->to_frag().to_owned(
                        this->jlf_line_values.lvv_allocator);
            }

            if (jlu.jlu_start_time && jlu.jlu_end_time && !jlu.jlu_duration) {
                if (jlu.jlu_end_time.value() > jlu.jlu_start_time.value()) {
                    jlu.jlu_duration
                        = jlu.jlu_end_time.value() - jlu.jlu_start_time.value();
                }
            }

            auto use_opid_hasher = false;
            if (this->elf_opid_field.empty()
                && this->lf_opid_source.value_or(
                       opid_source_t::from_description)
                    == opid_source_t::from_description
                && this->lf_opid_description_def->size() == 1)
            {
                const auto& od = this->lf_opid_description_def->begin()->second;
                for (const auto& desc : *od.od_descriptors) {
                    auto desc_iter
                        = this->lf_desc_captures.find(desc.od_field.pp_value);
                    if (desc_iter == this->lf_desc_captures.end()) {
                        continue;
                    }
                    jlu.jlu_opid_hasher.update(desc_iter->second);
                    use_opid_hasher = true;
                }
            } else if (!jlu.jlu_opid_desc_frag && !jlu.jlu_opid_frag
                       && !this->jlf_line_values.lvv_opid_value
                       && jlu.jlu_duration)
            {
                // This pass does not fill in jlu_opid_frag, so the opid
                // value from the line is the only sign of one.
                jlu.jlu_opid_hasher.update(line_frag);
                use_opid_hasher = true;
            } else if (jlu.jlu_opid_frag) {
                this->jlf_line_values.lvv_opid_value
                    = jlu.jlu_opid_frag->to_frag().to_owned(
                        this->jlf_line_values.lvv_allocator);
                this->jlf_line_values.lvv_opid_provenance
                    = logline_value_vector::opid_provenance::file;
            } else if (jlu.jlu_opid_desc_frag) {
                use_opid_hasher = true;
            }
            if (use_opid_hasher) {
                char opid_buf[hasher::STRING_SIZE];

                jlu.jlu_opid_hasher.to_string(opid_buf);
                this->jlf_line_values.lvv_opid_value
                    = string_fragment::from_bytes(opid_buf,
                                                  sizeof(opid_buf) - 1)
                          .to_owned(this->jlf_line_values.lvv_allocator);
                this->jlf_line_values.lvv_opid_provenance
                    = logline_value_vector::opid_provenance::file;
            }
            this->jlf_line_values.lvv_duration_value = jlu.jlu_duration;

            int sub_offset = 0;

            this->render_line_format(lffs,
                                     ll,
                                     opts,
                                     &jlu.jlu_exttm,
                                     this->jlf_used_values,
                                     sub_offset);

            this->json_append_to_cache("\n", 1);
            sub_offset += 1;

            this->emit_detail_block(this->jlf_used_values, sub_offset);
        }

        // The escapes are only matched in valid UTF-8, as erase_ansi() does.
        this->jlf_cached_has_ansi = ll.has_ansi();
        if (opts.erase_ansi && this->jlf_cached_has_ansi && valid_utf) {
            this->erase_rendered_ansi();
            this->jlf_cached_has_ansi = false;
        }
        this->compute_subline_offsets();
        this->jlf_cached_offset = ll.get_offset();
        this->jlf_cached_opts = opts;
        this->jlf_cached_valid_utf = valid_utf;
    }

    this->share_rewritten_subline(ll, sub_line, sbr, opts);
}

struct compiled_header_expr {
    auto_mem<sqlite3_stmt> che_stmt{sqlite3_finalize};
    bool che_enabled{true};
};

struct format_header_expressions : public lnav_config_listener {
    format_header_expressions() : lnav_config_listener(__FILE__) {}

    auto_sqlite3 e_db;
    std::map<intern_string_t, std::map<std::string, compiled_header_expr>>
        e_header_exprs;
};

using safe_format_header_expressions = safe::Safe<format_header_expressions>;

static safe_format_header_expressions format_header_exprs;

std::optional<external_file_format>
detect_mime_type(const std::filesystem::path& filename, string_fragment header)
{
    const auto* buffer = header.udata();
    const size_t buffer_size = header.length();

    auto hexbuf = auto_buffer::alloc(buffer_size * 2);

    for (size_t lpc = 0; lpc < buffer_size; lpc++) {
        fmt::format_to(
            std::back_inserter(hexbuf), FMT_STRING("{:02x}"), buffer[lpc]);
    }

    safe::WriteAccess<safe_format_header_expressions> in(format_header_exprs);

    for (const auto& format : log_format::get_root_formats()) {
        auto elf = std::dynamic_pointer_cast<external_log_format>(format);
        if (elf == nullptr) {
            continue;
        }

        if (elf->elf_converter.c_header.h_exprs.he_exprs.empty()) {
            continue;
        }

        if (buffer_size < elf->elf_converter.c_header.h_size) {
            log_debug(
                "%s: file content too small (%zu) for header detection: %s",
                filename.c_str(),
                buffer_size,
                elf->get_name().get());
            continue;
        }
        for (const auto& hpair : elf->elf_converter.c_header.h_exprs.he_exprs) {
            auto& he = in->e_header_exprs[elf->get_name()][hpair.first];

            if (!he.che_enabled) {
                continue;
            }

            auto* stmt = he.che_stmt.in();

            if (stmt == nullptr) {
                continue;
            }
            sqlite3_reset(stmt);
            auto count = sqlite3_bind_parameter_count(stmt);
            for (int lpc = 0; lpc < count; lpc++) {
                const auto* name = sqlite3_bind_parameter_name(stmt, lpc + 1);

                if (name[0] == '$') {
                    const char* env_value;

                    if ((env_value = getenv(&name[1])) != nullptr) {
                        sqlite3_bind_text(
                            stmt, lpc + 1, env_value, -1, SQLITE_STATIC);
                    }
                    continue;
                }
                if (strcmp(name, ":header") == 0) {
                    sqlite3_bind_text(stmt,
                                      lpc + 1,
                                      hexbuf.in(),
                                      hexbuf.size(),
                                      SQLITE_STATIC);
                    continue;
                }
                if (strcmp(name, ":filepath") == 0) {
                    sqlite3_bind_text(
                        stmt, lpc + 1, filename.c_str(), -1, SQLITE_STATIC);
                    continue;
                }
            }

            auto step_res = sqlite3_step(stmt);

            switch (step_res) {
                case SQLITE_OK:
                case SQLITE_DONE:
                    continue;
                case SQLITE_ROW:
                    break;
                default: {
                    log_error(
                        "failed to execute file-format header expression: "
                        "%s:%s -- %s",
                        elf->get_name().get(),
                        hpair.first.c_str(),
                        sqlite3_errmsg_to_string(in->e_db.in()).c_str());
                    he.che_enabled = false;
                    continue;
                }
            }

            log_info("detected format for: %s -- %s (header-expr: %s)",
                     filename.c_str(),
                     elf->get_name().get(),
                     hpair.first.c_str());
            return external_file_format{
                elf->get_name().to_string(),
                elf->elf_converter.c_command.pp_value,
                elf->elf_converter.c_command.pp_location.sl_source.to_string(),
            };
        }
    }

    return std::nullopt;
}

log_format::scan_result_t
log_format::test_line(sample_t& sample,
                      std::vector<lnav::console::user_message>& msgs)
{
    return scan_no_match{};
}

log_format::scan_result_t
external_log_format::test_line(sample_t& sample,
                               std::vector<lnav::console::user_message>& msgs)
{
    if (sample.s_filename
        && this->match_name(sample.s_filename.value()).is<name_mismatched>())
    {
        return scan_no_match{"file name does not match the file-pattern"};
    }

    auto lines
        = string_fragment::from_str(sample.s_line.pp_value).split_lines();

    if (this->lf_file_type == file_type_t::JSON) {
        auto alloc = ArenaAlloc::Alloc<char>{};
        pattern_locks pats;
        date_time_scanner time_scanner;
        auto sbc = scan_batch_context{
            alloc,
            pats,
            time_scanner,
        };
        sbc.sbc_value_stats.resize(this->elf_value_defs.size());
        std::vector<logline> dst;
        auto li = line_info{
            {0, lines[0].length()},
        };
        shared_buffer sb;
        shared_buffer_ref sbr;
        dst.emplace_back(0, 0us, LEVEL_UNKNOWN);
        sbr.share(sb, lines[0].data(), (size_t) lines[0].length());

        return this->scan_json(dst, li, sbr, sbc);
    }

    scan_result_t retval = scan_no_match{"no patterns matched"};
    auto found = false;

    for (auto pat_iter = this->elf_pattern_order.begin();
         pat_iter != this->elf_pattern_order.end();
         ++pat_iter)
    {
        auto& pat = *(*pat_iter);

        if (!pat.p_pcre.pp_value) {
            continue;
        }

        auto md = pat.p_pcre.pp_value->create_match_data();
        auto match_res = pat.p_pcre.pp_value->capture_from(lines[0])
                             .into(md)
                             .matches(PCRE2_NO_UTF_CHECK)
                             .ignore_error();
        if (!match_res) {
            continue;
        }
        pat.coalesce_dups(md);
        retval = scan_match{1000};
        found = true;

        sample.s_matched_regexes.insert(pat.p_name.to_string());
        const auto msgs_before = msgs.size();

        const auto ts_cap = md[pat.p_timestamp_field_index];
        const auto level_cap = md[pat.p_level_field_index];
        const char* const* custom_formats = this->get_timestamp_formats();
        date_time_scanner dts;
        timeval tv;
        exttm tm;

        if (ts_cap && ts_cap->sf_begin == 0) {
            sample.s_timestamp_ends[pat.p_name.to_string()] = ts_cap->sf_end;
        }
        const char* dts_scan_res = nullptr;

        if (ts_cap) {
            dts_scan_res = dts.scan(
                ts_cap->data(), ts_cap->length(), custom_formats, &tm, tv);
        }
        if (dts_scan_res != nullptr) {
            if (dts_scan_res != ts_cap->data() + ts_cap->length()) {
                auto match_len = dts_scan_res - ts_cap->data();
                auto notes = attr_line_t("the used timestamp format: ");
                if (custom_formats == nullptr) {
                    notes.append(PTIMEC_FORMATS[dts.dts_fmt_lock].pf_fmt);
                } else {
                    notes.append(custom_formats[dts.dts_fmt_lock]);
                }
                notes.append("\n  ")
                    .append(ts_cap.value())
                    .append("\n")
                    .append(2 + match_len, ' ')
                    .append("^ matched up to here"_snippet_border);
                auto um = lnav::console::user_message::warning(
                              attr_line_t("timestamp was not fully matched: ")
                                  .append_quoted(ts_cap.value()))
                              .with_snippet(sample.s_line.to_snippet())
                              .with_note(notes)
                              .move();

                msgs.emplace_back(um);
            }
        } else if (!ts_cap) {
            msgs.emplace_back(
                lnav::console::user_message::error(
                    attr_line_t("invalid sample log message: ")
                        .append(lnav::to_json(sample.s_line.pp_value)))
                    .with_reason(attr_line_t("timestamp was not captured"))
                    .with_snippet(sample.s_line.to_snippet())
                    .with_help(attr_line_t(
                        "A timestamp needs to be captured in order for a "
                        "line to be recognized as a log message")));
        } else {
            attr_line_t notes;

            if (custom_formats == nullptr) {
                notes.append("the following built-in formats were tried:");
                for (int lpc = 0; PTIMEC_FORMATS[lpc].pf_fmt != nullptr; lpc++)
                {
                    off_t off = 0;

                    PTIMEC_FORMATS[lpc].pf_func(
                        &tm, ts_cap->data(), off, ts_cap->length());
                    notes.append("\n  ")
                        .append(ts_cap.value())
                        .append("\n")
                        .append(2 + off, ' ')
                        .append("^ "_snippet_border)
                        .append_quoted(
                            lnav::roles::symbol(PTIMEC_FORMATS[lpc].pf_fmt))
                        .append(" matched up to here"_snippet_border);
                }
            } else {
                notes.append("the following custom formats were tried:");
                for (int lpc = 0; custom_formats[lpc] != nullptr; lpc++) {
                    off_t off = 0;

                    ptime_fmt(custom_formats[lpc],
                              &tm,
                              ts_cap->data(),
                              off,
                              ts_cap->length());
                    notes.append("\n  ")
                        .append(ts_cap.value())
                        .append("\n")
                        .append(2 + off, ' ')
                        .append("^ "_snippet_border)
                        .append_quoted(lnav::roles::symbol(custom_formats[lpc]))
                        .append(" matched up to here"_snippet_border);
                }
            }

            msgs.emplace_back(
                lnav::console::user_message::error(
                    attr_line_t("invalid sample log message: ")
                        .append(lnav::to_json(sample.s_line.pp_value)))
                    .with_reason(attr_line_t("unrecognized timestamp -- ")
                                     .append(ts_cap.value()))
                    .with_snippet(sample.s_line.to_snippet())
                    .with_note(notes)
                    .with_help(attr_line_t("If the timestamp format is not "
                                           "supported by default, you can "
                                           "add a custom format with the ")
                                   .append_quoted("timestamp-format"_symbol)
                                   .append(" property")));
        }

        auto level = this->convert_level(
            level_cap.value_or(string_fragment::invalid()), nullptr);

        if (sample.s_level != LEVEL_UNKNOWN && sample.s_level != level) {
            attr_line_t note_al;

            note_al.append("matched regex = ")
                .append(lnav::roles::symbol(pat.p_name.to_string()))
                .append("\n")
                .append("captured level = ")
                .append_quoted(level_cap->to_string());
            if (level_cap && !this->elf_level_patterns.empty()) {
                thread_local auto md = lnav::pcre2pp::match_data::unitialized();

                note_al.append("\nlevel regular expression match results:");
                for (const auto& level_pattern : this->elf_level_patterns) {
                    attr_line_t regex_al
                        = level_pattern.second.lp_pcre.pp_value->get_pattern();
                    lnav::snippets::regex_highlighter(
                        regex_al, -1, line_range{0, (int) regex_al.length()});
                    note_al.append("\n  ")
                        .append(lnav::roles::symbol(
                            level_pattern.second.lp_pcre.pp_path.to_string()))
                        .append(" = ")
                        .append(regex_al)
                        .append("\n    ");
                    auto match_res = level_pattern.second.lp_pcre.pp_value
                                         ->capture_from(level_cap.value())
                                         .into(md)
                                         .matches(PCRE2_NO_UTF_CHECK)
                                         .ignore_error();
                    if (!match_res) {
                        note_al.append(lnav::roles::warning("no match"));
                        continue;
                    }

                    note_al.append(level_cap.value())
                        .append("\n    ")
                        .append(md.leading().length(), ' ')
                        .append("^"_snippet_border);
                    if (match_res->f_all.length() > 2) {
                        note_al.append(lnav::roles::snippet_border(
                            std::string(match_res->f_all.length() - 2, '-')));
                    }
                    if (match_res->f_all.length() > 1) {
                        note_al.append("^"_snippet_border);
                    }
                }
            }
            auto um
                = lnav::console::user_message::error(
                      attr_line_t("invalid sample log message: ")
                          .append(lnav::to_json(sample.s_line.pp_value)))
                      .with_reason(attr_line_t()
                                       .append_quoted(lnav::roles::symbol(
                                           level_names[level]))
                                       .append(" does not match the expected "
                                               "level of ")
                                       .append_quoted(lnav::roles::symbol(
                                           level_names[sample.s_level])))
                      .with_snippet(sample.s_line.to_snippet())
                      .with_note(note_al)
                      .move();
            if (!this->elf_level_patterns.empty()) {
                um.with_help(
                    attr_line_t("Level regexes are not anchored to the "
                                "start/end of the string.  Prepend ")
                        .append_quoted("^"_symbol)
                        .append(" to the expression to match from the "
                                "start of the string and append ")
                        .append_quoted("$"_symbol)
                        .append(" to match up to the end of the string."));
            }
            msgs.emplace_back(um);
        }

        {
            auto full_match_res
                = pat.p_pcre.pp_value->capture_from(sample.s_line.pp_value)
                      .into(md)
                      .matches()
                      .ignore_error();
            if (!full_match_res) {
                attr_line_t regex_al = pat.p_pcre.pp_value->get_pattern();
                lnav::snippets::regex_highlighter(
                    regex_al, -1, line_range{0, (int) regex_al.length()});
                msgs.emplace_back(
                    lnav::console::user_message::error(
                        attr_line_t("invalid pattern: ")
                            .append_quoted(
                                lnav::roles::symbol(pat.p_name.to_string())))
                        .with_reason("pattern does not match entire "
                                     "multiline sample message")
                        .with_snippet(sample.s_line.to_snippet())
                        .with_note(attr_line_t()
                                       .append(lnav::roles::symbol(
                                           pat.p_name.to_string()))
                                       .append(" = ")
                                       .append(regex_al))
                        .with_help(
                            attr_line_t("use ").append_quoted(".*").append(
                                " to match new-lines")));
            } else if (static_cast<size_t>(full_match_res->f_all.length())
                       != sample.s_line.pp_value.length())
            {
                attr_line_t regex_al = pat.p_pcre.pp_value->get_pattern();
                lnav::snippets::regex_highlighter(
                    regex_al, -1, line_range{0, (int) regex_al.length()});
                auto match_length
                    = static_cast<size_t>(full_match_res->f_all.length());
                attr_line_t sample_al = sample.s_line.pp_value;
                sample_al.append("\n")
                    .append(match_length, ' ')
                    .append("^ matched up to here"_error)
                    .with_attr_for_all(VC_ROLE.value(role_t::VCR_QUOTED_CODE));
                auto sample_snippet = lnav::console::snippet::from(
                    sample.s_line.pp_location, sample_al);
                msgs.emplace_back(
                    lnav::console::user_message::error(
                        attr_line_t("invalid pattern: ")
                            .append_quoted(
                                lnav::roles::symbol(pat.p_name.to_string())))
                        .with_reason("pattern does not match entire "
                                     "message")
                        .with_snippet(sample_snippet)
                        .with_note(attr_line_t()
                                       .append(lnav::roles::symbol(
                                           pat.p_name.to_string()))
                                       .append(" = ")
                                       .append(regex_al))
                        .with_help("update the regular expression to fully "
                                   "capture the sample message"));
            }
        }

        if (msgs.size() == msgs_before) {
            sample.s_clean_regexes.insert(pat.p_name);
        }
    }

    if (!found && !this->elf_pattern_order.empty()) {
        std::vector<std::pair<ssize_t, intern_string_t>> partial_indexes;
        attr_line_t notes;
        size_t max_name_width = 0;

        for (const auto& pat_iter : this->elf_pattern_order) {
            auto& pat = *pat_iter;

            if (!pat.p_pcre.pp_value) {
                continue;
            }

            partial_indexes.emplace_back(
                pat.p_pcre.pp_value->match_partial(lines[0]), pat.p_name);
            max_name_width = std::max(max_name_width, pat.p_name.size());
        }
        for (const auto& line_frag : lines) {
            auto src_line = attr_line_t(line_frag.to_string());
            if (!line_frag.endswith("\n")) {
                src_line.append("\n");
            }
            src_line.with_attr_for_all(VC_ROLE.value(role_t::VCR_QUOTED_CODE));
            notes.append("   ").append(src_line);
            for (auto& part_pair : partial_indexes) {
                if (part_pair.first >= 0
                    && part_pair.first < line_frag.length())
                {
                    notes.append("   ")
                        .append(part_pair.first, ' ')
                        .append("^ "_snippet_border)
                        .append(
                            lnav::roles::symbol(part_pair.second.to_string()))
                        .append(" matched up to here"_snippet_border)
                        .append("\n");
                }
                part_pair.first -= line_frag.length();
            }
        }
        notes.add_header(
            "the following shows how each pattern matched this sample:\n");

        attr_line_t regex_note;
        for (const auto& pat_iter : this->elf_pattern_order) {
            if (!pat_iter->p_pcre.pp_value) {
                regex_note
                    .append(lnav::roles::symbol(fmt::format(
                        FMT_STRING("{:{}}"), pat_iter->p_name, max_name_width)))
                    .append(" is invalid");
                continue;
            }

            attr_line_t regex_al = pat_iter->p_pcre.pp_value->get_pattern();
            lnav::snippets::regex_highlighter(
                regex_al, -1, line_range{0, (int) regex_al.length()});

            regex_note
                .append(lnav::roles::symbol(fmt::format(
                    FMT_STRING("{:{}}"), pat_iter->p_name, max_name_width)))
                .append(" = ")
                .append_quoted(regex_al)
                .append("\n");
        }

        msgs.emplace_back(
            lnav::console::user_message::error(
                attr_line_t("invalid sample log message: ")
                    .append(lnav::to_json(sample.s_line.pp_value)))
                .with_reason("sample does not match any patterns")
                .with_snippet(sample.s_line.to_snippet())
                .with_note(notes.rtrim())
                .with_note(regex_note));
    }

    return retval;
}

void
external_log_format::build(std::vector<lnav::console::user_message>& errors)
{
    auto& vc = view_colors::singleton();

    // md_display is loaded by now, and may differ from what was memoized
    // under the old id.
    this->elf_metric.md_settings_id = metric_def::next_settings_id();

    if (!this->lf_timestamp_field.empty()) {
        auto& vd = this->elf_value_defs[this->lf_timestamp_field];
        if (vd.get() == nullptr) {
            vd = std::make_shared<value_def>(
                this->lf_timestamp_field,
                value_kind_t::VALUE_TEXT,
                logline_value_meta::internal_column{},
                this);
            if (this->lf_file_type == file_type_t::JSON) {
                this->elf_value_def_order.emplace_back(vd);
            }
        }
        vd->vd_meta.lvm_name = this->lf_timestamp_field;
        vd->vd_meta.lvm_kind = value_kind_t::VALUE_TEXT;
        vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
        vd->vd_internal = true;

        this->elf_value_defs[LOG_TIME_STR] = vd;
    }

    if (!this->lf_subsecond_field.empty()) {
        if (!this->lf_subsecond_unit.has_value()) {
            errors.emplace_back(
                lnav::console::user_message::error(
                    attr_line_t()
                        .append_quoted(
                            lnav::roles::symbol(this->elf_name.to_string()))
                        .append(" is not a valid log format"))
                    .with_reason(attr_line_t()
                                     .append_quoted("subsecond-units"_symbol)
                                     .append(" must be set when ")
                                     .append_quoted("subsecond-field"_symbol)
                                     .append(" is used"))
                    .with_snippets(this->get_snippets()));
        } else {
            auto& vd = this->elf_value_defs[this->lf_subsecond_field];
            if (vd.get() == nullptr) {
                vd = std::make_shared<value_def>(
                    this->lf_subsecond_field,
                    value_kind_t::VALUE_INTEGER,
                    logline_value_meta::internal_column{},
                    this);
                if (this->lf_file_type == file_type_t::JSON) {
                    this->elf_value_def_order.emplace_back(vd);
                }
            }
            vd->vd_meta.lvm_name = this->lf_subsecond_field;
            vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
            vd->vd_meta.lvm_hidden = true;
            vd->vd_internal = true;
        }
    }

    if (startswith(this->elf_level_field.get(), "/")) {
        this->elf_level_field
            = intern_string::lookup(this->elf_level_field.get() + 1);
    }
    if (!this->elf_level_field.empty()) {
        auto level_iter = this->elf_value_defs.find(this->elf_level_field);
        if (level_iter == this->elf_value_defs.end()) {
            auto& vd = this->elf_value_defs[this->elf_level_field];
            vd = std::make_shared<value_def>(
                this->elf_level_field,
                value_kind_t::VALUE_TEXT,
                logline_value_meta::internal_column{},
                this);
            if (this->lf_file_type == file_type_t::JSON) {
                this->elf_value_def_order.emplace_back(vd);
            }
            vd->vd_meta.lvm_name = this->elf_level_field;
            vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
            vd->vd_internal = true;

            if (this->elf_level_field != this->elf_body_field) {
                this->elf_value_defs[LOG_LEVEL_STR] = vd;
            }
        } else {
            if (level_iter->second->vd_meta.lvm_kind
                != value_kind_t::VALUE_TEXT)
            {
                this->lf_level_hideable = false;
            }
            this->elf_value_defs[LOG_LEVEL_STR] = level_iter->second;
        }
    }

    auto opid_field_iter = this->elf_value_defs.find(LOG_OPID_STR);
    if (opid_field_iter == this->elf_value_defs.end()) {
        auto vd
            = std::make_shared<value_def>(this->elf_opid_field,
                                          value_kind_t::VALUE_TEXT,
                                          logline_value_meta::internal_column{},
                                          this);
        if (this->lf_file_type == file_type_t::JSON) {
            this->elf_value_def_order.emplace_back(vd);
        }
        vd->vd_meta.lvm_name = LOG_OPID_STR;
        vd->vd_meta.lvm_kind = value_kind_t::VALUE_TEXT;
        vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
        vd->vd_internal = true;

        this->elf_value_defs[LOG_OPID_STR] = vd;
    }

    if (!this->elf_body_field.empty()) {
        auto& vd = this->elf_value_defs[this->elf_body_field];
        if (vd.get() == nullptr) {
            vd = std::make_shared<value_def>(
                this->elf_body_field,
                value_kind_t::VALUE_TEXT,
                logline_value_meta::internal_column{},
                this);
            if (this->lf_file_type == file_type_t::JSON) {
                this->elf_value_def_order.emplace_back(vd);
            }
        }
        vd->vd_meta.lvm_name = this->elf_body_field;
        vd->vd_meta.lvm_kind = value_kind_t::VALUE_TEXT;
        vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
        vd->vd_internal = true;
    }

    this->lf_has_src_location = !this->elf_src_file_field.empty()
        && !this->elf_src_line_field.empty();
    if (!this->elf_src_file_field.empty()) {
        auto& vd = this->elf_value_defs[this->elf_src_file_field];
        if (vd.get() == nullptr) {
            vd = std::make_shared<value_def>(
                this->elf_src_file_field,
                value_kind_t::VALUE_TEXT,
                logline_value_meta::internal_column{},
                this);
        }
        vd->vd_meta.lvm_name = this->elf_src_file_field;
        vd->vd_meta.lvm_kind = value_kind_t::VALUE_TEXT;
        vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
    }

    if (!this->elf_src_line_field.empty()) {
        auto& vd = this->elf_value_defs[this->elf_src_line_field];
        if (vd.get() == nullptr) {
            vd = std::make_shared<value_def>(
                this->elf_src_line_field,
                value_kind_t::VALUE_INTEGER,
                logline_value_meta::internal_column{},
                this);
        }
        vd->vd_meta.lvm_name = this->elf_src_line_field;
        vd->vd_meta.lvm_kind = value_kind_t::VALUE_INTEGER;
        vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
    }

    if (!this->elf_thread_id_field.empty()) {
        auto& vd = this->elf_value_defs[this->elf_thread_id_field];
        if (vd.get() == nullptr) {
            vd = std::make_shared<value_def>(
                this->elf_thread_id_field,
                value_kind_t::VALUE_TEXT,
                logline_value_meta::internal_column{},
                this);
        }
        vd->vd_meta.lvm_name = this->elf_thread_id_field;
        vd->vd_meta.lvm_kind = value_kind_t::VALUE_TEXT;
        vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
    }

    if (!this->elf_duration_field.empty()) {
        auto& vd = this->elf_value_defs[this->elf_duration_field];
        if (vd.get() == nullptr) {
            vd = std::make_shared<value_def>(
                this->elf_duration_field,
                value_kind_t::VALUE_FLOAT,
                logline_value_meta::internal_column{},
                this);
        }
        vd->vd_meta.lvm_name = this->elf_duration_field;
        vd->vd_meta.lvm_kind = value_kind_t::VALUE_FLOAT;
        vd->vd_meta.lvm_column = logline_value_meta::internal_column{};
    }

    if (this->elf_metric.is_defined()) {
        auto metric_error = [this, &errors](attr_line_t reason) {
            errors.emplace_back(
                lnav::console::user_message::error(
                    attr_line_t()
                        .append_quoted(
                            lnav::roles::symbol(this->elf_name.to_string()))
                        .append(" is not a valid log format"))
                    .with_reason(reason)
                    .with_snippets(this->get_snippets()));
        };
        auto check_field = [this, &metric_error](const char* prop,
                                                 intern_string_t field,
                                                 bool numeric) {
            if (field.empty()) {
                metric_error(attr_line_t()
                                 .append_quoted(lnav::roles::symbol(
                                     fmt::format(FMT_STRING("metric/{}"), prop)))
                                 .append(" must be set"));
                return;
            }
            auto vd_iter = this->elf_value_defs.find(field);
            if (vd_iter == this->elf_value_defs.end()) {
                metric_error(attr_line_t()
                                 .append_quoted(lnav::roles::symbol(
                                     fmt::format(FMT_STRING("metric/{}"), prop)))
                                 .append(" refers to ")
                                 .append_quoted(
                                     lnav::roles::symbol(field.to_string()))
                                 .append(", which is not a defined value"));
                return;
            }
            const auto kind = vd_iter->second->vd_meta.lvm_kind;
            if (numeric && kind != value_kind_t::VALUE_INTEGER
                && kind != value_kind_t::VALUE_FLOAT)
            {
                metric_error(attr_line_t()
                                 .append_quoted(lnav::roles::symbol(
                                     fmt::format(FMT_STRING("metric/{}"), prop)))
                                 .append(" refers to ")
                                 .append_quoted(
                                     lnav::roles::symbol(field.to_string()))
                                 .append(", which must have a kind of ")
                                 .append_quoted("integer"_symbol)
                                 .append(" or ")
                                 .append_quoted("float"_symbol));
            }
            if (numeric
                && (vd_iter->second->vd_meta.lvm_identifier
                    || vd_iter->second->vd_meta.lvm_foreign_key))
            {
                metric_error(attr_line_t()
                                 .append_quoted(lnav::roles::symbol(
                                     fmt::format(FMT_STRING("metric/{}"), prop)))
                                 .append(" refers to ")
                                 .append_quoted(
                                     lnav::roles::symbol(field.to_string()))
                                 .append(", which cannot be an ")
                                 .append_quoted("identifier"_symbol)
                                 .append(" or a ")
                                 .append_quoted("foreign-key"_symbol));
            }
        };

        // Only scan_json() records the samples, so a section on a text
        // format would fold its lines without anything to show.
        if (this->lf_file_type != file_type_t::JSON) {
            metric_error(attr_line_t()
                             .append_quoted("metric"_symbol)
                             .append(" can only be used in a JSON-lines format"));
        }
        check_field("name-field", this->elf_metric.md_name_field, false);
        check_field("value-field", this->elf_metric.md_value_field, true);
        if (!this->elf_metric.md_kind_field.empty()) {
            check_field("kind-field", this->elf_metric.md_kind_field, false);
        }
        if (!this->elf_metric.md_counter_kinds.empty()
            && this->elf_metric.md_kind_field.empty())
        {
            metric_error(attr_line_t()
                             .append_quoted("metric/kind-field"_symbol)
                             .append(" must be set when ")
                             .append_quoted("metric/counter-kinds"_symbol)
                             .append(" is used"));
        }
        for (size_t lpc = 0; lpc < this->elf_metric.md_display.size(); lpc++) {
            const auto& mdd = this->elf_metric.md_display[lpc];
            if (mdd.mdd_name.empty() == !mdd.is_pattern()) {
                const auto name_sym = fmt::format(
                    FMT_STRING("metric/display/{}/name"), lpc);
                const auto pattern_sym = fmt::format(
                    FMT_STRING("metric/display/{}/name-pattern"), lpc);
                metric_error(
                    attr_line_t(mdd.is_pattern() ? "only one of " : "")
                        .append_quoted(lnav::roles::symbol(name_sym))
                        .append(" or ")
                        .append_quoted(lnav::roles::symbol(pattern_sym))
                        .append(mdd.is_pattern() ? " can be set"
                                                 : " must be set"));
            }
            if (mdd.mdd_min && mdd.mdd_max && mdd.mdd_min >= mdd.mdd_max) {
                metric_error(attr_line_t()
                                 .append_quoted(lnav::roles::symbol(fmt::format(
                                     FMT_STRING("metric/display/{}/min"), lpc)))
                                 .append(" must be less than ")
                                 .append_quoted(lnav::roles::symbol(fmt::format(
                                     FMT_STRING("metric/display/{}/max"), lpc))));
            }
        }
        this->update_metric_display();
        this->lf_is_metric = true;

        // The samples are read back from the fields on a message's first
        // line, and detection scores a JSON format by the line-format
        // fields a line has, so a format that leaves out the line-format
        // gets one that shows the sample.
        if (this->jlf_line_format.empty()
            && this->elf_value_defs.count(this->elf_metric.md_name_field)
            && this->elf_value_defs.count(this->elf_metric.md_value_field))
        {
            auto add_field = [this](const char* name) {
                auto& jfe = this->jlf_line_format.emplace_back();
                jfe.jfe_type = json_log_field::VARIABLE;
                jfe.jfe_value.pp_value = intern_string::lookup(name);
            };
            auto add_constant = [this](const char* text) {
                auto& jfe = this->jlf_line_format.emplace_back();
                jfe.jfe_type = json_log_field::CONSTANT;
                jfe.jfe_default_value = text;
            };
            add_field("__timestamp__");
            add_constant(" ");
            add_field(this->elf_metric.md_name_field.get());
            add_constant("=");
            add_field(this->elf_metric.md_value_field.get());
        }
    }

    for (auto& od_pair : *this->lf_opid_description_def) {
        od_pair.second.od_name = od_pair.first;
        od_pair.second.od_index
            = static_cast<uint16_t>(this->lf_opid_description_def_vec->size());
        this->lf_opid_description_def_vec->emplace_back(&od_pair.second);
    }

    for (auto& od_pair : *this->lf_subid_description_def) {
        od_pair.second.od_name = od_pair.first;
        od_pair.second.od_index
            = static_cast<uint16_t>(this->lf_subid_description_def_vec->size());
        this->lf_subid_description_def_vec->emplace_back(&od_pair.second);
    }

    if (!this->lf_timestamp_format.empty()) {
        this->lf_timestamp_format.push_back(nullptr);
    }
    auto src_file_found = 0;
    auto src_line_found = 0;
    auto thread_id_found = 0;
    auto duration_found = 0;
    for (auto& elf_pattern : this->elf_patterns) {
        auto& pat = *elf_pattern.second;

        if (pat.p_pcre.pp_value == nullptr) {
            continue;
        }

        // With "(?J)", a name can be used by more than one group.  The name
        // table lists those groups in order, so the first one is used for
        // the name and the others are copied into it after a match.
        std::set<size_t> dup_indexes;
        {
            std::optional<string_fragment> last_name;
            for (auto named_cap : pat.p_pcre.pp_value->get_named_captures()) {
                const auto cap_name = named_cap.get_name();

                if (last_name && last_name.value() == cap_name) {
                    pat.p_dup_captures.back().second.emplace_back(
                        named_cap.get_index());
                    dup_indexes.insert(named_cap.get_index());
                    continue;
                }
                last_name = cap_name;
                pat.p_dup_captures.emplace_back(named_cap.get_index(),
                                                std::vector<int>{});
            }
            pat.p_dup_captures.erase(
                std::remove_if(
                    pat.p_dup_captures.begin(),
                    pat.p_dup_captures.end(),
                    [](const auto& dup) { return dup.second.empty(); }),
                pat.p_dup_captures.end());
        }

        if (pat.p_opid_field_index == -1
            && this->lf_opid_source.value_or(opid_source_t::from_description)
                == opid_source_t::from_description
            && this->lf_opid_description_def->size() == 1)
        {
            const auto& opid_def
                = this->lf_opid_description_def->begin()->second;
            for (const auto& desc : *opid_def.od_descriptors) {
                for (auto named_cap : pat.p_pcre.pp_value->get_named_captures())
                {
                    if (dup_indexes.count(named_cap.get_index()) > 0) {
                        continue;
                    }

                    const intern_string_t name
                        = intern_string::lookup(named_cap.get_name());

                    if (name == desc.od_field.pp_value) {
                        pat.p_opid_description_field_indexes.emplace_back(
                            named_cap.get_index());
                    }
                }
            }
        }

        for (auto named_cap : pat.p_pcre.pp_value->get_named_captures()) {
            if (dup_indexes.count(named_cap.get_index()) > 0) {
                continue;
            }

            const intern_string_t name
                = intern_string::lookup(named_cap.get_name());

            if (name == this->lf_timestamp_field) {
                pat.p_timestamp_field_index = named_cap.get_index();
            }
            if (name == this->lf_time_field) {
                pat.p_time_field_index = named_cap.get_index();
            }
            if (name == this->elf_level_field) {
                pat.p_level_field_index = named_cap.get_index();
            }
            if (name == this->elf_opid_field) {
                pat.p_opid_field_index = named_cap.get_index();
            }
            if (name == this->elf_subid_field) {
                pat.p_subid_field_index = named_cap.get_index();
            }
            if (name == this->elf_body_field) {
                pat.p_body_field_index = named_cap.get_index();
            }
            if (name == this->elf_src_file_field) {
                pat.p_src_file_field_index = named_cap.get_index();
                src_file_found += 1;
            }
            if (name == this->elf_src_line_field) {
                pat.p_src_line_field_index = named_cap.get_index();
                src_line_found += 1;
            }
            if (name == this->elf_thread_id_field) {
                pat.p_thread_id_field_index = named_cap.get_index();
                thread_id_found += 1;
            }
            if (name == this->elf_duration_field) {
                pat.p_duration_field_index = named_cap.get_index();
                duration_found += 1;
            }
            if (name == this->lf_start_timestamp_field) {
                pat.p_start_timestamp_field_index = named_cap.get_index();
            }

            auto value_iter = this->elf_value_defs.find(name);
            if (value_iter != this->elf_value_defs.end()) {
                auto vd = value_iter->second;
                indexed_value_def ivd;

                ivd.ivd_index = named_cap.get_index();
                if (!vd->vd_unit_field.empty()) {
                    ivd.ivd_unit_field_index = pat.p_pcre.pp_value->name_index(
                        vd->vd_unit_field.get());
                } else {
                    ivd.ivd_unit_field_index = -1;
                }
                if (!vd->vd_internal
                    && !vd->vd_meta.lvm_column
                            .is<logline_value_meta::table_column>())
                {
                    vd->vd_meta.lvm_column = logline_value_meta::table_column{
                        this->elf_column_count++};
                }
                ivd.ivd_value_def = vd;
                pat.p_value_by_index.push_back(ivd);
            }
            pat.p_value_name_to_index[name] = named_cap.get_index();
        }

        stable_sort(pat.p_value_by_index.begin(), pat.p_value_by_index.end());

        for (int lpc = 0; lpc < (int) pat.p_value_by_index.size(); lpc++) {
            auto& ivd = pat.p_value_by_index[lpc];
            auto vd = ivd.ivd_value_def;

            if (!vd->vd_meta.lvm_foreign_key && !vd->vd_meta.lvm_identifier) {
                switch (vd->vd_meta.lvm_kind) {
                    case value_kind_t::VALUE_INTEGER:
                    case value_kind_t::VALUE_FLOAT:
                        pat.p_numeric_value_indexes.push_back(lpc);
                        break;
                    default:
                        break;
                }
            }
        }

        if (pat.p_timestamp_field_index == -1) {
            errors.emplace_back(
                lnav::console::user_message::error(
                    attr_line_t("invalid pattern: ")
                        .append_quoted(lnav::roles::symbol(pat.p_config_path)))
                    .with_reason("no timestamp capture found in the pattern")
                    .with_snippets(this->get_snippets())
                    .with_help("all log messages need a timestamp"));
        }

        if (!this->elf_level_field.empty() && pat.p_level_field_index == -1) {
            log_warning("%s:level field '%s' not found in pattern",
                        pat.p_config_path.c_str(),
                        this->elf_level_field.get());
        }
        if (!this->elf_body_field.empty() && pat.p_body_field_index == -1) {
            log_warning("%s:body field '%s' not found in pattern",
                        pat.p_config_path.c_str(),
                        this->elf_body_field.get());
        }

        this->elf_pattern_order.push_back(elf_pattern.second);
    }
    if (this->lf_file_type == file_type_t::TEXT) {
        this->lf_has_body = std::any_of(
            this->elf_pattern_order.begin(),
            this->elf_pattern_order.end(),
            [](const auto& pat) { return pat->p_body_field_index != -1; });
        this->lf_has_level = std::all_of(
            this->elf_pattern_order.begin(),
            this->elf_pattern_order.end(),
            [](const auto& pat) { return pat->p_level_field_index != -1; });
    } else {
        // A JSON or tabular format has no patterns: its fields are found by
        // name.
        if (this->lf_file_type == file_type_t::JSON) {
            this->lf_has_body = !this->elf_body_field.empty();
        }
        this->lf_has_level = !this->elf_level_field.empty();
    }
    // What scan_str() gives a message without a level capture.
    this->lf_default_level
        = this->convert_level(string_fragment::invalid(), nullptr);
    if (this->lf_file_type == file_type_t::TEXT
        && !this->elf_src_file_field.empty() && src_file_found == 0)
    {
        errors.emplace_back(
            lnav::console::user_message::error(
                attr_line_t("invalid pattern: ")
                    .append_quoted(
                        lnav::roles::symbol(this->elf_name.to_string())))
                .with_reason("no source file capture found in the pattern")
                .with_snippets(this->get_snippets())
                .with_help(attr_line_t("at least one pattern needs a source "
                                       "file capture named ")
                               .append_quoted(this->elf_src_file_field.get())));
    }
    if (this->lf_file_type == file_type_t::TEXT
        && !this->elf_src_line_field.empty() && src_line_found == 0)
    {
        errors.emplace_back(
            lnav::console::user_message::error(
                attr_line_t("invalid pattern: ")
                    .append_quoted(
                        lnav::roles::symbol(this->elf_name.to_string())))
                .with_reason("no source line capture found in the pattern")
                .with_snippets(this->get_snippets())
                .with_help(attr_line_t("at least one pattern needs a source "
                                       "line capture named ")
                               .append_quoted(this->elf_src_line_field.get())));
    }
    if (this->lf_file_type == file_type_t::TEXT
        && !this->elf_thread_id_field.empty() && thread_id_found == 0)
    {
        errors.emplace_back(
            lnav::console::user_message::error(
                attr_line_t("invalid pattern: ")
                    .append_quoted(
                        lnav::roles::symbol(this->elf_name.to_string())))
                .with_reason("no thread ID capture found in the pattern")
                .with_snippets(this->get_snippets())
                .with_help(
                    attr_line_t(
                        "at least one pattern needs a thread ID capture named ")
                        .append_quoted(this->elf_thread_id_field.get())));
    }
    if (this->lf_file_type == file_type_t::TEXT
        && !this->elf_duration_field.empty() && duration_found == 0)
    {
        errors.emplace_back(
            lnav::console::user_message::error(
                attr_line_t("invalid pattern: ")
                    .append_quoted(
                        lnav::roles::symbol(this->elf_name.to_string())))
                .with_reason("no duration capture found in the pattern")
                .with_snippets(this->get_snippets())
                .with_help(
                    attr_line_t(
                        "at least one pattern needs a duration capture named ")
                        .append_quoted(this->elf_duration_field.get())));
    }

    if (this->lf_file_type != file_type_t::TEXT) {
        if (!this->elf_patterns.empty()) {
            errors.emplace_back(
                lnav::console::user_message::error(
                    attr_line_t()
                        .append_quoted(
                            lnav::roles::symbol(this->elf_name.to_string()))
                        .append(" is not a valid log format"))
                    .with_reason("structured logs cannot have regexes")
                    .with_snippets(this->get_snippets()));
        }
        if (this->lf_file_type == file_type_t::JSON) {
            // Each message is a single line of input, even when it is
            // rendered over several.
            this->lf_multiline = false;
            this->lf_structured = true;
            this->lf_formatted_lines = true;
            this->jlf_parse_context
                = std::make_shared<yajlpp_parse_context>(this->elf_name);
            this->jlf_yajl_handle.reset(
                yajl_alloc(&this->jlf_parse_context->ypc_callbacks,
                           nullptr,
                           this->jlf_parse_context.get()),
                yajl_handle_deleter());
            yajl_config(
                this->jlf_yajl_handle.get(), yajl_dont_validate_strings, 1);
        } else if (this->lf_file_type == file_type_t::TABULAR) {
            this->lf_structured = true;
            if (!this->jlf_line_format.empty()) {
                // The format owns its rendering via line-format.
                this->lf_formatted_lines = true;
            }
        }
    } else {
        if (this->elf_patterns.empty()) {
            errors.emplace_back(lnav::console::user_message::error(
                                    attr_line_t()
                                        .append_quoted(lnav::roles::symbol(
                                            this->elf_name.to_string()))
                                        .append(" is not a valid log format"))
                                    .with_reason("no regexes specified")
                                    .with_snippets(this->get_snippets()));
        }
    }

    stable_sort(this->elf_level_pairs.begin(), this->elf_level_pairs.end());

    {
        safe::WriteAccess<safe_format_header_expressions> hexprs(
            format_header_exprs);

        if (hexprs->e_db.in() == nullptr) {
            if (sqlite3_open(":memory:", hexprs->e_db.out()) != SQLITE_OK) {
                log_error("unable to open memory DB");
                return;
            }
            register_sqlite_funcs(hexprs->e_db.in(), sqlite_registration_funcs);
        }

        for (const auto& hpair : this->elf_converter.c_header.h_exprs.he_exprs)
        {
            auto stmt_str
                = fmt::format(FMT_STRING("SELECT 1 WHERE {}"), hpair.second);
            compiled_header_expr che;

            log_info("preparing file-format header expression: %s",
                     stmt_str.c_str());
            auto retcode = sqlite3_prepare_v2(hexprs->e_db.in(),
                                              stmt_str.c_str(),
                                              stmt_str.size(),
                                              che.che_stmt.out(),
                                              nullptr);
            if (retcode != SQLITE_OK) {
                auto sql_al = attr_line_t(hpair.second)
                                  .with_attr_for_all(SA_PREFORMATTED.value())
                                  .with_attr_for_all(
                                      VC_ROLE.value(role_t::VCR_QUOTED_CODE))
                                  .move();
                readline_sql_highlighter(
                    sql_al, lnav::sql::dialect::sqlite, std::nullopt);
                intern_string_t watch_expr_path = intern_string::lookup(
                    fmt::format(FMT_STRING("/{}/converter/header/expr/{}"),
                                this->elf_name,
                                hpair.first));
                auto snippet = lnav::console::snippet::from(
                    source_location(watch_expr_path), sql_al);

                auto um = lnav::console::user_message::error(
                              "SQL expression is invalid")
                              .with_reason(sqlite3_errmsg_to_attr_line(
                                  hexprs->e_db.in()))
                              .with_snippet(snippet)
                              .move();

                errors.emplace_back(um);
                continue;
            }

            hexprs->e_header_exprs[this->elf_name][hpair.first]
                = std::move(che);
        }

        if (!this->elf_converter.c_header.h_exprs.he_exprs.empty()
            && this->elf_converter.c_command.pp_value.empty())
        {
            auto um = lnav::console::user_message::error(
                          "A command is required when a converter is defined")
                          .with_help(
                              "The converter command transforms the file "
                              "into a format that can be consumed by lnav")
                          .with_snippets(this->get_snippets())
                          .move();
            errors.emplace_back(um);
        }
    }

    if (this->lf_file_type == file_type_t::TABULAR) {
        auto vd
            = std::make_shared<value_def>(LOG_EXTRA_FIELDS_STR,
                                          value_kind_t::VALUE_JSON,
                                          logline_value_meta::external_column{},
                                          this);
        vd->vd_description
            = "unknown fields in the file are stored in this JSON column";
        this->elf_value_defs[LOG_EXTRA_FIELDS_STR] = vd;
        this->elf_value_def_order.emplace_back(vd);
    }

    for (auto& vd : this->elf_value_def_order) {
        std::vector<std::string>::iterator act_iter;

        if (!vd->vd_internal
            && log_vtab_impl::RESERVED_COLUMNS.count(
                vd->vd_meta.lvm_name.to_string_fragment()))
        {
            auto um = lnav::console::user_message::error(
                          attr_line_t("value name ")
                              .append_quoted(lnav::roles::symbol(
                                  fmt::format(FMT_STRING("/{}/value/{}"),
                                              this->elf_name,
                                              vd->vd_meta.lvm_name)))
                              .append(" is reserved and cannot be used"))
                          .with_reason(
                              "lnav automatically defines several columns in "
                              "the log virtual table")
                          .with_snippets(this->get_snippets())
                          .with_help("Choose another name")
                          .move();
            errors.emplace_back(um);
        }

        vd->vd_meta.lvm_format = this;
        if (!vd->vd_internal
            && !vd->vd_meta.lvm_column.is<logline_value_meta::table_column>())
        {
            vd->vd_meta.lvm_column
                = logline_value_meta::table_column{this->elf_column_count++};
        }

        if (vd->vd_meta.lvm_kind == value_kind_t::VALUE_UNKNOWN) {
            log_warning("no kind set for %s, assuming text",
                        vd->vd_meta.lvm_name.c_str());
            vd->vd_meta.lvm_kind = value_kind_t::VALUE_TEXT;
        }

        if (this->lf_file_type == file_type_t::TEXT) {
            std::set<std::string> available_captures;

            bool found_in_pattern = false;
            for (const auto& pat : this->elf_patterns) {
                if (pat.second->p_pcre.pp_value == nullptr) {
                    continue;
                }

                auto cap_index = pat.second->p_pcre.pp_value->name_index(
                    vd->vd_meta.lvm_name.get());
                if (cap_index >= 0) {
                    found_in_pattern = true;
                    break;
                }

                for (auto named_cap :
                     pat.second->p_pcre.pp_value->get_named_captures())
                {
                    available_captures.insert(named_cap.get_name().to_string());
                }
            }
            if (!found_in_pattern) {
                auto notes
                    = attr_line_t("the following captures are available:\n  ")
                          .join(available_captures,
                                VC_ROLE.value(role_t::VCR_SYMBOL),
                                ", ")
                          .move();
                errors.emplace_back(
                    lnav::console::user_message::warning(
                        attr_line_t("invalid value ")
                            .append_quoted(lnav::roles::symbol(
                                fmt::format(FMT_STRING("/{}/value/{}"),
                                            this->elf_name,
                                            vd->vd_meta.lvm_name.get()))))
                        .with_reason(
                            attr_line_t("no patterns have a capture named ")
                                .append_quoted(vd->vd_meta.lvm_name.get()))
                        .with_note(notes)
                        .with_snippets(this->get_snippets())
                        .with_help("values are populated from captures in "
                                   "patterns, so at least one pattern must "
                                   "have a capture with this value name"));
            }
        }

        for (act_iter = vd->vd_action_list.begin();
             act_iter != vd->vd_action_list.end();
             ++act_iter)
        {
            if (this->lf_action_defs.find(*act_iter)
                == this->lf_action_defs.end())
            {
#if 0
                errors.push_back("error:" + this->elf_name.to_string() + ":"
                                 + vd->vd_meta.lvm_name.get()
                                 + ": cannot find action -- " + (*act_iter));
#endif
            }
        }

        vd->set_rewrite_src_name();

        for (auto& hd_pair : vd->vd_highlighter_patterns) {
            auto& hd = hd_pair.second;
            auto attrs = vc.to_attrs(hd.hd_base_style, errors);

            if (hd.hd_pattern.pp_value == nullptr) {
                hd.hd_pattern.pp_value
                    = lnav::pcre2pp::code::from_const(".*").to_shared();
            }
            if (hd.hd_pattern.pp_value != nullptr) {
                this->lf_highlighters.emplace_back(hd.hd_pattern.pp_value);
                auto& hl = this->lf_highlighters.back();

                hl.with_field(vd->vd_meta.lvm_name)
                    .with_name(hd_pair.first.to_string())
                    .with_attrs(attrs)
                    .with_nestable(hd.hd_base_style.sc_nestable);
                if (attrs.empty() && hd.hd_capture_styles.empty()) {
                    hl.with_role(role_t::VCR_IDENTIFIER);
                }
                for (const auto& [cap_key, cap_style] : hd.hd_capture_styles) {
                    auto cap_index = hl.h_regex->name_index(cap_key.c_str());
                    if (cap_index < 0) {
                        auto um
                            = lnav::console::user_message::error(
                                  attr_line_t(
                                      "invalid highlight capture named ")
                                      .append_quoted(cap_key)
                                      .append(" in highlight ")
                                      .append_quoted(fmt::format(
                                          FMT_STRING("/{}/value/{}/highlights/"
                                                     "{}/captures"),
                                          this->elf_name,
                                          vd->vd_meta.lvm_name,
                                          hd_pair.first)))
                                  .with_reason(
                                      attr_line_t("pattern does not have a "
                                                  "capture named ")
                                          .append_quoted(cap_key));
                        errors.emplace_back(um);
                        continue;
                    }

                    hl.h_capture_attrs[cap_index - 1]
                        = vc.to_attrs(cap_style, errors);
                }
            }
        }
    }

    if (this->lf_file_type == file_type_t::JSON
        || this->lf_file_type == file_type_t::TABULAR)
    {
        for (const auto& vd : this->elf_value_def_order) {
            this->elf_value_def_frag_map[vd->vd_meta.lvm_name
                                             .to_string_fragment()] = vd.get();
        }
    }

    for (const auto& td_pair : this->lf_tag_defs) {
        const auto& td = td_pair.second;

        if (td->ftd_pattern.pp_value == nullptr
            || td->ftd_pattern.pp_value->get_pattern().empty())
        {
            errors.emplace_back(
                lnav::console::user_message::error(
                    attr_line_t("invalid tag definition ")
                        .append_quoted(lnav::roles::symbol(
                            fmt::format(FMT_STRING("/{}/tags/{}"),
                                        this->elf_name,
                                        td_pair.first))))
                    .with_reason(
                        "tag definitions must have a non-empty pattern")
                    .with_snippets(this->get_snippets()));
        }
    }

    if (this->elf_opid_field.empty()
        && this->lf_opid_description_def->size() > 1)
    {
        errors.emplace_back(
            lnav::console::user_message::error(
                attr_line_t("too many opid descriptions")
                    .append_quoted(lnav::roles::symbol(fmt::format(
                        FMT_STRING("/{}/opid/description"), this->elf_name))))
                .with_reason(attr_line_t("when no ")
                                 .append("opid-field"_symbol)
                                 .append(" is specified, only a single "
                                         "description is supported"))
                .with_snippets(this->get_snippets()));
    }

    for (const auto& opid_desc_pair : *this->lf_opid_description_def) {
        for (const auto& opid_desc : *opid_desc_pair.second.od_descriptors) {
            auto iter = this->elf_value_defs.find(opid_desc.od_field.pp_value);
            if (iter == this->elf_value_defs.end()) {
                errors.emplace_back(
                    lnav::console::user_message::error(
                        attr_line_t("invalid opid description field ")
                            .append_quoted(lnav::roles::symbol(
                                opid_desc.od_field.pp_path.to_string())))
                        .with_reason(
                            attr_line_t("unknown value name ")
                                .append_quoted(opid_desc.od_field.pp_value))
                        .with_snippets(this->get_snippets()));
            } else {
                this->lf_desc_fields.insert(iter->first);
                iter->second->vd_is_desc_field = true;
            }
        }
    }

    // Flag the fields the tabular scan hashes into a synthetic opid, so the
    // per-cell check is a load instead of a lookup.  Only the first
    // description, which is the one scan_tabular() reads.
    if (!this->lf_opid_description_def->empty()) {
        const auto& opid_def = this->lf_opid_description_def->begin()->second;

        for (const auto& opid_desc : *opid_def.od_descriptors) {
            auto iter = this->elf_value_defs.find(opid_desc.od_field.pp_value);

            if (iter != this->elf_value_defs.end()) {
                iter->second->vd_is_opid_desc_field = true;
            }
        }
    }

    for (const auto& subid_desc_pair : *this->lf_subid_description_def) {
        for (const auto& subid_desc : *subid_desc_pair.second.od_descriptors) {
            auto iter = this->elf_value_defs.find(subid_desc.od_field.pp_value);
            if (iter == this->elf_value_defs.end()) {
                errors.emplace_back(
                    lnav::console::user_message::error(
                        attr_line_t("invalid subid description field ")
                            .append_quoted(lnav::roles::symbol(
                                subid_desc.od_field.pp_path.to_string())))
                        .with_reason(
                            attr_line_t("unknown value name ")
                                .append_quoted(subid_desc.od_field.pp_value))
                        .with_snippets(this->get_snippets()));
            } else {
                this->lf_desc_fields.insert(iter->first);
                iter->second->vd_is_desc_field = true;
            }
        }
    }

    if (this->lf_file_type == file_type_t::TEXT && this->elf_samples.empty()) {
        errors.emplace_back(
            lnav::console::user_message::error(
                attr_line_t()
                    .append_quoted(
                        lnav::roles::symbol(this->elf_name.to_string()))
                    .append(" is not a valid log format"))
                .with_reason("log message samples must be included in a format "
                             "definition")
                .with_snippets(this->get_snippets()));
    }

    for (const auto& pat : this->elf_pattern_order) {
        if (this->lf_file_type != file_type_t::TEXT) {
            continue;
        }
        if (pat->p_pcre.pp_value->name_index(this->lf_timestamp_field.get())
            < 0)
        {
            attr_line_t notes;
            bool first_note = true;

            if (pat->p_pcre.pp_value->get_capture_count() > 0) {
                notes.append("the following captures are available:\n  ");
            }
            for (auto named_cap : pat->p_pcre.pp_value->get_named_captures()) {
                if (!first_note) {
                    notes.append(", ");
                }
                notes.append(
                    lnav::roles::symbol(named_cap.get_name().to_string()));
                first_note = false;
            }
            errors.emplace_back(
                lnav::console::user_message::error(
                    attr_line_t("invalid value for property ")
                        .append_quoted(lnav::roles::symbol(
                            fmt::format(FMT_STRING("/{}/timestamp-field"),
                                        this->elf_name))))
                    .with_reason(
                        attr_line_t()
                            .append_quoted(this->lf_timestamp_field)
                            .append(" was not found in the pattern at ")
                            .append(lnav::roles::symbol(pat->p_config_path)))
                    .with_note(notes)
                    .with_snippets(this->get_snippets()));
        }
    }

    if (this->lf_timestamp_anchor_pattern.pp_value
        && this->lf_timestamp_anchor_pattern.pp_value->get_capture_count() != 1)
    {
        errors.emplace_back(
            lnav::console::user_message::error(
                attr_line_t("invalid value for property ")
                    .append_quoted(lnav::roles::symbol(
                        fmt::format(FMT_STRING("/{}/timestamp-anchor/pattern"),
                                    this->elf_name))))
                .with_reason(attr_line_t("timestamp anchor pattern must have a "
                                         "single capture group"))
                .with_snippets(this->get_snippets()));
    }

    for (size_t sample_index = 0; sample_index < this->elf_samples.size();
         sample_index += 1)
    {
        auto& elf_sample = this->elf_samples[sample_index];
        auto sample_lines
            = string_fragment(elf_sample.s_line.pp_value).split_lines();

        if (this->test_line(elf_sample, errors).is<scan_match>()) {
            for (const auto& pat_name : elf_sample.s_matched_regexes) {
                this->elf_patterns[pat_name]->p_matched_samples.emplace(
                    sample_index);
            }
            for (const auto& [pat_name, ts_end] : elf_sample.s_timestamp_ends) {
                this->elf_patterns[pat_name]->p_timestamp_end = ts_end;
            }
        }
    }

    if (!this->elf_samples.empty()) {
        for (const auto& elf_sample : this->elf_samples) {
            if (elf_sample.s_matched_regexes.size() <= 1) {
                continue;
            }

            errors.emplace_back(
                lnav::console::user_message::warning(
                    attr_line_t("invalid log format: ")
                        .append_quoted(
                            lnav::roles::symbol(this->elf_name.to_string())))
                    .with_reason(
                        attr_line_t(
                            "sample is matched by more than one regex: ")
                            .join(elf_sample.s_matched_regexes,
                                  VC_ROLE.value(role_t::VCR_SYMBOL),
                                  ", "))
                    .with_snippet(lnav::console::snippet::from(
                        elf_sample.s_line.pp_location,
                        attr_line_t().append(lnav::roles::quoted_code(
                            elf_sample.s_line.pp_value))))
                    .with_help("log format regexes must match a single type "
                               "of log message"));
        }

        for (const auto& pat : this->elf_pattern_order) {
            if (pat->p_matched_samples.empty()) {
                errors.emplace_back(
                    lnav::console::user_message::warning(
                        attr_line_t("invalid pattern: ")
                            .append_quoted(
                                lnav::roles::symbol(pat->p_config_path)))
                        .with_reason("pattern does not match any samples")
                        .with_snippet(lnav::console::snippet::from(
                            pat->p_pcre.pp_location, ""))
                        .with_help(
                            "every pattern should have at least one sample "
                            "that it matches"));
            }
        }
    }

    size_t value_def_index = 0;
    for (auto& elf_value_def : this->elf_value_def_order) {
        elf_value_def->vd_meta.lvm_values_index
            = std::make_optional(value_def_index++);

        if (elf_value_def->vd_meta.lvm_foreign_key
            || elf_value_def->vd_meta.lvm_identifier)
        {
            continue;
        }

        switch (elf_value_def->vd_meta.lvm_kind) {
            case value_kind_t::VALUE_INTEGER:
            case value_kind_t::VALUE_FLOAT:
                this->elf_numeric_value_defs.push_back(elf_value_def);
                break;
            default:
                break;
        }
    }

    int format_index = 0;
    for (auto iter = this->jlf_line_format.begin();
         iter != this->jlf_line_format.end();
         ++iter, format_index++)
    {
        static const intern_string_t ts
            = intern_string::lookup("__timestamp__");
        static const intern_string_t level_field
            = intern_string::lookup("__level__");
        static const intern_string_t duration_field
            = intern_string::lookup("__duration__");
        auto& jfe = *iter;

        if (startswith(jfe.jfe_value.pp_value.get(), "/")) {
            jfe.jfe_value.pp_value
                = intern_string::lookup(jfe.jfe_value.pp_value.get() + 1);
        }
        if (!jfe.jfe_ts_format.empty()) {
            if (!jfe.jfe_value.pp_value.empty() && jfe.jfe_value.pp_value != ts)
            {
                log_warning(
                    "%s:line-format[%d]:ignoring field '%s' since "
                    "timestamp-format was used",
                    this->elf_name.get(),
                    format_index,
                    jfe.jfe_value.pp_value.get());
            }
            jfe.jfe_value.pp_value = ts;
        }

        switch (jfe.jfe_type) {
            case json_log_field::VARIABLE: {
                auto vd_iter
                    = this->elf_value_defs.find(jfe.jfe_value.pp_value);
                if (jfe.jfe_value.pp_value == ts) {
                    this->elf_value_defs[this->lf_timestamp_field]
                        ->vd_meta.lvm_hidden = true;
                } else if (jfe.jfe_value.pp_value == level_field) {
                    this->elf_value_defs[this->elf_level_field]
                        ->vd_meta.lvm_hidden = true;
                } else if (jfe.jfe_value.pp_value == duration_field) {
                    if (!this->elf_duration_field.empty()) {
                        this->elf_value_defs[this->elf_duration_field]
                            ->vd_meta.lvm_hidden = true;
                    }
                } else if (vd_iter == this->elf_value_defs.end()) {
                    errors.emplace_back(
                        lnav::console::user_message::error(
                            attr_line_t("invalid line format element ")
                                .append_quoted(lnav::roles::symbol(fmt::format(
                                    FMT_STRING("/{}/line-format/{}/field"),
                                    this->elf_name,
                                    format_index))))
                            .with_reason(
                                attr_line_t()
                                    .append_quoted(jfe.jfe_value.pp_value)
                                    .append(" is not a defined value"))
                            .with_snippet(jfe.jfe_value.to_snippet()));
                } else {
                    vd_iter->second->vd_line_format_index = format_index;
                    switch (vd_iter->second->vd_meta.lvm_kind) {
                        case value_kind_t::VALUE_INTEGER:
                        case value_kind_t::VALUE_FLOAT:
                            if (jfe.jfe_align
                                == json_format_element::align_t::NONE)
                            {
                                jfe.jfe_align
                                    = json_format_element::align_t::RIGHT;
                            }
                            break;
                        default:
                            break;
                    }
                }
                break;
            }
            default:
                break;
        }
        jfe.jfe_default_value_line_feeds = std::count(
            jfe.jfe_default_value.begin(), jfe.jfe_default_value.end(), '\n');
        jfe.jfe_prefix_line_feeds
            = std::count(jfe.jfe_prefix.begin(), jfe.jfe_prefix.end(), '\n');
        jfe.jfe_suffix_line_feeds
            = std::count(jfe.jfe_suffix.begin(), jfe.jfe_suffix.end(), '\n');
        this->jlf_line_format_init_count += jfe.jfe_default_value_line_feeds
            + jfe.jfe_prefix_line_feeds + jfe.jfe_suffix_line_feeds;
    }

    for (auto& hd_pair : this->elf_highlighter_patterns) {
        auto& hd = hd_pair.second;
        auto attrs = vc.to_attrs(hd.hd_base_style, errors);
        if (hd.hd_pattern.pp_value != nullptr) {
            this->lf_highlighters.emplace_back(hd.hd_pattern.pp_value);
            auto& hl = this->lf_highlighters.back();

            hl.with_name(hd_pair.first.to_string())
                .with_attrs(attrs)
                .with_nestable(hd.hd_base_style.sc_nestable);
            if (attrs.empty()) {
                hl.with_role(role_t::VCR_IDENTIFIER);
            }
        }
    }

    switch (this->lf_file_type) {
        case file_type_t::JSON:
            this->lf_max_unrecognized_lines = 50;
            break;
        default:
            break;
    }
}

void
external_log_format::register_vtabs(
    log_vtab_manager* vtab_manager,
    std::vector<lnav::console::user_message>& errors)
{
    for (auto& elf_search_table : this->elf_search_tables) {
        if (elf_search_table.second.std_pattern.pp_value == nullptr) {
            continue;
        }

        auto lst = std::make_shared<log_search_table>(
            elf_search_table.second.std_pattern.pp_value,
            elf_search_table.first);
        lst->lst_format = this;
        lst->lst_log_path_glob = elf_search_table.second.std_glob;
        lst->vi_description = elf_search_table.second.std_description;
        if (elf_search_table.second.std_level != LEVEL_UNKNOWN) {
            lst->lst_log_level = elf_search_table.second.std_level;
        }
        auto errmsg = vtab_manager->register_vtab(lst);
        if (!errmsg.empty()) {
#if 0
            errors.push_back("error:" + this->elf_name.to_string() + ":"
                             + search_iter->first.to_string()
                             + ":unable to register table -- " + errmsg);
#endif
        }
    }
}

bool
external_log_format::match_samples(const std::vector<sample_t>& samples) const
{
    for (const auto& sample_iter : samples) {
        for (const auto& pat_iter : this->elf_pattern_order) {
            auto& pat = *pat_iter;

            if (!pat.p_pcre.pp_value) {
                continue;
            }

            if (pat.p_pcre.pp_value
                    ->find_in(sample_iter.s_line.pp_value, PCRE2_NO_UTF_CHECK)
                    .ignore_error())
            {
                return true;
            }
        }
    }

    return false;
}

class external_log_table : public log_format_vtab_impl {
public:
    explicit external_log_table(std::shared_ptr<const log_format> elf)
        : log_format_vtab_impl(elf),
          elt_format(dynamic_cast<const external_log_format*>(elf.get()))
    {
    }

    void get_format_columns(std::vector<vtab_column>& cols) const override
    {
        const auto& elf = this->elt_format;

        cols.resize(elf->elf_column_count);
        for (const auto& vd : elf->elf_value_def_order) {
            auto type_pair = logline_value_to_sqlite_type(vd->vd_meta.lvm_kind);

            if (!vd->vd_meta.lvm_column.is<logline_value_meta::table_column>())
            {
                continue;
            }

            auto col
                = vd->vd_meta.lvm_column.get<logline_value_meta::table_column>()
                      .value;
            require(0 <= col && col < elf->elf_column_count);

            cols[col].vc_name = vd->vd_meta.lvm_name;
            cols[col].vc_type = type_pair.first;
            cols[col].vc_subtype = type_pair.second;
            cols[col].vc_collator = intern_string::lookup(vd->vd_collate);
            /* the value_def outlives the columns built from it */
            cols[col].vc_comment
                = string_fragment::from_str(vd->vd_description);
        }
    }

    void get_foreign_keys(
        std::unordered_set<std::string>& keys_inout) const override
    {
        log_vtab_impl::get_foreign_keys(keys_inout);

        for (const auto& elf_value_def : this->elt_format->elf_value_defs) {
            if (elf_value_def.second->vd_meta.lvm_foreign_key
                || elf_value_def.second->vd_meta.lvm_identifier)
            {
                keys_inout.emplace(elf_value_def.first.to_string());
            }
        }
    }

    bool next(log_cursor& lc, logfile_sub_source& lss) override
    {
        if (lc.is_eof()) {
            return true;
        }

        content_line_t cl(lss.at(lc.lc_curr_line));
        auto* lf = lss.find_file_ptr(cl);
        auto lf_iter = lf->begin() + cl;
        if (lf_iter->is_continued()) {
            return false;
        }

        if (lf->get_format_name() == this->lfvi_format->get_name()) {
            return true;
        }

        return false;
    }

    void extract_format(const log_cursor::extract_context& ec,
                        logfile* lf,
                        uint64_t line_number,
                        string_attrs_t& sa,
                        logline_value_vector& values) override
    {
        auto format = lf->get_format();
        // The extra-column count is worked out from this file's header, so
        // it lives on the file's own copy of the format.  elt_format is the
        // shared one every file of this format is registered against.
        auto* file_elf = dynamic_cast<external_log_format*>(format.get());

        sa.clear();
        format->annotate(lf, line_number, sa, values);
        if (this->elt_format->lf_file_type == log_format::file_type_t::TABULAR
            && file_elf != nullptr && file_elf->tlf_extra_count > 0)
        {
            auto iter = this->elt_format->elf_value_defs.find(
                log_format::LOG_EXTRA_FIELDS_STR);
            require(iter != this->elt_format->elf_value_defs.end());
            yajlpp_gen gen;

            {
                yajlpp_map root(gen);

                for (const auto& lv : values.lvv_values) {
                    if (lv.lv_meta.lvm_struct_name
                        != log_format::LOG_EXTRA_FIELDS_STR)
                    {
                        continue;
                    }

                    root.gen(lv.lv_meta.lvm_name);
                    switch (lv.lv_meta.lvm_kind) {
                        case value_kind_t::VALUE_NULL:
                            root.gen();
                            break;
                        case value_kind_t::VALUE_INTEGER:
                            root.gen(lv.lv_value.i);
                            break;
                        case value_kind_t::VALUE_FLOAT:
                            root.gen(lv.lv_value.d);
                            break;
                        default:
                            root.gen(lv.text_value_fragment());
                            break;
                    }
                }
            }
            auto owned_sf
                = gen.to_string_fragment().to_owned(values.lvv_allocator);
            values.lvv_values.emplace_back(iter->second->vd_meta, owned_sf);
        }
    }

    const external_log_format* elt_format;
    line_range elt_container_body;
};

std::shared_ptr<log_vtab_impl>
external_log_format::get_vtab_impl() const
{
    return std::make_shared<external_log_table>(this->shared_from_this());
}

void
external_log_format::json_scan_scratch::ensure_parser()
{
    if (this->jss_parse_context != nullptr) {
        return;
    }

    static const auto PROBE_SRC = intern_string::lookup("json-probe");

    this->jss_parse_context = std::make_shared<yajlpp_parse_context>(PROBE_SRC);
    this->jss_yajl_handle.reset(
        yajl_alloc(&this->jss_parse_context->ypc_callbacks,
                   nullptr,
                   this->jss_parse_context.get()),
        yajl_handle_deleter());
    yajl_config(this->jss_yajl_handle.get(), yajl_dont_validate_strings, 1);
}

void
external_log_format::adopt_scan_state(format_scan_state& fss)
{
    auto& st = static_cast<external_scan_state&>(fss);

    this->tlf_separator = st.ess_separator;
    this->tlf_header_end = st.ess_header_end;
    this->tlf_extra_count = st.ess_extra_count;
    this->tlf_suspended_state = std::nullopt;

    // The names were interned in the batch's arena, which belongs to the
    // file's indexing pass; re-own them here so they live as long as this
    // format does.
    this->elf_value_def_read_order.clear();
    this->elf_value_def_read_order.reserve(st.ess_value_def_read_order.size());
    for (const auto& [name, vd] : st.ess_value_def_read_order) {
        this->elf_value_def_read_order.emplace_back(
            vd == nullptr ? name.to_owned(this->elf_allocator) : name, vd);
    }
}

std::shared_ptr<log_format>
external_log_format::specialized(scan_batch_context& sbc, int fmt_lock)
{
    auto retval = std::make_shared<external_log_format>(*this);

    sbc.sbc_value_stats.resize(this->elf_value_defs.size());
    retval->lf_specialized = true;
    // Everything below sets up the copy.  The root keeps what build() gave it,
    // which is what it uses when it scans as a candidate during format
    // detection, and is left alone here so that two files settling on the same
    // format do not have to take turns.
    if (this->lf_file_type == file_type_t::JSON) {
        // The parse context and the handle that refers to it come across as
        // shared_ptr copies, so the clone needs its own pair rather than the
        // root's.
        retval->jlf_parse_context
            = std::make_shared<yajlpp_parse_context>(retval->elf_name);
        retval->jlf_yajl_handle.reset(
            yajl_alloc(&retval->jlf_parse_context->ypc_callbacks,
                       nullptr,
                       retval->jlf_parse_context.get()),
            yajl_handle_deleter());
        yajl_config(
            retval->jlf_yajl_handle.get(), yajl_dont_validate_strings, 1);
        retval->jlf_attr_line.al_string.reserve(16 * 1024);
    }

    // Start the clone in step with the value defs as they stand, so that
    // format_changed() only reports a change that happens from here on.
    retval->elf_specialized_value_defs_state = *retval->elf_value_defs_state;

    // ArenaAlloc's copy constructor shares the implementation by refcount, so
    // the copy above left the clone allocating out of the root's arenas.
    // Give it its own; the fragments interned at load time keep pointing into
    // the root's, which outlives every clone in lf_root_formats.
    retval->elf_allocator = ArenaAlloc::Alloc<char>{4096};
    // scan_json() reset()s this one at the top of every line, which frees the
    // whole arena.  Sharing it between clones means two files being scanned
    // at once free each other's blocks.
    retval->lf_desc_allocator = ArenaAlloc::Alloc<char>{2 * 1024};

    return retval;
}

log_format::match_name_result
external_log_format::match_name(const std::string& filename)
{
    if (this->elf_filename_pcre.pp_value == nullptr) {
        return name_matched{};
    }

    if (this->elf_filename_pcre.pp_value->find_in(filename)
            .ignore_error()
            .has_value())
    {
        return name_matched{};
    }

    return name_mismatched{
        this->elf_filename_pcre.pp_value->match_partial(filename),
        this->elf_filename_pcre.pp_value->get_pattern(),
    };
}

auto
external_log_format::value_line_count(scan_batch_context& sbc,
                                      const value_def* vd,
                                      bool top_level,
                                      std::optional<double> val,
                                      const unsigned char* str,
                                      ssize_t len,
                                      yajl_string_props_t* props)
    -> value_line_count_result
{
    value_line_count_result retval;

    if (str != nullptr && props != nullptr && !val) {
        auto frag = string_fragment::from_bytes(str, len);
        while (frag.endswith("\n")) {
            frag.pop_back();
            props->line_feeds -= 1;
        }
        retval.vlcr_has_ansi |= props->has_ansi;
        retval.vlcr_count += props->line_feeds;
    }

    if (vd == nullptr) {
        if (this->jlf_hide_extra || !top_level) {
            retval.vlcr_count = 0;
        }

        return retval;
    }

    // The samples of a metric are kept per metric by metric_table, and stats
    // of every metric's samples together would mean nothing.
    if (vd->vd_meta.lvm_values_index
        && !this->elf_metric.is_sample_field(vd->vd_meta.lvm_name))
    {
        auto& lvs = sbc.sbc_value_stats[vd->vd_meta.lvm_values_index.value()];
        if (len > lvs.lvs_width) {
            lvs.lvs_width = len;
        }
        if (val) {
            lvs.add_value(val.value());
        } else if (vd->vd_meta.lvm_identifier && str != nullptr && len > 0) {
            // Identifier fields parsed as strings (no numeric `val`)
            // contribute to the column's distinct-count estimate
            // instead, mirroring the regex/tabular paths.
            lvs.add_text(string_fragment::from_bytes(str, len));
        }
    }

    if (vd->vd_line_format_index) {
        retval.vlcr_line_format_count += 1;
        retval.vlcr_count -= 1;
        retval.vlcr_line_format_index = vd->vd_line_format_index;
    }
    if (vd->vd_meta.is_hidden()) {
        retval.vlcr_count = 0;
        return retval;
    }

    return retval;
}

log_level_t
external_log_format::convert_level(string_fragment sf,
                                   scan_batch_context* sbc) const
{
    auto retval = LEVEL_INFO;

    if (sf.is_valid()) {
        if (sbc != nullptr) {
            auto ssm_res = sbc->sbc_level_cache.lookup(sf);
            if (ssm_res.has_value()) {
                return static_cast<log_level_t>(ssm_res.value());
            }
        }

        if (this->elf_level_patterns.empty()) {
            retval = string2level(sf.data(), sf.length());
        } else {
            for (const auto& elf_level_pattern : this->elf_level_patterns) {
                if (elf_level_pattern.second.lp_pcre.pp_value
                        ->find_in(sf, PCRE2_NO_UTF_CHECK)
                        .ignore_error()
                        .has_value())
                {
                    retval = elf_level_pattern.first;
                    break;
                }
            }
        }

        if (sbc != nullptr
            && sf.length() <= lnav::small_string_map::MAX_KEY_SIZE)
        {
            sbc->sbc_level_cache.insert(sf, retval);
        }
    }

    return retval;
}

logline_value_meta
external_log_format::get_value_meta(intern_string_t field_name,
                                    value_kind_t kind) const
{
    const auto iter = this->elf_value_defs.find(field_name);
    if (iter == this->elf_value_defs.end()) {
        auto retval
            = logline_value_meta(field_name,
                                 kind,
                                 logline_value_meta::external_column{},
                                 const_cast<external_log_format*>(this));

        retval.lvm_hidden = this->jlf_hide_extra;
        return retval;
    }

    auto lvm = iter->second->vd_meta;

    lvm.lvm_kind = kind;
    return lvm;
}

logline_value_meta
external_log_format::get_value_meta(yajlpp_parse_context* ypc,
                                    const value_def* vd,
                                    value_kind_t kind)
{
    if (vd == nullptr) {
        auto retval = logline_value_meta(
            ypc->get_path(), kind, logline_value_meta::external_column{}, this);

        retval.lvm_hidden = this->jlf_hide_extra;
        return retval;
    }

    auto lvm = vd->vd_meta;

    switch (vd->vd_meta.lvm_kind) {
        case value_kind_t::VALUE_TIMESTAMP:
            break;
        default:
            lvm.lvm_kind = kind;
            break;
    }
    return lvm;
}

void
external_log_format::json_append(const log_format_file_state& lffs,
                                 const json_format_element& jfe,
                                 const value_def* vd,
                                 const string_fragment& sf)
{
    size_t padding = 0;
    if (jfe.jfe_min_width > 0 || jfe.jfe_auto_width) {
        const auto sf_width = static_cast<int64_t>(sf.column_width());

        if (sf_width < jfe.jfe_min_width) {
            padding = jfe.jfe_min_width - sf_width;
        } else if (jfe.jfe_auto_width && vd != nullptr) {
            const auto stats_index = vd->vd_meta.lvm_values_index.value();

            // The stats are empty while a file is being indexed, since they
            // are only merged in at the end of a pass, but lines can be
            // rendered for the filters before then.
            if (stats_index < lffs.lffs_value_stats.size()) {
                const auto auto_width
                    = lffs.lffs_value_stats[stats_index].lvs_width;

                if (sf_width < auto_width) {
                    padding = auto_width - sf_width;
                }
            }
        }
    }

    const auto align_right
        = jfe.jfe_align == json_format_element::align_t::RIGHT;
    if (align_right && padding > 0) {
        this->json_append_to_cache(padding);
    }
    this->json_append_to_cache(sf.data(), sf.length());
    if (!align_right && padding > 0) {
        this->json_append_to_cache(padding);
    }
}

intern_string_t
external_log_format::get_pattern_name(const pattern_locks& pl,
                                      uint64_t line_number) const
{
    if (this->lf_file_type != file_type_t::TEXT) {
        static auto structured = intern_string::lookup("structured");

        return structured;
    }
    auto pat_index = pl.pattern_index_for_line(line_number);
    return this->elf_pattern_order[pat_index]->p_name;
}

bool
log_format::has_level_for_line(const pattern_locks& pl,
                               uint64_t line_number) const
{
    if (this->lf_has_level) {
        return true;
    }
    auto pat_index = pl.pattern_index_for_line(line_number);
    if (pat_index < 0) {
        return false;
    }
    return this->pattern_has_level(pat_index);
}

bool
external_log_format::pattern_has_level(int pat_index) const
{
    if (this->lf_has_level || this->lf_file_type != file_type_t::TEXT) {
        return this->lf_has_level;
    }
    return this->elf_pattern_order[pat_index]->p_level_field_index != -1;
}

std::string
log_format::get_pattern_path(const pattern_locks& pl,
                             uint64_t line_number) const
{
    auto pat_index = pl.pattern_index_for_line(line_number);
    return fmt::format(FMT_STRING("builtin ({})"), pat_index);
}

intern_string_t
log_format::get_pattern_name(const pattern_locks& pl,
                             uint64_t line_number) const
{
    char pat_str[128];

    auto pat_index = pl.pattern_index_for_line(line_number);
    auto to_n_res = fmt::format_to_n(
        pat_str, sizeof(pat_str) - 1, FMT_STRING("builtin ({})"), pat_index);
    pat_str[to_n_res.size] = '\0';
    return intern_string::lookup(pat_str);
}

std::shared_ptr<log_format>
log_format::find_root_format(const char* name)
{
    auto& fmts = get_root_formats();
    for (auto& lf : fmts) {
        if (lf->get_name() == name) {
            return lf;
        }
    }
    return nullptr;
}

exttm
log_format::tm_for_display(logfile::iterator ll,
                           string_fragment sf,
                           date_time_scanner& dts)
{
    auto adjusted_time = ll->get_timeval();
    exttm retval;

    retval.et_nsec = std::chrono::duration_cast<std::chrono::nanoseconds>(
                         std::chrono::microseconds{adjusted_time.tv_usec})
                         .count();
    if (this->lf_timestamp_flags & ETF_NANOS_SET) {
        timeval actual_tv;
        exttm tm;
        if (dts.scan(sf.data(),
                     sf.length(),
                     this->get_timestamp_formats(),
                     &tm,
                     actual_tv,
                     false))
        {
            adjusted_time.tv_usec = actual_tv.tv_usec;
            retval.et_nsec = tm.et_nsec;
        }
    }
    gmtime_r(&adjusted_time.tv_sec, &retval.et_tm);
    retval.et_flags = this->lf_timestamp_flags;
    if (this->lf_timestamp_flags & ETF_ZONE_SET && dts.dts_zoned_to_local) {
        retval.et_flags &= ~ETF_Z_IS_UTC;
    }
    retval.et_gmtoff = dts.dts_local_offset_cache;

    return retval;
}

pattern_for_lines::pattern_for_lines(uint32_t pfl_line, uint32_t pfl_pat_index)
    : pfl_line(pfl_line), pfl_pat_index(pfl_pat_index)
{
}

void
logline_value_stats::merge(const logline_value_stats& other)
{
    if (other.lvs_width > this->lvs_width) {
        this->lvs_width = other.lvs_width;
    }

    // Distinct-count merge runs before the lvs_count == 0 short-circuit
    // because a text-only column has count == 0 but may still carry an
    // HLL whose registers we need to fold in.
    this->lvs_text_count += other.lvs_text_count;
    if (other.lvs_distinct) {
        if (this->lvs_distinct) {
            this->lvs_distinct->merge(other.lvs_distinct.value());
        } else {
            this->lvs_distinct = other.lvs_distinct;
        }
    }

    if (other.lvs_count == 0) {
        return;
    }

    require(other.lvs_min_value <= other.lvs_max_value);

    if (other.lvs_min_value < this->lvs_min_value) {
        this->lvs_min_value = other.lvs_min_value;
    }
    if (other.lvs_max_value > this->lvs_max_value) {
        this->lvs_max_value = other.lvs_max_value;
    }
    this->lvs_count += other.lvs_count;
    this->lvs_total += other.lvs_total;
    if (other.lvs_tdigest && this->lvs_keep_digest) {
        if (!this->lvs_tdigest) {
            this->lvs_tdigest.emplace(TDIGEST_SIZE);
        }
        this->lvs_tdigest->insert(other.lvs_tdigest.value());
    }
    ensure(this->lvs_count >= 0);
    ensure(this->lvs_min_value <= this->lvs_max_value);
}

void
logline_value_stats::add_value(double value)
{
    if (value < this->lvs_min_value) {
        this->lvs_min_value = value;
    }
    if (value > this->lvs_max_value) {
        this->lvs_max_value = value;
    }
    this->lvs_count += 1;
    this->lvs_total += value;
    if (!this->lvs_keep_digest) {
        return;
    }
    if (!this->lvs_tdigest) {
        this->lvs_tdigest.emplace(TDIGEST_SIZE);
    }
    this->lvs_tdigest->insert(value);
}

size_t
metric_table::insert_slot(intern_string_t name)
{
    auto [iter, inserted] = this->mt_slots.emplace(name, this->mt_names.size());
    if (inserted) {
        this->mt_names.emplace_back(name);
        auto& si = this->mt_slot_info.emplace_back();
        if (this->mt_prior != nullptr) {
            auto prior_slot = this->mt_prior->slot_for(name);
            if (prior_slot) {
                si.si_last
                    = this->mt_prior->mt_slot_info[prior_slot.value()].si_last;
            }
        }
    }

    return iter->second;
}

std::optional<double>
metric_table::add_sample(intern_string_t name,
                         double value,
                         bool counter,
                         size_t line_index,
                         std::chrono::microseconds time,
                         string_fragment unit_suffix,
                         double unit_divisor)
{
    const auto shown_width = [unit_suffix, unit_divisor](double v) {
        if (unit_divisor != 0.0 && unit_divisor != 1.0) {
            v /= unit_divisor;
        }
        return (int64_t) humanize::format(
                   v, unit_suffix, humanize::alignment::columnar)
            .size();
    };

    this->mt_generation += 1;
    const auto slot_count = this->mt_names.size();
    const auto slot = this->insert_slot(name);
    auto& si = this->mt_slot_info[slot];
    this->mt_last_sample = last_sample{
        line_index,
        slot,
        this->mt_names.size() > slot_count,
        si,
    };
    const auto prev = std::exchange(si.si_last, value);
    if (si.si_times) {
        si.si_times->tr_first = std::min(si.si_times->tr_first, time);
        si.si_times->tr_last = std::max(si.si_times->tr_last, time);
    } else {
        si.si_times = time_range{time, time};
    }

    si.si_counter = si.si_counter || counter;
    if (!counter) {
        si.si_stats.add_value(value);
        const auto width = shown_width(value);
        if (width > si.si_stats.lvs_width) {
            si.si_stats.lvs_width = width;
        }
        return std::nullopt;
    }
    if (!prev) {
        return std::nullopt;
    }

    // A total that went down was reset, e.g. by a restart, so the new value
    // is all that was counted since.
    const auto change = value < prev.value() ? value : value - prev.value();
    si.si_stats.add_value(change);
    const auto change_width = shown_width(change);
    if (change_width > si.si_stats.lvs_width) {
        si.si_stats.lvs_width = change_width;
    }
    return change;
}

void
metric_table::merge(const metric_table& other)
{
    this->mt_generation += 1;
    for (size_t lpc = 0; lpc < other.mt_names.size(); lpc++) {
        const auto& other_si = other.mt_slot_info[lpc];
        auto& si = this->mt_slot_info[this->insert_slot(other.mt_names[lpc])];

        si.si_stats.merge(other_si.si_stats);
        si.si_counter = si.si_counter || other_si.si_counter;
        if (other_si.si_last) {
            si.si_last = other_si.si_last;
        }
        if (other_si.si_times) {
            if (si.si_times) {
                si.si_times->tr_first = std::min(
                    si.si_times->tr_first, other_si.si_times->tr_first);
                si.si_times->tr_last = std::max(si.si_times->tr_last,
                                                other_si.si_times->tr_last);
            } else {
                si.si_times = other_si.si_times;
            }
        }
    }
}

void
metric_table::clear()
{
    this->mt_generation += 1;
    this->mt_names.clear();
    this->mt_slot_info.clear();
    this->mt_slots.clear();
    this->mt_last_sample.reset();
}

void
metric_table::drop_samples_from(size_t line_count)
{
    if (!this->mt_last_sample || this->mt_last_sample->ls_line < line_count) {
        return;
    }

    auto& ls = this->mt_last_sample.value();
    this->mt_generation += 1;
    if (ls.ls_new_slot && ls.ls_slot + 1 == this->mt_names.size()) {
        this->mt_slots.erase(this->mt_names.back());
        this->mt_names.pop_back();
        this->mt_slot_info.pop_back();
    } else {
        this->mt_slot_info[ls.ls_slot] = std::move(ls.ls_before);
    }
    this->mt_last_sample.reset();
}

void
metric_table::retime_sample(size_t line_index, std::chrono::microseconds time)
{
    if (!this->mt_last_sample || this->mt_last_sample->ls_line != line_index) {
        return;
    }

    const auto& ls = this->mt_last_sample.value();
    auto& times = this->mt_slot_info[ls.ls_slot].si_times;
    times = ls.ls_before.si_times;
    if (times) {
        times->tr_first = std::min(times->tr_first, time);
        times->tr_last = std::max(times->tr_last, time);
    } else {
        times = time_range{time, time};
    }
}

void
metric_table::discard_front_lines()
{
    this->mt_generation += 1;
}

std::optional<size_t>
metric_table::slot_for(intern_string_t name) const
{
    auto iter = this->mt_slots.find(name);
    if (iter == this->mt_slots.end()) {
        return std::nullopt;
    }

    return iter->second;
}

const logline_value_stats*
metric_table::stats_for(intern_string_t name) const
{
    auto slot = this->slot_for(name);
    if (!slot) {
        return nullptr;
    }

    return &this->mt_slot_info[slot.value()].si_stats;
}

bool
metric_table::is_counter(intern_string_t name) const
{
    auto slot = this->slot_for(name);

    return slot && this->mt_slot_info[slot.value()].si_counter;
}

void
metric_table::shift_times(std::chrono::microseconds delta)
{
    const auto shift = [delta](slot_info& si) {
        if (si.si_times) {
            si.si_times->tr_first += delta;
            si.si_times->tr_last += delta;
        }
    };

    this->mt_generation += 1;
    for (auto& si : this->mt_slot_info) {
        shift(si);
    }
    if (this->mt_last_sample) {
        shift(this->mt_last_sample->ls_before);
    }
}

std::optional<metric_table::time_range>
metric_table::time_range_for(intern_string_t name) const
{
    auto slot = this->slot_for(name);
    if (!slot) {
        return std::nullopt;
    }

    return this->mt_slot_info[slot.value()].si_times;
}

void
logline_value_stats::add_text(string_fragment sf)
{
    if (!this->lvs_distinct) {
        this->lvs_distinct.emplace(12);
    }
    this->lvs_distinct->add(sf.data(), static_cast<uint32_t>(sf.length()));
    this->lvs_text_count += 1;
}

std::optional<double>
logline_value_stats::distinct_estimate() const
{
    if (!this->lvs_distinct) {
        return std::nullopt;
    }
    return this->lvs_distinct->estimate();
}

void
logline_value_stats::finalize()
{
    if (this->lvs_tdigest) {
        this->lvs_tdigest->merge();
    }
}

std::vector<logline_value_meta>
external_log_format::get_value_metadata() const
{
    std::vector<logline_value_meta> retval;

    for (const auto& vd : this->elf_value_def_order) {
        retval.emplace_back(vd->vd_meta);
    }

    return retval;
}

std::optional<size_t>
external_log_format::stats_index_for_value(const intern_string_t& name) const
{
    const auto iter = this->elf_value_defs.find(name);
    if (iter != this->elf_value_defs.end()
        && iter->second->vd_meta.lvm_values_index)
    {
        return iter->second->vd_meta.lvm_values_index.value();
    }

    return std::nullopt;
}

std::string
external_log_format::get_pattern_regex(const pattern_locks& pl,
                                       uint64_t line_number) const
{
    if (this->lf_file_type != file_type_t::TEXT) {
        return "";
    }
    auto pat_index = pl.pattern_index_for_line(line_number);
    return this->elf_pattern_order[pat_index]->p_pcre.pp_value->get_pattern();
}

const std::vector<logline_value>&
external_log_format::get_metric_values(
    const logline_value_vector& values,
    std::vector<logline_value>& scratch) const
{
    if (!this->elf_metric.is_defined()) {
        return values.lvv_values;
    }

    scratch.clear();
    const logline_value* name_lv = nullptr;
    const logline_value* value_lv = nullptr;
    for (const auto& lv : values.lvv_values) {
        if (lv.lv_meta.lvm_name == this->elf_metric.md_name_field) {
            name_lv = &lv;
        } else if (lv.lv_meta.lvm_name == this->elf_metric.md_value_field) {
            value_lv = &lv;
        }
    }
    // A line without both, or whose value is not a number, is not a sample.
    if (name_lv == nullptr || value_lv == nullptr) {
        return scratch;
    }
    const auto kind = value_lv->lv_meta.lvm_kind;
    if (kind != value_kind_t::VALUE_INTEGER && kind != value_kind_t::VALUE_FLOAT)
    {
        return scratch;
    }
    const auto name_sf = name_lv->text_value_fragment();
    if (name_sf.empty()) {
        return scratch;
    }

    auto& sample = scratch.emplace_back(*value_lv);
    sample.lv_meta.lvm_name = intern_string::lookup(name_sf);
    this->apply_metric_unit(sample.lv_meta);

    return scratch;
}

const logline_value_meta*
external_log_format::get_metric_hidden_source(intern_string_t name) const
{
    if (!this->elf_metric.is_defined()) {
        return nullptr;
    }

    // Every sample is a copy of the value field, see get_metric_values().
    auto vd_iter = this->elf_value_defs.find(this->elf_metric.md_value_field);
    if (vd_iter == this->elf_value_defs.end()) {
        return nullptr;
    }
    return &vd_iter->second->vd_meta;
}

std::optional<logline_value_meta>
external_log_format::get_metric_meta(intern_string_t name) const
{
    if (!this->elf_metric.is_defined()) {
        return log_format::get_metric_meta(name);
    }

    auto vd_iter = this->elf_value_defs.find(this->elf_metric.md_value_field);
    if (vd_iter == this->elf_value_defs.end()) {
        return std::nullopt;
    }
    auto retval = vd_iter->second->vd_meta;
    retval.lvm_name = name;
    this->apply_metric_unit(retval);

    return retval;
}

void
external_log_format::apply_metric_unit(logline_value_meta& meta) const
{
    const auto settings = this->elf_metric.display_settings_for(meta.lvm_name);
    if (!settings.ds_unit_suffix.empty()) {
        meta.lvm_unit_suffix = settings.ds_unit_suffix;
    }
    if (settings.ds_unit_divisor) {
        meta.lvm_unit_divisor = settings.ds_unit_divisor.value();
    }
}

size_t
external_log_format::get_metric_value_count() const
{
    if (this->elf_metric.is_defined()) {
        return 1;
    }

    return log_format::get_metric_value_count();
}

void
external_log_format::update_metric_display()
{
    auto& mds = *this->elf_metric_display_state;
    const auto& config = this->elf_metric.md_display;

    mds.mds_entry_hidden.resize(config.size());
    mds.mds_shown.clear();
    for (size_t lpc = 0; lpc < config.size(); lpc++) {
        if (!config[lpc].is_pattern()
            && !mds.mds_entry_hidden[lpc].value_or(config[lpc].mdd_hidden))
        {
            mds.mds_shown.emplace_back(config[lpc]);
        }
    }
    mds.mds_shown.insert(
        mds.mds_shown.end(), mds.mds_extra.begin(), mds.mds_extra.end());
    mds.mds_generation += 1;
    field_visibility_changed();
}

bool
external_log_format::is_metric_hidden(string_fragment name) const
{
    const auto& mds = *this->elf_metric_display_state;
    const auto& config = this->elf_metric.md_display;
    for (size_t lpc = 0; lpc < config.size(); lpc++) {
        if (!config[lpc].is_pattern() && config[lpc].matches(name)) {
            return lpc < mds.mds_entry_hidden.size()
                ? mds.mds_entry_hidden[lpc].value_or(config[lpc].mdd_hidden)
                : config[lpc].mdd_hidden;
        }
    }
    for (const auto& mdd : mds.mds_hidden) {
        if (mdd.matches(name)) {
            return true;
        }
    }
    // A pattern only hides, so the user's choice for a metric comes first.
    for (const auto& mdd : config) {
        if (mdd.is_pattern() && mdd.mdd_hidden && mdd.matches(name)) {
            return true;
        }
    }
    return false;
}

bool
external_log_format::is_metric_shown(string_fragment name) const
{
    for (const auto& mdd : this->elf_metric_display_state->mds_shown) {
        if (mdd.matches(name)) {
            return true;
        }
    }
    return false;
}

metric_range
external_log_format::get_metric_range(string_fragment name) const
{
    const auto settings = this->elf_metric.display_settings_for(
        intern_string::lookup(name));

    // The bounds are in the unit the values are shown in, and the values
    // they are compared with are not.
    auto divisor = 1.0;
    if (settings.ds_unit_divisor) {
        divisor = settings.ds_unit_divisor.value();
    } else {
        auto vd_iter
            = this->elf_value_defs.find(this->elf_metric.md_value_field);
        if (vd_iter != this->elf_value_defs.end()
            && vd_iter->second->vd_meta.lvm_unit_divisor != 0.0)
        {
            divisor = vd_iter->second->vd_meta.lvm_unit_divisor;
        }
    }
    metric_range retval;
    if (settings.ds_range.mr_min) {
        retval.mr_min = settings.ds_range.mr_min.value() * divisor;
    }
    if (settings.ds_range.mr_max) {
        retval.mr_max = settings.ds_range.mr_max.value() * divisor;
    }
    return retval;
}

std::map<intern_string_t, logline_value_meta>
external_log_format::get_field_states()
{
    std::map<intern_string_t, logline_value_meta> retval;

    for (const auto& vd : this->elf_value_defs) {
        retval.emplace(vd.first, vd.second->vd_meta);
    }

    // The metrics on the line, as fields, so the session saves what the user
    // changed about them the way it does for other fields.
    const auto& mds = *this->elf_metric_display_state;
    auto add_metric = [this, &retval](const std::string& name,
                                      bool hidden,
                                      std::optional<bool> user_hidden) {
        const auto key = intern_string::lookup(name);
        if (retval.count(key) > 0) {
            return;
        }
        auto meta = logline_value_meta(key,
                                       value_kind_t::VALUE_FLOAT,
                                       logline_value_meta::internal_column{},
                                       this);
        meta.lvm_hidden = hidden;
        meta.lvm_user_hidden = user_hidden;
        retval.emplace(key, meta);
    };
    const auto& config = this->elf_metric.md_display;
    for (size_t lpc = 0; lpc < config.size(); lpc++) {
        if (config[lpc].is_pattern()) {
            continue;
        }
        add_metric(config[lpc].get_label(),
                   config[lpc].mdd_hidden,
                   lpc < mds.mds_entry_hidden.size()
                       ? mds.mds_entry_hidden[lpc]
                       : std::nullopt);
    }
    for (const auto& mdd : mds.mds_extra) {
        add_metric(mdd.mdd_name, true, false);
    }
    for (const auto& mdd : mds.mds_hidden) {
        add_metric(mdd.mdd_name, false, true);
    }

    return retval;
}

void
external_log_format::reset_user_field_state()
{
    for (const auto& vd : this->elf_value_defs) {
        this->hide_field(vd.first, false);
    }

    auto& mds = *this->elf_metric_display_state;
    mds.mds_entry_hidden.clear();
    mds.mds_extra.clear();
    mds.mds_hidden.clear();
    this->update_metric_display();
}

bool
external_log_format::apply_hide_field(const intern_string_t field_name,
                                      bool val)
{
    const auto vd_iter = this->elf_value_defs.find(field_name);
    if (vd_iter == this->elf_value_defs.end() && this->elf_metric.is_defined())
    {
        // For a format whose metrics are named in the data, the name is that
        // of a metric on the line.
        auto& mds = *this->elf_metric_display_state;
        const auto name = field_name.to_string();
        auto found = false;

        const auto& config = this->elf_metric.md_display;
        mds.mds_entry_hidden.resize(config.size());
        // The name can be an entry's label, or the name of a metric it
        // matches, which is what the overlay passes.
        const auto name_sf = string_fragment::from_str(name);
        auto same = [&name, &name_sf](const metric_display_def& mdd) {
            return mdd.mdd_name == name || mdd.matches(name_sf);
        };
        // A pattern isn't a column, so the user's choice for one of the
        // metrics it matches is kept for that metric alone.
        for (size_t lpc = 0; lpc < config.size(); lpc++) {
            if (config[lpc].is_pattern()) {
                continue;
            }
            if (config[lpc].get_label() == name || same(config[lpc])) {
                mds.mds_entry_hidden[lpc] = val;
                found = true;
            }
        }
        if (!found) {
            auto extra_iter
                = std::find_if(mds.mds_extra.begin(), mds.mds_extra.end(), same);
            auto hidden_iter = std::find_if(
                mds.mds_hidden.begin(), mds.mds_hidden.end(), same);
            if (val) {
                if (extra_iter != mds.mds_extra.end()) {
                    mds.mds_extra.erase(extra_iter);
                } else if (hidden_iter == mds.mds_hidden.end()) {
                    mds.mds_hidden.emplace_back(metric_display_def{name, {}});
                }
            } else if (hidden_iter != mds.mds_hidden.end()) {
                mds.mds_hidden.erase(hidden_iter);
            } else if (extra_iter == mds.mds_extra.end()) {
                mds.mds_extra.emplace_back(metric_display_def{name, {}});
            }
        }
        this->update_metric_display();
        return true;
    }
    if (vd_iter == this->elf_value_defs.end()) {
        log_warning("field to hide not found: %s.%s",
                    this->elf_name.c_str(),
                    field_name.c_str());
        return false;
    }

    vd_iter->second->vd_meta.lvm_user_hidden = val;
    if (!this->jlf_line_format.empty()) {
        bool found = false;

        if (!field_name.to_string_fragment().find('#')) {
            for (const auto& jfe : this->jlf_line_format) {
                if (jfe.jfe_value.pp_value == field_name) {
                    log_debug(
                        "hide-field not triggering rebuild since it is in "
                        "line-format: %s.%s",
                        this->elf_name.c_str(),
                        field_name.c_str());
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            log_info("format field %s.%s changed, rebuilding",
                     this->elf_name.get(),
                     field_name.get());
            this->elf_value_defs_state->vds_generation += 1;
        }
    }
    return true;
}

bool
external_log_format::format_changed()
{
    if (this->elf_specialized_value_defs_state.vds_generation
        != this->elf_value_defs_state->vds_generation)
    {
        this->elf_specialized_value_defs_state = *this->elf_value_defs_state;
        this->jlf_cached_offset = -1;
        return true;
    }

    return false;
}

bool
format_tag_def::path_restriction::matches(const char* fn) const
{
    return fnmatch(this->p_glob.c_str(), fn, 0) == 0;
}

bool
format_partition_def::path_restriction::matches(const char* fn) const
{
    return fnmatch(this->p_glob.c_str(), fn, 0) == 0;
}

std::optional<pattern_for_lines>
pattern_locks::get_pattern_for_line(uint64_t line_number) const
{
    if (this->pl_lines.empty()) {
        return std::nullopt;
    }

    auto iter
        = std::lower_bound(this->pl_lines.cbegin(),
                           this->pl_lines.cend(),
                           line_number,
                           [](const pattern_for_lines& pfl, uint32_t line) {
                               return pfl.pfl_line < line;
                           });

    if (iter == this->pl_lines.end() || iter->pfl_line != line_number) {
        --iter;
    }

    return *iter;
}

int
pattern_locks::pattern_index_for_line(uint64_t line_number) const
{
    auto pat_opt = this->get_pattern_for_line(line_number);
    if (pat_opt.has_value()) {
        return pat_opt.value().pfl_pat_index;
    }

    return -1;
}

/* XXX */
#include "log_format_impls.cc"
