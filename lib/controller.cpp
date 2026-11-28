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

#include "include/stoker/controller.h"
#include "session_internal.h"
#include "include/stoker/dbus_service.h"
#include "include/stoker/property.h"

#include "metacall/application.h"
#include "metacall/timer.h"

#include "_rapidjson_serializer/rapidjson_serializer.h"

#include <filesystem>
#include <fstream>

#include "dbus_adaptor.h"

#include "generated/controller_adaptor.h"

namespace stoker
{

namespace _dbus
{

constexpr size_t MAX_LOG_BAG_SIZE{ 25 };
constexpr std::chrono::milliseconds LOG_SEND_INTERVAL{ 250 };

using namespace stoker::constant;

template<>
sdbus::Variant to_variant<session::status_t>(const session::status_t & v)
{
    return to_variant(stoker::_utils::to_string(v));
}

template<>
sdbus::Variant to_variant<session::starting_policy_t>(const session::starting_policy_t & v)
{
    return to_variant(stoker::_utils::to_string(v));
}

template<>
sdbus::Variant to_variant<session::watchdog_policy_t>(const session::watchdog_policy_t & v)
{
    return to_variant(stoker::_utils::to_string(v));
}

template<>
session::starting_policy_t from_variant<session::starting_policy_t>(const sdbus::Variant & v)
{
    return _utils::to_enum<session::starting_policy_t>(v.get<std::string>());
}

template<>
session::watchdog_policy_t from_variant<session::watchdog_policy_t>(const sdbus::Variant & v)
{
    return _utils::to_enum<session::watchdog_policy_t>(v.get<std::string>());
}

class controller_adaptor_impl final : public metacall::object
                                    , public dbus_adaptor<io::github::ipariparipa::stoker::controller_adaptor>
{
    controller * m_ctrl;

    std::unordered_map<std::string, std::map<session*, std::weak_ptr<session>>> m_sender_sessions_subscriptions;
    std::unordered_map<session*, std::set<std::string>> m_session_senders_subscriptions;

    struct log_t
    {
        session * sess;
        session::io_channel_t ch;
        std::chrono::system_clock::time_point tp;
        std::string txt;
    };

    std::unordered_map<std::string, std::vector<log_t>> m_log_bags;

    std::shared_ptr<metacall::timer> m_log_flush_timer;

    void flush_logs()
    {
        for(auto & bag : m_log_bags)
            flush_logs(bag.first, bag.second);

        m_log_bags.clear();
    }

    void flush_logs(const std::string & sess_name)
    {
        if(auto it = m_log_bags.find(sess_name); it != m_log_bags.end())
            flush_logs(it->first, it->second);
    }

    void flush_logs(const std::string & sess_name, std::vector<log_t> & bag)
    {
        std::unordered_map<std::string, std::vector<const log_t *>> to_be_sent;

        for(const auto & log : bag)
            if(auto it = m_session_senders_subscriptions.find(log.sess); it != m_session_senders_subscriptions.end())
                for(const auto & sender : it->second)
                    to_be_sent[sender].push_back(&log);

        for(auto ll : to_be_sent)
        {
            std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>> entries;
            for(const auto & l : ll.second)
                entries.push_back({ static_cast<int32_t>(l->ch), l->tp.time_since_epoch().count(), std::vector<uint8_t>{ l->txt.begin(), l->txt.end() } });

            auto sign = this->getObject().createSignal(INTERFACE_NAME, "session_log");
            sign.setDestination(ll.first);
            sign << sess_name;
            sign << entries;
            sign.send();

            //emitSession_log(sess_name, entries);
        }

        bag.clear();
    }

    void set_session_fields(const std::shared_ptr<session> & sess, bool admin, const std::map<std::string, sdbus::Variant>& fields)
    {
        std::string _dir_hint;
        for(const auto & f : fields)
        {
#define _CHECK(op) if(!op) throw dbus_exception(dbus_exception::kind_t::operation_not_allowed, "cannot set poperty: " + f.first);
            switch(property_id(f.first))
            {
            case property_id(property_starting_policy):
                _CHECK(sess->set_property(property_starting_policy, admin, _dbus::from_variant<property<property_id(property_starting_policy)>::type>(f.second)));
                break;
            case property_id(property_user):
                _CHECK(sess->set_property(property_user, admin, _dbus::from_variant<property<property_id(property_user)>::type>(f.second)));
                break;
            case property_id(property_command):
                if(f.second.containsValueOfType<std::string>())
                    sess->set_property(property_command, admin, property<property_id(property_command)>::type{ _dbus::from_variant<std::string>(f.second) });
                else
                    _CHECK(sess->set_property(property_command, admin, _dbus::from_variant<property<property_id(property_command)>::type>(f.second)));
                break;
            case property_id(property_env_var):
                if(f.second.containsValueOfType<sdbus::Struct<std::string, std::string>>())
                {
                    const auto & v = _dbus::from_variant<sdbus::Struct<std::string, std::string>>(f.second);
                    sess->set_property(property_env_var, admin, property<property_id(property_env_var)>::type{ { std::get<0>(v), std::get<1>(v) } });
                }
                else
                    _CHECK(sess->set_property(property_env_var, admin, _dbus::from_variant<property<property_id(property_env_var)>::type>(f.second)));
                break;
            case property_id(property_run_dir):
                _CHECK(sess->set_property(property_run_dir, admin, _dbus::from_variant<property<property_id(property_run_dir)>::type>(f.second)));
                break;
            case property_id(property_watchdog_policy):
                _CHECK(sess->set_property(property_watchdog_policy, admin, _dbus::from_variant<property<property_id(property_watchdog_policy)>::type>(f.second)));
                break;
            case property_id(property_watchdog_restart_delay):
                _CHECK(sess->set_property(property_watchdog_restart_delay, admin, _dbus::from_variant<property<property_id(property_watchdog_restart_delay)>::type>(f.second)));
                break;
            case property_id(property_logging_saving_interval):
                _CHECK(sess->set_property(property_logging_saving_interval, admin, _dbus::from_variant<property<property_id(property_logging_saving_interval)>::type>(f.second)));
                break;
            case property_id(property_logging_saving_enabled):
                _CHECK(sess->set_property(property_logging_saving_enabled, admin, _dbus::from_variant<property<property_id(property_logging_saving_enabled)>::type>(f.second)));
                break;
            case property_id(property_logging_file):
                _CHECK(sess->set_property(property_logging_file, admin, _dbus::from_variant<property<property_id(property_logging_file)>::type>(f.second)));
                break;
            case property_id(property_log_cache_lines):
                _CHECK(sess->set_property(property_log_cache_lines, admin, _dbus::from_variant<property<property_id(property_log_cache_lines)>::type>(f.second)));
                break;
            case property_id(property_log_cache_auto_clear_enabled):
                _CHECK(sess->set_property(property_log_cache_auto_clear_enabled, admin, _dbus::from_variant<property<property_id(property_log_cache_auto_clear_enabled)>::type>(f.second)));
                break;
            case property_id(property_log_cache_auto_clear_delay):
                _CHECK(sess->set_property(property_log_cache_auto_clear_delay, admin, _dbus::from_variant<property<property_id(property_log_cache_auto_clear_delay)>::type>(f.second)));
                break;
            case property_id(property_stopping_abort):
                _CHECK(sess->set_property(property_stopping_abort, admin, _dbus::from_variant<property<property_id(property_stopping_abort)>::type>(f.second)));
                break;
            case property_id(property_stopping_auto_abort_enabled):
                _CHECK(sess->set_property(property_stopping_auto_abort_enabled, admin, _dbus::from_variant<property<property_id(property_stopping_auto_abort_enabled)>::type>(f.second)));
                break;
            case property_id(property_stopping_auto_abort_timeout):
                _CHECK(sess->set_property(property_stopping_auto_abort_timeout, admin, _dbus::from_variant<property<property_id(property_stopping_auto_abort_timeout)>::type>(f.second)));
                break;
            }
#undef _CHECK
            if(!_dir_hint.empty())
            {
                if(std::filesystem::path run_dir{ sess->get_property<property_id(property_run_dir)>(property_run_dir) }; run_dir.is_relative())
                    sess->set_property(property_run_dir, admin, _dir_hint + "/" + run_dir.string());
                if(std::filesystem::path log_file{ sess->get_property<property_id(property_logging_file)>(property_logging_file) }; log_file.is_relative())
                    sess->set_property(property_logging_file, admin, _dir_hint + "/" + log_file.string());
            }
        }
    }
public:
    controller_adaptor_impl(sdbus::IConnection & conn, controller * ctrl)
        : metacall::object(ctrl->app())
        , dbus_adaptor(conn)
        , m_ctrl(ctrl)
        , m_log_flush_timer(metacall::object::make<metacall::timer>(ctrl->app()))
    {
        app()->connect(m_log_flush_timer.get(), &metacall::timer::trigger, this, metacall::overload<>(&controller_adaptor_impl::flush_logs));
    }

    ~controller_adaptor_impl() /*final*/ = default;

    void add_log(const std::string & sess_name, session * sess, session::io_channel_t ch, std::chrono::system_clock::time_point tp, const std::string & txt)
    {
        auto & bag = m_log_bags[sess_name];
        bag.push_back({sess, ch, tp, txt});
        if(bag.size() >= MAX_LOG_BAG_SIZE)
            flush_logs(sess_name, bag);
        else if(!m_log_flush_timer->active())
            m_log_flush_timer->start(LOG_SEND_INTERVAL, 1);
    }

    void session_make(const std::string& name, const std::vector<uint8_t> & json, const std::map<std::string, sdbus::Variant>& fields, const bool& floating) final
    {
        auto sess = metacall::object::make<session>(floating, m_ctrl->app());

        bool admin;
        sess->set_property(constant::property_user, true, detect_user(&admin));

        if(!json.empty())
        {
            std::istringstream strm{ std::string{ json.begin(), json.end() } };
            if(!sess->load(strm, admin))
                throw dbus_exception(dbus_exception::kind_t::execution_error, "could not load session from json");
        }

        set_session_fields(sess, admin, fields);

        if(!m_ctrl->add_session(name, sess))
            throw dbus_exception(dbus_exception::kind_t::execution_error, "could not add new session");

        if(!sess->activate())
            throw dbus_exception(dbus_exception::kind_t::execution_error, "new session could not be activated");
    }

    std::vector<uint8_t> session_get_json(const std::string& name, const bool& pretty)
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        std::stringstream strm;
        if(!sess->save(strm, pretty))
            throw dbus_exception(dbus_exception::kind_t::not_found, "unexpected: could not save session data to json");

        std::string str = strm.str();
        return std::vector<uint8_t>{ str.begin(), str.end() };
    }

    void session_remove(const std::string & name) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        if(sess->status() == session::status_t::running)
            throw dbus_exception(dbus_exception::kind_t::execution_error, "session status: " + std::string{ _utils::to_string(sess->status()) });

        if(!m_ctrl->remove_session(admin ? std::string{ } : user, name))
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");
    }

    std::vector< std::map< std::string, sdbus::Variant > > session_list(const std::map< std::string, sdbus::Variant > & filter) final
    {
        bool admin;
        auto user = detect_user(&admin);

        std::vector< std::map< std::string, sdbus::Variant > > ret;

        m_ctrl->for_each_sessions(admin ? std::string() : user, [&](const std::string & name, const std::shared_ptr<session> & sess){
            if(auto it = filter.find("name"); it != filter.end() && it->second.get<std::string>() != name)
                return true;
            if(auto it = filter.find("user"); it != filter.end() && it->second.get<std::string>() != sess->get_property<property_id(property_user)>(property_user))
                return true;

            auto & data = ret.emplace_back();
            data["_name"] = to_variant(name);
            data["_status"] = to_variant(sess->status());
            data["_floating"] = to_variant(sess->floating());
            data[property_user] = to_variant(sess->get_property<property_id(property_user)>(property_user));
            data[property_run_dir] = to_variant(sess->get_property<property_id(property_run_dir)>(property_run_dir));
            data[property_starting_policy] = to_variant(sess->get_property<property_id(property_starting_policy)>(property_starting_policy));
            data[property_watchdog_policy] = to_variant(sess->get_property<property_id(property_watchdog_policy)>(property_watchdog_policy));
            data[property_watchdog_restart_delay] = to_variant(sess->get_property<property_id(property_watchdog_restart_delay)>(property_watchdog_restart_delay));
            data[property_logging_saving_interval] = to_variant(sess->get_property<property_id(property_logging_saving_interval)>(property_logging_saving_interval));
            data[property_logging_saving_enabled] = to_variant(sess->get_property<property_id(property_logging_saving_enabled)>(property_logging_saving_enabled));
            data[property_log_cache_lines] = to_variant(sess->get_property<property_id(property_log_cache_lines)>(property_log_cache_lines));
            data[property_logging_file] = to_variant(sess->get_property<property_id(property_logging_file)>(property_logging_file));
            data[property_command] = to_variant(sess->get_property<property_id(property_command)>(property_command));
            data[property_env_var] = to_variant(sess->get_property<property_id(property_env_var)>(property_env_var));
            data[property_stopping_abort] = to_variant(sess->get_property<property_id(property_stopping_abort)>(property_stopping_abort));
            data[property_stopping_auto_abort_timeout] = to_variant(sess->get_property<property_id(property_stopping_auto_abort_timeout)>(property_stopping_auto_abort_timeout));
            data[property_stopping_auto_abort_enabled] = to_variant(sess->get_property<property_id(property_stopping_auto_abort_enabled)>(property_stopping_auto_abort_enabled));
            data[property_log_cache_auto_clear_delay] = to_variant(sess->get_property<property_id(property_log_cache_auto_clear_delay)>(property_log_cache_auto_clear_delay));
            data[property_log_cache_auto_clear_enabled] = to_variant(sess->get_property<property_id(property_log_cache_auto_clear_enabled)>(property_log_cache_auto_clear_enabled));
            return true;
        });

        return ret;
    }

    void session_edit(const std::string & name, const std::vector<uint8_t>& json, const std::map<std::string, sdbus::Variant> & fields) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        if(sess->status() != session::status_t::ready)
            throw dbus_exception(dbus_exception::kind_t::execution_error, "session status: " + std::string{ _utils::to_string(sess->status()) });

        if(!json.empty())
        {
            std::istringstream strm{ std::string{ json.begin(), json.end() } };
            if(!sess->load(strm, admin))
                throw dbus_exception(dbus_exception::kind_t::execution_error, "could not load session from json");
        }

        set_session_fields(sess, admin, fields);

        if(!sess->floating() && !m_ctrl->save_session(name))
            throw dbus_exception(dbus_exception::kind_t::execution_error, "could not save the session");
    }

    void session_start(const std::string & name) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        if(sess->status() != session::status_t::ready)
            throw dbus_exception(dbus_exception::kind_t::execution_error, "session status: " + std::string{ _utils::to_string(sess->status()) });

        if(!sess->start())
            throw dbus_exception(dbus_exception::kind_t::execution_error, "session could not be started");
    }

    void session_stop(const std::string & name, const sdbus::Variant& arg) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        if(arg.containsValueOfType<int64_t>())
        {
            if(!sess->stop(from_variant<std::chrono::steady_clock::duration>(arg)))
                throw dbus_exception(dbus_exception::kind_t::execution_error, "session could not be stopped");
        }
        if(arg.containsValueOfType<bool>())
        {
            if(!sess->stop(arg.get<bool>()))
                throw dbus_exception(dbus_exception::kind_t::execution_error, "session could not be stopped");
        }
        else
            if(!sess->stop())
                throw dbus_exception(dbus_exception::kind_t::execution_error, "session could not be stopped");
    }

    void session_write(const std::string& name, const std::vector<uint8_t>& data) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        if(sess->status() == session::status_t::ready)
            throw dbus_exception(dbus_exception::kind_t::execution_error, "session status: " + std::string{ _utils::to_string(sess->status()) });

        if(!sess->write(std::string{ data.begin(), data.end() }))
            throw dbus_exception(dbus_exception::kind_t::execution_error, "cannot write to process input");
    }

    std::vector<sdbus::Struct<std::string, std::string, std::vector<std::string>, std::string>> session_get_property_schema(const std::string& name) final
    {
        bool admin;
        auto user = detect_user(&admin);

        std::vector<sdbus::Struct<std::string, std::string, std::vector<std::string>, std::string>> ret{
            { property_command, property_type_string, { }, "Command to start the process." },
            { property_command, property_type_string_list, { }, "Command arguments to start the process." },
            { property_run_dir, property_type_string, { }, "Running directory of the process." },
            { property_env_var, property_type_string_pair, { }, "Set environment variable for the process." },
            { property_env_var, property_type_string_map, { }, "Set environment variables for the process." },
            { property_watchdog_policy, property_type_watchdog_policy, { "none", "restart" }, "Session watchdog policy."},
            { property_watchdog_restart_delay, property_type_milliseconds, { }, "Delay before restarting the prrocess."},
            { property_stopping_abort, property_type_boolean, { }, "Stop the session always with aborting of the process."},
            { property_stopping_auto_abort_timeout, property_type_milliseconds, { }, "Timeout befor auto aborting is activated."},
            { property_stopping_auto_abort_enabled, property_type_boolean, { }, "Enable auto aborting of the process."},
            { property_logging_file, property_type_string, { }, "Path of the logfile."},
            { property_logging_saving_interval, property_type_milliseconds, { }, "Log flushing interval."},
            { property_logging_saving_enabled, property_type_boolean, { }, "Enable writing the logfile."},
            { property_log_cache_lines, property_type_size, { }, "Number of log lines to be cached."},
            { property_log_cache_auto_clear_delay, property_type_seconds, { }, "Delay of auto clearing the log cache of the session."},
            { property_log_cache_auto_clear_enabled, property_type_boolean, { }, "Enable auto clearing the log cache of the session."},
        };

        if(admin)
        {
            ret.push_back({ "user", property_type_string, { }, "The runner user."});
            ret.push_back({ "starting.policy", property_type_starting_policy, { "none", "auto_start" }, "Session starting policy."});
            return ret;
        }

        if(name.empty())
            return ret;

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        if(sess->get_property<property_id(property_starting_policy)>(property_starting_policy) == session::starting_policy_t::manual)
            return ret;

        return { };
    }

    std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>> session_get_all_logs(const std::string & name) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>> ret;
        sess->for_each_logs([&](session::io_channel_t ch, std::chrono::system_clock::time_point tp, const std::string & txt){
            ret.push_back({ static_cast<int32_t>(ch), tp.time_since_epoch().count(), std::vector<uint8_t>{ txt.begin(), txt.end() } });
            return true;
        });

        return ret;
    }

    void session_clear_logs(const std::string& name) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        flush_logs(name);

        if(!sess->clear_cached_logs())
            throw dbus_exception(dbus_exception::kind_t::not_found, "cannot clear log cache of th esession");
    }

    void session_subscribe(const std::string & name) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        auto sender = this->getObject().getCurrentlyProcessedMessage()->getSender();
        m_sender_sessions_subscriptions[sender][sess.get()] = sess;
        m_session_senders_subscriptions[sess.get()].insert(sender);
    }

    void session_unsubscribe(const std::string & name) final
    {
        bool admin;
        auto user = detect_user(&admin);

        auto sess = m_ctrl->get_session(admin ? std::string{ } : user, name);
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found");

        auto sender = this->getObject().getCurrentlyProcessedMessage()->getSender();

        if(auto it = m_sender_sessions_subscriptions.find(sender); it != m_sender_sessions_subscriptions.end())
        {
            for(const auto & s : it->second)
                if(auto it = m_session_senders_subscriptions.find(s.first); it != m_session_senders_subscriptions.end())
                {
                    it->second.erase(sender);
                    if(!it->second.size())
                        m_session_senders_subscriptions.erase(it);
                }

            m_sender_sessions_subscriptions.erase(it);
        }
    }
};

}

struct controller::_private
{
    _private(controller * that)
        : that(that)
    { }

    controller * that;
    std::unordered_map<std::string, const std::shared_ptr<session>> m_sessions;
    std::string m_sessions_dir{ "sessions" };
    bool m_auto_activate_sessions = true;
    bool m_auto_stop_sessions = true;

    bool m_exiting = false;

    class dbus_service_impl final : public dbus_service
    {
        controller * that;
        std::unique_ptr<_dbus::controller_adaptor_impl> controller_adaptor;
    public:
        dbus_service_impl(controller * that, space_t space, const std::string & service_name, const std::shared_ptr<metacall::application> & app)
            : dbus_service(space, service_name, app)
            , that(that)
        { }

        _dbus::controller_adaptor_impl * adaptor() const
        {
            return controller_adaptor.get();
        }

    protected:
        void connected(const dbus_service::conn_ref::ptr & conn) final
        {
            controller_adaptor = std::make_unique<_dbus::controller_adaptor_impl>(conn->get(), that);
        }

        void disconnected() final
        {
            controller_adaptor.reset();
        }
    };
    std::shared_ptr<dbus_service_impl> m_dbus;

    bool save_session(const std::string & name, const std::shared_ptr<session> & sess)
    {
        if(auto sess_dir = m_sessions_dir + "/" + name; std::filesystem::is_directory(sess_dir) ||
                                                        std::filesystem::create_directories(sess_dir))
        {
            if(std::ofstream file(sess_dir + "/session.json"); file.is_open())
                return sess->save(file);
            else
                that->error("could not write file: " + sess_dir + "/session.json");
        }
        else
            that->error("could not create session dir: " + sess_dir);

        return false;
    }

    bool set_default_log_file(const std::string & session_dir, const std::shared_ptr<session> & sess)
    {
        if(auto log_dir = session_dir + "/log"; !std::filesystem::is_directory(log_dir))
        {
            if(!std::filesystem::create_directories(log_dir))
            {
                that->error("could not create log dir: " + log_dir);
                return false;
            }
            else
                goto LOG_DIR_OK;
        }
        else LOG_DIR_OK:
            sess->base_log_file(log_dir + "/" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + ".log");

        return true;
    }

    void attach_session(const std::string & sess_name, const std::shared_ptr<session> & sess)
    {
        that->app()->connect(sess.get(), &session::error, that, &controller::error);
        that->app()->connect(sess.get(), &session::log, that, [this, s=sess.get(), sess_name](session::io_channel_t ch, std::chrono::system_clock::time_point tp, const std::string & txt){
            m_dbus->adaptor()->add_log(sess_name, s, ch, tp, txt);
        });
        that->app()->connect(sess.get(), &session::status_changed, that, [this,  s=sess.get()](session::status_t st){
            if(m_exiting && st == session::status_t::ready)
            {
                for(auto & sess : m_sessions)
                    if(sess.second->status() != session::status_t::ready)
                        return;

                that->quit();
            }
        });
    }
};

controller::controller(const std::shared_ptr<metacall::application> & app)
    : metacall::object(app)
    , p(new _private(this))
{ }

controller::~controller() = default;

bool controller::load(std::istream & strm)
{
    auto doc = _serializer::json::make_document();
    if(!doc->content(strm))
    {
        error("parse errror");
        return false;
    }

    if(!doc->is_object())
    {
        error("format errror");
        return false;
    }

    auto obj = doc->as_object();

    if(auto v = obj->member("sessions_dir"))
        _serializer::json::from_value(v, p->m_sessions_dir);

    if(auto v = obj->member("auto_activate_sessions"))
        _serializer::json::from_value(v, p->m_auto_activate_sessions);

    if(std::filesystem::exists(p->m_sessions_dir) && !std::filesystem::is_directory(p->m_sessions_dir))
    {
        error("sessions dir exists, but not a directory: " + p->m_sessions_dir);
        return false;
    }

    if(!std::filesystem::exists(p->m_sessions_dir) && !std::filesystem::create_directories(p->m_sessions_dir))
    {
        error("could not create sessions dir: " + p->m_sessions_dir);
        return false;
    }

    return true;
}

bool controller::save(std::ostream & strm)
{
    for(const auto & sess : p->m_sessions)
        if(!sess.second->floating())
            p->save_session(sess.first, sess.second);

    auto doc = _serializer::json::make_document();
    auto obj = doc->as_object();
    obj->add("sessions_dir", _serializer::json::to_value(doc, _serializer::json::make_value(doc), p->m_sessions_dir));
    obj->add("auto_activate_sessions", _serializer::json::to_value(doc, _serializer::json::make_value(doc), p->m_auto_activate_sessions));

    return doc->content(strm);
}

bool controller::save_session(const std::string & name)
{
    if(auto it = p->m_sessions.find(name); it != p->m_sessions.end())
        return p->save_session(name, it->second);

    return false;
}

bool controller::activate()
{
    p->m_dbus = metacall::object::make<_private::dbus_service_impl>(this, dbus_service::space_t::system, "io.github.ipariparipa.stoker", app());
    app()->connect(p->m_dbus.get(), &_private::dbus_service_impl::error, this, &controller::error);
    if(!p->m_dbus->start())
        error("could not initialize dbus connection");

    for(const auto & entry : std::filesystem::directory_iterator(p->m_sessions_dir))
        if(entry.is_directory())
            if(auto session_file = entry.path().string() + "/session.json"; std::filesystem::is_regular_file(session_file))
            {
                if(std::ifstream file(session_file); file.is_open())
                {
                    auto sess_name = entry.path().filename();

                    auto sess = metacall::object::make<session>(false, app());
                    p->attach_session(sess_name, sess);

                    p->set_default_log_file(entry.path(), sess);

                    if(sess->load(file, true))
                        p->m_sessions.insert({ sess_name, sess });
                }
                else
                    error("could not open file: " + session_file);
            }

    if(p->m_auto_activate_sessions)
        for(const auto & sess : p->m_sessions)
            sess.second->activate();

    return true;
}

std::shared_ptr<session> controller::remove_session(const std::string & name)
{ return remove_session({ }, name); }

std::shared_ptr<session> controller::remove_session(const std::string & user, const std::string & name)
{
    if(auto it = p->m_sessions.find(name); it != p->m_sessions.end() &&
                                            (user.empty() || it->second->get_property<property_id(constant::property_user)>(constant::property_user) == user))
    {
        auto sess = it->second;
        p->m_sessions.erase(it);

        if(auto sess_dir = p->m_sessions_dir + "/" + name; std::filesystem::is_directory(sess_dir))
            if(!std::filesystem::remove_all(sess_dir))
                error("could not remove session dir: " + sess_dir);

        return sess;
    }

    error("session not found: " + name);
    return { };
}

bool controller::add_session(const std::string & name, const std::shared_ptr<session> & sess)
{
    if(p->m_sessions.count(name))
    {
        error("session already exists: " + name);
        return false;
    }

    p->attach_session(name, sess);

    if(!sess->floating())
        p->set_default_log_file(p->m_sessions_dir + "/" + name, sess);

    p->m_sessions.insert({ name, sess });
    return !sess->floating() ? p->save_session(name, sess) : true;
}

std::shared_ptr<session> controller::get_session(const std::string & name)
{ return get_session({ }, name ); }

std::shared_ptr<session> controller::get_session(const std::string & user, const std::string & name)
{
    if(auto it = p->m_sessions.find(name); it != p->m_sessions.end() &&
       (user.empty() || it->second->get_property<property_id(constant::property_user)>(constant::property_user) == user))
        return it->second;

    error("session not found: " + name);
    return { };
}

bool controller::for_each_sessions(const std::string & user, std::function<bool(const std::string & name, const std::shared_ptr<session> &)> func) const
{
    for(const auto & sess : p->m_sessions)
        if((user.empty() || sess.second->get_property<property_id(constant::property_user)>(constant::property_user) == user) && !func(sess.first, sess.second))
            return false;

    return true;
}

void controller::do_exiting()
{
    p->m_exiting = true;

    if(p->m_auto_stop_sessions)
    {
        for(const auto & sess : p->m_sessions)
            sess.second->stop();
    }
    else
        quit();
}

//SIGNALS
void controller::error(const std::string & str)
{ app()->emit(this, &controller::error, str); }

void controller::quit()
{app()->emit(this, &controller::quit); }

}
