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

#ifndef STOKER_CONTROLLER_H
#define STOKER_CONTROLLER_H

#include "metacall/object.h"

#include <memory>
#include <functional>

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

    bool save_session(const std::string & name);

    bool activate();

    std::shared_ptr<session> remove_session(const std::string & name);
    std::shared_ptr<session> remove_session(const std::string & user, const std::string & name);
    bool add_session(const std::string & name, const std::shared_ptr<session> &);

    std::shared_ptr<session> get_session(const std::string & name);
    std::shared_ptr<session> get_session(const std::string & user, const std::string & name);

    bool for_each_sessions(std::function<bool(const std::string & name, const std::shared_ptr<session> &)>) const;
    bool for_each_sessions(const std::string & user, std::function<bool(const std::string & name, const std::shared_ptr<session> &)>) const;

    void do_exiting();

//SIGNALS
    void error(const std::string &);
    void quit();
};

}

#endif // STOKER_CONTROLLER_H
