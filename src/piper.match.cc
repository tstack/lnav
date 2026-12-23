/**
 * Copyright (c) 2024, Timothy Stack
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

#include "piper.match.hh"

#include "base/ansi_scrubber.hh"
#include "base/injector.hh"
#include "base/is_utf8.hh"
#include "base/snippet_highlighters.hh"
#include "log_format_ext.hh"
#include "piper.looper.cfg.hh"
#include "readline_highlighters.hh"
#include "yajlpp/json_ptr.hh"

using namespace lnav::roles::literals;

namespace lnav::piper {

/**
 * Find a user-provided text format that matches the whole line, including any
 * prefix that a demuxer would strip off, and the name of the file.
 */
static std::optional<intern_string_t>
find_custom_format_for(const std::string& filename,
                       const string_fragment& line)
{
    auto line_str = line.rtrim("\r\n").to_string();
    // The formats are matched against lines without escape sequences.
    if (is_utf8(string_fragment::from_str(line_str)).is_valid()) {
        line_str.resize(erase_ansi_escapes(line_str));
    }

    for (const auto& format : log_format::get_root_formats()) {
        auto* elf = dynamic_cast<external_log_format*>(format.get());

        // Testing a JSON format changes the parser state in the shared format
        // object, which is not safe to do from a background thread.
        if (elf == nullptr || elf->elf_builtin_format
            || elf->lf_file_type != log_format::file_type_t::TEXT)
        {
            continue;
        }

        log_format::sample_t sample;
        sample.s_line.pp_value = line_str;
        sample.s_filename = filename;
        std::vector<lnav::console::user_message> msgs;
        if (elf->test_line(sample, msgs).is<log_format::scan_match>()
            && !sample.s_clean_regexes.empty())
        {
            return elf->get_name();
        }
    }

    return std::nullopt;
}

multiplex_matcher::match_result
multiplex_matcher::match(const string_fragment& line)
{
    const auto& cfg = injector::get<const config&>();

    if (line.startswith("{") && line.endswith("}\n")) {
        auto parse_res = json_walk_collector::parse_fully(line);

        if (parse_res.isErr()) {
            log_error("unable to parse JSON-line: %s",
                      parse_res.unwrapErr().c_str());
            return not_found{};
        }

        log_info("trying JSON demux");
        auto jwc = parse_res.unwrap();
        for (const auto& demux_pair : cfg.c_demux_json_definitions) {
            log_info(" JSON demuxer: %s", demux_pair.first.c_str());
            const auto& djd = demux_pair.second;
            std::optional<bool> found_timestamp;
            auto found_mux_id = false;
            auto found_body = false;

            for (const auto& triple : jwc.jwc_values) {
                auto ptr = string_fragment::from_str(triple.first).substr(1);

                if (!djd.djd_timestamp.empty() && ptr == djd.djd_timestamp) {
                    found_timestamp = true;
                } else if (ptr == djd.djd_mux_id) {
                    found_mux_id = true;
                } else if (ptr == djd.djd_body) {
                    found_body = true;
                }
            }

            if ((!found_timestamp || found_timestamp.value()) && found_mux_id
                && found_body)
            {
                log_info("  matched!");
                return found_json{demux_pair.first};
            }
        }
    }

    auto md = lnav::pcre2pp::match_data::unitialized();

    for (const auto& demux_pair : cfg.c_demux_definitions) {
        const auto& df = demux_pair.second;

        if (!df.dd_valid) {
            continue;
        }

        if (!this->mm_partial_match_ids.empty()
            && this->mm_partial_match_ids.count(demux_pair.first) == 0)
        {
            continue;
        }

        log_info("attempting to demux using: %s", demux_pair.first.c_str());
        {
            md = df.dd_pattern.pp_value->create_match_data();
            if (df.dd_pattern.pp_value->capture_from(line)
                    .into(md)
                    .matches()
                    .ignore_error())
            {
                log_info("  demuxer pattern matched");
                if (!md[df.dd_muxid_capture_index].has_value()) {
                    log_info("    however, mux_id was not captured");

                    const auto match_um = lnav::console::user_message::warning(
                        attr_line_t("demuxer ")
                            .append_quoted(demux_pair.first)
                            .append(" matched, however the ")
                            .append("mux_id"_symbol)
                            .append(" was not captured"));
                    this->mm_details.emplace_back(match_um);
                    continue;
                }
                if (!md[df.dd_body_capture_index].has_value()) {
                    log_info("    however, body was not captured");
                    const auto match_um = lnav::console::user_message::warning(
                        attr_line_t("demuxer ")
                            .append_quoted(demux_pair.first)
                            .append(" matched, however the ")
                            .append("body"_symbol)
                            .append(" was not captured"));
                    this->mm_details.emplace_back(match_um);
                    continue;
                }
                log_info("  and required captures were found, using demuxer");

                if (df.dd_enabled) {
                    const auto custom_format
                        = find_custom_format_for(this->mm_filename, line);
                    if (custom_format) {
                        log_info("  line matches custom format %s, not demuxing",
                                 custom_format->c_str());
                        this->mm_details.emplace_back(
                            lnav::console::user_message::info(
                                attr_line_t("demuxer ")
                                    .append_quoted(demux_pair.first)
                                    .append(" matched line ")
                                    .append(lnav::roles::number(
                                        fmt::to_string(this->mm_line_count)))
                                    .append(", however, the line also matches "
                                            "the custom log format ")
                                    .append_quoted(lnav::roles::symbol(
                                        custom_format->to_string()))));
                        return not_found{};
                    }

                    auto match_um = lnav::console::user_message::ok(
                        attr_line_t("demuxer ")
                            .append_quoted(demux_pair.first)
                            .append(" matched line ")
                            .append(lnav::roles::number(
                                fmt::to_string(this->mm_line_count))));
                    this->mm_details.emplace_back(match_um);
                    return found_regex{demux_pair.first};
                }
                auto config_al
                    = attr_line_t()
                          .append(fmt::format(
                              FMT_STRING(":config /log/demux/{}/enabled "
                                         "true"),
                              demux_pair.first))
                          .move();
                readline_lnav_highlighter(config_al, -1);
                auto match_um
                    = lnav::console::user_message::info(
                          attr_line_t("demuxer ")
                              .append_quoted(demux_pair.first)
                              .append(" matched line ")
                              .append(lnav::roles::number(
                                  fmt::to_string(this->mm_line_count)))
                              .append(", however, it is disabled"))
                          .with_help(
                              attr_line_t("Use ")
                                  .append_quoted(
                                      lnav::roles::quoted_code(config_al))
                                  .append(" to enable this demuxer"))
                          .move();
                this->mm_details.emplace_back(match_um);
            }

            auto partial_size = df.dd_pattern.pp_value->match_partial(
                line.sub_range(0, 1024));
            auto regex_al = attr_line_t(df.dd_pattern.pp_value->get_pattern());
            lnav::snippets::regex_highlighter(
                regex_al, -1, line_range{0, (int) regex_al.length()});
            auto in_line = line.sub_range(0, 1024).rtrim("\n").to_string();
            auto esc_res = fmt::detail::find_escape(
                in_line.data(), in_line.data() + in_line.size());
            if (esc_res.end != nullptr) {
                in_line = fmt::format(FMT_STRING("{:?}"), in_line);
            }
            auto note = attr_line_t("pattern: ")
                            .append(regex_al)
                            .append("\n  ")
                            .append(lnav::roles::quoted_code(in_line))
                            .append("\n")
                            .append(partial_size + 2, ' ')
                            .append("^ matched up to here")
                            .move();
            auto match_um = lnav::console::user_message::info(
                                attr_line_t("demuxer ")
                                    .append_quoted(demux_pair.first)
                                    .append(" did not match line ")
                                    .append(lnav::roles::number(
                                        fmt::to_string(this->mm_line_count))))
                                .with_note(note)
                                .move();
            this->mm_details.emplace_back(match_um);
        }
        if (df.dd_control_pattern.pp_value) {
            md = df.dd_control_pattern.pp_value->create_match_data();
            if (df.dd_control_pattern.pp_value->capture_from(line)
                    .into(md)
                    .matches()
                    .ignore_error())
            {
                log_info("  demuxer control pattern matched");
                this->mm_partial_match_ids.emplace(demux_pair.first);
            }
        }
    }

    this->mm_line_count += 1;
    if (this->mm_partial_match_ids.empty()) {
        return not_found{};
    }

    return partial{};
}

}  // namespace lnav::piper
