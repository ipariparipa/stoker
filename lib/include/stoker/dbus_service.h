#ifndef STOKER_DBUS_SERVICE_H
#define STOKER_DBUS_SERVICE_H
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

#include "metacall/object.h"

#include <memory>

namespace sdbus
{
class IConnection;
}

namespace stoker
{

class dbus_service : public metacall::object
{
    struct _private;
    std::unique_ptr<_private> p;
public:
    enum class space_t
    {
        user,
        system,
    };

    dbus_service(space_t, const std::string & service_name, const std::shared_ptr<metacall::application> & app);
    ~dbus_service() override;
    bool start();
    bool stop();

    template<typename T>
    struct ref
    {
        using ptr = std::shared_ptr<ref>;
        virtual inline ~ref() = default;
        virtual T & get() = 0;
    };
    using conn_ref = ref<sdbus::IConnection>;

//SIGNALS
    void error(const std::string &);

protected:
    virtual void connected(const conn_ref::ptr &) = 0;
    virtual void disconnected() = 0;
};

}

#endif // STOKER_DBUS_SERVICE_H
