/**
 * Copyright (c) 2026, Timothy Stack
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

#ifndef lnav_widening_histogram_hh
#define lnav_widening_histogram_hh

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace lnav {

/**
 * Counts integer keys in N buckets.  A bucket is 2^shift() keys wide and
 * starts at a multiple of that, and the width is the smallest power of two
 * that fits the span of the keys added so far in N buckets, so the size
 * doesn't grow with the span.  The keys can be added in any order.  Since
 * (k >> s) >> 1 == k >> (s + 1), the counts merged when the buckets widen
 * are the same as if the keys had been counted at the final width.
 */
template<size_t N, typename Count = uint32_t>
class widening_histogram {
public:
    static_assert(N >= 2, "one bucket can't fit a span of two keys");
    static_assert(std::is_unsigned_v<Count>);

    /** Counts [n] of [key]. */
    void add(int64_t key, Count n = 1)
    {
        if (this->wh_empty) {
            this->wh_empty = false;
            this->wh_lo = key;
            this->wh_hi = key;
            this->wh_base = key;
        } else if (key < this->wh_lo || key > this->wh_hi) {
            this->widen(std::min(key, this->wh_lo), std::max(key, this->wh_hi));
        }
        this->wh_counts[(key >> this->wh_shift) - this->wh_base] += n;
    }

    bool empty() const { return this->wh_empty; }

    /** The buckets' width, as a power of two. */
    unsigned shift() const { return this->wh_shift; }

    /**
     * Calls [func] with the first key and the count of each bucket with a
     * count, in key order.
     */
    template<typename F>
    void for_each(F func) const
    {
        for (size_t index = 0; index < N; index++) {
            if (this->wh_counts[index] == 0) {
                continue;
            }
            const auto key = this->wh_base + static_cast<int64_t>(index);
            // A negative key can't be shifted left, so do it unsigned.
            func(static_cast<int64_t>(static_cast<uint64_t>(key)
                                      << this->wh_shift),
                 this->wh_counts[index]);
        }
    }

private:
    /** Whether the keys from [lo] to [hi] fit in N buckets at [shift]. */
    static bool fits(int64_t lo, int64_t hi, unsigned shift)
    {
        // Unsigned, since the span of two int64_t's can be wider than one.
        return static_cast<uint64_t>(hi >> shift)
            - static_cast<uint64_t>(lo >> shift)
            < N;
    }

    void widen(int64_t lo, int64_t hi)
    {
        auto shift = this->wh_shift;
        while (!fits(lo, hi, shift)) {
            shift += 1;
        }
        const auto base = lo >> shift;
        if (shift != this->wh_shift || base != this->wh_base) {
            const auto delta = static_cast<unsigned>(shift - this->wh_shift);
            std::array<Count, N> counts{};
            for (size_t index = 0; index < N; index++) {
                if (this->wh_counts[index] == 0) {
                    continue;
                }
                const auto key = this->wh_base + static_cast<int64_t>(index);
                counts[(key >> delta) - base] += this->wh_counts[index];
            }
            this->wh_counts = counts;
            this->wh_shift = shift;
            this->wh_base = base;
        }
        this->wh_lo = lo;
        this->wh_hi = hi;
    }

    bool wh_empty{true};
    /** At most 63, since any span of int64_t's fits in two buckets there. */
    uint8_t wh_shift{0};
    /** The lowest and highest keys added. */
    int64_t wh_lo{0};
    int64_t wh_hi{0};
    /** wh_counts[0] is the bucket for keys whose key >> wh_shift is this. */
    int64_t wh_base{0};
    std::array<Count, N> wh_counts{};
};

}  // namespace lnav

#endif
