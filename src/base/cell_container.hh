/**
 * Copyright (c) 2025, Timothy Stack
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

#ifndef lnav_cell_container_hh
#define lnav_cell_container_hh

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include "auto_mem.hh"
#include "intern_string.hh"
#include "lnav_log.hh"

namespace lnav {

namespace cell_type {

constexpr uint8_t CT_NULL = 0;
constexpr uint8_t CT_INTEGER = 1;
constexpr uint8_t CT_FLOAT = 2;
constexpr uint8_t CT_TEXT = 3;

}  // namespace cell_type

struct cell_container;

/**
 * A chunk holds two regions in one buffer.  Cell payloads grow forward
 * from the start and the one-byte tags grow backward from cc_tag_end,
 * so tag i is at cc_tag_end - 1 - i.  Sealing a full chunk moves the
 * tags next to the payloads, which changes only cc_tag_end, so cursors
 * (tag index, payload offset) stay valid.
 */
struct cell_chunk {
    cell_chunk(cell_container* parent,
               std::unique_ptr<unsigned char[]> data,
               size_t capacity);

    size_t available() const
    {
        return this->cc_capacity - this->cc_payload_size - this->cc_tag_count;
    }

    /** The number of bytes holding cells, which is what gets compressed. */
    size_t used() const { return this->cc_payload_size + this->cc_tag_count; }

    /** Appends a tag and returns the space for its payload. */
    unsigned char* alloc(uint8_t tag, size_t payload_size)
    {
        this->cc_data[this->cc_tag_end - 1 - this->cc_tag_count] = tag;
        this->cc_tag_count += 1;

        auto* retval = &this->cc_data[this->cc_payload_size];
        this->cc_payload_size += payload_size;
        return retval;
    }

    uint8_t tag_at(size_t index) const
    {
        return this->cc_data[this->cc_tag_end - 1 - index];
    }

    /** Moves the tags next to the payloads before compression. */
    void seal();

    void reset();

    void load() const;

    /** Drops the uncompressed data, unless the looper still needs it. */
    void evict() const;

    cell_container* cc_parent;
    std::unique_ptr<cell_chunk> cc_next;
    mutable std::unique_ptr<unsigned char[]> cc_data;
    const size_t cc_capacity;
    size_t cc_payload_size{0};
    size_t cc_tag_count{0};
    size_t cc_tag_end;
    std::unique_ptr<const unsigned char[]> cc_compressed;
    size_t cc_compressed_size{0};
    /**
     * Full and handed to the compression looper, whose result hasn't been
     * collected, so cc_data has to stay.  Only touched by the thread that
     * owns the container.
     */
    bool cc_pending{false};
};

struct cell_container {
    cell_container();
    ~cell_container();

    static constexpr uint8_t SHORT_TEXT_LENGTH = 0xff >> 2;

    void push_null_cell();
    void push_int_cell(int64_t i);
    void push_float_cell(double f);
    void push_float_with_units_cell(double actual,
                                    const string_fragment& as_str);
    void push_text_cell(const string_fragment& sf);

    /**
     * The bytes the container holds: the chunks, their uncompressed and
     * compressed data, the compressed data that has not been collected
     * yet, and the spare buffers.
     */
    size_t memory_bytes() const;

    struct cursor {
        const cell_chunk* c_chunk;
        uint32_t c_tag_index;
        uint32_t c_payload_offset;

        cursor(const cell_chunk* chunk, size_t tag_index, size_t payload_offset)
            : c_chunk(chunk), c_tag_index(tag_index),
              c_payload_offset(payload_offset)
        {
        }

        uint8_t tag() const { return this->c_chunk->tag_at(this->c_tag_index); }

        const unsigned char* payload() const
        {
            return &this->c_chunk->cc_data[this->c_payload_offset];
        }

        std::optional<cursor> sync() const;

        /**
         * This cursor, or the first cell of the next chunk with cells if
         * this one is at the end of its chunk.  Unlike sync(), it reads
         * only chunk headers and loads nothing.
         */
        std::optional<cursor> locate() const
        {
            const auto* cc = this->c_chunk;
            if (this->c_tag_index < cc->cc_tag_count) {
                return *this;
            }
            do {
                cc = cc->cc_next.get();
            } while (cc != nullptr && cc->cc_tag_count == 0);
            if (cc == nullptr) {
                return std::nullopt;
            }
            return cursor{cc, size_t{0}, size_t{0}};
        }

        std::optional<cursor> next() const
        {
            const auto* cc = this->c_chunk;
            const auto next_index = this->c_tag_index + size_t{1};
            // Staying in a chunk whose data is being read needs no cache
            // work.  A pending chunk still goes through the cache so that
            // the looper's result doesn't take its data while this cursor
            // is on it.
            if (next_index < cc->cc_tag_count && !cc->cc_pending) {
                return cursor{
                    cc,
                    next_index,
                    this->c_payload_offset
                        + payload_size(this->tag(), this->payload()),
                };
            }
            return this->next_slow();
        }

        /** Move past count cells from a synchronized cursor, or return null at
         * the end. */
        std::optional<cursor> advance(size_t count) const;

        uint8_t get_type() const;
        uint8_t get_sub_value() const;
        size_t get_text_length() const;
        string_fragment get_text() const;
        bool has_float_text() const
        {
            const auto sub = this->get_sub_value();
            return sub > 0 && sub <= FLOAT_EXTENDED_TEXT;
        }
        string_fragment get_float_as_text() const;
        int64_t get_int() const;

        std::optional<cursor> next_slow() const;
        double get_float() const;

        template<typename A>
        string_fragment to_string_fragment(A allocator) const
        {
            switch (this->get_type()) {
                case cell_type::CT_NULL:
                    return string_fragment::from_const("<NULL>");
                case cell_type::CT_INTEGER: {
                    constexpr size_t buf_size = 32;
                    auto* bits = allocator.allocate(buf_size);
                    auto fmt_res = fmt::format_to_n(
                        bits, buf_size, FMT_STRING("{}"), this->get_int());
                    return string_fragment::from_bytes(bits, fmt_res.size);
                }
                case cell_type::CT_FLOAT: {
                    if (this->has_float_text()) {
                        return this->get_float_as_text();
                    }
                    constexpr size_t buf_size = 32;
                    auto* bits = allocator.allocate(buf_size);
                    auto fmt_res = fmt::format_to_n(
                        bits, buf_size, FMT_STRING("{}"), this->get_float());
                    return string_fragment::from_bytes(bits, fmt_res.size);
                }
                case cell_type::CT_TEXT: {
                    return this->get_text();
                }
                default:
                    ensure(false);
            }
        }

    private:
        static constexpr uint8_t VARIABLE_PAYLOAD = 0xff;

        /** Payload sizes by tag, VARIABLE_PAYLOAD where the size is stored. */
        static const std::array<uint8_t, 256>& payload_sizes()
        {
            static constexpr auto SIZES = [] {
                std::array<uint8_t, 256> sizes{};
                for (size_t sub = 0; sub <= SHORT_TEXT_LENGTH; ++sub) {
                    const auto base = sub << 2;
                    sizes[base | cell_type::CT_NULL] = 0;
                    sizes[base | cell_type::CT_INTEGER]
                        = sub >= INTEGER_WIDTH_BASE
                        ? (1U << (sub - INTEGER_WIDTH_BASE))
                        : (sub >= INTEGER_BIASED_BASE);
                    if (sub < FLOAT_EXTENDED_TEXT) {
                        sizes[base | cell_type::CT_FLOAT]
                            = sizeof(double) + sub;
                    } else if (sub == FLOAT_EXTENDED_TEXT) {
                        sizes[base | cell_type::CT_FLOAT] = VARIABLE_PAYLOAD;
                    } else if (sub == FLOAT_NARROW) {
                        sizes[base | cell_type::CT_FLOAT] = sizeof(float);
                    } else {
                        sizes[base | cell_type::CT_FLOAT] = 0;
                    }
                    sizes[base | cell_type::CT_TEXT]
                        = sub == SHORT_TEXT_LENGTH ? VARIABLE_PAYLOAD : sub;
                }
                return sizes;
            }();
            return SIZES;
        }

        static uint8_t fixed_payload_size(uint8_t tag)
        {
            return payload_sizes()[tag];
        }

        static size_t payload_size(uint8_t tag, const unsigned char* payload)
        {
            const auto size = fixed_payload_size(tag);
            if (size != VARIABLE_PAYLOAD) {
                return size;
            }
            if ((tag & 0x03) == cell_type::CT_FLOAT) {
                return sizeof(double) + 1 + payload[sizeof(double)];
            }
            uint32_t len;
            memcpy(&len, payload, sizeof(len));
            return sizeof(len) + size_t{len};
        }

        /**
         * The payload offset after skipping count cells, whose tags start
         * at data[tag_pos] and run toward lower addresses.
         */
        static size_t skip_payloads(const unsigned char* data,
                                    size_t tag_pos,
                                    size_t offset,
                                    size_t count);
    };

    cursor end_cursor() const
    {
        return cursor{
            this->cc_last,
            this->cc_last->cc_tag_count,
            this->cc_last->cc_payload_size,
        };
    }

    /**
     * Starts a row and returns the cursor for its first cell.  The cells
     * pushed until the next begin_row() stay in one chunk: when one does
     * not fit, the row's cells move to the next chunk.  The row-start
     * cursor remains valid through sync() and locate().  Relocation
     * invalidates cursors to later cells in the row.
     */
    cursor begin_row()
    {
        this->cc_row_open = true;
        this->cc_row_tag = this->cc_last->cc_tag_count;
        this->cc_row_payload = this->cc_last->cc_payload_size;
        return this->end_cursor();
    }

    /** Appends a tag and returns the space for its payload. */
    unsigned char* alloc(uint8_t tag, size_t payload_size);

    void load_chunk_into_cache(const cell_chunk* cc);

    void reset();

    std::unique_ptr<cell_chunk> cc_first;
    cell_chunk* cc_last;

    static constexpr size_t CHUNK_CACHE_SIZE = 3;
    std::array<const cell_chunk*, CHUNK_CACHE_SIZE> cc_chunk_cache;

    /**
     * Buffers no chunk is using, kept for new chunks and for chunks that
     * are decompressed.
     */
    std::vector<std::unique_ptr<unsigned char[]>> cc_spare_buffers;

    /**
     * The jobs this container sent to the compression looper and their
     * results.  Shared with the jobs, so a job that runs after the
     * container is gone finds its generation is stale and does nothing.
     */
    struct compress_state;
    std::shared_ptr<compress_state> cc_compress_state;

    std::unique_ptr<unsigned char[]> take_buffer(size_t capacity);

    void give_buffer(std::unique_ptr<unsigned char[]> buf, size_t capacity);

private:
    // Integer sub-values 0 through 57 store a value relative to INLINE_INT_MIN.
    // Sub-values 58 and 59 are followed by an unsigned byte that counts up
    // from INLINE_INT_MAX + 1 and INLINE_INT_MAX + 257, respectively.
    // Sub-values 60 through 63 store log2 of the payload width in bytes.
    static constexpr int64_t INLINE_INT_MIN = -8;
    static constexpr uint8_t INTEGER_BIASED_BASE = 58;
    static constexpr uint8_t INTEGER_WIDTH_BASE = 60;
    static constexpr int64_t INLINE_INT_MAX
        = INLINE_INT_MIN + INTEGER_BIASED_BASE - 1;
    static constexpr int64_t BIASED_INT_MAX
        = INLINE_INT_MAX + (INTEGER_WIDTH_BASE - INTEGER_BIASED_BASE) * 256;

    // Float sub-values 0 through 29 store a double and this many text bytes.
    // At 30, a length byte follows the double. At 31, the payload is a float.
    // Sub-values 32 through 63 store a whole number relative to
    // FLOAT_INLINE_MIN.
    static constexpr uint8_t FLOAT_EXTENDED_TEXT = 30;
    static constexpr uint8_t FLOAT_NARROW = 31;
    static constexpr uint8_t FLOAT_INLINE_BASE = 32;
    static constexpr int FLOAT_INLINE_MIN = -8;
    static constexpr int FLOAT_INLINE_MAX
        = FLOAT_INLINE_MIN + SHORT_TEXT_LENGTH - FLOAT_INLINE_BASE;

    /** Where the open row starts in cc_last, set by begin_row(). */
    bool cc_row_open{false};
    size_t cc_row_tag{0};
    size_t cc_row_payload{0};

    bool in_cache(const cell_chunk* cc) const;

    /**
     * Hands a full chunk to the compression looper, or compresses it here
     * when the looper isn't running.
     */
    void compress_chunk(cell_chunk* cc);

    /** Applies the looper's finished chunks and frees their data. */
    void collect_compressed();

    /**
     * Makes the queued jobs do nothing and waits for the ones reading a
     * chunk.
     */
    void cancel_compression();
};

}  // namespace lnav

#endif
