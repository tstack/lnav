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

#include <cstdint>
#include <limits>

#include "math_util.hh"

#include "doctest/doctest.h"

TEST_CASE("count_digits")
{
    const auto v = 209;

    auto width = count_digits(v);
    CHECK(width == 3);
    CHECK(count_digits(0) == 1);
    CHECK(count_digits(9) == 1);
    CHECK(count_digits(10) == 2);
    CHECK(count_digits(-10) == 2);
    CHECK(count_digits(int64_t{999999999999999999}) == 18);
    CHECK(count_digits(int64_t{1000000000000000000}) == 19);
    CHECK(count_digits(std::numeric_limits<int64_t>::min()) == 19);
    CHECK(count_digits(std::numeric_limits<uint64_t>::max()) == 20);
    CHECK(count_digits(int8_t{-128}) == 3);
    CHECK(count_digits(uint8_t{255}) == 3);

    // Each side of every power of ten.
    uint64_t pow10 = 1;
    for (size_t digits = 1; digits <= 20; digits++) {
        CHECK(count_digits(pow10) == digits);
        if (digits > 1) {
            CHECK(count_digits(pow10 - 1) == digits - 1);
        }
        if (digits < 20) {
            pow10 *= 10;
        }
    }
}

TEST_CASE("nearest_rank")
{
    CHECK(lnav::math::nearest_rank(50, 0) == 0);
    CHECK(lnav::math::nearest_rank(50, 1) == 1);
    CHECK(lnav::math::nearest_rank(0, 10) == 1);
    CHECK(lnav::math::nearest_rank(100, 10) == 10);
    // (n + 1) / 2, ceil(9n / 10), and ceil(n / 10) for whole percentiles.
    CHECK(lnav::math::nearest_rank(50, 10) == 5);
    CHECK(lnav::math::nearest_rank(50, 11) == 6);
    CHECK(lnav::math::nearest_rank(90, 10) == 9);
    CHECK(lnav::math::nearest_rank(90, 11) == 10);
    CHECK(lnav::math::nearest_rank(10, 10) == 1);
    CHECK(lnav::math::nearest_rank(10, 11) == 2);
    CHECK(lnav::math::nearest_rank(99.9, 1000) == 999);
    CHECK(lnav::math::nearest_rank(12.5, 8) == 1);
}
