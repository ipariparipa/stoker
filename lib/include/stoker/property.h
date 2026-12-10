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

#ifndef STOKER_PROPERTY_H
#define STOKER_PROPERTY_H

#include "common.h"

#include <variant>
#include <vector>
#include <map>
#include <chrono>
#include <stdexcept>
#include <functional>

namespace stoker {

using property_hash_t = string_hash_t;

struct property_hash_def
{
    static constexpr property_hash_t begin = 14695981039346656037ull;
    static constexpr property_hash_t mod = 1099511628211ull;
};

template<std::size_t N>
struct property_id : string_id<property_hash_def, N>
{
    using base = string_id<property_hash_def, N>;
    using base::base;
};

template<std::size_t N>
property_id(const char (&)[N]) -> property_id<N>;

constexpr property_hash_t property_hash(std::string_view s)
{ return string_hash<property_hash_def>(s); }

namespace constant
{

constexpr property_id property_type_boolean = "boolean";
constexpr property_id property_type_size = "size";
constexpr property_id property_type_string = "string";
constexpr property_id property_type_string_list = "string_list";
constexpr property_id property_type_string_map = "string_map";
constexpr property_id property_type_string_pair = "string_pair";
constexpr property_id property_type_milliseconds = "milliseconds";
constexpr property_id property_type_seconds = "seconds";

}

using property_boolean_t = bool;
using property_size_t = size_t;
using property_string_t = std::string;
using property_string_list_t = std::vector<std::string>;
using property_string_map_t = std::map<std::string, std::string>;
using property_string_pair_t = std::pair<std::string, std::string>;
using property_milliseconds_t = std::chrono::milliseconds;
using property_seconds_t = std::chrono::seconds;

template<typename> struct property_type_id { };

template<> struct property_type_id<property_boolean_t> { static constexpr auto id = constant::property_type_boolean; };
template<> struct property_type_id<property_size_t> { static constexpr auto id = constant::property_type_size; };
template<> struct property_type_id<property_string_t> { static constexpr auto id = constant::property_type_string; };
template<> struct property_type_id<property_string_list_t> { static constexpr auto id = constant::property_type_string_list; };
template<> struct property_type_id<property_string_map_t> { static constexpr auto id = constant::property_type_string_map; };
template<> struct property_type_id<property_string_pair_t> { static constexpr auto id = constant::property_type_string_pair; };
template<> struct property_type_id<property_milliseconds_t> { static constexpr auto id = constant::property_type_milliseconds; };
template<> struct property_type_id<property_seconds_t> { static constexpr auto id = constant::property_type_seconds; };

template<auto Id>
struct property_base
{ static constexpr auto id = Id; };

template<auto Id>
struct property : property_base<Id> { };

template<auto id, typename PropertyValueT>
const typename property<id>::type & get_property(const PropertyValueT & value)
{
    if(const auto * ret = std::get_if<typename stoker::property<id>::type>(&value))
        return *ret;

    throw std::runtime_error("unexpected: invalid property type");
}

template<typename... Props>
struct property_registry {};

template<typename PropertyRegistryT>
class property_visitor;

template<typename FirstProp, typename... RestProps>
class property_visitor<property_registry<FirstProp, RestProps...>>
{
    template<typename PropT, typename... RemainingProps, typename PropertyValueT, typename VisitorFuncT>
    static auto visit_impl(PropertyValueT && value, property_hash_t hash, VisitorFuncT & func)
    {
        if(hash == PropT::id.hash())
            return std::invoke(func, PropT{ }, std::get<typename PropT::type>(value));
        else if constexpr (sizeof...(RemainingProps) > 0)
            return visit_impl<RemainingProps...>(value, hash, func);
        else
            throw std::runtime_error("unknown property hash: " + std::to_string(hash));
    }

    template<typename PropT, typename... RemainingProps, typename VisitorFuncT>
    static auto visit_impl(property_hash_t hash, VisitorFuncT & func)
    {
        if(hash == PropT::id.hash())
            return std::invoke(func, PropT{ });
        else if constexpr (sizeof...(RemainingProps) > 0)
            return visit_impl<RemainingProps...>(hash, func);
        else
            throw std::runtime_error("unknown property hash " + std::to_string(hash));
    }

public:
    template<typename PropertyValueT, typename VisitorFuncT>
    static auto visit(PropertyValueT && value, property_hash_t hash, VisitorFuncT && func)
    { return visit_impl<FirstProp, RestProps...>(value, hash, func); }

    template<typename VisitorFuncT>
    static auto visit(property_hash_t hash, VisitorFuncT && func)
    { return visit_impl<FirstProp, RestProps...>(hash, func); }
};

}

#endif // STOKER_PROPERTY_H
