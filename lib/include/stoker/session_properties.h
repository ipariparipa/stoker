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

#ifndef STOKER_SESSION_PROPERTIES_H
#define STOKER_SESSION_PROPERTIES_H

#include "property.h"

namespace stoker
{

namespace constant
{

constexpr property_id property_type_watchdog_policy = "string:watchdog_policy";
constexpr property_id property_type_starting_policy = "string:starting_policy";

constexpr property_id property_user = "user";
constexpr property_id property_command = "command";
constexpr property_id property_run_dir = "run_dir";
constexpr property_id property_env_var = "env_var";
constexpr property_id property_starting_policy = "starting.policy";
constexpr property_id property_watchdog_policy = "watchdog.policy";
constexpr property_id property_watchdog_restart_delay = "watchdog.restart_delay";
constexpr property_id property_stopping_abort = "stopping.abort";
constexpr property_id property_stopping_auto_abort_enabled = "stopping.auto_abort_enabled";
constexpr property_id property_stopping_auto_abort_timeout = "stopping.auto_abort_timeout";
constexpr property_id property_logging_file = "logging.file";
constexpr property_id property_logging_saving_enabled = "logging.saving_enabled";
constexpr property_id property_logging_saving_interval = "logging.saving_interval";
constexpr property_id property_log_cache_lines = "log_cache.lines";
constexpr property_id property_log_cache_auto_clear_enabled = "log_cache.auto_clear_enabled";
constexpr property_id property_log_cache_auto_clear_delay = "log_cache.auto_clear_delay";

}

enum class watchdog_policy_t
{
    none,
    restart,
};

enum class starting_policy_t
{
    manual,
    auto_start,
};

template<> struct property_type_id<starting_policy_t> { static constexpr auto id = constant::property_type_starting_policy; };
template<> struct property_type_id<watchdog_policy_t> { static constexpr auto id = constant::property_type_watchdog_policy; };

template<> struct property<constant::property_user> : property_base<constant::property_user> { using type = property_string_t; };
template<> struct property<constant::property_command> : property_base<constant::property_command> { using type = property_string_list_t; };
template<> struct property<constant::property_run_dir> : property_base<constant::property_run_dir> { using type = property_string_t; };
template<> struct property<constant::property_env_var> : property_base<constant::property_env_var> { using type = property_string_map_t; };
template<> struct property<constant::property_starting_policy> : property_base<constant::property_starting_policy> { using type = starting_policy_t; };
template<> struct property<constant::property_watchdog_policy> : property_base<constant::property_watchdog_policy> { using type = watchdog_policy_t; };
template<> struct property<constant::property_watchdog_restart_delay> : property_base<constant::property_watchdog_restart_delay> { using type = property_milliseconds_t; };
template<> struct property<constant::property_stopping_abort> : property_base<constant::property_stopping_abort> { using type = property_boolean_t; };
template<> struct property<constant::property_stopping_auto_abort_enabled> : property_base<constant::property_stopping_auto_abort_enabled> { using type = property_boolean_t; };
template<> struct property<constant::property_stopping_auto_abort_timeout> : property_base<constant::property_stopping_auto_abort_timeout> { using type = property_milliseconds_t; };
template<> struct property<constant::property_logging_file> : property_base<constant::property_logging_file> { using type = property_string_t; };
template<> struct property<constant::property_logging_saving_enabled> : property_base<constant::property_logging_saving_enabled> { using type = property_boolean_t; };
template<> struct property<constant::property_logging_saving_interval> : property_base<constant::property_logging_saving_interval> { using type = property_milliseconds_t; };
template<> struct property<constant::property_log_cache_lines> : property_base<constant::property_log_cache_lines> { using type = size_t; };
template<> struct property<constant::property_log_cache_auto_clear_enabled> : property_base<constant::property_log_cache_auto_clear_enabled> { using type = property_boolean_t; };
template<> struct property<constant::property_log_cache_auto_clear_delay> : property_base<constant::property_log_cache_auto_clear_delay> { using type = property_seconds_t; };

using session_properties = property_registry<
    property<constant::property_user>,
    property<constant::property_command>,
    property<constant::property_run_dir>,
    property<constant::property_env_var>,
    property<constant::property_starting_policy>,
    property<constant::property_watchdog_policy>,
    property<constant::property_watchdog_restart_delay>,
    property<constant::property_stopping_abort>,
    property<constant::property_stopping_auto_abort_enabled>,
    property<constant::property_stopping_auto_abort_timeout>,
    property<constant::property_logging_file>,
    property<constant::property_logging_saving_enabled>,
    property<constant::property_logging_saving_interval>,
    property<constant::property_log_cache_lines>,
    property<constant::property_log_cache_auto_clear_enabled>,
    property<constant::property_log_cache_auto_clear_delay>
>;
}

#endif // STOKER_SESSION_PROPERTIES_H
