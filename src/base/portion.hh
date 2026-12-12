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

#ifndef lnav_portion_hh
#define lnav_portion_hh

#include <cstdint>

#include "fmt/format.h"
#include "lnav_log.hh"
// bounded_type.hpp declares its literal operators with the space after the
// quotes that newer compilers warn about.
#if defined(__clang__)
#    pragma clang diagnostic push
#    pragma clang diagnostic ignored "-Wdeprecated-literal-operator"
#endif
#include "type_safe/bounded_type.hpp"
#if defined(__clang__)
#    pragma clang diagnostic pop
#endif

namespace lnav {

namespace portion_detail {

struct lower {
    static constexpr uint8_t value = 0;
};

struct upper {
    static constexpr uint8_t value = 100;
};

template<char... Digits>
constexpr unsigned long long
parse_digits()
{
    static_assert(((Digits >= '0' && Digits <= '9') && ...),
                  "a portion literal must be a decimal integer");

    unsigned long long retval = 0;
    for (const auto ch : {Digits...}) {
        retval = retval * 10 + (ch - '0');
    }
    return retval;
}

}  // namespace portion_detail

/**
 * A portion of a whole, as a percentage in [0, 100], like how much of some
 * work is done or how far down a view is.  Unlike percentages in general, it
 * cannot be negative or more than the whole.  A value out of range fails a
 * precondition check when it is constructed or assigned.
 */
using portion_t = type_safe::bounded_type<uint8_t,
                                          true,
                                          true,
                                          portion_detail::lower,
                                          portion_detail::upper>;

/**
 * @return How much of the whole the part is, rounded down.
 * @pre The whole is not zero and the part is not more than it.
 */
inline portion_t
portion_of(uint64_t part, uint64_t whole)
{
    require_gt(whole, 0);
    require_ge(whole, part);

    return portion_t{static_cast<uint8_t>(part * 100 / whole)};
}

namespace literals {

/**
 * A portion, like 0_pct or 100_pct, checked when it is compiled.
 */
template<char... Digits>
constexpr portion_t
operator""_pct()
{
    constexpr auto value = portion_detail::parse_digits<Digits...>();
    static_assert(value <= portion_detail::upper::value,
                  "a portion cannot be more than 100%");

    return portion_t{static_cast<uint8_t>(value)};
}

}  // namespace literals

}  // namespace lnav

namespace fmt {

/** Formats the number, so the integer format specs, like {:2}, work. */
template<>
struct formatter<lnav::portion_t> : formatter<unsigned int> {
    template<typename FormatContext>
    auto format(const lnav::portion_t& pct, FormatContext& ctx) const
    {
        return formatter<unsigned int>::format(pct.get_value(), ctx);
    }
};

}  // namespace fmt

#endif
