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

#ifndef STOKER_SESSION_H
#define STOKER_SESSION_H

#include "property.h"

#include "metacall/object.h"

#include <memory>
#include <vector>
#include <functional>
#include <map>
#include <string_view>
#include <variant>
#include <stdexcept>

namespace stoker
{

namespace constant
{

constexpr const char * property_user = "user";
constexpr const char * property_command = "command";
constexpr const char * property_run_dir = "run_dir";
constexpr const char * property_env_var = "env_var";
constexpr const char * property_starting_policy = "starting.policy";
constexpr const char * property_watchdog_policy = "watchdog.policy";
constexpr const char * property_watchdog_restart_delay = "watchdog.restart_delay";
constexpr const char * property_stopping_abort = "stopping.abort";
constexpr const char * property_stopping_auto_abort_enabled = "stopping.auto_abort_enabled";
constexpr const char * property_stopping_auto_abort_timeout = "stopping.auto_abort_timeout";
constexpr const char * property_logging_file = "logging.file";
constexpr const char * property_logging_saving_enabled = "logging.saving_enabled";
constexpr const char * property_logging_saving_interval = "logging.saving_interval";
constexpr const char * property_log_cache_lines = "log_cache.lines";
constexpr const char * property_log_cache_auto_clear_enabled = "log_cache.auto_clear_enabled";
constexpr const char * property_log_cache_auto_clear_delay = "log_cache.auto_clear_delay";

constexpr const char * property_type_watchdog_policy = "string:watchdog_policy";
constexpr const char * property_type_starting_policy = "string:starting_policy";

}

class session : public metacall::object
{
    struct _private;
    std::unique_ptr<_private> p;
public:
    session(bool floating, const std::shared_ptr<metacall::application> & app);
    ~session() override;

    enum class io_channel_t
    {
        stdin,
        stdout,
        stderr,
        log = 100,
    };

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

    enum class status_t
    {
        none,
        ready,
        running,
        stopped,
    };

    bool floating() const;

    bool load(std::istream &, bool admin);
    bool save(std::ostream &, bool pretty = false);

    using property_t = std::variant<std::string, size_t, bool, std::vector<std::string>, std::map<std::string, std::string>,
                                    std::chrono::milliseconds, std::chrono::seconds,
                                    starting_policy_t, watchdog_policy_t>;

    bool set_property(const std::string & name,  bool admin, const property_t &);
    const property_t & get_property(const std::string & name);

    template<property_id_t id>
    constexpr
    const typename property<id>::type & get_property(std::string_view name)
    { return stoker::get_property<id>(get_property(std::string{ name })); }

    void base_log_file(const std::string &);

    bool for_each_logs(std::function<bool(io_channel_t, std::chrono::system_clock::time_point, const std::string&)>) const;
    bool flush_logs();
    bool clear_cached_logs();

    bool activate();
    bool start();
    bool stop(bool abort = false);
    bool stop(std::chrono::steady_clock::duration timeout);

    bool write(const std::string & data);

    status_t status() const;

//SIGNALS
    void status_changed(status_t);
    void started();
    void log(io_channel_t, std::chrono::system_clock::time_point, const std::string &);
    void ended(int retval);
    void aborted();
    void error(const std::string & str);
};

template<> struct property<property_id(constant::property_user)> { using type = std::string; };
template<> struct property<property_id(constant::property_command)> { using type = std::vector<std::string>; };
template<> struct property<property_id(constant::property_run_dir)> { using type = std::string; };
template<> struct property<property_id(constant::property_env_var)> { using type = std::map<std::string, std::string>; };
template<> struct property<property_id(constant::property_starting_policy)> { using type = session::starting_policy_t; };
template<> struct property<property_id(constant::property_watchdog_policy)> { using type = session::watchdog_policy_t; };
template<> struct property<property_id(constant::property_watchdog_restart_delay)> { using type = std::chrono::milliseconds; };
template<> struct property<property_id(constant::property_stopping_abort)> { using type = bool; };
template<> struct property<property_id(constant::property_stopping_auto_abort_enabled)> { using type = bool; };
template<> struct property<property_id(constant::property_stopping_auto_abort_timeout)> { using type = std::chrono::milliseconds; };
template<> struct property<property_id(constant::property_logging_file)> { using type = std::string; };
template<> struct property<property_id(constant::property_logging_saving_enabled)> { using type = bool; };
template<> struct property<property_id(constant::property_logging_saving_interval)> { using type = std::chrono::milliseconds; };
template<> struct property<property_id(constant::property_log_cache_lines)> { using type = size_t; };
template<> struct property<property_id(constant::property_log_cache_auto_clear_enabled)> { using type = bool; };
template<> struct property<property_id(constant::property_log_cache_auto_clear_delay)> { using type = std::chrono::seconds; };

}

#endif // STOKER_SESSION_H
