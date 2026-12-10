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

#ifndef STOKER_DBUS_ADAPTOR_H
#define STOKER_DBUS_ADAPTOR_H

#include "include/stoker/common.h"

#include <pwd.h>
#include <sys/types.h>

#include <sdbus-c++/sdbus-c++.h>

namespace stoker { namespace _dbus
{

template<typename T>
sdbus::Variant to_variant(const T & v)
{ return sdbus::Variant { v }; }

template<>
sdbus::Variant to_variant<std::chrono::steady_clock::duration>(const std::chrono::steady_clock::duration & v)
{ return sdbus::Variant { static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(v).count()) }; }

template<>
sdbus::Variant to_variant<std::chrono::milliseconds>(const std::chrono::milliseconds & v)
{ return sdbus::Variant { static_cast<int64_t>(v.count()) }; }

template<>
sdbus::Variant to_variant<std::chrono::seconds>(const std::chrono::seconds & v)
{ return sdbus::Variant { static_cast<int64_t>(v.count()) }; }

template<>
sdbus::Variant to_variant<std::string_view>(const std::string_view & v)
{ return sdbus::Variant { std::string{ v } }; }

template<typename T>
T from_variant (const sdbus::Variant & v)
{ return v.get<T>(); }

template<>
std::vector<std::string> from_variant<std::vector<std::string>>(const sdbus::Variant & v)
{
    if(v.containsValueOfType<std::string>())
        return { v.get<std::string>() };
    return v.get<std::vector<std::string>>();
}

template<>
std::map<std::string, std::string> from_variant<std::map<std::string, std::string>>(const sdbus::Variant & v)
{
    if(v.containsValueOfType<sdbus::Struct<std::string, std::string>>())
    {
        auto p = v.get<sdbus::Struct<std::string, std::string>>();
        return { { std::get<0>(p), std::get<1>(p) } };
    }

    return v.get<std::map<std::string, std::string>>();
}

template<>
std::chrono::steady_clock::duration from_variant<std::chrono::steady_clock::duration>(const sdbus::Variant & v)
{ return std::chrono::milliseconds(v.get<int64_t>()); }

template<>
std::chrono::milliseconds from_variant<std::chrono::milliseconds>(const sdbus::Variant & v)
{ return std::chrono::milliseconds(v.get<int64_t>()); }

template<>
std::chrono::seconds from_variant<std::chrono::seconds>(const sdbus::Variant & v)
{ return std::chrono::seconds(v.get<int64_t>()); }

template<typename BaseAdaptorT>
class dbus_adaptor : public sdbus::AdaptorInterfaces<BaseAdaptorT>
{
    sdbus::IConnection & m_conn;
protected:
    class dbus_exception : public sdbus::Error
    {
    public:
        enum class kind_t
        {
            not_ready,
            operation_not_allowed,
            not_found,
            execution_error,
        };

        dbus_exception(const dbus_exception & o)
            : sdbus::Error(o)
        { }

        dbus_exception(kind_t kind, const std::string & message)
            : sdbus::Error(std::string{ BaseAdaptorT::INTERFACE_NAME } + "." + (kind == kind_t::not_ready ? "NotReady" :
                                                                                kind == kind_t::operation_not_allowed ? "OperationNotAllowed" :
                                                                                kind == kind_t::not_found ? "NotFound" :
                                                                                kind == kind_t::execution_error ? "ExecutionError" :
                                                                                "UnknownError"),
                           message)
        { }

        ~dbus_exception() override = default;
    };

    user_t detect_user()
    {
        if(auto pwd = ::getpwuid(this->getObject().getCurrentlyProcessedMessage()->getCredsUid()))
            return { pwd->pw_name, pwd->pw_uid == 0 };

        throw dbus_exception(dbus_exception::kind_t::execution_error, "could detect user");
    }

public:
    dbus_adaptor(sdbus::IConnection & conn)
        : sdbus::AdaptorInterfaces<BaseAdaptorT>(conn, "/org/codeberg/ipariparipa/stoker")
        , m_conn(conn)
    {
        this->registerAdaptor();
    }

    ~dbus_adaptor() //override
    {
        this->unregisterAdaptor();
    }
};

}}

#endif // STOKER_DBUS_ADAPTOR_H
