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

#ifndef UTILS_H
#define UTILS_H

#include "include/stoker/common.h"

namespace stoker { namespace _utils
{
    struct string_hash_def
    {
        static constexpr string_hash_t begin = 14695981039346656037ull;
        static constexpr string_hash_t mod = 1099511628211ull;
    };

    constexpr string_hash_t string_type(std::string_view s)
    { return string_hash<string_hash_def>(s); }

    template<typename T>
    constexpr std::string_view to_string(T v);

    template<typename EnumT>
    constexpr EnumT to_enum(std::string_view v);
}}

#endif // UTILS_H
