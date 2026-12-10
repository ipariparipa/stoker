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

#ifndef STOKER_CONTROLLER_H
#define STOKER_CONTROLLER_H

#include "common.h"

#include "metacall/object.h"

#include <memory>
#include <functional>
#include <string>

namespace stoker
{

class session;

class controller : public metacall::object
{
    struct _private;
    std::unique_ptr<_private> p;
public:
    controller(const std::shared_ptr<metacall::application> & app);
    ~controller() override;

    bool load(std::istream &);
    bool save(std::ostream &);

    struct session_name_t
    {
        std::string owner;
        std::string name;
    };

    bool save_session(const user_t & user, const session_name_t & name);

    bool activate();

    std::shared_ptr<session> remove_session(const session_name_t & name);
    std::shared_ptr<session> remove_session(const user_t & user, const session_name_t & name);
    bool add_session(const session_name_t & name, const std::shared_ptr<session> &);

    std::shared_ptr<session> get_session(const session_name_t & name);
    std::shared_ptr<session> get_session(const user_t & user, const session_name_t & name);

    bool for_each_sessions(std::function<bool(const session_name_t & name, const std::shared_ptr<session> &)>) const;
    bool for_each_sessions(const user_t & user, std::function<bool(const session_name_t & name, const std::shared_ptr<session> &)>) const;
    bool for_each_sessions(const user_t & user, const session_name_t & name, std::function<bool(const session_name_t & name, const std::shared_ptr<session> &)>) const;

    void do_exiting();

//SIGNALS
    void error(const std::string &);
    void quit();
};

}

#endif // STOKER_CONTROLLER_H
