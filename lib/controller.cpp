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

#include "include/stoker/controller.h"
#include "include/stoker/dbus_service.h"
#include "include/stoker/property.h"
#include "include/stoker/session.h"

#include "metacall/application.h"
#include "metacall/timer.h"

#include "_rapidjson_serializer/rapidjson_serializer.h"

#include <filesystem>
#include <fstream>

#include "dbus_adaptor.h"
#include "session_internal.h"

#include "generated/controller_adaptor.h"

#include <iostream>

namespace stoker
{

namespace
{

std::string to_string(const controller::session_name_t & name)
{ return (name.owner.empty() ? "(empty)/" : name.owner + "/") + name.name; }

}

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
sdbus::Variant to_variant<starting_policy_t>(const starting_policy_t & v)
{
    return to_variant(stoker::_utils::to_string(v));
}

template<>
sdbus::Variant to_variant<watchdog_policy_t>(const watchdog_policy_t & v)
{
    return to_variant(stoker::_utils::to_string(v));
}

template<typename T>
sdbus::Variant to_variant(const std::string_view & name, const T & v);

template<>
sdbus::Variant to_variant<session::property_t>(const std::string_view & name, const session::property_t & value)
{
    return property_visitor<session_properties>::visit(value, property_hash(name), [](const auto & prop, const auto & value){
        (void)prop;
        return to_variant(value);
    });
}

std::string_view to_type_name(const std::string_view & name)
{
    return property_visitor<session_properties>::visit(property_hash(name), [](const auto && prop){
        using PropT = std::decay_t<decltype(prop)>;
        return property_type_id<typename PropT::type>::id.str();
    });
}

template<>
starting_policy_t from_variant<starting_policy_t>(const sdbus::Variant & v)
{
    return _utils::to_enum<starting_policy_t>(v.get<std::string>());
}

template<>
watchdog_policy_t from_variant<watchdog_policy_t>(const sdbus::Variant & v)
{
    return _utils::to_enum<watchdog_policy_t>(v.get<std::string>());
}

controller::session_name_t to_session_name(const std::string & str)
{
    if(auto p = str.find("/"); p != std::string::npos)
        return { str.substr(0, p), str.substr(++p) };

    return { { }, str };
}

class controller_adaptor_impl final : public metacall::object
                                    , public dbus_adaptor<org::codeberg::ipariparipa::stoker::controller_adaptor>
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

    void set_session_fields(const std::shared_ptr<session> & sess, const user_t & user, const std::map<std::string, sdbus::Variant>& fields)
    {
        for(auto & f : fields)
            if(property_hash(f.first) != property_id{ "_dir_hint" })
                if(!sess->check_property_setter(f.first, user))
                    throw dbus_exception(dbus_exception::kind_t::operation_not_allowed, "cannot set poperty: " + f.first);

        std::string _dir_hint;
        for(const auto & f : fields)
            if(property_hash(f.first) == property_id{ "_dir_hint" })
                _dir_hint = _dbus::from_variant<std::string>(f.second);
            else
                try
                {
                    property_visitor<session_properties>::visit(property_hash(f.first), [&](const auto && prop){
                        using PropT = std::decay_t<decltype(prop)>;
                        if(!sess->set_property(PropT::id.str(), user, _dbus::from_variant<typename PropT::type>(f.second)))
                            throw dbus_exception(dbus_exception::kind_t::execution_error, "unexpected: cannot set poperty: " + f.first);
                    });
                }
                catch(std::runtime_error & ex)
                { throw dbus_exception(dbus_exception::kind_t::execution_error, std::string{ "unexpected error: " } + ex.what() + f.first); }

        if(!_dir_hint.empty())
        {
            if(std::filesystem::path run_dir{ sess->get_property<property_run_dir>() }; run_dir.is_relative())
                sess->set_property(property_run_dir, user, _dir_hint + "/" + run_dir.string());
            if(std::filesystem::path log_file{ sess->get_property<property_logging_file>() }; log_file.is_relative())
                sess->set_property(property_logging_file, user, _dir_hint + "/" + log_file.string());
        }
    }

    std::pair<controller::session_name_t, std::shared_ptr<session>> get_session(const user_t user, const controller::session_name_t name)
    {
        if(std::pair<controller::session_name_t, std::shared_ptr<session>> ret; m_ctrl->for_each_sessions(user, name, [&](const controller::session_name_t & name, const std::shared_ptr<session> & sess){
            if(ret.second)
                return false;

            ret = { name, sess };
            return true;
        }))
            return ret;
        else
            throw dbus_exception(dbus_exception::kind_t::operation_not_allowed, "session identification is ambiguous");

        return { };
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

    ~controller_adaptor_impl() final = default;

    void add_log(const controller::session_name_t & sess_name, session * sess, session::io_channel_t ch, std::chrono::system_clock::time_point tp, const std::string & txt)
    {
        auto name = to_string(sess_name);
        auto & bag = m_log_bags[name];
        bag.push_back({sess, ch, tp, txt});
        if(bag.size() >= MAX_LOG_BAG_SIZE)
            flush_logs(name, bag);
        else if(!m_log_flush_timer->active())
            m_log_flush_timer->start(LOG_SEND_INTERVAL, 1);
    }

    void session_make(const std::string& name, const std::vector<uint8_t> & json, const std::map<std::string, sdbus::Variant>& fields, const bool& floating) final
    {
        auto user = detect_user();

        auto sess = metacall::object::make<session>(floating, user.name, m_ctrl->app());
        sess->set_property(constant::property_user, user, user.name);

        if(!json.empty())
        {
            std::istringstream strm{ std::string{ json.begin(), json.end() } };
            if(!sess->load(strm, user))
                throw dbus_exception(dbus_exception::kind_t::execution_error, "could not load session from json");
        }

        auto sess_name = to_session_name(name);
        if(sess_name.owner.empty())
            sess_name.owner = user.name;

        set_session_fields(sess, user, fields);

        if(!m_ctrl->add_session(sess_name, sess))
            throw dbus_exception(dbus_exception::kind_t::execution_error, "could not add new session: " + to_string(sess_name));

        if(!sess->activate())
            throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess_name) + "] new session could not be activated");
    }

    std::vector<uint8_t> session_get_json(const std::string& name, const bool& pretty)
    {
        auto user = detect_user();

        auto sess = get_session(user, to_session_name(name));
        if(!sess.second)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        std::stringstream strm;
        if(!sess.second->save(strm, user, pretty))
            throw dbus_exception(dbus_exception::kind_t::not_found, "[" + to_string(sess.first) + "] unexpected: could not save session to json");

        std::string str = strm.str();
        return std::vector<uint8_t>{ str.begin(), str.end() };
    }

    void session_remove(const std::string & name) final
    {
        auto user = detect_user();

        auto sess = get_session(user, to_session_name(name));
        if(!sess.second)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        if(sess.second->status() == session::status_t::running)
            throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess.first) + "] invalid session status: " + std::string{ _utils::to_string(sess.second->status()) });

        if(!m_ctrl->remove_session(user, sess.first))
            throw dbus_exception(dbus_exception::kind_t::not_found, "[" + to_string(sess.first) + "] unable to remove session");
    }

    std::vector< std::map< std::string, sdbus::Variant > > session_list(const std::map< std::string, sdbus::Variant > & filter) final
    {
        auto user = detect_user();

        std::string filter_user;
        controller::session_name_t filter_session_name;
        if(auto it = filter.find("name"); it != filter.end())
            filter_session_name = to_session_name(it->second.get<std::string>());
        if(auto it = filter.find("owner"); it != filter.end())
            filter_session_name.owner = it->second.get<std::string>();
        if(auto it = filter.find("user"); it != filter.end())
            filter_user = it->second.get<std::string>();

        if(std::vector< std::map< std::string, sdbus::Variant > > ret;
            m_ctrl->for_each_sessions(user, filter_session_name, [&](const controller::session_name_t & name, const std::shared_ptr<session> & sess){
                if(!filter_user.empty() && filter_user != sess->get_property<property_user>())
                    return true;

                auto & data = ret.emplace_back();
                data["_owner"] = to_variant(name.owner);
                data["_name"] = to_variant(name.name);
                data["_status"] = to_variant(sess->status());
                data["_floating"] = to_variant(sess->floating());
                return sess->for_each_properties(user, [&](const std::string_view & name, const session::property_t & value){
                    data[std::string{ name }] = to_variant(name, value);
                    return true;
            });
        }))
            return ret;

        return { };
    }

    void session_edit(const std::string & name, const std::vector<uint8_t>& json, const std::map<std::string, sdbus::Variant> & fields) final
    {
        auto user = detect_user();

        auto sess = get_session(user, to_session_name(name));
        if(!sess.second)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        if(sess.second->status() != session::status_t::ready)
            throw dbus_exception(dbus_exception::kind_t::operation_not_allowed, "[" + to_string(sess.first) + "] invalid session status: " + std::string{ _utils::to_string(sess.second->status()) });

        if(!json.empty())
        {
            std::istringstream strm{ std::string{ json.begin(), json.end() } };
            if(!sess.second->load(strm, user))
                throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess.first) + "] could not load session from json");
        }

        set_session_fields(sess.second, user, fields);

        if(!m_ctrl->save_session(user, sess.first))
            throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess.first) + "] could not save the session");
    }

    void session_start(const std::string & name) final
    {
        auto sess = get_session(detect_user(), to_session_name(name));
        if(!sess.second)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        if(sess.second->status() != session::status_t::ready)
            throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess.first) + "] invalid session status: " + std::string{ _utils::to_string(sess.second->status()) });

        if(!sess.second->start())
            throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess.first) + "] session could not be started");
    }

    void session_stop(const std::string & name, const sdbus::Variant& arg) final
    {
        auto sess = get_session(detect_user(), to_session_name(name));
        if(!sess.second)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        if(arg.containsValueOfType<int64_t>())
        {
            if(!sess.second->stop(from_variant<std::chrono::steady_clock::duration>(arg)))
                goto ERROR;
        }
        if(arg.containsValueOfType<bool>())
        {
            if(!sess.second->stop(arg.get<bool>()))
                goto ERROR;
        }
        else
            if(!sess.second->stop())
            ERROR:
                throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess.first) + "] session could not be stopped");
    }

    void session_write(const std::string& name, const std::vector<uint8_t>& data) final
    {
        auto sess = get_session(detect_user(), to_session_name(name));
        if(!sess.second)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        if(sess.second->status() == session::status_t::ready)
            throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess.first) + "] invlid session status: " + std::string{ _utils::to_string(sess.second->status()) });

        if(!sess.second->write(std::string{ data.begin(), data.end() }))
            throw dbus_exception(dbus_exception::kind_t::execution_error, "[" + to_string(sess.first) + "] cannot write to process input");
    }

    std::vector<sdbus::Struct<std::string, std::string, bool, std::vector<sdbus::Variant>, std::string>> session_get_property_schema(const std::string& name) final
    {
        auto user = detect_user();

        std::shared_ptr<session> sess;

        if(!name.empty())
        {
            if(!(sess = get_session(user, to_session_name(name)).second))
                throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);
        }
        else
            sess = std::make_shared<session>(true, user.name, app()); // make an unnamed temorary session for the given user

        std::vector<sdbus::Struct<std::string, std::string, bool, std::vector<sdbus::Variant>, std::string>> ret;
        sess->for_each_properties(user, [&](const std::string_view & name, const session::property_t &, bool has_setter, const std::vector<session::property_t> & available, const std::string_view & description){
            std::vector<sdbus::Variant> dbus_available;
            for(const auto & v : available)
                dbus_available.push_back(to_variant(name, v));

            auto type_name = to_type_name(name);
            ret.push_back({ std::string{ name }, std::string{ type_name }, has_setter, dbus_available, std::string{ description } });
            switch(property_hash(type_name))
            {
            case property_id(constant::property_type_string_list):
                ret.push_back({ std::string{ name }, std::string{ constant::property_type_string.str() }, has_setter, dbus_available, std::string{ description } });
                break;
            case property_id(constant::property_type_string_map):
                ret.push_back({ std::string{ name }, std::string{ constant::property_type_string_pair.str() }, has_setter, dbus_available, std::string{ description } });
                break;
            }

            return true;
        });

        return ret;
    }

    std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>> session_get_all_logs(const std::string & name) final
    {
        auto sess = get_session(detect_user(), to_session_name(name));
        if(!sess.second)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>> ret;
        sess.second->for_each_logs([&](session::io_channel_t ch, std::chrono::system_clock::time_point tp, const std::string & txt){
            ret.push_back({ static_cast<int32_t>(ch), tp.time_since_epoch().count(), std::vector<uint8_t>{ txt.begin(), txt.end() } });
            return true;
        });

        return ret;
    }

    void session_clear_logs(const std::string& name) final
    {
        auto sess = get_session(detect_user(), to_session_name(name));
        if(!sess.second)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        flush_logs(to_string(sess.first));

        sess.second->clear_cached_logs();
    }

    void session_subscribe(const std::string & name) final
    {
        auto sess = get_session(detect_user(), to_session_name(name)).second;
        if(!sess)
            throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

        auto sender = this->getObject().getCurrentlyProcessedMessage()->getSender();
        m_sender_sessions_subscriptions[sender][sess.get()] = sess;
        m_session_senders_subscriptions[sess.get()].insert(sender);
    }

    void session_unsubscribe(const std::string & name) final
    {
        auto sender = this->getObject().getCurrentlyProcessedMessage()->getSender();

        if(name.empty())
        {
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
        else
        {
            auto sess = get_session(detect_user(), to_session_name(name));
            if(!sess.second)
                throw dbus_exception(dbus_exception::kind_t::not_found, "session not found: " + name);

            if(auto it = m_sender_sessions_subscriptions.find(sender); it != m_sender_sessions_subscriptions.end())
                if(auto sess_it = it->second.find(sess.second.get()); sess_it != it->second.end())
                {
                    it->second.erase(sess_it);
                    if(!it->second.size())
                        m_sender_sessions_subscriptions.erase(it);
                }

            if(auto it = m_session_senders_subscriptions.find(sess.second.get()); it != m_session_senders_subscriptions.end())
                if(auto sndr_it = it->second.find(sender); sndr_it != it->second.end())
                {
                    it->second.erase(sndr_it);
                    if(!it->second.size())
                        m_session_senders_subscriptions.erase(it);
                }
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
    std::unordered_map<std::string, std::unordered_map<std::string, const std::shared_ptr<session>>> m_sessions;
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

    bool save_session(const session_name_t & name, const std::shared_ptr<session> & sess)
    {
        if(auto sess_dir = m_sessions_dir + "/" + sess->owner() + "/" + name.name; std::filesystem::is_directory(sess_dir) ||
                                                        std::filesystem::create_directories(sess_dir))
        {
            if(std::ofstream file(sess_dir + "/session.json"); file.is_open())
                return sess->save(file, { { }, true });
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

    void attach_session(const session_name_t & name, const std::shared_ptr<session> & sess)
    {
        that->app()->connect(sess.get(), &session::error, that, &controller::error);
        that->app()->connect(sess.get(), &session::log, that, [this, s=sess.get(), sess_name = session_name_t{ sess->owner(), name.name }](session::io_channel_t ch, std::chrono::system_clock::time_point tp, const std::string & txt){
            m_dbus->adaptor()->add_log(sess_name, s, ch, tp, txt);
        });
        that->app()->connect(sess.get(), &session::status_changed, that, [this,  s=sess.get()](session::status_t st){
            if(m_exiting && st == session::status_t::ready)
            {
                for(auto & owners : m_sessions)
                    for(auto & sess : owners.second)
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
    for(const auto & owner : p->m_sessions)
        for(const auto & sess : owner.second)
            if(!sess.second->floating())
                p->save_session({ owner.first, sess.first }, sess.second);

    auto doc = _serializer::json::make_document();
    auto obj = doc->as_object();
    obj->add("sessions_dir", _serializer::json::to_value(doc, _serializer::json::make_value(doc), p->m_sessions_dir));
    obj->add("auto_activate_sessions", _serializer::json::to_value(doc, _serializer::json::make_value(doc), p->m_auto_activate_sessions));

    return doc->content(strm);
}

bool controller::save_session(const user_t & user, const session_name_t & name)
{
    if(auto sess = get_session(user, name))
        return sess->floating() ? true : p->save_session(name, sess);

    return false;
}

bool controller::activate()
{
    p->m_dbus = metacall::object::make<_private::dbus_service_impl>(this, dbus_service::space_t::system, "org.codeberg.ipariparipa.stoker", app());
    app()->connect(p->m_dbus.get(), &_private::dbus_service_impl::error, this, &controller::error);
    if(!p->m_dbus->start())
        error("could not initialize dbus connection");

    if(!std::filesystem::exists(p->m_sessions_dir))
        if(!std::filesystem::create_directories(p->m_sessions_dir))
        {
            error("could not create sessions dir: " + p->m_sessions_dir);
            return false;
        }

    for(const auto & owner : std::filesystem::directory_iterator(p->m_sessions_dir))
        for(const auto & entry : std::filesystem::directory_iterator(owner))
            if(entry.is_directory())
                if(auto session_file = entry.path().string() + "/session.json"; std::filesystem::is_regular_file(session_file))
                {
                    if(std::ifstream file(session_file); file.is_open())
                    {
                        session_name_t sess_name{ owner.path().filename(), entry.path().filename() };

                        auto sess = metacall::object::make<session>(false, sess_name.owner, app());
                        p->attach_session(sess_name, sess);

                        p->set_default_log_file(entry.path(), sess);

                        if(sess->load(file, { { }, true }))
                            p->m_sessions[sess_name.owner].insert({ sess_name.name, sess });
                    }
                    else
                        error("could not open file: " + session_file);
                }

    if(p->m_auto_activate_sessions)
        for(const auto & owner : p->m_sessions)
            for(const auto & sess : owner.second)
                sess.second->activate();

    return true;
}

std::shared_ptr<session> controller::remove_session(const session_name_t & name)
{ return remove_session({ { }, false }, name); }

std::shared_ptr<session> controller::remove_session(const user_t & user, const session_name_t & name)
{
    if(!user.admin && user.name != name.owner)
    {
        error("unable to remove session: " + to_string(name));
        return { };
    }

    std::shared_ptr<session> sess;
    if(auto it_o = p->m_sessions.find(name.owner); it_o != p->m_sessions.end())
        if(auto it = it_o->second.find(name.name); it != it_o->second.end())
        {
            sess = it->second;
            if(it_o->second.size() > 1)
                it_o->second.erase(it);
            else
                p->m_sessions.erase(it_o);
        }

    if(sess)
        return sess;

    error("session not found: " + to_string(name));
    return { };
}

bool controller::add_session(const session_name_t & name, const std::shared_ptr<session> & sess)
{
    if(name.owner.empty())
    {
        error("session owner cannot be empty: " + name.name);
        return false;
    }

    if(p->m_sessions[name.owner].count(name.name))
    {
        error("session already exists: " + to_string(session_name_t{ sess->owner(),  name.name }));
        return false;
    }

    p->attach_session(name, sess);

    if(!sess->floating())
        p->set_default_log_file(p->m_sessions_dir + "/" + sess->owner() + "/" + name.name, sess);

    p->m_sessions[name.owner].insert({ name.name, sess });
    return !sess->floating() ? p->save_session(name, sess) : true;
}

std::shared_ptr<session> controller::get_session(const session_name_t & name)
{ return get_session({ }, name ); }

std::shared_ptr<session> controller::get_session(const user_t & user, const session_name_t & name)
{
  if(auto it_o = p->m_sessions.find(name.owner); it_o != p->m_sessions.end())
        if(auto it = it_o->second.find(name.name); it != it_o->second.end())
        {
            if(user.admin || user.name.empty() || it_o->first == user.name ||
                it->second->get_property<constant::property_user>() == user.name)
                return it->second;
            else
                error("unable to get session: " + to_string(name));
        }

    error("session not found: " + to_string(name));
    return { };
}

bool controller::for_each_sessions(const user_t &user, std::function<bool(const session_name_t & name, const std::shared_ptr<session> &)> func) const
{
    return for_each_sessions(user, { }, func);
}

bool controller::for_each_sessions(const user_t & user, const session_name_t & name, std::function<bool(const session_name_t & name, const std::shared_ptr<session> &)> func) const
{
    auto handle_sessions = [&](const std::unordered_map<std::string, const std::shared_ptr<session>> & sess_map) {

        auto handle = [&](const std::string & name, const std::shared_ptr<session> & sess) {
            if(auto sess_owner = sess->owner();
               (user.admin || user.name.empty() ||
                sess_owner == user.name ||
                sess->get_property<constant::property_user>() == user.name) &&
               !func({ sess_owner, name }, sess))
                return false;

            return true;
        };

        if(name.name.empty())
        {
            for(const auto & sess : sess_map)
                if(!handle(sess.first, sess.second))
                    return false;
        }
        else if(auto it = sess_map.find(name.name); it != sess_map.end())
            return handle(it->first, it->second);

        return true;
    };

    if(name.owner.empty())
    {
        for(auto & owner_m : p->m_sessions)
            if(!handle_sessions(owner_m.second))
                return false;
    }
    else if(auto o_it = p->m_sessions.find(name.owner); o_it != p->m_sessions.end())
        return handle_sessions(o_it->second);

    return true;
}

void controller::do_exiting()
{
    p->m_exiting = true;

    if(p->m_auto_stop_sessions)
    {
        bool has_session = false;
        for(const auto & owner_m : p->m_sessions)
            for(const auto & sess : owner_m.second)
            {
                sess.second->stop();
                has_session = true;
            }

        if(!has_session)
            quit();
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
