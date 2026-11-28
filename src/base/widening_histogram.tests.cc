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

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

#include "widening_histogram.hh"

#include "doctest/doctest.h"

namespace {

using buckets_t = std::vector<std::pair<int64_t, uint64_t>>;

template<size_t N>
buckets_t
buckets_of(const lnav::widening_histogram<N>& hist)
{
    buckets_t retval;
    hist.for_each([&retval](int64_t key, uint32_t count) {
        retval.emplace_back(key, count);
    });
    return retval;
}

/**
 * The same counts done the slow way: all of the keys, sorted, then merged
 * at the smallest width that fits their span.
 */
std::pair<buckets_t, int>
reference(std::vector<int64_t> keys, size_t n)
{
    std::sort(keys.begin(), keys.end());
    int shift = 0;
    while ((keys.back() >> shift) - (keys.front() >> shift) + 1
           > static_cast<int64_t>(n))
    {
        shift += 1;
    }
    buckets_t buckets;
    for (auto key : keys) {
        auto start = (key >> shift) * (int64_t{1} << shift);
        if (!buckets.empty() && buckets.back().first == start) {
            buckets.back().second += 1;
        } else {
            buckets.emplace_back(start, 1);
        }
    }
    return {buckets, shift};
}

}  // namespace

TEST_CASE("widening_histogram empty")
{
    lnav::widening_histogram<4> hist;

    CHECK(hist.empty());
    CHECK(hist.shift() == 0);
    CHECK(buckets_of(hist).empty());
}

TEST_CASE("widening_histogram one key")
{
    lnav::widening_histogram<4> hist;

    hist.add(1000);
    hist.add(1000);
    CHECK_FALSE(hist.empty());
    CHECK(hist.shift() == 0);
    CHECK(buckets_of(hist) == buckets_t{{1000, 2}});
}

TEST_CASE("widening_histogram counts")
{
    lnav::widening_histogram<4> hist;

    hist.add(5, 3);
    hist.add(6);
    CHECK(buckets_of(hist) == buckets_t{{5, 3}, {6, 1}});
}

TEST_CASE("widening_histogram widens")
{
    lnav::widening_histogram<4> hist;

    // Four keys fit at width 1.
    for (int64_t key = 0; key < 4; key++) {
        hist.add(key);
    }
    CHECK(hist.shift() == 0);
    CHECK(buckets_of(hist) == buckets_t{{0, 1}, {1, 1}, {2, 1}, {3, 1}});

    // A fifth doesn't, so the buckets are two wide.
    hist.add(4);
    CHECK(hist.shift() == 1);
    CHECK(buckets_of(hist) == buckets_t{{0, 2}, {2, 2}, {4, 1}});

    // The buckets start at multiples of their width, so 5 to 8 is three
    // buckets at width 2, not two.
    lnav::widening_histogram<2> aligned;
    aligned.add(5);
    aligned.add(8);
    CHECK(aligned.shift() == 2);
    CHECK(buckets_of(aligned) == buckets_t{{4, 1}, {8, 1}});
}

TEST_CASE("widening_histogram lower keys")
{
    lnav::widening_histogram<4> hist;

    hist.add(10);
    hist.add(8);
    CHECK(hist.shift() == 0);
    CHECK(buckets_of(hist) == buckets_t{{8, 1}, {10, 1}});

    hist.add(3);
    CHECK(hist.shift() == 2);
    CHECK(buckets_of(hist) == buckets_t{{0, 1}, {8, 2}});
}

TEST_CASE("widening_histogram negative keys")
{
    lnav::widening_histogram<2> hist;

    // The buckets are floor-aligned, so -3 is in [-4, -2).
    hist.add(-3);
    hist.add(0);
    CHECK(hist.shift() == 2);
    CHECK(buckets_of(hist) == buckets_t{{-4, 1}, {0, 1}});
}

TEST_CASE("widening_histogram extremes")
{
    lnav::widening_histogram<32> hist;

    hist.add(std::numeric_limits<int64_t>::min());
    hist.add(std::numeric_limits<int64_t>::max());
    hist.add(0);
    CHECK(hist.shift() == 59);
    CHECK(buckets_of(hist)
          == buckets_t{
              {std::numeric_limits<int64_t>::min(), 1},
              {0, 1},
              {int64_t{15} << 59, 1},
          });
}

TEST_CASE("widening_histogram matches the reference")
{
    std::mt19937_64 rng(1662);

    for (int iter = 0; iter < 20000; iter++) {
        const auto count = 1 + rng() % 200;
        const auto span = int64_t{1} << (rng() % 40);
        const auto start = static_cast<int64_t>(rng() % (uint64_t{1} << 40))
            - (int64_t{1} << 39);
        std::vector<int64_t> keys;
        for (size_t index = 0; index < count; index++) {
            keys.push_back(start
                           + static_cast<int64_t>(rng()
                                                  % static_cast<uint64_t>(span)));
        }
        if (rng() % 2) {
            std::sort(keys.begin(), keys.end());
        }

        lnav::widening_histogram<32> hist;
        for (auto key : keys) {
            hist.add(key);
        }
        const auto [expected, expected_shift] = reference(keys, 32);
        CHECK(hist.shift() == expected_shift);
        CHECK(buckets_of(hist) == expected);
    }
}
