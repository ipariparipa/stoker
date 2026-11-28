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

#ifndef STOKER_PROCESS_H
#define STOKER_PROCESS_H

#include "metacall/object.h"

#include <string>
#include <memory>
#include <vector>
#include <chrono>
#include <map>

namespace stoker
{

class process : public metacall::object
{
    struct _private;
    std::unique_ptr<_private> p;
public:
    //! @brief Constructor sets the @p listener and @p threadPool.
    process(const std::shared_ptr<metacall::application> & app);

    ~process() override;

    bool start(const std::string & user, const std::map<std::string, std::string> &env, const std::string & run_dir, const std::string & bin, const std::vector<std::string> & args);

    bool wait(std::chrono::milliseconds timeout);

    bool terminate();

    bool kill();

    bool write(const std::vector<std::byte> & ba);

//SIGNALS:
    void read_stdout(const std::vector<std::byte> & ba);
    void read_stderr(const std::vector<std::byte> & ba);
    void ended(int retval);
    void aborted();
    void error(const std::string &);
};

}

#endif // STOKER_PROCESS_H
