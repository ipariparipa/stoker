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

#ifndef STOKER_SESSION_H
#define STOKER_SESSION_H

#include "common.h"
#include "session_properties.h"

#include "metacall/object.h"

#include <memory>
#include <vector>
#include <functional>
#include <map>
#include <string_view>
#include <variant>

namespace stoker
{

class session : public metacall::object
{
    struct _private;
    std::unique_ptr<_private> p;
public:
    session(bool floating, const std::string & owner, const std::shared_ptr<metacall::application> & app);
    ~session() override;

    enum class io_channel_t
    {
        stdin,
        stdout,
        stderr,
        log = 100,
    };

    enum class status_t
    {
        none,
        ready,
        running,
        stopped,
    };

    bool floating() const;
    std::string owner() const;

    bool load(std::istream &, const user_t &);
    bool save(std::ostream &, const user_t &, bool pretty = false);

    using property_t = std::variant<std::string, size_t, bool, std::vector<std::string>, std::map<std::string, std::string>,
                                    std::chrono::milliseconds, std::chrono::seconds,
                                    starting_policy_t, watchdog_policy_t>;

    bool check_property_setter(const std::string &name, const user_t & user) const;
    bool set_property(const std::string & name, const user_t & user, const property_t &);
    inline bool set_property(const std::string_view & name, const user_t & user, const property_t & v)
    { return set_property(std::string{ name }, user, v); }

    const property_t & get_property(const std::string & name) const;

    template<property_id id>
    constexpr const typename property<id>::type & get_property(std::string_view name) const
    { return stoker::get_property<id>(get_property(std::string{ name })); }

    template<property_id id>
    constexpr const typename property<id>::type & get_property() const
    { return stoker::get_property<id>(get_property(std::string{ id.str() })); }

    bool for_each_properties(const user_t & user, std::function<bool(const std::string_view & name, const property_t & value)>) const;

    bool for_each_properties(const user_t & user, std::function<bool(const std::string_view & name, const property_t & value, bool has_setter, const std::vector<property_t> & available, const std::string_view & description)>) const;

    void base_log_file(const std::string &);

    bool for_each_logs(std::function<bool(io_channel_t, std::chrono::system_clock::time_point, const std::string&)>) const;
    bool flush_logs();
    void clear_cached_logs();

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

}

#endif // STOKER_SESSION_H
