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

#include <iostream>

#include <signal.h>
#include <fstream>
#include <filesystem>
#include <set>
#include <optional>

#include <stdio.h>
#include <termios.h>
#include <unistd.h>

#include <sdbus-c++/sdbus-c++.h>

#include <generated/controller_proxy.h>

#include "_serializer/to_string.h"

#include "stoker/session_properties.h"

namespace _dbus
{

class controller_proxy final : public sdbus::ProxyInterfaces<org::codeberg::ipariparipa::stoker::controller_proxy>
{
    std::vector<std::function<bool(const std::string& name, const std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>>& entries)>> m_log_filters;

public:
    controller_proxy(sdbus::IConnection & conn) : ProxyInterfaces(conn, "org.codeberg.ipariparipa.stoker", "/org/codeberg/ipariparipa/stoker")
    { registerProxy(); }

    ~controller_proxy()
    { unregisterProxy(); }

    void onSession_log(const std::string& name, const std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>>& entries) final
    {
        for(const auto & f : m_log_filters)
            if(f(name, entries))
                break;
    }

    void add_log_filter(std::function<bool(const std::string& session_name, const std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>>& entries)> func)
    {
        m_log_filters.push_back(func);
    }
};

}

namespace _utils
{

void print_format(
    const std::string & format,
    const std::unordered_map<std::string, std::function<std::string()>> & getters,
    std::ostream & out)
{
    const char * pos = format.data();
    const char * end = pos + format.size();

    while (pos < end)
    {
        const char * open = pos;

        while (open + 1 < end && !(open[0] == '{' && open[1] == '{'))
            ++open;

        out.write(pos, open - pos);

        if (open + 1 >= end)
            break;

        const char * close = open + 2;

        while (close + 1 < end &&
               !(close[0] == '}' && close[1] == '}'))
            ++close;

        if (close + 1 >= end)
        {
            out.write(open, end - open);
            break;
        }

        const std::string_view key(open + 2, close - open - 2);

        if (auto it = getters.find(std::string(key)); it != getters.end())
            out << it->second();
        else
            out.write(open, close + 2 - open);

        pos = close + 2;
    }

    out << std::endl;
}

template<typename ClockT, typename DurationT>
std::string timepoint_hash(std::chrono::time_point<ClockT, DurationT> tp)
{
    static constexpr char chars[] = "0123456789abcdefghijklmnopqrstuvwxyz";

    auto value = static_cast<uint64_t>(tp.time_since_epoch().count());

    uint64_t hash = 14695981039346656037ull;

    for (int i = 0; i < 8; ++i)
    {
        hash ^= (value >> (i * 8)) & 0xff;
        hash *= 1099511628211ull;
    }

    std::string result(10, '0');

    for (int i = 9; i >= 0; --i)
    {
        result[i] = chars[hash % 36];
        hash /= 36;
    }

    return result;
}

std::string string_hash(std::string_view input)
{
    static constexpr char chars[] = "0123456789abcdefghijklmnopqrstuvwxyz";

    uint64_t hash = 14695981039346656037ull;

    for (unsigned char c : input)
    {
        hash ^= c;
        hash *= 1099511628211ull;
    }

    std::string result(10, '0');

    for (int i = 9; i >= 0; --i)
    {
        result[i] = chars[hash % 36];
        hash /= 36;
    }

    return result;
}

std::map<std::string, std::string> get_env()
{
    std::map<std::string, std::string> result;

    for (char **env = environ; *env; ++env)
    {
        std::string entry(*env);
        auto pos = entry.find('=');

        if (pos != std::string::npos)
            result.emplace(entry.substr(0, pos), entry.substr(pos + 1));
    }

    return result;
}

}

namespace _cmd
{

_dbus::controller_proxy * ctrl;
std::ostream * err;
std::function<void()> finalizer;

bool parse_setter(const std::string & sess_name, std::vector<std::string>::iterator & it, const std::vector<std::string>::iterator end, std::map<std::string, sdbus::Variant> & ret)
{
    auto schema = ctrl->session_get_property_schema(sess_name);
    std::map<std::string, const sdbus::Struct<std::string, std::string, bool, std::vector<sdbus::Variant>, std::string>&> schemap;
    for(const auto & sch : schema)
        if(std::get<1>(sch) == stoker::constant::property_type_string_list.str() ||
           std::get<1>(sch) == stoker::constant::property_type_string_map.str())
            schemap.insert({ std::get<0>(sch) + "{", sch });
        else
            schemap.insert({ std::get<0>(sch), sch });

    std::set<std::string> available;

    enum class stat_t
    {
        set,
        string_field,
        size_field,
        msec_field,
        sec_field,
        bool_field,
        string_list,
        string_map,
        string_pair,
    } st = stat_t::set;

    std::vector<std::string> string_list;
    std::map<std::string, std::string> string_map;

    std::string field;
    for( ; it != end; ++it)
    {
        switch(st)
        {
        case stat_t::set:
            if((field = *it).back() == '{')
                field.pop_back();

            if(auto sch_it = schemap.find(*it); sch_it != schemap.end())
            {
                const auto & type = std::get<1>(sch_it->second);
                switch(stoker::property_hash(type.substr(0, type.find(':'))))
                {
                case stoker::constant::property_type_string:
                    st = stat_t::string_field;
                    break;
                case stoker::constant::property_type_string_list:
                    st = stat_t::string_list;
                    string_list.clear();
                    break;
                case stoker::constant::property_type_string_map:
                    st = stat_t::string_map;
                    string_map.clear();
                    break;
                case stoker::constant::property_type_boolean:
                    st = stat_t::bool_field;
                    break;
                case stoker::constant::property_type_size:
                    st = stat_t::size_field;
                    break;
                case stoker::constant::property_type_milliseconds:
                    st = stat_t::msec_field;
                    break;
                case stoker::constant::property_type_seconds:
                    st = stat_t::sec_field;
                    break;
                case stoker::constant::property_type_string_pair:
                    st = stat_t::string_pair;
                    break;
                default:
                    *err << "unsupported type: " + type << std::endl;
                    return false;
                }

                available = std::set<std::string>{ std::get<3>(sch_it->second).begin(), std::get<3>(sch_it->second).end() };
            }
            else
            {
                *err << "unsupported field: " + *it << std::endl;
                return false;
            }
            break;
        case stat_t::string_field:
            if(available.size() && !available.count(*it))
            {
                *err << "unsupported value of " << field << ": " + *it << std::endl;
                return false;
            }

            ret[field] = sdbus::Variant{ *it };
            goto OK;
        case stat_t::size_field:
            ret[field] = sdbus::Variant{ static_cast<uint64_t>(std::stoull(*it)) };
            goto OK;
        case stat_t::msec_field:
        case stat_t::sec_field:
            ret[field] = sdbus::Variant{ static_cast<int64_t>(std::stoull(*it)) };
            goto OK;
        case stat_t::bool_field:
            ret[field] = *it == "true" || *it == "yes" || *it == "1" || *it == "on";
            goto OK;
        case stat_t::string_list:
            if(*it == "}")
            {
                ret[field] = sdbus::Variant{ string_list };
                goto OK;
            }
            else
                string_list.push_back(*it);
            break;
        case stat_t::string_map:
            if(*it == "}")
            {
                ret[field] = sdbus::Variant{ string_map };
                goto OK;
            }
            else
            {
                if(auto p = it->find('='); p == std::string::npos)
                {
                    *err << "missing '=' in value of " + *it << std::endl;
                    return false;
                }
                else
                    string_map[it->substr(0, p)] = it->substr(p + 1);
            }
            break;
        case stat_t::string_pair:
            if(auto p = it->find('='); p == std::string::npos)
            {
                *err << "missing '=' in value of " + *it << std::endl;
                return false;
            }
            else
                ret[field] = sdbus::Variant{ sdbus::Struct<std::string, std::string>{ it->substr(0, p), it->substr(p + 1) } };
            goto OK;
        }
    }

    return false;

OK:
    return true;
}

void print_log_default(const std::string & sess, const sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>> & log, std::ostream & out)
{
    (void)sess;
    out << std::get<0>(log) << "| " << std::string{ std::get<2>(log).begin(), std::get<2>(log).end() } << std::endl;
}

void print_log(const std::string & format, const std::string & sess, const sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>> & log, std::ostream & out)
{
    _utils::print_format(format, {
        { "session", [sess]{ return sess; } },
        { "channel:num", [log]{ return std::to_string(std::get<0>(log)); } },
        { "channel:str", [log] () -> std::string {
            switch(auto ch = std::get<0>(log))
            {
            case 0: return "in";
            case 1: return "out";
            case 2: return "err";
            case 100: return "log";
            default: return std::to_string(ch);
            }

            return { };
        } },
        { "timepoint:ns", [log]{ return std::to_string(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::duration(std::get<1>(log))).count()); } },
        { "timepoint:us", [log]{ return std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::duration(std::get<1>(log))).count()); } },
        { "timepoint:ms", [log]{ return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::duration(std::get<1>(log))).count()); } },
        { "timepoint:s", [log]{ return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::duration(std::get<1>(log))).count()); } },
        { "timepoint:iso", [log]{ return _serializer::to_string(std::chrono::system_clock::time_point(std::chrono::system_clock::duration(std::get<1>(log)))); } },
        { "text", [log]{ return std::string{ std::get<2>(log).begin(), std::get<2>(log).end() }; } },
    }, out);
}

void print_list_simple(const std::vector<std::map<std::string, sdbus::Variant>> & list, std::ostream & out)
{
    for(auto & s : list)
    {
        std::string owner;
        if(auto it = s.find("_owner"); it != s.end())
            owner = it->second.get<std::string>();

        if(auto it = s.find("_name"); it != s.end())
            out << (owner.empty() ? "(empty)" : owner) + "/" + it->second.get<std::string>();
        else
            out << (owner.empty() ? "(empty)" : owner) + "/" + "(no name)";

        out << std::endl;
    }
}

void print_list_status(const std::vector<std::map<std::string, sdbus::Variant>> & list, std::ostream & out)
{
    for(auto & s : list)
    {
        if(auto it = s.find("_floating"); it != s.end())
            out << std::left << std::setw(2) << (it->second.get<bool>() ? "f" : " ");
        else
            out << std::left << std::setw(2) << " ";

        std::string owner;
        if(auto it = s.find("_owner"); it != s.end())
            owner = it->second.get<std::string>();

        if(auto it = s.find("_name"); it != s.end())
            out << std::left << std::setw(24) << (owner.empty() ? "(empty)" : owner) + "/" + it->second.get<std::string>();
        else
            out << std::left << std::setw(24) << (owner.empty() ? "(empty)" : owner) + "/" + "(no name)";

        if(auto it = s.find("user"); it != s.end())
            out << std::left << std::setw(12) << it->second.get<std::string>();
        else
            out << std::left << std::setw(12) << "(no user)";

        if(auto it = s.find("_status"); it != s.end())
            out << it->second.get<std::string>();
        else
            out << "(unknown)";

        out << std::endl;
    }
}

void print_variant(const sdbus::Variant & v, std::ostream & out)
{
    if(v.containsValueOfType<std::vector<std::string>>())
    {
        bool first = true;
        for(const auto & i : v.get<std::vector<std::string>>())
            if(first)
            {
                out << i;
                first = false;
            }
            else
                out << " " << i;

        out << std::endl;
    }
    else if(v.containsValueOfType<std::map<std::string, std::string>>())
    {
        if(auto vars = v.get<std::map<std::string, std::string>>(); vars.size() > 1)
        {
            out << std::endl;
            for(const auto & i : vars)
                out << "        " << i.first << "=" << i.second << std::endl;
        }
        else if(vars.size() > 0)
        {
            for(const auto & i : vars)
                out << i.first << "=" << i.second << std::endl;
        }
        else
            out << std::endl;
    }
    else if(v.containsValueOfType<std::string>())
        out << v.get<std::string>() << std::endl;
    else if(v.containsValueOfType<uint64_t>())
        out << v.get<uint64_t>() << std::endl;
    else if(v.containsValueOfType<int64_t>())
        out << v.get<int64_t>() << std::endl;
    else if(v.containsValueOfType<bool>())
        out << (v.get<bool>() ? "true" : "false") << std::endl;
}

void print_list_long(const std::vector<std::map<std::string, sdbus::Variant>> & list, std::ostream & out)
{
    for(auto & s : list)
    {
        std::string owner;
        if(auto it = s.find("_owner"); it != s.end())
            owner = it->second.get<std::string>();

        if(auto it = s.find("_name"); it != s.end())
            out << (owner.empty() ? "(empty)" : owner) + "/" + it->second.get<std::string>();
        else
            out << (owner.empty() ? "(empty)" : owner) + "/" + "(no name)";

        out << std::endl;

        for(const auto & f : s)
        {
            out << "    " << f.first << ": ";
            print_variant(f.second, out);
        }
    }
}

void help_log_format(std::ostream & out)
{
    out << std::left << std::setw(64) << "{{session}}" << "The name of the source session" << std::endl;
    out << std::left << std::setw(64) << "{{channel:num}}" << "The id of log channel (0: stdin, 1: stdout, 2: stderr, 100: internal log)" << std::endl;
    out << std::left << std::setw(64) << "{{channel:str}}" << "the log channel as string (in, out, err, log)" << std::endl;
    out << std::left << std::setw(64) << "{{timepoint:ns}}" << "Timepoint in epoch nanoseconds" << std::endl;
    out << std::left << std::setw(64) << "{{timepoint:us}}" << "Timepoint in epoch microseconds" << std::endl;
    out << std::left << std::setw(64) << "{{timepoint:ms}}" << "Timepoint in epoch milliseconds" << std::endl;
    out << std::left << std::setw(64) << "{{timepoint:s}}" << "Timepoint in epoch seconds" << std::endl;
    out << std::left << std::setw(64) << "{{timepoint:iso}}" << "Timepoint in iso" << std::endl;
    out << std::left << std::setw(64) << "{{text}}" << "The log text" << std::endl;
}

bool load_stokerfile(const std::string & path, std::string & ret)
{
    std::ifstream file(path);
    if(!file.is_open())
    {
        *err << "could not open stoker file" << std::endl;
        return false;
    }
    ret = std::string{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    return true;
}

bool start_monitoring(const std::string & name, const std::string & format, std::ostream & out)
{
    auto ret = ctrl->session_get_all_logs(name);
    for(const auto & log : ret)
        if(format.empty())
            print_log_default(name, log, out);
        else
            print_log(format, name, log, out);

    ctrl->session_subscribe(name);

    ctrl->add_log_filter([&out, name, format](const std::string& _name, const std::vector<sdbus::Struct<int32_t, int64_t, std::vector<uint8_t>>>& entries) mutable {
        (void)_name;
        for(const auto & log : entries)
            if(format.empty())
                print_log_default(name, log, out);
            else
                print_log(format, name, log, out);
        return true;
    });

    finalizer = [name](){ ctrl->session_unsubscribe(name); };
    return true;
}

std::string to_string(const std::string & type_name, const sdbus::Variant & value)
{
    switch(stoker::property_hash(type_name.substr(0, type_name.find(':'))))
    {
    case stoker::constant::property_type_boolean:
        return value.get<bool>() ? "true" : "false";
    case stoker::constant::property_type_string:
        return value.get<std::string>();
    case stoker::constant::property_type_string_list:
    {
        std::string str;
        for(const auto & s : value.get<std::vector<std::string>>())
        {
            if(!str.empty())
                str += ", ";

            str += s;
        }
        return str;
    }
    case stoker::property_id(stoker::constant::property_type_string_pair):
    {
        auto p = value.get<sdbus::Struct<std::string, std::string>>();
        return std::get<0>(p) + "=" + std::get<1>(p);
    }
    case stoker::property_id(stoker::constant::property_type_string_map):
    {
        std::string str;
        for(const auto & s : value.get<std::map<std::string, std::string>>())
        {
            if(!str.empty())
                str += ", ";

            str += s.first + "=" + s.second;
        }
        return str;
    }
    case stoker::property_id(stoker::constant::property_type_seconds):
    case stoker::property_id(stoker::constant::property_type_milliseconds):
        return std::to_string(value.get<int64_t>());
    }

    return { };
}

struct command
{
    virtual void help(std::ostream & out) = 0;

    enum class run_stat_t
    {
        done,
        keep,
        error,
    };

    virtual run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) = 0;
};

struct info final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "info <name> <args>" << "Retrieves information about the session." << std::endl;
        out << std::left << std::setw(64) << "    -s|--setter-schema" << "Shows the schema of properties able to set." << std::endl;
        out << std::left << std::setw(64) << "    -s1" << "Same as \"--setter-schema\", but enumerates only the property names." << std::endl;
        out << std::left << std::setw(64) << "    -g|--getter-schema" << "Shows the schema of properties able to get." << std::endl;
        out << std::left << std::setw(64) << "    -g1" << "Same as --getter-schema, but enumerates only the property names." << std::endl;
        out << std::left << std::setw(64) << "    -p|--properties" << "Retrieves all the properties." << std::endl;
        out << std::left << std::setw(64) << "    -v|--value <propererty>" << "Retrieves the value of a property of the session." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::string value;
        bool properties = false;
        bool setter_schema = false;
        bool setter_schema_1 = false;
        bool getter_schema = false;
        bool getter_schema_1 = false;
        enum class stat_t
        {
            none,
            value,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(*it == "-p" || *it == "--properties")
                    properties = true;
                else if(*it == "-s" || *it == "--setter-schema")
                    setter_schema = true;
                else if(*it == "-s1")
                    setter_schema_1 = true;
                else if(*it == "-g" || *it == "--getter-schema")
                    getter_schema = true;
                else if(*it == "-g1")
                    getter_schema_1 = true;
                else if(*it == "-v" || *it == "--value")
                    st = stat_t::value;
                else if(it == begin)
                    name = *it;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::value:
                value = *it;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(properties || !value.empty())
        {
            if(name.empty())
            {
                *err << "missing argument" << std::endl;
                help(*err);
                return run_stat_t::error;
            }

            auto list = ctrl->session_list({ { "name", name } });

            if(properties)
                print_list_long(list, out);

            if(!value.empty())
            {
                if(!list.size())
                {
                    *err << "session not found" << std::endl;
                    return run_stat_t::error;
                }

                auto props = list.front();
                if(auto it = props.find(value); it != props.end())
                    print_variant(it->second, out);
            }
        }

        if(setter_schema_1 || getter_schema_1)
        {
            for(const auto & sch : ctrl->session_get_property_schema(name))
                if(getter_schema_1 || std::get<2>(sch))
                    out << std::get<0>(sch) << std::endl;
        }
        else if(setter_schema || getter_schema)
        {
            for(const auto & sch : ctrl->session_get_property_schema(name))
                if(getter_schema || std::get<2>(sch))
                {
                    using namespace stoker::constant;

                    const auto & type = std::get<1>(sch);

                    std::stringstream ss;
                    ss << std::get<0>(sch);

                    switch(stoker::property_hash(type))
                    {
                    case property_type_string_list:
                    case property_type_string_map:
                        ss << "{";
                    }

                    switch(stoker::property_hash(type.substr(0, type.find(':'))))
                    {
                    case property_type_boolean:
                        ss << " true|false"; break;
                    case property_type_string:
                        ss << " <value>"; break;
                    case property_type_string_list:
                        ss << " <value>[ <value>...]"; break;
                    case property_type_string_pair:
                        ss << " <key>=<value>"; break;
                    case property_type_string_map:
                        ss << " <key>=<value>[ <key>=<value>...]"; break;
                    case property_type_milliseconds:
                    case property_type_seconds:
                        ss << " <value>"; break;
                    case property_type_size:
                        ss << " <value>"; break;
                    }

                    switch(stoker::property_hash(type))
                    {
                    case property_type_string_list:
                    case property_type_string_map:
                        ss << " }";
                    }

                    out << std::left << std::setw(64) << ss.str() << std::get<4>(sch) << std::endl;

                    for(const auto & e : std::get<3>(sch))
                        out << std::setw(16) << std::string{ } << to_string(type, e) << std::endl;
                }
        }

        return run_stat_t::done;
    }
};

struct list final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "list|ls [<name>|<args>]" << "Shows the existing sessions and its users with the actual status of them." << std::endl;
        out << std::left << std::setw(64) << "    -o|--owner <ownerr>" << "Filter for session owner." << std::endl;
        out << std::left << std::setw(64) << "    -n|--name <name>" << "Filter for session name." << std::endl;
        out << std::left << std::setw(64) << "    -u|--user <user>" << "Filter for user." << std::endl;
        out << std::left << std::setw(64) << "    -s|--status <status>" << "Filter for status." << std::endl;
        out << std::left << std::setw(64) << "    -l|--long" << "Print all the known properties of the sessions" << std::endl;
        out << std::left << std::setw(64) << "    -1" << "Enumerates only the existing session names." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        bool long_ = false;
        bool short_ = false;
        std::map<std::string, sdbus::Variant> filter;
        enum class stat_t
        {
            none,
            name,
            owner,
            user,
            status
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                if(*it == "-1")
                    short_ = true;
                else if(*it == "-l" || *it == "--long")
                    long_ = true;
                else if(*it == "-o" || *it == "--owner")
                    st = stat_t::owner;
                else if(*it == "-n" || *it == "--name")
                    st = stat_t::name;
                else if(*it == "-u" || *it == "--user")
                    st = stat_t::user;
                else if(*it == "-s" || *it == "--status")
                    st = stat_t::status;
                else if(it == begin)
                    filter["name"] = *it;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::owner:
                filter["owner"] = sdbus::Variant{ *it }; st = stat_t::none; break;
            case stat_t::name:
                filter["name"] = sdbus::Variant{ *it }; st = stat_t::none; break;
            case stat_t::status:
                filter["status"] = sdbus::Variant{ *it }; st = stat_t::none; break;
            case stat_t::user:
                filter["user"] = sdbus::Variant{ *it }; st = stat_t::none; break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(long_)
            print_list_long(ctrl->session_list(filter), out);
        else if(short_)
            print_list_simple(ctrl->session_list(filter), out);
        else
            print_list_status(ctrl->session_list(filter), out);

        return run_stat_t::done;
    }
};

struct make final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "make <name>" << "Creates a new session based on \"Stokerfile\"." << std::endl;
        out << std::left << std::setw(64) << "    -p|--path <file path>" << "Path of stocker file (set to empty to do not use Stokerfile)." << std::endl;
        out << std::left << std::setw(64) << "    -f|--floating" << "Makes a floating session" << std::endl;
        out << std::left << std::setw(64) << "    -s|--set <field> <value>" << "Sets the properties of the new session. `stoker info <name> -s` for more details." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::optional<std::string> stokerfile;
        bool floating = false;
        std::map<std::string, sdbus::Variant> fields;
        enum class stat_t
        {
            none,
            stokerfile,
            set,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(it == begin)
                    name = *it;
                else if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(*it == "-p" || *it == "--path")
                    st = stat_t::stokerfile;
                else if(*it == "-s" || *it == "--set")
                    st = stat_t::set;
                else if(*it == "-f" || *it == "--floating")
                    floating = true;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::stokerfile:
                stokerfile = *it;
                st = stat_t::none;
                break;
            case stat_t::set:
                if(!parse_setter(name, it, end, fields))
                    goto ARG_ERROR;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(!stokerfile)
            stokerfile = "Stokerfile";

        assert(stokerfile);
        std::string json;
        if(!stokerfile->empty())
            if(!load_stokerfile(*stokerfile, json))
                return run_stat_t::error;

        fields["_dir_hint"] = sdbus::Variant{ std::filesystem::absolute(std::filesystem::path{ *stokerfile }).parent_path().string() };

        ctrl->session_make(name, std::vector<uint8_t>{ json.begin(), json.end() }, fields, floating);

        return run_stat_t::done;
    }
};

struct remove final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "remove <name>" << "Removes the sessions" << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        enum class stat_t
        {
            none,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(it == begin)
                    name = *it;
                else
                    goto ARG_ERROR;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        ctrl->session_remove(name);

        return run_stat_t::done;
    }
};

struct clear final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "clear <name>" << "Clearing traces of the session run. The stored logs are not deleted." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        enum class stat_t
        {
            none,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(it == begin)
                    name = *it;
                else
                    goto ARG_ERROR;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        ctrl->session_clear_logs(name);

        return run_stat_t::done;
    }
};

struct edit final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "edit <name>" << "Edits the session's properties." << std::endl;
        out << std::left << std::setw(64) << "    -p|--path <file path>" << "Loads from Stockerfile." << std::endl;
        out << std::left << std::setw(64) << "    -s|--set <field> <value>" << "Sets the properties of the session. `stoker info <name> -s` for more details." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::string stokerfile;
        std::map<std::string, sdbus::Variant> fields;
        enum class stat_t
        {
            none,
            stokerfile,
            set,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(it == begin)
                    name = *it;
                else if(*it == "-p" || *it == "--path")
                    st = stat_t::stokerfile;
                else if(*it == "-s" || *it == "--set")
                    st = stat_t::set;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::stokerfile:
                stokerfile = *it;
                st = stat_t::stokerfile;
                break;
            case stat_t::set:
                if(!parse_setter(name, it, end, fields))
                    goto ARG_ERROR;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        std::string json;
        if(!stokerfile.empty())
            if(!load_stokerfile(stokerfile, json))
                return run_stat_t::error;

        ctrl->session_edit(name, std::vector<uint8_t>{ json.begin(), json.end() }, fields);

        return run_stat_t::done;
    }
};

struct save final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "save <name>[ <arg>...]" << "Saves the Stokerfile of the session." << std::endl;
        out << std::left << std::setw(64) << "    -o|--output <file path>" << "The path of the stoker file (default: \"Stokerfile\")." << std::endl;
        out << std::left << std::setw(64) << "    -p|--pretty" << "Generate pretty format." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::string path;
        bool pretty = false;
        enum class stat_t
        {
            none,
            path,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(it == begin)
                    name = *it;
                else if(*it == "-o" || *it == "--output")
                    st = stat_t::path;
                else if(*it == "-p" || *it == "--pretty")
                    pretty = true;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::path:
                path = *it;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(path.empty())
            path = "Stokerfile";

        auto ret = ctrl->session_get_json(name, pretty);
        std::ofstream file(path);
        if(!file.is_open())
        {
            *err << "could not write file: " << path << std::endl;
            return run_stat_t::error;
        }

        file << std::string{ ret.begin(), ret.end() };

        return run_stat_t::done;
    }
};

struct start final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "start <name> [<args>...]" << "Starts the session." << std::endl;
        out << std::left << std::setw(64) << "    -m|--monitoring" << "Start monitoring." << std::endl;
        out << std::left << std::setw(64) << "    -f|--format <template>" << "The writing format. `stoker help -f` for more details." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        bool monitoring = false;
        std::string format;
        enum class stat_t
        {
            none,
            format,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(it == begin)
                    name = *it;
                else if(*it == "-m" || *it == "--monitoring")
                    monitoring = true;
                else if(*it == "-f" || *it == "--format")
                    st = stat_t::format;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::format:
                format = *it;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        ctrl->session_start(name);

        if(monitoring)
            return start_monitoring(name, format, out) ? run_stat_t::keep : run_stat_t::error;

        return run_stat_t::done;
    }
};

struct stop final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "stop <name> [<args>...]" << "Stops the session" << std::endl;
        out << std::left << std::setw(64) << "    -a|--abort" << "Aborts the process" << std::endl;
        out << std::left << std::setw(64) << "    -t|--timeout <ms>" << "Waits for ended before aborting" << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::optional<bool> abort;
        std::optional<std::chrono::milliseconds> timeout;
        enum class stat_t
        {
            none,
            timeout,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(it == begin)
                    name = *it;
                else if(*it == "-a" || *it == "--abort")
                    abort.emplace(true);
                else if(*it == "-t" || *it == "--timeout")
                    st = stat_t::timeout;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::timeout:
                timeout = std::chrono::milliseconds(std::stoll(*it));
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        sdbus::Variant arg;
        if(abort)
            arg = sdbus::Variant{ *abort };
        else if(timeout)
            arg = sdbus::Variant{ timeout->count() };
        else
            arg = sdbus::Variant{ false }; //no empty variant!

        ctrl->session_stop(name, arg);

        return run_stat_t::done;
    }
};

struct write final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "write <name> [<data>|<args>...]" << "Sends to stdin" << std::endl;
        out << std::left << std::setw(64) << "    -p|--passwd" << "Hides the input" << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::string data;
        bool passwd = false;
        enum class stat_t
        {
            none,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                else if(it == begin)
                    name = *it;
                else if(*it == "-p" || *it == "--passwd")
                    passwd = true;
                else
                    *it = data;
                break;
            }

        if(st != stat_t::none)
        { //ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(passwd)
        {
            out << "Password: "; std::flush(out);

            data.clear();
            char ch;

            struct termios oldt, newt;
            tcgetattr(STDIN_FILENO, &oldt);
            newt = oldt;
            newt.c_lflag &= ~(ECHO); // ECHO kikapcsolása
            tcsetattr(STDIN_FILENO, TCSANOW, &newt);

            while ((ch = getchar()) != '\n')
            {
                if (ch == 127 || ch == 8) {
                    if (!data.empty()) {
                        data.pop_back();
                        out << "\b \b"; std::flush(out);
                    }
                } else {
                    data += ch;
                    out << '*'; std::flush(out);
                }
            }

            tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
        }

        ctrl->session_write(name, std::vector<uint8_t>{ data.begin(), data.end() });

        return run_stat_t::done;
    }
};

struct exec final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "exec [<name>] [<args>...]" << "Creates a new floating session with using \"Stokerfile\"." << std::endl;
        out << std::left << std::setw(64) << "    -p|--path <file path>" << "Sets the path of the Stokerfile (set to empty to do not use Stokerfile)." << std::endl;
        out << std::left << std::setw(64) << "    -s|--set <field> <value>" << "Sets the properties of the new session. `stoker info <name> -s` for more details." << std::endl;
        out << std::left << std::setw(64) << "    -m|--monitoring" << "Start monitoring." << std::endl;
        out << std::left << std::setw(64) << "    -f|--format <template>" << "The writing format. `stoker help -f` for more details." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::string path = "Stokerfile";
        std::map<std::string, sdbus::Variant> fields;
        std::string format;
        bool monitoring = false;
        enum class stat_t
        {
            none,
            path,
            set,
            format,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                if(*it == "-p" || *it == "--path")
                    st = stat_t::path;
                else if(*it == "-s" || *it == "--set")
                    st = stat_t::set;
                else if(*it == "-f" || *it == "--format")
                    st = stat_t::format;
                else if(*it == "-m" || *it == "--monitoring")
                    monitoring = true;
                else if(it == begin)
                    name = *it;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::path:
                path = *it;
                st = stat_t::none;
                break;
            case stat_t::set:
                if(!parse_setter(name, it, end, fields))
                    goto ARG_ERROR;
                st = stat_t::none;
                break;
            case stat_t::format:
                format = *it;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(path.empty())
        {
            *err << "stokerfile is not specified" << std::endl;
            return run_stat_t::error;
        }

        std::string json;
        if(!path.empty())
            if(!load_stokerfile(path, json))
                return run_stat_t::error;

        auto abs_path = std::filesystem::absolute(std::filesystem::path{ path });

        if(name.empty())
            name = _utils::string_hash(abs_path.string());

        fields["_dir_hint"] = sdbus::Variant{ abs_path.parent_path().string() };

        if(auto ret = ctrl->session_list({ { "name", sdbus::Variant{ name } } }); ret.size())
        {
            if(ret.front()["status"].get<std::string>() == "running")
            {
                *err << "session is now running" << std::endl;
                return run_stat_t::error;
            }

            ctrl->session_edit(name, std::vector<uint8_t>{ json.begin(), json.end() }, fields);
        }
        else
            ctrl->session_make(name, std::vector<uint8_t>{ json.begin(), json.end() }, fields, true);

        ctrl->session_start(name);

        if(monitoring)
            return start_monitoring(name, format, out) ? run_stat_t::keep : run_stat_t::error;

        return run_stat_t::done;
    }
};

struct launch final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "launch [<args>...] <command>[ <command args>...]" << "Creates a new floating session using the given command." << std::endl;
        out << std::left << std::setw(64) << "    -n|--name <name>" << "Sets the name of the floating session." << std::endl;
        out << std::left << std::setw(64) << "    -s|--set <field> <value>" << "Sets the properties of the new session." << std::endl;
        out << std::left << std::setw(64) << "    -m|--monitoring" << "Start log monitoring." << std::endl;
        out << std::left << std::setw(64) << "    -f|--format <template>" << "The writing format.  `stoker help -f` for more details." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::map<std::string, sdbus::Variant> fields;
        std::string format;
        bool monitoring = false;
        std::vector<std::string> command;
        enum class stat_t
        {
            none,
            name,
            set,
            format,
            command,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(*it == "-h" || *it == "--help")
                {
                    help(out);
                    return run_stat_t::done;
                }
                if(*it == "-n" || *it == "--name")
                    st = stat_t::name;
                else if(*it == "-s" || *it == "--set")
                    st = stat_t::set;
                else if(*it == "-f" || *it == "--format")
                    st = stat_t::format;
                else if(*it == "-m" || *it == "--monitoring")
                    monitoring = true;
                else
                {
                    command.push_back(*it);
                    st = stat_t::command;
                }
                break;
            case stat_t::command:
                command.push_back(*it);
                break;
            case stat_t::name:
                name = *it;
                st = stat_t::none;
                break;
            case stat_t::set:
                if(!parse_setter(name, it, end, fields))
                    goto ARG_ERROR;
                st = stat_t::none;
                break;
            case stat_t::format:
                format = *it;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none && st != stat_t::command)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(command.empty())
        {
            *err << "command is not specified" << std::endl;
            return run_stat_t::error;
        }

        auto abs_path = std::filesystem::absolute(std::filesystem::path{ command.front() });

        if(name.empty())
            name = _utils::string_hash(abs_path.string());

        fields["_dir_hint"] = sdbus::Variant{ abs_path.parent_path().string() };
        fields[std::string{ stoker::constant::property_command.str() }] = sdbus::Variant{ command };
        fields[std::string{ stoker::constant::property_env_var.str() }] = sdbus::Variant{ _utils::get_env() };
        fields[std::string{ stoker::constant::property_run_dir.str() }] = sdbus::Variant{ std::filesystem::current_path().string() };

        if(std::string prop_name{ stoker::constant::property_log_cache_lines.str() }; !fields.count(prop_name))
            fields[prop_name] = sdbus::Variant{ size_t(100) };

        if(auto ret = ctrl->session_list({ { "name", sdbus::Variant{ name } } }); ret.size())
        {
            if(ret.front()["status"].get<std::string>() == "running")
            {
                *err << "session is now running" << std::endl;
                return run_stat_t::error;
            }

            ctrl->session_edit(name, { }, fields);
        }
        else
            ctrl->session_make(name, { }, fields, true);

        ctrl->session_start(name);

        if(monitoring)
            return start_monitoring(name, format, out) ? run_stat_t::keep : run_stat_t::error;

        return run_stat_t::done;
    }
};

struct log final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "log <name>" << "Gets all the cached logs of the session." << std::endl;
        out << std::left << std::setw(64) << "    -f|--format <template>" << "The writing format. `stoker help -f` for more details." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::string format;
        enum class stat_t
        {
            none,
            format,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(it == begin)
                    name = *it;
                else if(*it == "-f" || *it == "--format")
                    st = stat_t::format;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::format:
                format = *it;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        auto ret = ctrl->session_get_all_logs(name);
        for(const auto & log : ret)
            if(format.empty())
                print_log_default(name, log, out);
            else
                print_log(format, name, log, out);

        return run_stat_t::done;
    }

};

struct monitor final : command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "monitoring|mon <name>[ <name>...[ <args>]]" << "Starts monitoring the session logs." << std::endl;
        out << std::left << std::setw(64) << "    -f|--format <template>" << "The writing format. `stoker help -f` for more details." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        std::string name;
        std::string format;
        enum class stat_t
        {
            none,
            format,
        } st = stat_t::none;

        for(auto it = begin; it != end; ++it)
            switch(st)
            {
            case stat_t::none:
                if(it == begin)
                    name = *it;
                else if(*it == "-f" || *it == "--format")
                    st = stat_t::format;
                else
                    goto ARG_ERROR;
                break;
            case stat_t::format:
                format = *it;
                st = stat_t::none;
                break;
            }

        if(st != stat_t::none)
        { ARG_ERROR:
            *err << "argument parsing error" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        if(name.empty())
        {
            *err << "missing argument" << std::endl;
            help(*err);
            return run_stat_t::error;
        }

        return start_monitoring(name, format, out) ? run_stat_t::keep : run_stat_t::error;
    }

};

}

void cfinish(int sig)
{
    (void)sig;
    signal(SIGINT, NULL);
    if(_cmd::finalizer)
        _cmd::finalizer();
    exit(0);
}

struct help_command : _cmd::command
{
    void help(std::ostream & out) final
    {
        out << std::left << std::setw(64) << "help" << "Show this page." << std::endl;
    }

    run_stat_t run(std::vector<std::string>::iterator & begin, const std::vector<std::string>::iterator end, std::ostream & out) final
    {
        (void)begin, (void)end;
        return run(out) ? run_stat_t::done : run_stat_t::error;
    }

    bool run(std::ostream & out);
};

auto help = std::make_shared<help_command>();

static const std::vector<std::pair<std::vector<std::string>, std::shared_ptr<_cmd::command>>> commands{
    { std::vector<std::string>{ "help", "--help", "-h" }, std::static_pointer_cast<_cmd::command>(help) },
    { std::vector<std::string>{ "info" }, std::shared_ptr<_cmd::command>{ new _cmd::info } },
    { std::vector<std::string>{ "list", "ls" }, std::shared_ptr<_cmd::command>{ new _cmd::list } },
    { std::vector<std::string>{ "log" }, std::shared_ptr<_cmd::command>{ new _cmd::log } },
    { std::vector<std::string>{ "clear" }, std::shared_ptr<_cmd::command>{ new _cmd::clear } },
    { std::vector<std::string>{ "monitor", "mon" }, std::shared_ptr<_cmd::command>{ new _cmd::monitor } },
    { std::vector<std::string>{ "make" }, std::shared_ptr<_cmd::command>{ new _cmd::make } },
    { std::vector<std::string>{ "remove" }, std::shared_ptr<_cmd::command>{ new _cmd::remove } },
    { std::vector<std::string>{ "edit", "set" }, std::shared_ptr<_cmd::command>{ new _cmd::edit } },
    { std::vector<std::string>{ "save" }, std::shared_ptr<_cmd::command>{ new _cmd::save } },
    { std::vector<std::string>{ "start" }, std::shared_ptr<_cmd::command>{ new _cmd::start } },
    { std::vector<std::string>{ "stop" }, std::shared_ptr<_cmd::command>{ new _cmd::stop } },
    { std::vector<std::string>{ "write" }, std::shared_ptr<_cmd::command>{ new _cmd::write } },
    { std::vector<std::string>{ "exec" }, std::shared_ptr<_cmd::command>{ new _cmd::exec } },
    { std::vector<std::string>{ "launch" }, std::shared_ptr<_cmd::command>{ new _cmd::launch } },
};

bool help_command::run(std::ostream & out)
{
    out << "usage:" << std::endl;
    out << std::left << std::setw(64) << "stoker <subcommand> [<args>...]" << "starts a subcommand with its arguments" << std::endl;

    out << "subcommands:" << std::endl;
    for(const auto & c : commands)
        c.second->help(out);

    out << "log writing format:" << std::endl;
    _cmd::help_log_format(out);
    return true;
}

int main(int argc, char ** argv)
{
    _cmd::err = &std::cerr;

    signal(SIGINT, cfinish);
    signal(SIGTERM, cfinish);

    auto connection = sdbus::createSystemBusConnection();
    auto ctrl = std::make_unique<_dbus::controller_proxy>(*connection);
    _cmd::ctrl = ctrl.get();

    std::vector<std::string> args(argv, (argv + argc));

    try
    {
        for(auto it = args.begin() + 1; it != args.end(); ++it)
        {
            std::optional<_cmd::command::run_stat_t> run_st;

            for(const auto & c : commands)
            {
                for(const auto & n : c.first)
                    if(*it == n)
                    {
                        run_st = c.second->run(++it, args.end(), std::cout);
                        goto RET;
                    }
            }

            if(!run_st)
            {
                *_cmd::err << "invalid command: " << *it << std::endl;
                help->run(*_cmd::err);
                run_st = _cmd::command::run_stat_t::error;
            }

        RET:
            switch(*run_st)
            {
            case _cmd::command::run_stat_t::done:
                return 0;
            case _cmd::command::run_stat_t::error:
                return 1;
            case _cmd::command::run_stat_t::keep:
                connection->enterEventLoop();
                return 0;
            }
        }
    }
    catch(sdbus::Error & e)
    {
        *_cmd::err << e.getName() << ": " << e.getMessage() << std::endl;
        return 1;
    }
    catch(std::exception & e)
    {
        *_cmd::err << e.what() << std::endl;
        return 1;
    }
    catch(...)
    {
        *_cmd::err << "unknown error" << std::endl;
        return 1;
    }

    return 0;
}
