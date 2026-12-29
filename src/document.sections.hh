/**
 * Copyright (c) 2022, Timothy Stack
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

#ifndef lnav_attr_line_breadcrumbs_hh
#define lnav_attr_line_breadcrumbs_hh

#include <map>
#include <set>
#include <optional>
#include <string>
#include <memory>
#include <vector>

#include "base/attr_line.hh"
#include "base/file_range.hh"
#include "breadcrumb.hh"
#include "intervaltree/IntervalTree.h"
#include "mapbox/variant.hpp"
#include "text_format.hh"

namespace lnav::document {

using section_key_t = mapbox::util::variant<std::string, size_t>;
using section_interval_t = interval_tree::Interval<file_off_t, section_key_t>;
using sections_tree_t = interval_tree::IntervalTree<file_off_t, section_key_t>;

enum class section_types_t {
    comment,
    multiline_string,
};

using section_type_interval_t
    = interval_tree::Interval<file_off_t, section_types_t>;
using section_types_tree_t
    = interval_tree::IntervalTree<file_off_t, section_types_t>;

struct hier_node {
    hier_node* hn_parent{nullptr};
    file_off_t hn_start{0};
    size_t hn_line_number{0};
    std::multimap<std::string, hier_node*> hn_named_children;
    std::vector<std::unique_ptr<hier_node>> hn_children;

    std::optional<hier_node*> lookup_child(section_key_t key) const;

    std::optional<size_t> child_index(const hier_node* hn) const;

    std::optional<section_key_t> child_key(const hier_node *hn) const;

    struct child_neighbors_result {
        std::optional<const hier_node*> cnr_previous;
        std::optional<const hier_node*> cnr_next;
    };

    std::optional<child_neighbors_result> child_neighbors(
        const hier_node* hn, file_off_t offset) const;

    std::optional<child_neighbors_result> line_neighbors(size_t ln) const;

    std::optional<size_t> find_line_number(const std::string& str) const
    {
        const auto iter = this->hn_named_children.find(str);
        if (iter != this->hn_named_children.end()) {
            return std::make_optional(iter->second->hn_line_number);
        }

        return std::nullopt;
    }

    std::optional<size_t> find_line_number(size_t index) const
    {
        if (index < this->hn_children.size()) {
            return std::make_optional(this->hn_children[index]->hn_line_number);
        }
        return std::nullopt;
    }

    bool is_named_only() const
    {
        return this->hn_children.size() == this->hn_named_children.size();
    }

    static std::optional<const hier_node*> lookup_path(
        const hier_node* root, const std::vector<section_key_t>& path);

    template<typename F>
    static void depth_first(hier_node* root, F func)
    {
        if (root == nullptr) {
            return;
        }

        for (auto& child : root->hn_children) {
            depth_first(child.get(), func);
        }
        func(root);
    }
};

/**
 * Adjusts the offsets of sections in some text for a prefix that is inserted
 * at the start of every line.
 */
class line_prefix_shifter {
public:
    explicit line_prefix_shifter(size_t prefix_len) : lps_prefix_len(prefix_len)
    {
    }

    /**
     * Add the next line of the text.
     *
     * @param length The length of the line without the prefix or the newline.
     */
    void add_line(size_t length);

    /**
     * @return The length of the lines added so far, with their prefixes and
     * newlines.
     */
    file_off_t length() const;

    /**
     * Convert offsets in the text without prefixes to ones with them.
     *
     * @param intervals The intervals to adjust.
     * @param root The root of the nodes to adjust, can be null.
     * @param base The offset of the text in the document it was added to.
     */
    void apply(std::vector<section_interval_t>& intervals,
               hier_node* root,
               file_off_t base) const;

private:
    size_t lps_prefix_len;
    /** The start of each line in the text without prefixes, in order. */
    std::vector<file_off_t> lps_line_starts;
    file_off_t lps_text_length{0};
};

struct metadata {
    sections_tree_t m_sections_tree;
    std::unique_ptr<hier_node> m_sections_root;
    section_types_tree_t m_section_types_tree;
    std::set<size_t> m_indents;
    text_format_t m_text_format{text_format_t::TF_PLAINTEXT};
    std::set<std::string> m_words;

    std::vector<section_key_t> path_for_range(size_t start, size_t stop);

    std::vector<breadcrumb::possibility> possibility_provider(
        const std::vector<section_key_t>& path);
};

/**
 * @return The metadata for the text, with offsets that are into the text
 * itself, see discover_builder::with_text_offsets().
 */
metadata discover_metadata(const attr_line_t& al);

struct discover_builder {
    explicit discover_builder(attr_line_t& al) : db_line(al) {}

    discover_builder& over_range(line_range lr)
    {
        this->db_range = lr;
        return *this;
    }

    discover_builder& with_text_format(text_format_t tf)
    {
        this->db_text_format = tf;
        return *this;
    }

    discover_builder& save_words()
    {
        this->db_save_words = true;
        return *this;
    }

    /**
     * Leave the offsets in the metadata as offsets into the given text.  By
     * default, they are converted to offsets in the original content, from
     * before ANSI escapes were removed, using the SA_ORIGIN_OFFSET attributes.
     */
    discover_builder& with_text_offsets()
    {
        this->db_origin_offsets = false;
        return *this;
    }

    metadata perform();

    attr_line_t& db_line;
    line_range db_range{0, -1};
    text_format_t db_text_format{text_format_t::TF_PLAINTEXT};
    bool db_save_words{false};
    bool db_origin_offsets{true};
};

inline discover_builder
discover(attr_line_t& al)
{
    return discover_builder(al);
}

}  // namespace lnav::document

namespace fmt {
template<>
struct formatter<lnav::document::section_key_t> : formatter<string_view> {
    auto format(const lnav::document::section_key_t& p, format_context& ctx)
        const -> decltype(ctx.out());
};

template<>
struct formatter<std::vector<lnav::document::section_key_t>>
    : formatter<string_view> {
    auto format(const std::vector<lnav::document::section_key_t>& p,
                format_context& ctx) const -> decltype(ctx.out());
};
}  // namespace fmt

#endif
