/**
 * Copyright (c) 2014, Timothy Stack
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
 * @file intern_string.hh
 */

#ifndef intern_string_hh
#define intern_string_hh

#include <functional>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include <assert.h>
#include <string.h>
#include <sys/types.h>

#include "fmt/format.h"
#include "mapbox/variant.hpp"
#include "result.h"
#include "spookyhash/SpookyV2.h"
#include "strnatcmp.h"

unsigned long hash_str(const char* str, size_t len);

struct string_fragment {
    using iterator = const char*;

    static constexpr string_fragment invalid()
    {
        string_fragment retval;

        retval.invalidate();
        return retval;
    }

    static string_fragment from_string_view(std::string_view str)
    {
        return string_fragment{str.data(), 0, (int) str.size()};
    }

    static string_fragment from_c_str(const char* str)
    {
        return string_fragment{str, 0, str != nullptr ? (int) strlen(str) : 0};
    }

    static string_fragment from_c_str(const unsigned char* str)
    {
        return string_fragment{
            str, 0, str != nullptr ? (int) strlen((char*) str) : 0};
    }

    template<typename T, std::size_t N>
    static constexpr string_fragment from_const(const T (&str)[N])
    {
        return string_fragment{str, 0, (int) N - 1};
    }

    /** A char array holding a string that fills it up to its last byte, a NUL.
     */
    template<std::size_t N>
    static string_fragment from(const char (&buf)[N])
    {
        return string_fragment{buf, 0, (int) N - 1};
    }

    /** Any contiguous string with data() and size(), e.g. rust::String. */
    template<typename S,
             typename = decltype(std::declval<const S&>().data()),
             typename = decltype(std::declval<const S&>().size())>
    static string_fragment from(const S& str)
    {
        return string_fragment{str.data(), 0, (int) str.size()};
    }

    static string_fragment from_str(const std::string& str)
    {
        return string_fragment{str.c_str(), 0, (int) str.size()};
    }

    static string_fragment from_substr(const std::string& str,
                                       size_t offset,
                                       size_t length)
    {
        return string_fragment{
            str.c_str(), (int) offset, (int) (offset + length)};
    }

    static string_fragment from_str_range(const std::string& str,
                                          size_t begin,
                                          size_t end)
    {
        return string_fragment{str.c_str(), (int) begin, (int) end};
    }

    static string_fragment from_bytes(const char* bytes, size_t len)
    {
        return string_fragment{bytes, 0, (int) len};
    }

    static string_fragment from_bytes(const unsigned char* bytes, size_t len)
    {
        return string_fragment{(const char*) bytes, 0, (int) len};
    }

    static string_fragment from_memory_buffer(const fmt::memory_buffer& buf)
    {
        return string_fragment{buf.data(), 0, (int) buf.size()};
    }

    static string_fragment from_byte_range(const char* bytes,
                                           size_t begin,
                                           size_t end)
    {
        return string_fragment{bytes, (int) begin, (int) end};
    }

    constexpr string_fragment() : sf_string(""), sf_begin(0), sf_end(0) {}

    explicit constexpr string_fragment(const char* str,
                                       int begin = 0,
                                       int end = -1)
        : sf_string(str), sf_begin(begin),
          sf_end(end == -1
                     ? static_cast<int>(std::string::traits_type::length(str))
                     : end)
    {
    }

    explicit string_fragment(const unsigned char* str,
                             int begin = 0,
                             int end = -1)
        : sf_string((const char*) str), sf_begin(begin),
          sf_end(end == -1 ? strlen((const char*) str) : end)
    {
    }

    string_fragment(const std::string& str)
        : sf_string(str.c_str()), sf_begin(0), sf_end(str.length())
    {
    }

    constexpr bool is_valid() const
    {
        return this->sf_begin != -1 && this->sf_begin <= this->sf_end;
    }

    constexpr int length() const { return this->sf_end - this->sf_begin; }

    Result<ssize_t, const char*> utf8_length() const;

    size_t column_to_byte_index(size_t col) const;

    /**
     * Get the display column that the given byte is rendered at.  The column
     * is relative to the start of the row that the byte falls on, so an
     * embedded line feed resets it back to zero.
     */
    size_t byte_to_column_index(size_t byte_index) const;

    /**
     * Note that the returned pair is only meaningful when both bytes are on
     * the same row, since a line feed between them restarts the count.
     */
    std::tuple<int, int> byte_to_column_index(size_t byte_start,
                                              size_t byte_end) const
    {
        return {
            this->byte_to_column_index(byte_start),
            this->byte_to_column_index(byte_end),
        };
    }

    size_t column_width() const;

    constexpr const char* data() const
    {
        return &this->sf_string[this->sf_begin];
    }

    const unsigned char* udata() const
    {
        return (const unsigned char*) &this->sf_string[this->sf_begin];
    }

    char* writable_data(int offset = 0)
    {
        return (char*) &this->sf_string[this->sf_begin + offset];
    }

    constexpr char front() const { return this->sf_string[this->sf_begin]; }

    uint32_t front_codepoint() const;

    constexpr char back() const { return this->sf_string[this->sf_end - 1]; }

    constexpr void pop_back()
    {
        if (!this->empty()) {
            this->sf_end -= 1;
        }
    }

    iterator begin() const { return &this->sf_string[this->sf_begin]; }

    iterator end() const { return &this->sf_string[this->sf_end]; }

    constexpr bool empty() const { return !this->is_valid() || length() == 0; }

    Result<ssize_t, const char*> codepoint_to_byte_index(
        ssize_t cp_index) const;

    /**
     * Move a byte index back to the start of the code point that contains it.
     *
     * Unlike the other UTF-8 helpers here, this repairs an index rather than
     * asking a question of the content, so it cannot fail.  An index that
     * lands on a continuation byte walks back to the lead byte; one that is
     * already at a boundary is returned as-is.  Since a sequence is at most
     * four bytes, the walk gives up after three: a longer run of continuation
     * bytes is malformed, and leaving the index where it was lets the caller
     * treat those bytes as the garbage they are instead of sliding an offset
     * an unbounded distance.
     */
    size_t start_of_codepoint(size_t byte_index) const;

    /**
     * This fragment without its last character when that character is
     * incomplete: the one to three leading bytes of a UTF-8 sequence that a
     * cut at a byte count left without its end.  A fragment that ends on a
     * whole character, or on bytes that aren't UTF-8 at all, is returned
     * as-is.
     */
    string_fragment without_partial_codepoint() const;

    string_fragment sub_cell_range(int cell_start, int cell_end) const;

    constexpr const char& operator[](size_t index) const
    {
        return this->sf_string[sf_begin + index];
    }

    bool operator==(const std::string& str) const
    {
        if (this->length() != (int) str.length()) {
            return false;
        }

        return memcmp(
                   &this->sf_string[this->sf_begin], str.c_str(), str.length())
            == 0;
    }

    /**
     * Equal when both are invalid, or both are valid with the same text: an
     * invalid fragment (no value) isn't equal to a valid empty one.
     */
    bool operator==(const string_fragment& sf) const
    {
        // Equal only if both are invalid; and data() of an invalid fragment
        // isn't safe to read.
        if (!this->is_valid() || !sf.is_valid()) {
            return this->is_valid() == sf.is_valid();
        }
        if (this->length() != sf.length()) {
            return false;
        }

        return memcmp(this->data(), sf.data(), sf.length()) == 0;
    }

    bool operator!=(const string_fragment& rhs) const
    {
        return !(*this == rhs);
    }

    bool operator<(const string_fragment& rhs) const
    {
        if (!this->is_valid() || !rhs.is_valid()) {
            return this->is_valid() < rhs.is_valid();
        }

        auto rc = strncmp(
            this->data(), rhs.data(), std::min(this->length(), rhs.length()));
        if (rc < 0 || (rc == 0 && this->length() < rhs.length())) {
            return true;
        }

        return false;
    }

    /**
     * Ordering that ignores case, so names that differ only in case sort
     * together, with case breaking ties so the order is total.
     */
    bool iless(const string_fragment& rhs) const;

    bool iequal(const string_fragment& sf) const
    {
        if (this->length() != sf.length()) {
            return false;
        }

        return strnatcasecmp(
                   this->length(), this->data(), sf.length(), sf.data())
            == 0;
    }

    template<std::size_t N>
    bool operator==(const char (&str)[N]) const
    {
        return (N - 1) == (size_t) this->length()
            && strncmp(this->data(), str, N - 1) == 0;
    }

    bool operator!=(const char* str) const { return !(*this == str); }

    template<typename... Args>
    bool is_one_of(Args... args) const
    {
        return (this->operator==(args) || ...);
    }

    bool startswith(const char* prefix) const
    {
        const auto* iter = this->begin();

        while (*prefix != '\0' && iter < this->end() && *prefix == *iter) {
            prefix += 1;
            iter += 1;
        }

        return *prefix == '\0';
    }

    bool endswith(const char* suffix) const
    {
        int suffix_len = strlen(suffix);

        if (suffix_len > this->length()) {
            return false;
        }

        const auto* curr = this->end() - suffix_len;
        while (*suffix != '\0' && *curr == *suffix) {
            suffix += 1;
            curr += 1;
        }

        return *suffix == '\0';
    }

    constexpr string_fragment substr(int begin) const
    {
        return string_fragment{
            this->sf_string, this->sf_begin + begin, this->sf_end};
    }

    string_fragment sub_range(int begin, int end) const
    {
        if (this->sf_begin + begin > this->sf_end) {
            begin = this->sf_end - this->sf_begin;
        }
        if (this->sf_begin + end > this->sf_end) {
            end = this->sf_end - this->sf_begin;
        }
        return string_fragment{
            this->sf_string, this->sf_begin + begin, this->sf_begin + end};
    }

    constexpr bool contains(const string_fragment& sf) const
    {
        return this->sf_string == sf.sf_string && this->sf_begin <= sf.sf_begin
            && sf.sf_end <= this->sf_end;
    }

    constexpr size_t count(char ch) const
    {
        size_t retval = 0;

        for (int lpc = this->sf_begin; lpc < this->sf_end; lpc++) {
            if (this->sf_string[lpc] == ch) {
                retval += 1;
            }
        }

        return retval;
    }

    std::optional<int> find(char ch) const
    {
        for (int lpc = this->sf_begin; lpc < this->sf_end; lpc++) {
            if (this->sf_string[lpc] == ch) {
                return lpc - this->sf_begin;
            }
        }

        return std::nullopt;
    }

    std::optional<int> rfind(char ch) const;

    std::optional<int> next_word(int start_col) const;
    std::optional<int> prev_word(int start_col) const;
    std::optional<int> curr_word(int start_col) const;

    std::string transform_codepoints(
        const std::function<uint32_t(uint32_t)>& xform) const;

    template<typename P>
    string_fragment find_left_boundary(size_t start,
                                       P&& predicate,
                                       size_t count = 1) const
    {
        assert((int) start <= this->length());

        if (this->empty()) {
            return *this;
        }

        if (start > 0 && start == static_cast<size_t>(this->length())) {
            start -= 1;
        }
        while (true) {
            if (predicate(this->data()[start])) {
                count -= 1;
                if (count == 0) {
                    start += 1;
                    break;
                }
            } else if (start == 0) {
                break;
            }
            start -= 1;
        }

        return string_fragment{
            this->sf_string,
            this->sf_begin + (int) start,
            this->sf_end,
        };
    }

    template<typename P>
    string_fragment find_right_boundary(size_t start,
                                        P&& predicate,
                                        size_t count = 1) const
    {
        while ((int) start < this->length()) {
            if (predicate(this->data()[start])) {
                count -= 1;
                if (count == 0) {
                    break;
                }
            }
            start += 1;
        }

        return string_fragment{
            this->sf_string,
            this->sf_begin,
            this->sf_begin + (int) start,
        };
    }

    template<typename P>
    string_fragment find_boundaries_around(size_t start,
                                           P&& predicate,
                                           size_t count = 1) const
    {
        auto left = this->find_left_boundary(start, predicate, count);

        return left.find_right_boundary(
            start - left.sf_begin, predicate, count);
    }

    std::optional<std::pair<uint32_t, string_fragment>> consume_codepoint()
        const
    {
        auto cp = this->front_codepoint();
        auto index_res = this->codepoint_to_byte_index(1);

        if (index_res.isErr()) {
            return std::nullopt;
        }

        return std::make_pair(cp, this->substr(index_res.unwrap()));
    }

    template<typename P>
    std::optional<string_fragment> consume(P predicate) const
    {
        int consumed = 0;
        while (consumed < this->length()) {
            if (!predicate(this->data()[consumed])) {
                break;
            }

            consumed += 1;
        }

        if (consumed == 0) {
            return std::nullopt;
        }

        return string_fragment{
            this->sf_string,
            this->sf_begin + consumed,
            this->sf_end,
        };
    }

    std::optional<string_fragment> consume_n(int amount) const;

    template<typename P>
    string_fragment skip(P predicate) const
    {
        int offset = 0;
        while (offset < this->length() && predicate(this->data()[offset])) {
            offset += 1;
        }

        return string_fragment{
            this->sf_string,
            this->sf_begin + offset,
            this->sf_end,
        };
    }

    using split_result
        = std::optional<std::pair<string_fragment, string_fragment>>;

    template<typename P>
    split_result split_while(P&& predicate) const
    {
        int consumed = 0;
        while (consumed < this->length()) {
            if (!predicate(this->data()[consumed])) {
                break;
            }

            consumed += 1;
        }

        if (consumed == 0) {
            return std::nullopt;
        }

        return std::make_pair(
            string_fragment{
                this->sf_string,
                this->sf_begin,
                this->sf_begin + consumed,
            },
            string_fragment{
                this->sf_string,
                this->sf_begin + consumed,
                this->sf_end,
            });
    }

    using split_when_result = std::pair<string_fragment, string_fragment>;

    template<typename P>
    split_when_result split_when(P&& predicate) const
    {
        int consumed = 0;
        while (consumed < this->length()) {
            if (predicate(this->data()[consumed])) {
                break;
            }

            consumed += 1;
        }

        return std::make_pair(
            string_fragment{
                this->sf_string,
                this->sf_begin,
                this->sf_begin + consumed,
            },
            string_fragment{
                this->sf_string,
                this->sf_begin + consumed
                    + ((consumed == this->length()) ? 0 : 1),
                this->sf_end,
            });
    }

    template<typename P>
    split_result split_pair(P&& predicate) const
    {
        int consumed = 0;
        while (consumed < this->length()) {
            if (predicate(this->data()[consumed])) {
                break;
            }

            consumed += 1;
        }

        if (consumed == this->length()) {
            return std::nullopt;
        }

        return std::make_pair(
            string_fragment{
                this->sf_string,
                this->sf_begin,
                this->sf_begin + consumed,
            },
            string_fragment{
                this->sf_string,
                this->sf_begin + consumed + 1,
                this->sf_end,
            });
    }

    template<typename P>
    split_result rsplit_pair(P&& predicate) const
    {
        if (this->empty()) {
            return std::nullopt;
        }

        auto curr = this->sf_end - 1;
        while (curr >= this->sf_begin) {
            if (predicate(this->sf_string[curr])) {
                return std::make_pair(
                    string_fragment{
                        this->sf_string,
                        this->sf_begin,
                        curr,
                    },
                    string_fragment{
                        this->sf_string,
                        curr + 1,
                        this->sf_end,
                    });
            }

            curr -= 1;
        }

        return std::nullopt;
    }

    template<typename P>
    split_when_result rsplit_when(P&& predicate) const
    {
        if (this->empty()) {
            return std::make_pair(string_fragment{}, string_fragment{});
        }

        auto curr = this->sf_end - 1;
        while (curr >= this->sf_begin) {
            if (predicate(this->sf_string[curr])) {
                return std::make_pair(
                    string_fragment{
                        this->sf_string,
                        this->sf_begin,
                        curr + 1,
                    },
                    string_fragment{
                        this->sf_string,
                        curr + 1,
                        this->sf_end,
                    });
            }

            curr -= 1;
        }

        return std::make_pair(string_fragment{}, *this);
    }

    using split_n_result = std::pair<string_fragment, string_fragment>;

    split_n_result split_n(int amount) const;

    std::vector<string_fragment> split_lines() const;

    struct tag1 {
        const char t_value;

        constexpr explicit tag1(const char value) : t_value(value) {}

        constexpr bool operator()(char ch) const { return this->t_value == ch; }
    };

    struct quoted_string_body {
        bool qs_in_escape{false};

        bool operator()(char ch)
        {
            if (this->qs_in_escape) {
                this->qs_in_escape = false;
                return true;
            }
            if (ch == '\\') {
                this->qs_in_escape = true;
                return true;
            }
            if (ch == '"') {
                return false;
            }
            return true;
        }
    };

    const char* to_string(char* buf) const
    {
        memcpy(buf, this->data(), this->length());
        buf[this->length()] = '\0';

        return buf;
    }

    std::string to_string() const
    {
        if (!this->is_valid()) {
            return "<invalid>";
        }

        return {this->data(), (size_t) this->length()};
    }

    template<typename OutputIt>
    void to_hex_string(OutputIt out) const
    {
        for (const auto ch : *this) {
            fmt::format_to(out, FMT_STRING("{:02x}"), ch);
        }
    }

    std::string to_unquoted_string() const;

    void clear()
    {
        this->sf_begin = 0;
        this->sf_end = 0;
    }

    constexpr void invalidate()
    {
        this->sf_begin = -1;
        this->sf_end = -1;
    }

    string_fragment trim(const char* tokens) const;
    string_fragment rtrim(const char* tokens) const;
    string_fragment trim() const;

    string_fragment prepend(const char* str, int amount) const
    {
        return string_fragment{
            str,
            this->sf_begin + amount,
            this->sf_end + amount,
        };
    }

    string_fragment erase_before(const char* str, int amount) const
    {
        return string_fragment{
            str,
            this->sf_begin - amount,
            this->sf_end - amount,
        };
    }

    string_fragment erase(const char* str, int amount) const
    {
        return string_fragment{
            str,
            this->sf_begin,
            this->sf_end - amount,
        };
    }

    template<typename A>
    const char* to_c_str(A allocator) const
    {
        auto* retval = allocator.allocate(this->length() + 1);
        memcpy(retval, this->data(), this->length());
        retval[this->length()] = '\0';
        return retval;
    }

    /** Copies nonempty text into the allocator. Invalid fragments stay invalid. */
    template<typename A>
    string_fragment to_owned(A allocator) const
    {
        if (!this->is_valid()) {
            return *this;
        }
        if (this->empty()) {
            return {};
        }
        return string_fragment{
            this->to_c_str(allocator),
            0,
            this->length(),
        };
    }

    std::string_view to_string_view() const
    {
        return std::string_view{
            this->data(),
            static_cast<std::string_view::size_type>(this->length())};
    }

    enum class case_style : uint8_t {
        lower,
        upper,
        camel,
        mixed,
    };

    case_style detect_text_case_style() const;

    std::string to_string_with_case_style(case_style style) const;

    unsigned long hash() const
    {
        return hash_str(this->data(), this->length());
    }

    class cursor_impl {
    public:
        std::optional<uint32_t> lookbehind() const
        {
            return this->ci_lookbehind;
        }

        std::optional<uint32_t> lookahead() const;

        std::optional<uint32_t> next();

    private:
        friend string_fragment;

        explicit cursor_impl(const string_fragment& parent)
            : ci_string(parent.sf_string), ci_end(parent.sf_end),
              ci_next_index(parent.sf_begin)
        {
        }

        const char* ci_string;
        int32_t ci_end;
        int32_t ci_next_index;
        std::optional<uint32_t> ci_lookbehind;
        std::optional<uint32_t> ci_next_lookbehind;
    };

    cursor_impl cursor() const { return cursor_impl(*this); }

    const char* sf_string;
    int32_t sf_begin;
    int32_t sf_end;
};

inline bool
operator==(const std::string& left, const string_fragment& right)
{
    return right == left;
}

inline bool
operator<(const char* left, const string_fragment& right)
{
    int rc = strncmp(left, right.data(), right.length());
    return rc < 0;
}

inline void
operator+=(std::string& left, const string_fragment& right)
{
    left.append(right.data(), right.length());
}

inline bool
operator<(const string_fragment& left, const char* right)
{
    return strncmp(left.data(), right, left.length()) < 0;
}

inline std::ostream&
operator<<(std::ostream& os, const string_fragment& sf)
{
    os.write(sf.data(), sf.length());
    return os;
}

/**
 * A fragment of text that lasts as long as lnav and never changes (an
 * interned string, the statement map's descriptions of statements), so it can
 * be handed to SQLite without a copy (SQLITE_STATIC).  The type is the
 * promise: make one only for text that is never freed or modified.
 */
struct permanent_fragment {
    template<typename T, std::size_t N>
    static constexpr permanent_fragment from_const(const T (&str)[N])
    {
        return permanent_fragment{string_fragment::from_const(str)};
    }

    /** Empty by default, as a literal so its data is never null. */
    string_fragment pf_frag{string_fragment::from_const("")};
};

class string_fragment_producer {
public:
    struct eof {};
    struct error {
        std::string what;
    };
    using next_result = mapbox::util::variant<eof, string_fragment, error>;
    static std::unique_ptr<string_fragment_producer> from(string_fragment sf);

    Result<void, std::string> for_each(
        std::function<Result<void, std::string>(string_fragment)> cb)
    {
        while (true) {
            auto next_res = this->next();
            if (next_res.is<error>()) {
                auto err = next_res.get<error>();

                return Err(err.what);
            }

            if (next_res.is<eof>()) {
                break;
            }

            const auto sf = next_res.get<string_fragment>();
            auto cb_res = cb(sf);

            if (cb_res.isErr()) {
                return Err(cb_res.unwrapErr());
            }
        }

        return Ok();
    }

    virtual ~string_fragment_producer() {}

    virtual size_t estimated_size() const { return 1024; }

    virtual next_result next() = 0;

    std::string to_string();
};

class intern_string {
public:
    /**
     * Find or create the entry for the given string.
     *
     * An empty string is not interned, the null entry is returned for it so
     * that the intern_string_t built from it reports itself as empty.
     */
    static const intern_string* lookup(const char* str, ssize_t len) noexcept;

    static const intern_string* lookup(const string_fragment& sf) noexcept;

    static const intern_string* lookup(const std::string& str) noexcept;

    const char* get() const { return this->is_data; };

    const char* data() const { return this->is_data; };

    size_t size() const { return this->is_len; }

    std::string to_string() const
    {
        return std::string(this->is_data, this->is_len);
    }

    string_fragment to_string_fragment() const
    {
        return string_fragment::from_bytes(this->is_data, this->is_len);
    }

    /** The text, which lasts as long as lnav: interned strings are never freed.
     */
    permanent_fragment to_permanent_fragment() const
    {
        return {this->to_string_fragment()};
    }

    bool startswith(const char* prefix) const;

    struct intern_table;
    static std::shared_ptr<intern_table> get_table_lifetime();

    intern_string(const intern_string&) = delete;
    intern_string& operator=(const intern_string&) = delete;

private:
    friend intern_table;

    /**
     * Allocate one block holding the node and its characters, which are
     * NUL-terminated so get() can be handed to anything wanting a C string.
     *
     * The characters never change and are freed with the node, so there is
     * nothing for a separate string to buy here -- most interned strings run
     * past the small-string limit, and each would otherwise carry a second
     * allocation.
     */
    static intern_string* create(const char* str, size_t len);

    /** Undoes create(); the table owns every node until it is destroyed. */
    static void destroy(intern_string* is);

    explicit intern_string(size_t len)
        : is_next(nullptr), is_len(static_cast<uint32_t>(len))
    {
    }

    intern_string* is_next;
    uint32_t is_len;
    /** Over-allocated by create() to hold is_len characters and a NUL. */
    char is_data[1];
};

using intern_table_lifetime = std::shared_ptr<intern_string::intern_table>;

class intern_string_t {
public:
    using iterator = const char*;

    intern_string_t(const intern_string* is = nullptr) : ist_interned_string(is)
    {
    }

    const intern_string* unwrap() const { return this->ist_interned_string; }

    void clear() { this->ist_interned_string = nullptr; };

    bool empty() const { return this->ist_interned_string == nullptr; }

    const char* get() const
    {
        if (this->empty()) {
            return "";
        }
        return this->ist_interned_string->get();
    }

    const char* c_str() const { return this->get(); }

    const char* data() const { return this->get(); }

    iterator begin() const { return this->get(); }

    iterator end() const { return this->get() + this->size(); }

    size_t size() const
    {
        if (this->ist_interned_string == nullptr) {
            return 0;
        }
        return this->ist_interned_string->size();
    }

    size_t hash() const
    {
        auto ptr = (uintptr_t) this->ist_interned_string;

        return ptr;
    }

    std::string to_string() const
    {
        if (this->ist_interned_string == nullptr) {
            return "";
        }
        return this->ist_interned_string->to_string();
    }

    string_fragment to_string_fragment() const
    {
        if (this->ist_interned_string == nullptr) {
            return string_fragment{"", 0, 0};
        }
        return this->ist_interned_string->to_string_fragment();
    }

    bool operator<(const intern_string_t& rhs) const
    {
        return strcmp(this->get(), rhs.get()) < 0;
    }

    bool operator==(const intern_string_t& rhs) const
    {
        return this->ist_interned_string == rhs.ist_interned_string;
    }

    bool operator!=(const intern_string_t& rhs) const
    {
        return !(*this == rhs);
    }

    bool operator==(const char* rhs) const
    {
        return strcmp(this->get(), rhs) == 0;
    }

    bool operator!=(const char* rhs) const
    {
        return strcmp(this->get(), rhs) != 0;
    }

    static bool case_lt(const intern_string_t& lhs, const intern_string_t& rhs)
    {
        return strnatcasecmp(lhs.size(), lhs.get(), rhs.size(), rhs.get()) < 0;
    }

private:
    const intern_string* ist_interned_string;
};

namespace fmt {
template<>
struct formatter<string_fragment> : formatter<string_view> {
    template<typename FormatContext>
    auto format(const string_fragment& sf, FormatContext& ctx) const
    {
        return formatter<string_view>::format(
            string_view{sf.data(), (size_t) sf.length()}, ctx);
    }
};

template<>
struct formatter<intern_string_t> : formatter<string_view> {
    template<typename FormatContext>
    auto format(const intern_string_t& is, FormatContext& ctx) const
    {
        return formatter<string_view>::format(string_view{is.get(), is.size()},
                                              ctx);
    }
};

template<>
struct formatter<std::error_code> : formatter<string_view> {
    template<typename FormatContext>
    auto format(const std::error_code& ec, FormatContext& ctx) const
    {
        return formatter<string_view>::format(ec.message(), ctx);
    }
};

template<typename I>
struct formatter<std::optional<I>> : formatter<I> {
    template<typename FormatContext>
    auto format(const std::optional<I>& opt, FormatContext& ctx) const
    {
        if (!opt) {
            return formatter<string_view>::format("\u2205", ctx);
        }

        return formatter<I>::format(opt.value(), ctx);
    }
};

}  // namespace fmt

namespace std {
template<>
struct hash<const intern_string_t> {
    std::size_t operator()(const intern_string_t& ist) const noexcept
    {
        return ist.hash();
    }
};
}  // namespace std

inline bool
operator<(const char* left, const intern_string_t& right)
{
    int rc = strncmp(left, right.get(), right.size());
    return rc < 0;
}

inline bool
operator<(const intern_string_t& left, const char* right)
{
    return strncmp(left.get(), right, left.size()) < 0;
}

inline bool
operator==(const intern_string_t& left, const string_fragment& sf)
{
    return ((int) left.size() == sf.length())
        && (memcmp(left.get(), sf.data(), left.size()) == 0);
}

inline bool
operator<(const intern_string_t& left, const string_fragment& sf)
{
    return left.to_string_fragment() < sf;
}

inline bool
operator<(const string_fragment& lhs, const intern_string_t& rhs)
{
    return lhs < rhs.to_string_fragment();
}

inline bool
operator==(const string_fragment& left, const intern_string_t& right)
{
    return (left.length() == (int) right.size())
        && (memcmp(left.data(), right.get(), left.length()) == 0);
}

constexpr string_fragment
operator""_frag(const char* str, std::size_t len)
{
    return string_fragment{str, 0, (int) len};
}

namespace std {
inline string
to_string(const string_fragment& s)
{
    return {s.data(), (size_t) s.length()};
}

inline string
to_string(const intern_string_t& s)
{
    return s.to_string();
}
}  // namespace std

inline string_fragment
to_string_fragment(const string_fragment& s)
{
    return s;
}

inline string_fragment
to_string_fragment(const intern_string_t& s)
{
    return string_fragment(s.get(), 0, s.size());
}

inline string_fragment
to_string_fragment(const std::string& s)
{
    return string_fragment(s.c_str(), 0, s.length());
}

inline string_fragment
to_string_fragment(const std::string_view& sv)
{
    return string_fragment::from_bytes(sv.data(), sv.length());
}

template<typename A>
std::optional<string_fragment>
to_owned(std::optional<string_fragment> sf, A allocator)
{
    if (!sf) {
        return sf;
    }

    return sf->to_owned(allocator);
}

/**
 * A fragment along with its hash(), for a value that is used for more than
 * one table lookup, so it is only hashed once.
 */
class string_key {
public:
    /** The hash used for fragments that are keys: the low 32 bits of hash(). */
    static uint32_t hash_of(const string_fragment& sf)
    {
        return static_cast<uint32_t>(sf.hash());
    }

    static string_key from(const string_fragment& sf)
    {
        if (!sf.is_valid()) {
            return invalid();
        }

        return string_key{sf.data(), (uint32_t) sf.length(), hash_of(sf)};
    }

    static string_key from(const char* data, uint32_t len)
    {
        return string_key{
            data, len, static_cast<uint32_t>(hash_str(data, len))};
    }

    /** A key for no value, distinct from the key for an empty value. */
    static string_key invalid() { return string_key{}; }

    string_key() = default;

    bool is_valid() const { return this->sk_length != INVALID_LENGTH; }

    template<typename Alloc>
    string_key to_owned(Alloc alloc) const
    {
        if (!this->is_valid()) {
            return *this;
        }

        auto* new_data = alloc.allocate(this->sk_length + 1);
        memcpy(new_data, this->sk_data, this->sk_length);
        new_data[this->sk_length] = '\0';
        return string_key{new_data, this->sk_length, this->sk_hash};
    }

    string_fragment to_frag() const
    {
        if (!this->is_valid()) {
            return string_fragment::invalid();
        }
        return string_fragment::from_bytes(this->sk_data, this->sk_length);
    }

    std::string to_string() const
    {
        if (!this->is_valid()) {
            return "";
        }
        return std::string{this->sk_data, this->sk_length};
    }

    uint32_t hash() const { return this->sk_hash; }

    bool operator==(const string_key& rhs) const
    {
        return this->sk_hash == rhs.sk_hash && this->sk_length == rhs.sk_length
            && this->to_frag() == rhs.to_frag();
    }

    bool operator!=(const string_key& rhs) const { return !(*this == rhs); }

    bool operator<(const string_key& rhs) const
    {
        if (!this->is_valid() || !rhs.is_valid()) {
            return this->is_valid() < rhs.is_valid();
        }

        auto rc = memcmp(
            this->sk_data, rhs.sk_data, std::min(this->length(), rhs.length()));
        if (rc < 0 || (rc == 0 && this->length() < rhs.length())) {
            return true;
        }

        return false;
    }

    const char* data() const { return this->sk_data; }

    const unsigned char* udata() const
    {
        return reinterpret_cast<const unsigned char*>(this->sk_data);
    }

    uint32_t length() const { return this->sk_length; }

    bool empty() const { return this->sk_length == 0; }

private:
    static constexpr uint32_t INVALID_LENGTH = UINT32_MAX;

    string_key(const char* data, uint32_t len, uint32_t hash)
        : sk_data(data), sk_length(len), sk_hash(hash)
    {
    }

    const char* sk_data{nullptr};
    uint32_t sk_length{INVALID_LENGTH};
    uint32_t sk_hash{0};
};

static_assert(sizeof(string_key) == 16);

/**
 * Hashes fragments for unordered maps.  Together with frag_equal, a map
 * can also be searched with a string_key, which reuses its hash.
 */
struct frag_hasher {
    using is_transparent = void;

    size_t operator()(const string_fragment& sf) const
    {
        return string_key::hash_of(sf);
    }

    size_t operator()(const string_key& hf) const { return hf.hash(); }
};

struct frag_equal {
    using is_transparent = void;

    bool operator()(const string_fragment& lhs,
                    const string_fragment& rhs) const
    {
        return lhs == rhs;
    }

    bool operator()(const string_key& lhs, const string_key& rhs) const
    {
        return lhs == rhs;
    }

    bool operator()(const string_key& lhs, const string_fragment& rhs) const
    {
        return lhs.to_frag() == rhs;
    }

    bool operator()(const string_fragment& lhs, const string_key& rhs) const
    {
        return lhs == rhs.to_frag();
    }
};

struct intern_hasher {
    size_t operator()(const intern_string_t& is) const
    {
        return hash_str(is.c_str(), is.size());
    }
};

/**
 * Hashes an interned string by its address, which is unique to its text.
 * Faster than intern_hasher, but the order of a map's entries then changes
 * from run to run.
 */
struct intern_ptr_hasher {
    size_t operator()(const intern_string_t& is) const
    {
        return std::hash<const void*>{}(is.unwrap());
    }
};

namespace lnav {
inline std::error_code
from_errno()
{
    return std::error_code{errno, std::generic_category()};
}
}  // namespace lnav

#endif
