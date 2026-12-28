/**
 * Copyright (c) 2021, Timothy Stack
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
 * @file log_data_helper.cc
 */

#include <memory>

#include "log_data_helper.hh"

#include "all_logs_vtab.hh"

#include "base/ansi_scrubber.hh"
#include "base/attr_line.builder.hh"
#include "config.h"
#include "lnav_util.hh"
#include "logfile.hh"
#include "pugixml/pugixml.hpp"
#include "scn/scan.h"
#include "sql_util.hh"
#include "xml_util.hh"

#ifdef HAVE_RUST_DEPS
#    include "lnav_rs_ext.cxx.hh"
#endif

void
log_data_helper::clear()
{
    this->ldh_file = nullptr;
    this->ldh_line_values.lvv_sbr.disown();
    this->ldh_parser.reset();
    this->ldh_scanner.reset();
    this->ldh_namer.reset();
    this->ldh_extra_json.clear();
    this->ldh_json_pairs.clear();
    this->ldh_xml_pairs.clear();
    this->ldh_share_manager.invalidate_refs();
    this->ldh_attr_line.clear();
}

bool
log_data_helper::load_line(content_line_t line, bool allow_middle)
{
    auto retval = false;

    this->ldh_source_line = this->ldh_line_index = line;

    this->ldh_file = this->ldh_log_source.find(this->ldh_line_index);
    auto ll = this->ldh_file->begin() + this->ldh_line_index;
    this->ldh_y_offset = 0;
    while (allow_middle && ll->is_continued()) {
        --ll;
        this->ldh_y_offset += 1;
    }
    this->ldh_line = ll;
    if (!ll->is_message()) {
        this->ldh_share_manager.invalidate_refs();
        this->ldh_parser.reset();
        this->ldh_scanner.reset();
        this->ldh_namer.reset();
        this->ldh_extra_json.clear();
        this->ldh_json_pairs.clear();
        this->ldh_xml_pairs.clear();
        this->ldh_attr_line.clear();
        this->ldh_msg_format.clear();
#ifdef HAVE_RUST_DEPS
        this->ldh_src_ref = std::nullopt;
        this->ldh_src_vars.clear();
#endif

        if (ll->is_continued() && ll->has_ansi() && ll->is_valid_utf()) {
            auto read_res = this->ldh_file->read_line(ll);
            if (read_res.isOk()) {
                this->ldh_attr_line.al_string = to_string(read_res.unwrap());
                scrub_ansi_string(this->ldh_attr_line.al_string,
                                  &this->ldh_attr_line.al_attrs);
                retval = true;
            }
        }
    } else {
        auto format = this->ldh_file->get_format();

#ifdef HAVE_RUST_DEPS
        this->ldh_src_ref = std::nullopt;
        this->ldh_src_vars.clear();
#endif
        this->ldh_share_manager.invalidate_refs();
        this->ldh_parser.reset();
        this->ldh_scanner.reset();
        this->ldh_namer.reset();
        this->ldh_attr_line.clear();
        this->ldh_line_values.clear();
        auto& sbr = this->ldh_line_values.lvv_sbr;
        this->ldh_file->read_full_message(ll, sbr);
        auto& sbr_meta = sbr.get_metadata();
        this->ldh_attr_line.al_string = to_string(sbr);
        if (sbr_meta.m_valid_utf && sbr_meta.m_has_ansi) {
            scrub_ansi_string(this->ldh_attr_line.al_string,
                              &this->ldh_attr_line.al_attrs);
            sbr.share(this->ldh_share_manager,
                      this->ldh_attr_line.al_string.data(),
                      this->ldh_attr_line.al_string.size());
        }
        // The user's metadata and the pattern locks are kept under the first line
        // of the message, which is not the given line if it is a continuation.
        format->annotate(this->ldh_file.get(),
                         std::distance(this->ldh_file->begin(), ll),
                         this->ldh_attr_line.al_attrs,
                         this->ldh_line_values);

        this->ldh_extra_json.clear();
        this->ldh_json_pairs.clear();
        this->ldh_xml_pairs.clear();
        for (auto& ldh_line_value : this->ldh_line_values.lvv_values) {
            if (ldh_line_value.lv_meta.lvm_name == format->lf_timestamp_field) {
                continue;
            }
            if (ldh_line_value.lv_meta.lvm_column
                    .is<logline_value_meta::external_column>())
            {
                stack_buf allocator;
                auto* buf = allocator.allocate(
                    ldh_line_value.lv_meta.lvm_name.size() + 2);

                auto* rc = fmt::format_to(
                    buf, FMT_STRING("/{}"), ldh_line_value.lv_meta.lvm_name);
                *rc = '\0';
                auto ns = ldh_line_value.lv_meta.lvm_struct_name;
                if (ns.empty()) {
                    ns = log_format::LOG_RAW_TEXT_STR;
                }
                this->ldh_extra_json[intern_string::lookup(buf, -1)]
                    = std::make_pair(ns, ldh_line_value.to_string());
                continue;
            }

            switch (ldh_line_value.lv_meta.lvm_kind) {
                case value_kind_t::VALUE_JSON: {
                    if (!ldh_line_value.lv_meta.lvm_struct_name.empty()) {
                        continue;
                    }

                    auto parse_res = json_walk_collector::parse_fully(
                        ldh_line_value.text_value_fragment());

                    if (parse_res.isOk()) {
                        this->ldh_json_pairs[ldh_line_value.lv_meta.lvm_name]
                            = parse_res.unwrap();
                    }
                    break;
                }
                case value_kind_t::VALUE_XML: {
                    auto col_name = ldh_line_value.lv_meta.lvm_name;
                    pugi::xml_document doc;

                    auto parse_res
                        = doc.load_buffer(ldh_line_value.text_value(),
                                          ldh_line_value.text_length());

                    if (parse_res) {
                        pugi::xpath_query query("//*");
                        auto node_set = doc.select_nodes(query);

                        for (const auto& xpath_node : node_set) {
                            auto node_path = lnav::pugixml::get_actual_path(
                                xpath_node.node());
                            for (auto& attr : xpath_node.node().attributes()) {
                                auto attr_path
                                    = fmt::format(FMT_STRING("{}/@{}"),
                                                  node_path,
                                                  attr.name());

                                this->ldh_xml_pairs[std::make_pair(
                                    col_name, attr_path)] = attr.value();
                            }

                            if (xpath_node.node().text().empty()) {
                                continue;
                            }

                            auto text_path = fmt::format(
                                FMT_STRING("{}/text()"), node_path);
                            this->ldh_xml_pairs[std::make_pair(col_name,
                                                               text_path)]
                                = trim(xpath_node.node().text().get());
                        }
                    }
                    break;
                }
                default:
                    break;
            }
        }

        retval = true;
    }

    if (retval) {
        for (auto& sa : this->ldh_attr_line.al_attrs) {
            if (sa.sa_type != &VC_HYPERLINK) {
                continue;
            }
            sa.sa_type = &SAT_UNSUPPORTED;
            sa.sa_value = fmt::format(FMT_STRING("hyperlink <{}>"),
                                      sa.sa_value.get<std::string>());
        }
    }

    return retval;
}

void
log_data_helper::parse_body()
{
    if (!this->ldh_line->is_message()) {
        return;
    }

    if (!this->ldh_line_values.lvv_sbr.get_metadata().m_valid_utf) {
        return;
    }

    auto& sbr = this->ldh_line_values.lvv_sbr;
    auto& sa = this->ldh_attr_line.al_attrs;
    auto body = find_string_attr_range(sa, &SA_BODY);
    if (body.lr_start == -1) {
        body.lr_start = this->ldh_line_values.lvv_sbr.length();
        body.lr_end = this->ldh_line_values.lvv_sbr.length();
    }
    auto body_sf = sbr.to_string_fragment(body);
#ifdef HAVE_RUST_DEPS
    auto file_rust_str
        = lnav_rs_ext::to_rust_str(this->ldh_line_values.lvv_src_file_value);
    auto lineno = 0UL;
    auto body_rust_str = lnav_rs_ext::to_rust_str(body_sf);
    if (this->ldh_line_values.lvv_src_line_value) {
        auto scan_res = scn::scan_int<decltype(lineno)>(
            this->ldh_line_values.lvv_src_line_value->to_string_view());
        if (scan_res) {
            lineno = scan_res->value();
        }
    }
    this->ldh_src_ref = std::nullopt;
    this->ldh_src_vars.clear();
    std::unique_ptr<lnav_rs_ext::FindLogResult> find_res;
    if (!body_sf.empty()) {
        using line_stmt = all_logs_vtab::line_stmt;

        const auto text_rust_str
            = lnav_rs_ext::to_rust_str(sbr.to_string_fragment());
        // The map only gives answers for the version of the source that it
        // last checked for, and there's no scan of a table here to do that.
        if (all_logs_vtab::alv_scan_started != nullptr) {
            all_logs_vtab::alv_scan_started();
        }
        // The statement map already matched most messages, so only match the
        // ones it doesn't have an answer for.
        const auto stmt = all_logs_vtab::alv_line_stmt != nullptr
            ? all_logs_vtab::alv_line_stmt(
                  this->ldh_file.get(),
                  std::distance(this->ldh_file->begin(), this->ldh_line))
            : line_stmt{all_logs_vtab::line_stmt_unmapped{}};
        auto needs_match = stmt.is<all_logs_vtab::line_stmt_unmapped>();
        if (stmt.is<all_logs_vtab::line_stmt_mapped>()) {
            const auto& mapped = stmt.get<all_logs_vtab::line_stmt_mapped>();
            // The other kinds mean that no statement was found.
            if (mapped.lsm_kind == all_logs_vtab::schema_kind::statement) {
                find_res = lnav_rs_ext::find_log_statement_by_schema(
                    lnav_rs_ext::to_rust_str(mapped.lsm_schema),
                    text_rust_str,
                    body_rust_str);
                needs_match = find_res == nullptr;
            }
        }
        if (needs_match) {
            find_res = lnav_rs_ext::find_log_statement(
                file_rust_str,
                lineno,
                all_logs_vtab::to_stmt_level(all_logs_vtab::level_hint(
                    *this->ldh_file, this->ldh_line)),
                text_rust_str,
                body_rust_str);
        }
    }
    if (find_res != nullptr) {
        this->ldh_src_ref = lnav::src_ref{
            std::filesystem::path((std::string) find_res->src.file),
            (uint32_t) find_res->src.begin_line,
            (std::string) find_res->src.name,
        };
        for (const auto& [expr, value] : find_res->variables) {
            this->ldh_src_vars.emplace_back((std::string) expr,
                                            (std::string) value);
        }
    } else
#endif
    {
        this->ldh_scanner = std::make_unique<data_scanner>(body_sf);
        this->ldh_parser
            = std::make_unique<data_parser>(this->ldh_scanner.get());
        this->ldh_msg_format.clear();
        this->ldh_parser->dp_msg_format = &this->ldh_msg_format;
        if (body.length() < 128 * 1024) {
            this->ldh_parser->parse();
        }
        this->ldh_namer
            = std::make_unique<column_namer>(column_namer::language::SQL);
        for (const auto& lv : this->ldh_line_values.lvv_values) {
            this->ldh_namer->cn_builtin_names.emplace_back(
                lv.lv_meta.lvm_name.get());
        }
    }
}

int
log_data_helper::get_line_bounds(size_t& line_index_out,
                                 size_t& line_end_index_out) const
{
    int retval = 0;

    line_end_index_out = 0;
    do {
        line_index_out = line_end_index_out;
        const auto* line_end = (const char*) memchr(
            this->ldh_line_values.lvv_sbr.get_data() + line_index_out + 1,
            '\n',
            this->ldh_line_values.lvv_sbr.length() - line_index_out - 1);
        if (line_end != nullptr) {
            line_end_index_out
                = line_end - this->ldh_line_values.lvv_sbr.get_data();
        } else {
            line_end_index_out = std::string::npos;
        }
        retval += 1;
    } while (retval <= this->ldh_y_offset);

    if (line_end_index_out == std::string::npos) {
        line_end_index_out = this->ldh_line_values.lvv_sbr.length();
    }

    return retval;
}

std::string
log_data_helper::format_json_getter(const intern_string_t field, int index)
{
    std::string retval;

    auto qname = sql_quote_ident(field.get());
    retval = lnav::sql::mprintf(
        "jget(%s,%Q)",
        qname.in(),
        this->ldh_json_pairs[field].jwc_values[index].first.c_str());

    return retval;
}
