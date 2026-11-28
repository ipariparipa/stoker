/*
    This file is part of stoker.

    sasCore is free software: you can redistribute it and/or modify
    it under the terms of the Lesser GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    sasCore is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public License
    along with sasCore.  If not, see <http://www.gnu.org/licenses/>
 */

#ifndef STOKER_PROPERTY_H
#define STOKER_PROPERTY_H

#include <cstdint>
#include <string_view>
#include <variant>
#include <stdexcept>

namespace stoker {

namespace _internal
{

using string_id_t = std::uint64_t;

template<string_id_t BeginV, string_id_t ModV>
constexpr string_id_t string_id(std::string_view s)
{
    string_id_t h = BeginV;

    for (char c : s)
    {
        h ^= static_cast<unsigned char>(c);
        h *= ModV;
    }

    return h;
}

}

namespace constant
{

constexpr const char * property_type_boolean = "boolean";
constexpr const char * property_type_size = "size";
constexpr const char * property_type_string = "string";
constexpr const char * property_type_string_list = "string_list";
constexpr const char * property_type_string_map = "string_map";
constexpr const char * property_type_string_pair = "string_pair";
constexpr const char * property_type_milliseconds = "milliseconds";
constexpr const char * property_type_seconds = "seconds";

}

using property_id_t = _internal::string_id_t;

constexpr property_id_t property_id(std::string_view s)
{ return _internal::string_id<14695981039346656037ull, 1099511628211ull>(s); }

template<property_id_t> struct property { };

template<stoker::property_id_t id, typename PropertyT>
const typename stoker::property<id>::type & get_property(const PropertyT & p)
{
    if(const auto * v = std::get_if<typename stoker::property<id>::type>(&p))
        return *v;

    throw std::runtime_error("unexpected: invalid property type");
}

}

#endif // STOKER_PROPERTY_H
