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

#include "include/stoker/session.h"
#include "include/stoker/process.h"
#include "include/stoker/property.h"

#include "metacall/application.h"
#include "metacall/timer.h"

#include "_rapidjson_serializer/rapidjson_serializer.h"

#include "session_internal.h"

#include <string>
#include <fstream>
#include <filesystem>
#include <unordered_map>

//#define _LOGGING_SIMULATION_TIMER

namespace _serializer { namespace json
{

template<>
bool from_value<std::chrono::milliseconds>(const value::ref & v, std::chrono::milliseconds & r)
{
    if(std::chrono::milliseconds::rep num; from_value(v, num))
    {
        r = std::chrono::milliseconds(num);
        return true;
    }

    return false;
}

template<>
bool from_value<std::chrono::seconds>(const value::ref & v, std::chrono::seconds & r)
{
    if(std::chrono::seconds::rep num; from_value(v, num))
    {
        r = std::chrono::seconds(num);
        return true;
    }

    return false;
}

template<>
bool from_value<stoker::session::starting_policy_t>(const value::ref & v, stoker::session::starting_policy_t & r)
{
    if(std::string str; from_value(v, str))
    {
        r = stoker::_utils::to_enum<stoker::session::starting_policy_t>(str);
        return true;
    }

    return false;
}

template<>
bool from_value<stoker::session::watchdog_policy_t>(const value::ref & v, stoker::session::watchdog_policy_t & r)
{
    if(std::string str; from_value(v, str))
    {
        r = stoker::_utils::to_enum<stoker::session::watchdog_policy_t>(str);
        return true;
    }

    return false;
}

}}

namespace stoker
{

namespace {

std::vector<std::string_view> split(const std::string & input, const std::string & delimiter_list, std::string & chunk)
{
    chunk.clear();

    if (delimiter_list.empty())
        return { };

    std::string_view view{ input };
    auto pos = view.find_first_of(delimiter_list);

    if (pos == std::string_view::npos)
    {
        chunk.append(input);
        return { };
    }

    std::vector<std::string_view> result;
    result.emplace_back(view.substr(0, pos));

    std::string_view rest = view.substr(pos + 1);

    while (!rest.empty())
    {
        const auto next = rest.find_first_of(delimiter_list);

        if (next == std::string_view::npos)
        {
            chunk.append(rest);
            break;
        }

        result.emplace_back(rest.substr(0, next));
        rest = rest.substr(next + 1);
    }

    return result;
}

}

struct session::_private
{
#define _GET_PROPERTY(prop_name) that->get_property<property_id(prop_name)>(prop_name)

    _private(session * that, bool floating)
        : that(that)
        , m_floating(floating)
        , m_proc(metacall::object::make<process>(that->app()))
        , m_stopping_timer(metacall::object::make<metacall::timer>(that->app()))
        , m_restart_timer(metacall::object::make<metacall::timer>(that->app()))
        , m_log_saver_timer(metacall::object::make<metacall::timer>(that->app()))
        , m_log_clearer_timer(metacall::object::make<metacall::timer>(that->app()))
        , m_auto_abort_timer(metacall::object::make<metacall::timer>(that->app()))
#ifdef _LOGGING_SIMULATION_TIMER
        , m_test_timer(metacall::object::make<metacall::timer>(that->app()))
#endif
    {
        that->app()->connect(m_proc.get(), &process::read_stdout, that, [this](std::vector<std::byte> & ba){
            auto data = m_stdout_chunk + std::string{ reinterpret_cast<const char *>(ba.data()), reinterpret_cast<const char *>(ba.data() + ba.size()) };
            for(const auto & str : split(data, { '\n', '\r' }, m_stdout_chunk))
                add_log_line(io_channel_t::stdout, std::string{ str });
        });
        that->app()->connect(m_proc.get(), &process::read_stderr, that, [this](std::vector<std::byte> & ba){
            auto data = m_stderr_chunk + std::string{ reinterpret_cast<const char *>(ba.data()), reinterpret_cast<const char *>(ba.data() + ba.size()) };
            for(const auto & str : split(data, { '\n', '\r' }, m_stderr_chunk))
                add_log_line(io_channel_t::stderr, std::string{ str });
        });
        that->app()->connect(m_proc.get(), &process::ended, that, [this, that](int retval){
            m_stopping_timer->stop();
            add_log_line(io_channel_t::log, "process ended. retval: " + std::to_string(retval));
            that->ended(retval);
            this->apply_watchdog();
        });
        that->app()->connect(m_proc.get(), &process::aborted, that, [this, that](){
            m_stopping_timer->stop();
            add_log_line(io_channel_t::log, "process aborted");
            that->aborted();
            this->apply_watchdog();
        });

        that->app()->connect(m_stopping_timer.get(), &metacall::timer::trigger, m_proc.get(), &process::kill);
        that->app()->connect(m_restart_timer.get(), &metacall::timer::trigger, that, &session::start);
        that->app()->connect(m_log_saver_timer.get(), &metacall::timer::trigger, that, &session::flush_logs);
        that->app()->connect(m_log_clearer_timer.get(), &metacall::timer::trigger, that, &session::clear_cached_logs);
        that->app()->connect(m_auto_abort_timer.get(), &metacall::timer::trigger, that, [that](){ that->stop(true); });

#ifdef _LOGGING_SIMULATION_TIMER
        that->app()->connect(m_test_timer.get(), &metacall::timer::trigger, that, [this](){
            add_log_line(io_channel_t::log, std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
        });
        m_test_timer->start(std::chrono::seconds(1));
#endif
    }

    session * that;

    bool m_floating = false;
    status_t m_status = status_t::none;
    void set_status(status_t v)
    {
        if(m_status != v)
        {
            switch(m_status)
            {
            case status_t::none:
                break;
            case status_t::running:
            case status_t::stopped:
                if(_GET_PROPERTY(constant::property_log_cache_auto_clear_enabled) &&  v == status_t::ready)
                    m_log_clearer_timer->start(_GET_PROPERTY(constant::property_log_cache_auto_clear_delay), 1);
                break;
            case status_t::ready:
                if(v == status_t::running)
                    m_log_clearer_timer->stop();
                break;
            }

            that->status_changed(m_status = v);
        }
    }

    std::string m_stdout_chunk, m_stderr_chunk;
    std::shared_ptr<process> m_proc;
    std::shared_ptr<metacall::timer> m_stopping_timer;
    std::shared_ptr<metacall::timer> m_restart_timer;
    std::shared_ptr<metacall::timer> m_log_saver_timer;
    std::shared_ptr<metacall::timer> m_log_clearer_timer;
    std::shared_ptr<metacall::timer> m_auto_abort_timer;

#ifdef _LOGGING_SIMULATION_TIMER
        std::shared_ptr<metacall::timer> m_test_timer;
#endif
    std::unordered_map<std::string, property_t> m_properties{
        { constant::property_user, property<property_id(constant::property_user)>::type{ } },
        { constant::property_env_var, property<property_id(constant::property_env_var)>::type{ } },
        { constant::property_run_dir, property<property_id(constant::property_run_dir)>::type{ } },
        { constant::property_command, property<property_id(constant::property_command)>::type{ } },
        { constant::property_starting_policy, property<property_id(constant::property_starting_policy)>::type{ starting_policy_t::manual } },
        { constant::property_watchdog_policy, property<property_id(constant::property_watchdog_policy)>::type{ watchdog_policy_t::none } },
        { constant::property_watchdog_restart_delay, property<property_id(constant::property_watchdog_restart_delay)>::type{ std::chrono::milliseconds(500) } },
        { constant::property_log_cache_lines, property<property_id(constant::property_log_cache_lines)>::type{ 50 } },
        { constant::property_logging_file, property<property_id(constant::property_logging_file)>::type{ } },
        { constant::property_logging_saving_enabled, property<property_id(constant::property_logging_saving_enabled)>::type{ false } },
        { constant::property_logging_saving_interval, property<property_id(constant::property_logging_saving_interval)>::type{ std::chrono::milliseconds(1000) } },
        { constant::property_stopping_abort, property<property_id(constant::property_stopping_abort)>::type{ false } },
        { constant::property_log_cache_auto_clear_enabled, property<property_id(constant::property_log_cache_auto_clear_enabled)>::type{ false } },
        { constant::property_log_cache_auto_clear_delay, property<property_id(constant::property_log_cache_auto_clear_delay)>::type{ std::chrono::minutes(10) } },
        { constant::property_stopping_auto_abort_enabled, property<property_id(constant::property_stopping_auto_abort_enabled)>::type{ false } },
        { constant::property_stopping_auto_abort_timeout, property<property_id(constant::property_stopping_auto_abort_timeout)>::type{ std::chrono::seconds(5) } },
    };

    std::string m_base_log_file;
    bool m_logging_active = false;

    struct log_line
    {
        bool saved;
        std::chrono::system_clock::time_point tp;
        io_channel_t ch;
        std::string txt;
    };

    std::list<log_line> m_logs;

    void add_log_line(io_channel_t ch, const std::string & str)
    {
        auto now = std::chrono::system_clock::now();
        that->log(ch, now, str);

        m_logs.push_back({false, now, ch, str});
        if(m_logs.size() > _GET_PROPERTY(constant::property_log_cache_lines))
        {
            if(!m_logs.front().saved)
                that->flush_logs();

            m_logs.pop_front();
        }
        if(m_logging_active && _GET_PROPERTY(constant::property_logging_saving_enabled) && !m_log_saver_timer->active())
            m_log_saver_timer->start(_GET_PROPERTY(constant::property_logging_saving_interval), 1);
    }

    void apply_watchdog()
    {
        switch(_GET_PROPERTY(constant::property_watchdog_policy))
        {
        case watchdog_policy_t::none:
            set_status(status_t::ready);
            break;
        case watchdog_policy_t::restart:
            add_log_line(io_channel_t::log, "watchdog: auto restart");
            m_restart_timer->start(_GET_PROPERTY(constant::property_watchdog_restart_delay), 1);
            break;
        }
    }

    void activate_logging()
    {
        m_logging_active = false;
        if(auto log_file = this->log_file();
            !_GET_PROPERTY(constant::property_logging_file).empty())
        {
            std::filesystem::path log_path{ log_file };
            if(auto log_dir = log_path.parent_path(); !log_dir.empty() &&
                                                       std::filesystem::exists(log_path.parent_path()) &&
                                                       !std::filesystem::is_directory(log_path.parent_path()))
                that->error("log dir exists, but not a dirrectory: " + log_dir.string());
            else if(!std::filesystem::is_directory(log_path.parent_path()) &&
                    !std::filesystem::create_directories(log_dir))
                that->error("coud not create log directory: " + log_dir.string());
            else if(_GET_PROPERTY(constant::property_logging_saving_enabled))
            {
                if(std::ofstream file(log_file, std::ofstream::app); !file.is_open())
                    that->error("coud not create log file: " + log_file);
                else
                    m_logging_active = true;
            }
            else
                m_logging_active = true;
        }
    }

    const std::string & log_file()
    {
        const std::string & path = _GET_PROPERTY(constant::property_logging_file);
        return !path.empty() ? path : m_base_log_file;
    }

    template<property_id_t id>
    bool try_get_from_json(const _serializer::json::object::ref & o, const std::string & name)
    {
        if(auto v = o->member(name))
        {
            typename property<id>::type data;
            if(_serializer::json::from_value(v, data))
            {
                m_properties[name] = data;
                return true;
            }
        }

        return false;
    }

#undef _GET_PROPERTY
};

#define _GET_PROPERTY(prop_name) this->get_property<property_id(prop_name)>(prop_name)

session::session(bool floating, const std::shared_ptr<metacall::application> & app)
    : metacall::object(app)
    , p(new _private(this, floating))
{ }

session::~session() = default;

bool session::floating() const
{ return p->m_floating; }

bool session::load(std::istream & strm, bool admin)
{
    auto doc = _serializer::json::make_document();
    if(!doc->content(strm))
    {
        error("parse error");
        return false;
    }
    if(!doc->is_object())
    {
        error("format error");
        return false;
    }
    auto obj = doc->as_object();

    using namespace stoker::constant;

    try
    {
        if(admin)
        {
            p->try_get_from_json<property_id(property_starting_policy)>(obj, property_starting_policy);
            p->try_get_from_json<property_id(property_user)>(obj, property_user);
        }

        if(admin || _GET_PROPERTY(constant::property_starting_policy) == starting_policy_t::manual)
        {
            p->try_get_from_json<property_id(property_env_var)>(obj, property_env_var);
            p->try_get_from_json<property_id(property_run_dir)>(obj, property_run_dir);
            p->try_get_from_json<property_id(property_command)>(obj, property_command);
            p->try_get_from_json<property_id(property_watchdog_policy)>(obj, property_watchdog_policy);
            p->try_get_from_json<property_id(property_watchdog_restart_delay)>(obj, property_watchdog_restart_delay);
            p->try_get_from_json<property_id(property_logging_saving_interval)>(obj, property_logging_saving_interval);
            p->try_get_from_json<property_id(property_logging_saving_enabled)>(obj, property_logging_saving_enabled);
            p->try_get_from_json<property_id(property_stopping_abort)>(obj, property_stopping_abort);
            p->try_get_from_json<property_id(property_log_cache_lines)>(obj, property_log_cache_lines);
            p->try_get_from_json<property_id(property_logging_file)>(obj, property_logging_file);
            p->try_get_from_json<property_id(property_log_cache_auto_clear_delay)>(obj, property_log_cache_auto_clear_delay);
            p->try_get_from_json<property_id(property_log_cache_auto_clear_enabled)>(obj, property_log_cache_auto_clear_enabled);
            p->try_get_from_json<property_id(property_stopping_auto_abort_timeout)>(obj, property_stopping_auto_abort_timeout);
            p->try_get_from_json<property_id(property_stopping_auto_abort_enabled)>(obj, property_stopping_auto_abort_enabled);
        }
    }
    catch(std::exception &e)
    {
        error(e.what());
        return false;
    }

    p->activate_logging();
    return true;
}

bool session::save(std::ostream & strm, bool pretty)
{
    using namespace stoker::constant;

    auto doc = _serializer::json::make_document();
    auto obj = doc->as_object();

    for(auto p : p->m_properties)
        switch(property_id(p.first))
        {
        case property_id(property_user):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_user)>(p.second)));
            break;
        case property_id(property_env_var):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_env_var)>(p.second)));
            break;
        case property_id(property_run_dir):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_run_dir)>(p.second)));
            break;
        case property_id(property_command):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_command)>(p.second)));
            break;
        case property_id(property_starting_policy):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), std::string{ _utils::to_string(stoker::get_property<property_id(property_starting_policy)>(p.second)) }));
            break;
        case property_id(property_watchdog_policy):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), std::string{ _utils::to_string(stoker::get_property<property_id(property_watchdog_policy)>(p.second)) }));
            break;
        case property_id(property_watchdog_restart_delay):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_watchdog_restart_delay)>(p.second).count()));
            break;
        case property_id(property_logging_file):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_logging_file)>(p.second)));
            break;
        case property_id(property_logging_saving_interval):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_logging_saving_interval)>(p.second).count()));
            break;
        case property_id(property_logging_saving_enabled):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_logging_saving_enabled)>(p.second)));
            break;
        case property_id(property_log_cache_lines):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_log_cache_lines)>(p.second)));
            break;
        case property_id(property_log_cache_auto_clear_enabled):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_log_cache_auto_clear_enabled)>(p.second)));
            break;
        case property_id(property_log_cache_auto_clear_delay):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_log_cache_auto_clear_delay)>(p.second).count()));
            break;
        case property_id(property_stopping_abort):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_stopping_abort)>(p.second)));
            break;
        case property_id(property_stopping_auto_abort_enabled):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_stopping_auto_abort_enabled)>(p.second)));
            break;
        case property_id(property_stopping_auto_abort_timeout):
            obj->add(p.first, _serializer::json::to_value(doc, _serializer::json::make_value(doc), stoker::get_property<property_id(property_stopping_auto_abort_timeout)>(p.second).count()));
            break;
        }

    return pretty ? doc->content_pretty(strm) : doc->content(strm);
}

bool session::set_property(const std::string & name, bool admin, const property_t & v)
{
    using namespace stoker::constant;

    switch(property_id(name))
    {
    case property_id(property_user):
    case property_id(property_starting_policy):
        if(!admin)
            return false;
        break;
    case property_id(property_env_var):
    case property_id(property_run_dir):
    case property_id(property_command):
    case property_id(property_watchdog_policy):
    case property_id(property_watchdog_restart_delay):
    case property_id(property_logging_file):
    case property_id(property_logging_saving_interval):
    case property_id(property_logging_saving_enabled):
    case property_id(property_log_cache_lines):
    case property_id(property_log_cache_auto_clear_enabled):
    case property_id(property_log_cache_auto_clear_delay):
    case property_id(property_stopping_abort):
    case property_id(property_stopping_auto_abort_enabled):
    case property_id(property_stopping_auto_abort_timeout):
        if(!admin && get_property<property_id(property_starting_policy)>(property_starting_policy) != starting_policy_t::manual)
            return false;
        break;
    }
    switch(property_id(name))
    {
    case property_id(property_user):
    case property_id(property_starting_policy):
    case property_id(property_env_var):
    case property_id(property_run_dir):
    case property_id(property_command):
    case property_id(property_watchdog_policy):
    case property_id(property_watchdog_restart_delay):
    case property_id(property_logging_file):
        p->m_properties[name] = v;
        break;
    case property_id(property_logging_saving_interval):
        p->m_properties[name] = v;
        if(p->m_logging_active && get_property<property_id(property_logging_saving_enabled)>(property_logging_saving_enabled) &&
            p->m_log_saver_timer->active())
        {
            p->m_log_saver_timer->stop();
            p->m_log_saver_timer->start(_GET_PROPERTY(constant::property_logging_saving_interval), 1);
        }
        break;
    case property_id(property_logging_saving_enabled):
        p->m_properties[name] = v;
        break;
    case property_id(property_log_cache_lines):
        if( stoker::get_property<property_id(property_log_cache_lines)>(p->m_properties[name] = v) < p->m_logs.size())
        {
            flush_logs();
            p->m_logs.erase(p->m_logs.begin(), std::next(p->m_logs.begin(), p->m_logs.size() - _GET_PROPERTY(constant::property_log_cache_lines)));
        }
        break;
    case property_id(property_log_cache_auto_clear_enabled):
    {
        auto & prop = p->m_properties[name];
        auto cur_v = stoker::get_property<property_id(property_log_cache_auto_clear_enabled)>(prop);
        auto new_v = stoker::get_property<property_id(property_log_cache_auto_clear_enabled)>(v);
        if(!cur_v && new_v && p->m_status == status_t::stopped)
            p->m_log_clearer_timer->start(get_property<property_id(property_log_cache_auto_clear_delay)>(property_log_cache_auto_clear_delay), 1);
        if(cur_v && !new_v)
            p->m_log_clearer_timer->stop();

        p->m_properties[name] = v;
    }
        break;
    case property_id(property_log_cache_auto_clear_delay):
        if(auto & prop = p->m_properties[name]; prop != v)
        {
            prop = v;
            if(p->m_log_clearer_timer->active())
            {
                p->m_log_clearer_timer->stop();
                p->m_log_clearer_timer->start(stoker::get_property<property_id(property_log_cache_auto_clear_delay)>(prop), 1);
            }
        }
        break;
    case property_id(property_stopping_abort):
        p->m_properties[name] = v;
        break;
    case property_id(property_stopping_auto_abort_enabled):
    {
        auto & prop = p->m_properties[name];
        auto cur_v = stoker::get_property<property_id(property_stopping_auto_abort_enabled)>(prop);
        auto new_v = stoker::get_property<property_id(property_stopping_auto_abort_enabled)>(v);
        if(!cur_v && new_v && p->m_status == status_t::stopped)
            p->m_auto_abort_timer->start(_GET_PROPERTY(property_stopping_auto_abort_timeout), 1);
        if(cur_v && !new_v)
            p->m_auto_abort_timer->stop();

        p->m_properties[name] = v;
    }
        break;
    case property_id(property_stopping_auto_abort_timeout):
        if(auto & prop = p->m_properties[name]; prop != v)
        {
            prop = v;
            if(p->m_auto_abort_timer->active())
            {
                p->m_auto_abort_timer->stop();
                p->m_auto_abort_timer->start(stoker::get_property<property_id(property_stopping_auto_abort_timeout)>(prop), 1);
            }
        }
        break;
    }

    return true;
}

const session::property_t & session::get_property(const std::string & name)
{
    if(auto it = p->m_properties.find(name); it != p->m_properties.end())
        return it->second;

    throw std::runtime_error("unexpected: unknown property");
}

void session::base_log_file(const std::string & v)
{ p->m_base_log_file = v; }

bool session::for_each_logs(std::function<bool(io_channel_t, std::chrono::system_clock::time_point, const std::string &)> func) const
{
    for(const auto & log : p->m_logs)
        if(!func(log.ch, log.tp, log.txt))
            return false;

    return true;
}

bool session::flush_logs()
{
    if(!p->m_logging_active ||
       !_GET_PROPERTY(constant::property_logging_saving_enabled) ||
       (p->m_base_log_file.empty() && _GET_PROPERTY(constant::property_logging_file).empty()))
        return true;

    p->m_log_saver_timer->stop();

    std::ofstream file;

    auto log_file = !_GET_PROPERTY(constant::property_logging_file).empty() ? _GET_PROPERTY(constant::property_logging_file) : p->m_base_log_file;

    for(auto & log : p->m_logs)
        if(!log.saved)
        {
            if(!file.is_open())
                file.open(log_file, std::ofstream::app);
            if(!file.is_open())
            {
                error("cound not open logile: " + log_file);
                return false;
            }

            auto doc = _serializer::json::make_document();
            auto obj = doc->as_object();
            obj->add("ch", _serializer::json::to_value(doc, _serializer::json::make_value(doc), static_cast<int>(log.ch)));
            obj->add("tp", _serializer::json::to_value(doc, _serializer::json::make_value(doc), log.tp.time_since_epoch().count()));
            obj->add("txt", _serializer::json::to_value(doc, _serializer::json::make_value(doc), log.txt));
            doc->content(file);
            file << std::endl;
            log.saved = true;
        }

    return true;
}

bool session::clear_cached_logs()
{
    flush_logs();
    p->m_logs.clear();
    return true;
}

bool session::activate()
{
    switch(_GET_PROPERTY(constant::property_starting_policy))
    {
    case starting_policy_t::manual:
        break;
    case starting_policy_t::auto_start:
        if(!start())
            return false;
    }

    p->set_status(status_t::ready);
    return true;
}

bool session::start()
{
    if(!_GET_PROPERTY(constant::property_command).size())
    {
        error("missing command");
        return false;
    }

    if(!p->m_proc->start(_GET_PROPERTY(constant::property_user),
                         _GET_PROPERTY(constant::property_env_var),
                         _GET_PROPERTY(constant::property_run_dir),
                         _GET_PROPERTY(constant::property_command).front(),
                         _GET_PROPERTY(constant::property_command)))
        return false;

    p->set_status(status_t::running);
    p->add_log_line(io_channel_t::log, "process started");
    started();
    return true;
}

bool session::stop(bool abort)
{
    if(abort || _GET_PROPERTY(constant::property_stopping_abort))
    {
        p->set_status(status_t::stopped);
        if(!p->m_proc->kill())
            return false;
    }
    else
    {
        if(p->m_status == status_t::running)
        {
            p->set_status(status_t::stopped);
            if(!p->m_proc->terminate())
                return false;

            if(_GET_PROPERTY(constant::property_stopping_auto_abort_enabled))
                p->m_auto_abort_timer->start(_GET_PROPERTY(constant::property_stopping_auto_abort_timeout), 1);
        }
    }

    return true;
}

bool session::stop(std::chrono::steady_clock::duration timeout)
{
    p->set_status(status_t::stopped);
    if(!p->m_proc->terminate())
        return false;

    p->m_stopping_timer->start(timeout, 1);
    return true;
}

bool session::write(const std::string & data)
{
    if(!p->m_proc->write({ reinterpret_cast<const std::byte*>(data.data()), reinterpret_cast<const std::byte*>(data.data() + data.size()) }))
        return false;

    log(io_channel_t::stdin, std::chrono::system_clock::now(), data);
    return true;
}

session::status_t session::status() const
{
    return p->m_status;
}

//SIGNALS
void session::status_changed(status_t v)
{ app()->emit(this, &session::status_changed, v); }

void session::started()
{ app()->emit(this, &session::started); }

void session::log(io_channel_t ch, std::chrono::system_clock::time_point tp, const std::string & txt)
{ app()->emit(this, &session::log, ch, tp, txt); }

void session::ended(int retval)
{ app()->emit(this, &session::ended, retval); }

void session::aborted()
{ app()->emit(this, &session::aborted); }

void session::error(const std::string & str)
{ app()->emit(this, &session::error, str); }

#undef _GET_PROPERTY

}
