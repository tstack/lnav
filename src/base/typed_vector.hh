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

#ifndef lnav_typed_vector_hh
#define lnav_typed_vector_hh

#include <deque>
#include <limits>
#include <type_traits>
#include <vector>

#include "type_safe/strong_typedef.hpp"

namespace lnav {
namespace detail {

/**
 * A sequence whose positional access takes an unsigned strong typedef.
 * Counts and iterators use the underlying container's conventions.
 */
template<typename Container, typename Index>
class typed_sequence : protected Container {
    using index_value_type = type_safe::underlying_type<Index>;

public:
    using index_type = Index;
    using typename Container::size_type;

    static_assert(std::is_integral_v<index_value_type>
                      && std::is_unsigned_v<index_value_type>
                      && !std::is_same_v<index_value_type, bool>,
                  "typed_sequence requires an unsigned integer index");
    static_assert(std::numeric_limits<index_value_type>::digits
                      <= std::numeric_limits<size_type>::digits,
                  "typed_sequence index must fit in size_type");

    using typename Container::const_iterator;
    using typename Container::const_reference;
    using typename Container::difference_type;
    using typename Container::iterator;
    using typename Container::reference;
    using typename Container::value_type;

    using Container::Container;

    reference operator[](index_type index)
    {
        return Container::operator[](type_safe::get(index));
    }

    const_reference operator[](index_type index) const
    {
        return Container::operator[](type_safe::get(index));
    }

    reference at(index_type index)
    {
        return Container::at(type_safe::get(index));
    }

    const_reference at(index_type index) const
    {
        return Container::at(type_safe::get(index));
    }

    bool contains(index_type index) const
    {
        return type_safe::get(index) < this->size();
    }

    using Container::back;
    using Container::begin;
    using Container::cbegin;
    using Container::cend;
    using Container::clear;
    using Container::emplace_back;
    using Container::empty;
    using Container::end;
    using Container::erase;
    using Container::front;
    using Container::insert;
    using Container::pop_back;
    using Container::push_back;
    using Container::resize;
    using Container::size;
};

}  // namespace detail

/** Vector storage with typed positional access. */
template<typename T, typename Index>
class typed_vector : public detail::typed_sequence<std::vector<T>, Index> {
    using base_type = detail::typed_sequence<std::vector<T>, Index>;

public:
    using base_type::base_type;
    using std::vector<T>::capacity;
    using std::vector<T>::reserve;
};

/** Typed positional access with deque reference stability on append. */
template<typename T, typename Index>
using typed_deque = detail::typed_sequence<std::deque<T>, Index>;

}  // namespace lnav

#endif
