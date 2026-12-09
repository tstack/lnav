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

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>

#include "cell_container.hh"

#include <zlib.h>

#if defined(__aarch64__)
#    include <arm_neon.h>
#endif

#include "auto_mem.hh"
#include "injector.bind.hh"
#include "isc.hh"

/** Compresses the containers' full chunks off the thread that fills them. */
class compression_looper : public isc::service<compression_looper, 2> {
protected:
    std::optional<std::chrono::milliseconds> compute_timeout(
        mstime_t current_time) const override
    {
        return std::nullopt;
    }
};

struct compression_looper_tag {};

static auto bound_compression
    = injector::bind_multiple<isc::service_base>()
          .add_singleton<compression_looper, compression_looper_tag>();

namespace injector {
template<>
void
force_linking(compression_looper_tag anno)
{
}
}  // namespace injector

namespace lnav {

static constexpr auto DEFAULT_CHUNK_SIZE = size_t{32 * 1024};
static constexpr auto NULL_CELL_SUB = 0x1;
static constexpr auto COMPRESSION_LEVEL = 2;
static constexpr uint8_t INT8_WIDTH_CODE = 0;
static constexpr uint8_t INT16_WIDTH_CODE = 1;
static constexpr uint8_t INT32_WIDTH_CODE = 2;
static constexpr uint8_t INT64_WIDTH_CODE = 3;
/**
 * How many of a container's full chunks can wait for the compression looper
 * before a push waits for it, which bounds the uncompressed data held for a
 * large result.
 */
static constexpr size_t MAX_CHUNKS_IN_FLIGHT = 8;
static constexpr size_t MAX_SPARE_BUFFERS = 4;

namespace {

struct compressed_data {
    std::unique_ptr<const unsigned char[]> cd_data;
    size_t cd_size;
};

/** A deflate stream that's reset for each chunk instead of set up again. */
struct deflater {
    z_stream d_strm{};
    auto_buffer d_buf{auto_buffer::alloc(compressBound(DEFAULT_CHUNK_SIZE))};

    deflater()
    {
        auto rc = deflateInit(&this->d_strm, COMPRESSION_LEVEL);
        require(rc == Z_OK);
    }

    deflater(const deflater&) = delete;
    deflater& operator=(const deflater&) = delete;

    ~deflater() { deflateEnd(&this->d_strm); }

    compressed_data compress(const unsigned char* data, size_t size)
    {
        auto buflen = compressBound(size);
        this->d_buf.expand_to(buflen);
        auto rc = deflateReset(&this->d_strm);
        require(rc == Z_OK);
        this->d_strm.next_in = const_cast<unsigned char*>(data);
        this->d_strm.avail_in = size;
        this->d_strm.next_out = this->d_buf.u_in();
        this->d_strm.avail_out = buflen;
        rc = deflate(&this->d_strm, Z_FINISH);
        require(rc == Z_STREAM_END);
        this->d_buf.resize(this->d_strm.total_out);

        return {this->d_buf.to_unique(), this->d_strm.total_out};
    }
};

compressed_data
compress_data(const unsigned char* data, size_t size)
{
    thread_local deflater DEFLATER;

    return DEFLATER.compress(data, size);
}

}  // namespace

static uint8_t
combine_type_value(uint8_t type, uint8_t subvalue)
{
    return type | subvalue << 2U;
}

struct cell_container::compress_state {
    struct result {
        cell_chunk* r_chunk;
        compressed_data r_data;
    };

    std::mutex cs_mutex;
    std::condition_variable cs_cond;
    /** Bumped by a cancel, so the jobs queued before it do nothing. */
    uint64_t cs_generation{0};
    /** The current generation's jobs that are queued or running. */
    size_t cs_in_flight{0};
    /** The jobs reading a chunk, of any generation. */
    size_t cs_running{0};
    std::vector<result> cs_results;
    /** Set with cs_results, so a check for them needn't take the lock. */
    std::atomic<bool> cs_have_results{false};
};

cell_chunk::cell_chunk(cell_container* parent,
                       std::unique_ptr<unsigned char[]> data,
                       size_t capacity)
    : cc_parent(parent), cc_data(std::move(data)), cc_capacity(capacity),
      cc_tag_end(capacity)
{
}

void
cell_chunk::seal()
{
    const auto tags_start = this->cc_tag_end - this->cc_tag_count;
    if (tags_start != this->cc_payload_size) {
        memmove(&this->cc_data[this->cc_payload_size],
                &this->cc_data[tags_start],
                this->cc_tag_count);
        this->cc_tag_end = this->used();
    }
}

void
cell_chunk::reset()
{
    this->cc_next.reset();
    this->cc_payload_size = 0;
    this->cc_tag_count = 0;
    this->cc_tag_end = this->cc_capacity;
    if (this->cc_data == nullptr) {
        this->cc_data = this->cc_parent->take_buffer(this->cc_capacity);
    }
    this->cc_compressed.reset();
    this->cc_compressed_size = 0;
    this->cc_pending = false;
}

void
cell_chunk::load() const
{
    if (this->cc_data != nullptr) {
        return;
    }

    this->cc_data = this->cc_parent->take_buffer(this->cc_capacity);
    uLongf cap = this->cc_capacity;
    auto rc = uncompress(this->cc_data.get(),
                         &cap,
                         this->cc_compressed.get(),
                         this->cc_compressed_size);
    ensure(rc == Z_OK);
    ensure(cap == this->used());
}

void
cell_chunk::evict() const
{
    if (!this->cc_pending && this->cc_data != nullptr) {
        this->cc_parent->give_buffer(std::move(this->cc_data),
                                     this->cc_capacity);
    }
}

cell_container::cell_container()
    : cc_first(std::make_unique<cell_chunk>(
          this,
          std::make_unique<unsigned char[]>(DEFAULT_CHUNK_SIZE),
          DEFAULT_CHUNK_SIZE)),
      cc_last(cc_first.get()), cc_chunk_cache({})
{
    // log_debug("cell container %p  chunk %p", this, this->cc_last);
}

cell_container::~cell_container()
{
    this->cancel_compression();
}

std::unique_ptr<unsigned char[]>
cell_container::take_buffer(size_t capacity)
{
    if (capacity == DEFAULT_CHUNK_SIZE && !this->cc_spare_buffers.empty()) {
        auto retval = std::move(this->cc_spare_buffers.back());
        this->cc_spare_buffers.pop_back();
        return retval;
    }

    return std::make_unique<unsigned char[]>(capacity);
}

void
cell_container::give_buffer(std::unique_ptr<unsigned char[]> buf,
                            size_t capacity)
{
    if (capacity == DEFAULT_CHUNK_SIZE
        && this->cc_spare_buffers.size() < MAX_SPARE_BUFFERS)
    {
        this->cc_spare_buffers.emplace_back(std::move(buf));
    }
}

size_t
cell_container::memory_bytes() const
{
    auto retval = sizeof(*this)
        + this->cc_spare_buffers.capacity()
            * sizeof(decltype(this->cc_spare_buffers)::value_type)
        + this->cc_spare_buffers.size() * DEFAULT_CHUNK_SIZE;
    for (const auto* cc = this->cc_first.get(); cc != nullptr;
         cc = cc->cc_next.get())
    {
        retval += sizeof(*cc) + cc->cc_compressed_size;
        if (cc->cc_data != nullptr) {
            retval += cc->cc_capacity;
        }
    }
    if (this->cc_compress_state != nullptr) {
        std::lock_guard<std::mutex> lk(this->cc_compress_state->cs_mutex);
        for (const auto& res : this->cc_compress_state->cs_results) {
            retval += res.r_data.cd_size;
        }
    }

    return retval;
}

bool
cell_container::in_cache(const cell_chunk* cc) const
{
    return std::find(
               this->cc_chunk_cache.begin(), this->cc_chunk_cache.end(), cc)
        != this->cc_chunk_cache.end();
}

void
cell_container::compress_chunk(cell_chunk* cc)
{
    auto& looper = injector::get<compression_looper&, compression_looper_tag>();
    if (!looper.is_started() || !looper.is_looping()) {
        auto res = compress_data(cc->cc_data.get(), cc->used());
        cc->cc_compressed = std::move(res.cd_data);
        cc->cc_compressed_size = res.cd_size;
        this->give_buffer(std::move(cc->cc_data), cc->cc_capacity);
        return;
    }

    if (this->cc_compress_state == nullptr) {
        this->cc_compress_state = std::make_shared<compress_state>();
    }
    auto& state = *this->cc_compress_state;
    uint64_t gen;
    {
        std::unique_lock<std::mutex> lk(state.cs_mutex);
        // The looper is only stopped at exit, but don't wait on one that is.
        while (state.cs_in_flight >= MAX_CHUNKS_IN_FLIGHT
               && looper.is_looping())
        {
            state.cs_cond.wait_for(lk, std::chrono::milliseconds{100});
        }
        state.cs_in_flight += 1;
        gen = state.cs_generation;
    }
    cc->cc_pending = true;

    looper.send([state_ptr = this->cc_compress_state,
                 cc,
                 data = static_cast<const unsigned char*>(cc->cc_data.get()),
                 size = cc->used(),
                 gen](auto& looper) {
        auto& state = *state_ptr;
        {
            std::lock_guard<std::mutex> lk(state.cs_mutex);
            if (state.cs_generation != gen) {
                return;
            }
            state.cs_running += 1;
        }

        auto res = compress_data(data, size);

        std::lock_guard<std::mutex> lk(state.cs_mutex);
        state.cs_running -= 1;
        if (state.cs_generation == gen) {
            state.cs_results.emplace_back(
                compress_state::result{cc, std::move(res)});
            state.cs_in_flight -= 1;
            state.cs_have_results.store(true, std::memory_order_release);
        }
        state.cs_cond.notify_all();
    });
}

void
cell_container::collect_compressed()
{
    if (this->cc_compress_state == nullptr
        || !this->cc_compress_state->cs_have_results.load(
            std::memory_order_acquire))
    {
        return;
    }

    std::vector<compress_state::result> results;
    {
        std::lock_guard<std::mutex> lk(this->cc_compress_state->cs_mutex);
        results.swap(this->cc_compress_state->cs_results);
        this->cc_compress_state->cs_have_results.store(
            false, std::memory_order_relaxed);
    }
    for (auto& res : results) {
        auto* cc = res.r_chunk;
        cc->cc_compressed = std::move(res.r_data.cd_data);
        cc->cc_compressed_size = res.r_data.cd_size;
        cc->cc_pending = false;
        // A chunk that was read while it waited is in the cache, and what
        // was read from it stays valid until the cache evicts it.
        if (!this->in_cache(cc)) {
            this->give_buffer(std::move(cc->cc_data), cc->cc_capacity);
        }
    }
}

void
cell_container::cancel_compression()
{
    if (this->cc_compress_state == nullptr) {
        return;
    }

    auto& state = *this->cc_compress_state;
    std::unique_lock<std::mutex> lk(state.cs_mutex);
    state.cs_generation += 1;
    state.cs_in_flight = 0;
    state.cs_results.clear();
    state.cs_have_results.store(false, std::memory_order_relaxed);
    state.cs_cond.wait(lk, [&state]() { return state.cs_running == 0; });
}

unsigned char*
cell_container::alloc(uint8_t tag, size_t payload_size)
{
    const auto amount = payload_size + 1;
    // Cursors hold payload offsets in 32 bits.
    require(amount <= UINT32_MAX);
    if (this->cc_last->available() < amount) {
        // A row that is moved below takes a buffer for the new chunk
        // before the collect further down, so the chunks that have
        // finished free their data first.
        this->collect_compressed();

        auto* last = this->cc_last;
        size_t moved_tags = 0;
        size_t moved_payload = 0;
        auto chunk_size = std::max(amount, DEFAULT_CHUNK_SIZE);
        if (this->cc_row_open) {
            moved_tags = last->cc_tag_count - this->cc_row_tag;
            moved_payload = last->cc_payload_size - this->cc_row_payload;
            chunk_size = std::max(amount + moved_tags + moved_payload,
                                  DEFAULT_CHUNK_SIZE);
            if (moved_tags > 0 && this->cc_row_tag == 0) {
                // The row fills the chunk by itself, so grow geometrically
                // to keep the copies linear in the row size.
                chunk_size = std::max(chunk_size, 2 * last->cc_capacity);
            }
            this->cc_row_tag = 0;
            this->cc_row_payload = 0;
        }

        std::unique_ptr<cell_chunk> next;
        if (moved_tags > 0) {
            next = std::make_unique<cell_chunk>(
                this, this->take_buffer(chunk_size), chunk_size);
            memcpy(next->cc_data.get(),
                   &last->cc_data[last->cc_payload_size - moved_payload],
                   moved_payload);
            memcpy(&next->cc_data[chunk_size - moved_tags],
                   &last->cc_data[last->cc_tag_end - last->cc_tag_count],
                   moved_tags);
            next->cc_payload_size = moved_payload;
            next->cc_tag_count = moved_tags;
            last->cc_payload_size -= moved_payload;
            last->cc_tag_count -= moved_tags;
        }

        last->seal();
        this->compress_chunk(last);
        // After the wait in compress_chunk(), so the chunks that finished
        // during it free their data before the new chunk takes a buffer.
        this->collect_compressed();

        if (next == nullptr) {
            next = std::make_unique<cell_chunk>(
                this, this->take_buffer(chunk_size), chunk_size);
        }
        last->cc_next = std::move(next);
        this->cc_last = last->cc_next.get();

        ensure(this->cc_last->available() >= amount);
    }

    return this->cc_last->alloc(tag, payload_size);
}

void
cell_container::load_chunk_into_cache(const cell_chunk* cc)
{
    this->collect_compressed();
    if (cc->cc_data != nullptr) {
        // A chunk waiting for the looper still has its data, but goes in
        // the cache like a loaded one so that its data stays until it's
        // evicted.
        if (!cc->cc_pending || this->in_cache(cc)) {
            return;
        }
    }

    if (this->cc_chunk_cache[2] != nullptr) {
        this->cc_chunk_cache[2]->evict();
    }
    this->cc_chunk_cache[2] = this->cc_chunk_cache[1];
    this->cc_chunk_cache[1] = this->cc_chunk_cache[0];
    this->cc_chunk_cache[0] = cc;
    cc->load();
}

void
cell_container::reset()
{
    this->cancel_compression();
    this->cc_row_open = false;
    this->cc_last = this->cc_first.get();
    this->cc_first->reset();
    this->cc_chunk_cache = {};
}

void
cell_container::push_null_cell()
{
    this->alloc(combine_type_value(cell_type::CT_NULL, NULL_CELL_SUB), 0);
}

void
cell_container::push_int_cell(int64_t i)
{
    if (i >= INLINE_INT_MIN && i <= INLINE_INT_MAX) {
        this->alloc(
            combine_type_value(cell_type::CT_INTEGER, i - INLINE_INT_MIN), 0);
        return;
    }

    if (i > INLINE_INT_MAX && i <= BIASED_INT_MAX) {
        const auto offset = i - (INLINE_INT_MAX + 1);
        auto* payload = this->alloc(
            combine_type_value(cell_type::CT_INTEGER,
                               INTEGER_BIASED_BASE + offset / 256),
            1);
        payload[0] = static_cast<uint8_t>(offset % 256);
        return;
    }

    // Choose the smallest supported signed payload width in native byte order.
    uint8_t width_code;
    if (i >= INT8_MIN && i <= INT8_MAX) {
        width_code = INT8_WIDTH_CODE;
    } else if (i >= INT16_MIN && i <= INT16_MAX) {
        width_code = INT16_WIDTH_CODE;
    } else if (i >= INT32_MIN && i <= INT32_MAX) {
        width_code = INT32_WIDTH_CODE;
    } else {
        width_code = INT64_WIDTH_CODE;
    }

    auto* payload
        = this->alloc(combine_type_value(cell_type::CT_INTEGER,
                                         INTEGER_WIDTH_BASE + width_code),
                      1U << width_code);
    switch (width_code) {
        case INT8_WIDTH_CODE:
            payload[0] = static_cast<uint8_t>(i);
            break;
        case INT16_WIDTH_CODE: {
            const auto v = static_cast<int16_t>(i);
            memcpy(payload, &v, sizeof(v));
            break;
        }
        case INT32_WIDTH_CODE: {
            const auto v = static_cast<int32_t>(i);
            memcpy(payload, &v, sizeof(v));
            break;
        }
        case INT64_WIDTH_CODE:
            memcpy(payload, &i, sizeof(i));
            break;
    }
}

void
cell_container::push_float_cell(double f)
{
    if (f >= FLOAT_INLINE_MIN && f <= FLOAT_INLINE_MAX) {
        const auto whole = static_cast<int>(f);
        if (f == whole && (whole != 0 || !std::signbit(f))) {
            const auto sub = FLOAT_INLINE_BASE + whole - FLOAT_INLINE_MIN;
            this->alloc(combine_type_value(cell_type::CT_FLOAT, sub), 0);
            return;
        }
    }

    constexpr double narrow_max = std::numeric_limits<float>::max();
    if (f >= -narrow_max && f <= narrow_max) {
        const auto narrow = static_cast<float>(f);
        if (static_cast<double>(narrow) == f) {
            auto* payload = this->alloc(
                combine_type_value(cell_type::CT_FLOAT, FLOAT_NARROW),
                sizeof(narrow));
            memcpy(payload, &narrow, sizeof(narrow));
            return;
        }
    }

    auto* payload
        = this->alloc(combine_type_value(cell_type::CT_FLOAT, 0), sizeof(f));
    memcpy(payload, &f, sizeof(f));
}

void
cell_container::push_float_with_units_cell(double actual,
                                           const string_fragment& as_str)
{
    const auto len = as_str.length();
    require(len < SHORT_TEXT_LENGTH);
    if (len == 0) {
        this->push_float_cell(actual);
        return;
    }

    const bool extended = len >= FLOAT_EXTENDED_TEXT;
    auto* payload
        = this->alloc(combine_type_value(cell_type::CT_FLOAT,
                                         extended ? FLOAT_EXTENDED_TEXT : len),
                      sizeof(actual) + extended + len);
    memcpy(payload, &actual, sizeof(actual));
    auto* text = &payload[sizeof(actual)];
    if (extended) {
        *text++ = len;
    }
    memcpy(text, as_str.data(), len);
}

void
cell_container::push_text_cell(const string_fragment& sf)
{
    // log_debug("push text %.*s", sf.length(), sf.data());
    if (sf.length() < SHORT_TEXT_LENGTH) {
        auto* payload = this->alloc(
            combine_type_value(cell_type::CT_TEXT, sf.length()), sf.length());
        memcpy(payload, sf.udata(), sf.length());
    } else {
        const auto len = static_cast<uint32_t>(sf.length());
        auto* payload = this->alloc(
            combine_type_value(cell_type::CT_TEXT, SHORT_TEXT_LENGTH),
            sizeof(len) + len);
        memcpy(payload, &len, sizeof(len));
        memcpy(&payload[sizeof(len)], sf.udata(), len);
    }
}

std::optional<cell_container::cursor>
cell_container::cursor::sync() const
{
    auto retval = this->locate();
    if (retval) {
        retval->c_chunk->cc_parent->load_chunk_into_cache(retval->c_chunk);
    }
    return retval;
}

std::optional<cell_container::cursor>
cell_container::cursor::advance(size_t count) const
{
    const auto* chunk = this->c_chunk;
    size_t index = this->c_tag_index;
    size_t offset = this->c_payload_offset;
    // Tag counts are kept outside the chunk data, so chunks that are
    // skipped whole are never loaded.
    while (count >= chunk->cc_tag_count - index) {
        count -= chunk->cc_tag_count - index;
        do {
            chunk = chunk->cc_next.get();
        } while (chunk != nullptr && chunk->cc_tag_count == 0);
        if (chunk == nullptr) {
            return std::nullopt;
        }
        index = 0;
        offset = 0;
    }

    if (chunk != this->c_chunk || chunk->cc_pending
        || chunk->cc_data == nullptr)
    {
        // Only the owning thread collects compression results.  Pin a
        // pending chunk before reading its data.
        chunk->cc_parent->load_chunk_into_cache(chunk);
    }

    offset = skip_payloads(
        chunk->cc_data.get(), chunk->cc_tag_end - 1 - index, offset, count);
    return cursor{chunk, index + count, offset};
}

size_t
cell_container::cursor::skip_payloads(const unsigned char* data,
                                      size_t tag_pos,
                                      size_t offset,
                                      size_t count)
{
#if defined(__aarch64__)
    if (count >= 16) {
        // A 256-entry lookup is four 64-byte table lookups; each returns
        // zero for indexes past its range, so OR-ing them gives the size.
        const auto* sizes = payload_sizes().data();
        const auto table0 = vld1q_u8_x4(&sizes[0]);
        const auto table1 = vld1q_u8_x4(&sizes[64]);
        const auto table2 = vld1q_u8_x4(&sizes[128]);
        const auto table3 = vld1q_u8_x4(&sizes[192]);
        const auto step = vdupq_n_u8(64);

        while (count >= 16) {
            // The 16 tags occupy data[tag_pos - 15 .. tag_pos].  Their order
            // does not matter for a sum.
            auto index = vld1q_u8(&data[tag_pos - 15]);
            auto block = vqtbl4q_u8(table0, index);
            index = vsubq_u8(index, step);
            block = vorrq_u8(block, vqtbl4q_u8(table1, index));
            index = vsubq_u8(index, step);
            block = vorrq_u8(block, vqtbl4q_u8(table2, index));
            index = vsubq_u8(index, step);
            block = vorrq_u8(block, vqtbl4q_u8(table3, index));

            if (vmaxvq_u8(block) != VARIABLE_PAYLOAD) {
                offset += vaddlvq_u8(block);
            } else {
                for (size_t lpc = 0; lpc < 16; ++lpc) {
                    offset += payload_size(data[tag_pos - lpc], &data[offset]);
                }
            }
            tag_pos -= 16;
            count -= 16;
        }
    }
#endif

    for (; count > 0; --count, --tag_pos) {
        offset += payload_size(data[tag_pos], &data[offset]);
    }
    return offset;
}

std::optional<cell_container::cursor>
cell_container::cursor::next_slow() const
{
    const auto* cc = this->c_chunk;
    const auto next_index = this->c_tag_index + size_t{1};
    if (next_index < cc->cc_tag_count) {
        cc->cc_parent->load_chunk_into_cache(cc);
        return cursor{
            cc,
            next_index,
            this->c_payload_offset + payload_size(this->tag(), this->payload()),
        };
    }

    return cursor{cc, next_index, size_t{0}}.sync();
}

uint8_t
cell_container::cursor::get_type() const
{
    return this->tag() & 0x03;
}

uint8_t
cell_container::cursor::get_sub_value() const
{
    return this->tag() >> 2;
}

string_fragment
cell_container::cursor::get_text() const
{
    auto sub = this->get_sub_value();
    auto len = this->get_text_length();

    if (sub < SHORT_TEXT_LENGTH) {
        return string_fragment::from_bytes(this->payload(), len);
    }

    return string_fragment::from_bytes(&this->payload()[sizeof(uint32_t)], len);
}

int64_t
cell_container::cursor::get_int() const
{
    const auto sub = this->get_sub_value();
    if (sub < INTEGER_BIASED_BASE) {
        return INLINE_INT_MIN + sub;
    }

    const auto* bytes = this->payload();
    if (sub < INTEGER_WIDTH_BASE) {
        return INLINE_INT_MAX + 1 + (sub - INTEGER_BIASED_BASE) * 256
            + bytes[0];
    }

    // The narrowing in push_int_cell() makes the payload a native
    // int8/16/32/64, so loading it as that type sign-extends for free.

    switch (sub - INTEGER_WIDTH_BASE) {
        case INT8_WIDTH_CODE:
            return static_cast<int8_t>(bytes[0]);
        case INT16_WIDTH_CODE: {
            int16_t v;
            memcpy(&v, bytes, sizeof(v));
            return v;
        }
        case INT32_WIDTH_CODE: {
            int32_t v;
            memcpy(&v, bytes, sizeof(v));
            return v;
        }
        case INT64_WIDTH_CODE: {
            int64_t v;
            memcpy(&v, bytes, sizeof(v));
            return v;
        }
    }
    ensure(false);
}

double
cell_container::cursor::get_float() const
{
    const auto sub = this->get_sub_value();
    if (sub >= FLOAT_INLINE_BASE) {
        return FLOAT_INLINE_MIN + (sub - FLOAT_INLINE_BASE);
    }
    const auto* bytes = this->payload();
    if (sub == FLOAT_NARROW) {
        float narrow;
        memcpy(&narrow, bytes, sizeof(narrow));
        return narrow;
    }

    double retval;
    memcpy(&retval, bytes, sizeof(retval));
    return retval;
}

string_fragment
cell_container::cursor::get_float_as_text() const
{
    const auto sub = this->get_sub_value();
    require(sub > 0 && sub <= FLOAT_EXTENDED_TEXT);

    const auto* text = &this->payload()[sizeof(double)];
    if (sub == FLOAT_EXTENDED_TEXT) {
        return string_fragment::from_bytes(&text[1], text[0]);
    }
    return string_fragment::from_bytes(text, sub);
}

size_t
cell_container::cursor::get_text_length() const
{
    auto sub = this->get_sub_value();
    if (sub < SHORT_TEXT_LENGTH) {
        return sub;
    }

    uint32_t retval;
    memcpy(&retval, this->payload(), sizeof(retval));

    return retval;
}

}  // namespace lnav
