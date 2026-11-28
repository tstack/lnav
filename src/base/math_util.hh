/**
 * Copyright (c) 2020, Timothy Stack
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

#ifndef lnav_math_util_hh
#define lnav_math_util_hh

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <type_traits>

#include <sys/types.h>

#undef rounddown
#undef roundup

/**
 * Round down a number based on a given granularity.
 *
 * @param
 * @param step The granularity.
 */
template<typename Size, typename Step>
auto
rounddown(Size size, Step step)
{
    return size - (size % step);
}

template<typename Size, typename Step>
auto
roundup(Size size, Step step)
{
    auto retval = size + (step - Step{1});

    retval -= (retval % step);

    return retval;
}

inline int
rounddown_offset(size_t size, int step, int offset)
{
    return size - ((size - offset) % step);
}

template<typename Size, typename Step>
auto
roundup_size(Size size, Step step)
{
    auto retval = size + step;

    retval -= (retval % step);

    return retval;
}

template<typename T>
T
abs_diff(T a, T b)
{
    return a > b ? a - b : b - a;
}

template<typename T>
class clamped {
public:
    static clamped from(T value, T min, T max) { return {value, min, max}; }

    clamped& operator+=(T rhs)
    {
        if (rhs < 0) {
            return this->operator-=(-rhs);
        }

        if (this->c_value + rhs < this->c_max) {
            this->c_value += rhs;
        } else {
            this->c_value = this->c_max;
        }

        return *this;
    }

    clamped& operator-=(T rhs)
    {
        if (rhs < 0) {
            return this->operator+=(-rhs);
        }

        if (this->c_value - rhs > this->c_min) {
            this->c_value -= rhs;
        } else {
            this->c_value = this->c_min;
        }

        return *this;
    }

    bool available_to_consume(T rhs) const
    {
        return (this->c_value - rhs > this->c_min);
    }

    bool try_consume(T rhs)
    {
        if (rhs == 0) {
            return false;
        }

        if (this->c_value - rhs > this->c_min) {
            this->c_value -= rhs;
            return true;
        }

        return false;
    }

    operator T() const { return this->c_value; }

    bool is_min() const { return this->c_value == this->c_min; }

    T get_min() const { return this->c_min; }

    T get_max() const { return this->c_max; }

private:
    clamped(T value, T min, T max) : c_value(value), c_min(min), c_max(max) {}

    T c_value;
    T c_min;
    T c_max;
};

/** The decimal digits in [n], not counting a minus sign. */
template<typename T>
std::enable_if_t<std::is_integral_v<T>, size_t>
count_digits(T n)
{
    static_assert(sizeof(T) <= sizeof(uint64_t));
    static constexpr uint64_t POW10[] = {
        1ULL,
        10ULL,
        100ULL,
        1000ULL,
        10000ULL,
        100000ULL,
        1000000ULL,
        10000000ULL,
        100000000ULL,
        1000000000ULL,
        10000000000ULL,
        100000000000ULL,
        1000000000000ULL,
        10000000000000ULL,
        100000000000000ULL,
        1000000000000000ULL,
        10000000000000000ULL,
        100000000000000000ULL,
        1000000000000000000ULL,
        10000000000000000000ULL,
    };

    using U = std::make_unsigned_t<T>;
    auto u = static_cast<U>(n);
    if constexpr (std::is_signed_v<T>) {
        if (n < 0) {
            u = U{0} - u;
        }
    }
    // Setting the low bit doesn't change the digits, since the powers of
    // ten past 1 are even, and keeps clz's argument nonzero.
    const auto v = static_cast<uint64_t>(u) | 1;
    const auto bits = 64 - __builtin_clzll(v);
    // 1233 / 4096 is just over log10(2), so this is the digits in v or
    // one less; the table says which.
    const auto approx = static_cast<size_t>(bits * 1233) >> 12;
    return approx + (v >= POW10[approx] ? 1 : 0);
}

namespace lnav::math {

/**
 * The 1-based rank of the p-th percentile (0-100) among n sorted values, by
 * the nearest-rank method: ceil(p / 100 * n), and at least 1.  The result is
 * always one of the values, never an interpolation.  Whole percentiles are
 * computed with integers, since 0.9 * 10 is 9.000000000000002 in doubles.
 * Returns 0 when there are no values.
 */
inline size_t
nearest_rank(double p, size_t n)
{
    if (n == 0) {
        return 0;
    }

    size_t rank;
    if (p == std::floor(p)) {
        rank = (static_cast<size_t>(p) * n + 99) / 100;
    } else {
        rank = static_cast<size_t>(std::ceil(p * n / 100.0 - 1e-9));
    }
    return std::clamp<size_t>(rank, 1, n);
}

template<typename T>
T
vmax(T a, T b)
{
    return (a > b) ? a : b;
}

template<typename T, typename... Args>
T
vmax(T a, T b, Args... args)
{
    return vmax(vmax(a, b), args...);
}

}  // namespace lnav::math

#endif
