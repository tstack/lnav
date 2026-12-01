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

#include <initializer_list>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "type_safe/strong_typedef.hpp"

namespace lnav {

/**
 * A vector whose positional access takes an unsigned strong typedef.
 * Counts and iterator arithmetic use the underlying container's conventions.
 * An iterator can also report its position as an index_type.
 */
template<typename T, typename Index>
class typed_vector : private std::vector<T> {
    using Container = std::vector<T>;
    using index_value_type = type_safe::underlying_type<Index>;

public:
    using index_type = Index;
    using typename Container::size_type;

    static_assert(std::is_integral_v<index_value_type>
                      && std::is_unsigned_v<index_value_type>
                      && !std::is_same_v<index_value_type, bool>,
                  "typed_vector requires an unsigned integer index");
    static_assert(std::numeric_limits<index_value_type>::digits
                      <= std::numeric_limits<size_type>::digits,
                  "typed_vector index must fit in size_type");

    using typename Container::const_reference;
    using typename Container::difference_type;
    using typename Container::reference;
    using typename Container::value_type;

    template<typename Base>
    class position_iterator {
        friend typed_vector;
        template<typename>
        friend class position_iterator;

        Base pi_iter{};
        size_type pi_position{0};

        position_iterator(Base iter, size_type position)
            : pi_iter(iter), pi_position(position)
        {
        }

    public:
        using traits = std::iterator_traits<Base>;
        using iterator_category = typename traits::iterator_category;
        using value_type = typename traits::value_type;
        using difference_type = typename traits::difference_type;
        using pointer = typename traits::pointer;
        using reference = typename traits::reference;

        position_iterator() = default;

        template<typename Other,
                 std::enable_if_t<std::is_convertible_v<Other, Base>, int> = 0>
        position_iterator(const position_iterator<Other>& other)
            : position_iterator(other.pi_iter, other.pi_position)
        {
        }

        /** The position of this iterator in the vector. */
        index_type index() const
        {
            return index_at(this->pi_position);
        }

        reference operator*() const { return *this->pi_iter; }

        pointer operator->() const
        {
            if constexpr (std::is_pointer_v<Base>) {
                return this->pi_iter;
            } else {
                return this->pi_iter.operator->();
            }
        }

        reference operator[](difference_type offset) const
        {
            return this->pi_iter[offset];
        }

        position_iterator& operator++()
        {
            ++this->pi_iter;
            ++this->pi_position;
            return *this;
        }

        position_iterator operator++(int)
        {
            auto previous = *this;
            ++*this;
            return previous;
        }

        position_iterator& operator--()
        {
            --this->pi_iter;
            --this->pi_position;
            return *this;
        }

        position_iterator operator--(int)
        {
            auto previous = *this;
            --*this;
            return previous;
        }

        position_iterator& operator+=(difference_type offset)
        {
            this->pi_iter += offset;
            this->pi_position += static_cast<size_type>(offset);
            return *this;
        }

        position_iterator& operator-=(difference_type offset)
        {
            this->pi_iter -= offset;
            this->pi_position -= static_cast<size_type>(offset);
            return *this;
        }

        friend position_iterator operator+(position_iterator iter,
                                           difference_type offset)
        {
            return iter += offset;
        }

        friend position_iterator operator+(difference_type offset,
                                           position_iterator iter)
        {
            return iter += offset;
        }

        friend position_iterator operator-(position_iterator iter,
                                           difference_type offset)
        {
            return iter -= offset;
        }

        friend difference_type operator-(position_iterator lhs,
                                         position_iterator rhs)
        {
            return lhs.pi_iter - rhs.pi_iter;
        }

        friend bool operator==(position_iterator lhs, position_iterator rhs)
        {
            return lhs.pi_iter == rhs.pi_iter;
        }

        friend bool operator!=(position_iterator lhs, position_iterator rhs)
        {
            return !(lhs == rhs);
        }

        friend bool operator<(position_iterator lhs, position_iterator rhs)
        {
            return lhs.pi_iter < rhs.pi_iter;
        }

        friend bool operator>(position_iterator lhs, position_iterator rhs)
        {
            return rhs < lhs;
        }

        friend bool operator<=(position_iterator lhs, position_iterator rhs)
        {
            return !(rhs < lhs);
        }

        friend bool operator>=(position_iterator lhs, position_iterator rhs)
        {
            return !(lhs < rhs);
        }
    };

    using iterator = position_iterator<typename Container::iterator>;
    using const_iterator = position_iterator<typename Container::const_iterator>;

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

    /** Appends an element and returns its index and reference. */
    template<typename... Args>
    std::pair<index_type, reference> emplace_back(Args&&... args)
    {
        const auto index = index_at(this->size());
        return {index, Container::emplace_back(std::forward<Args>(args)...)};
    }

    template<std::size_t N>
    static constexpr auto reserve()
    {
        return make_tuple_impl(std::make_index_sequence<N>{});
    }

    using Container::back;
    using Container::capacity;
    using Container::clear;
    using Container::empty;
    using Container::front;
    using Container::pop_back;
    using Container::push_back;
    using Container::reserve;
    using Container::resize;
    using Container::size;

    iterator begin() { return {Container::begin(), 0}; }
    iterator end() { return {Container::end(), this->size()}; }
    const_iterator begin() const { return this->cbegin(); }
    const_iterator end() const { return this->cend(); }
    const_iterator cbegin() const { return {Container::cbegin(), 0}; }
    const_iterator cend() const { return {Container::cend(), this->size()}; }

    iterator erase(const_iterator pos)
    {
        return {Container::erase(pos.pi_iter), pos.pi_position};
    }

    iterator erase(const_iterator first, const_iterator last)
    {
        return {Container::erase(first.pi_iter, last.pi_iter), first.pi_position};
    }

    template<typename... Args>
    iterator insert(const_iterator pos, Args&&... args)
    {
        return {Container::insert(pos.pi_iter, std::forward<Args>(args)...),
                pos.pi_position};
    }

    iterator insert(const_iterator pos, std::initializer_list<value_type> values)
    {
        return {Container::insert(pos.pi_iter, values), pos.pi_position};
    }

    iterator begin_at(index_type index)
    {
        return this->begin() + type_safe::get(index);
    }

    const_iterator cbegin_at(index_type index) const
    {
        return this->cbegin() + type_safe::get(index);
    }

private:
    static index_type index_at(size_type offset)
    {
        if (offset > std::numeric_limits<index_value_type>::max()) {
            throw std::length_error("typed_vector index out of range");
        }
        return index_type(static_cast<index_value_type>(offset));
    }

    template<std::size_t... Is>
    static constexpr auto make_tuple_impl(std::index_sequence<Is...>)
    {
        return std::make_tuple(Index{Is}...);
    }
};

}  // namespace lnav

#endif
