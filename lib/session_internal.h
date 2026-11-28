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

#ifndef STOKER_SESSION_INTERNAL_H
#define STOKER_SESSION_INTERNAL_H

#include "utils.h"

#include "include/stoker/session.h"

#include <stdexcept>

namespace stoker { namespace _utils
{

template<>
constexpr std::string_view to_string<session::status_t>(session::status_t v)
{
    switch(v)
    {
    case session::status_t::none:
        return "none";
    case session::status_t::ready:
        return "ready";
    case session::status_t::running:
        return "running";
    case session::status_t::stopped:
        return "stopped";
    }

    return { };
}

template<>
constexpr std::string_view to_string<session::starting_policy_t>(session::starting_policy_t v)
{
    switch(v)
    {
    case session::starting_policy_t::manual:
        return "manual";
    case session::starting_policy_t::auto_start:
        return "auto_start";
    }
    return { };
}

template<>
constexpr std::string_view to_string<session::watchdog_policy_t>(session::watchdog_policy_t v)
{
    switch(v)
    {
    case session::watchdog_policy_t::none:
        return "none";
    case session::watchdog_policy_t::restart:
        return "restart";
    }
    return { };
}


template<>
constexpr session::starting_policy_t to_enum<session::starting_policy_t>(std::string_view v)
{
    switch(string_type(v))
    {
    case string_type(""):
    case string_type("manual"):
        return session::starting_policy_t::manual;
    case string_type("auto_start"):
        return session::starting_policy_t::auto_start;
    }

    throw std::invalid_argument("invalid enum value");
}

template<>
constexpr session::watchdog_policy_t to_enum<session::watchdog_policy_t>(std::string_view v)
{
    switch(string_type(v))
    {
    case string_type(""):
    case string_type("none"):
        return session::watchdog_policy_t::none;
    case string_type("restart"):
        return session::watchdog_policy_t::restart;
    }

    throw std::invalid_argument("invalid enum value");
}

}}

#endif // STOKER_SESSION_INTERNAL_H
