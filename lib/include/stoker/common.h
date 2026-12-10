/*
    This file is part of stoker.

    stoker is free software: you can redistribute it and/or modify
    it under the terms of the Lesser GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    stoker is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public License
    along with stoker.  If not, see <http://www.gnu.org/licenses/>
 */

#ifndef STOKER_COMMON_H
#define STOKER_COMMON_H

#include <string>
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace stoker
{

struct user_t
{
    std::string name;
    bool admin;
};

using string_hash_t = std::uint64_t;

template<typename StringHashDef_T>
constexpr string_hash_t string_hash(std::string_view s)
{
    auto h = StringHashDef_T::begin;

    for (char c : s)
    {
        h ^= static_cast<unsigned char>(c);
        h *= StringHashDef_T::mod;
    }

    return h;
}

template<typename StringHashDef_T, std::size_t N>
struct string_id
{
    char m_value[N]{ };

    constexpr string_id(const char (&str)[N])
    { std::copy_n(str, N, m_value); }

    template<std::size_t O_N>
    constexpr bool operator == (const string_id<StringHashDef_T, O_N> & o) const
    { return o.hash() == hash(); }

    constexpr operator std::string_view() const
    { return str(); }

    constexpr operator const char*() const
    { return m_value; }

    constexpr operator string_hash_t() const
    { return hash(); }

    constexpr std::string_view str() const
    { return { m_value }; }

    constexpr string_hash_t hash() const
    { return string_hash<StringHashDef_T>(m_value); }
};

}

#endif // STOKER_COMMON_H
