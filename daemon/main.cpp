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

#include "metacall/application.h"

#include "stoker/controller.h"

#include <iostream>
#include <fstream>
#include <stdio.h>
#include <termios.h>
#include <signal.h>

std::ostream * err;
std::shared_ptr<stoker::controller> ctrl;

void print_help(const std::string_view & app, std::ostream & out)
{
    out << "usage:" << std::endl;
    out << app << " -h|--help              show this page" << std::endl;
    out << app << " -c|--config <path>     the path of the config file" << std::endl;
}

void cfinish(int sig)
{
    (void)sig;
    signal(SIGINT, NULL);

    std::cerr << "EXITING..." << std::endl;

    if(ctrl)
        ctrl->do_exiting();
}

int main(int argc, char ** argv)
{
    err = &std::cerr;

    signal(SIGINT, cfinish);
    signal(SIGTERM, cfinish);

    std::vector<std::string_view> args(argv+1, (argv + argc));

    std::string config;

    enum class stat_t
    {
        none,
        config,
    } st = stat_t::none;

    for(const auto  &  a : args)
        switch(st)
        {
        case stat_t::none:
            if(a == "-h " || a == "--help")
            {
                print_help(argv[0], std::cout);
                return 0;
            }
            else if(a == "-c " || a == "--config")
                st = stat_t::config;
            else
                goto ARG_ERROR;
            break;
        case stat_t::config:
            config = a;
            st = stat_t::none;
            break;
        }

    if(st != stat_t::none)
    { ARG_ERROR:
        *err << "argument parsing error" << std::endl;
        print_help(argv[0], *err);
        return 1;
    }

    auto app = std::make_shared<metacall::application>();

    ctrl = metacall::object::make<stoker::controller>(app);

    app->connect(ctrl.get(), &stoker::controller::error, [](const std::string & str){ *err << str << std::endl; });
    app->connect(ctrl.get(), &stoker::controller::quit, [&](){ app->exit(0); });

    if(!config.empty())
    {
        if(std::ifstream file(config); file.is_open())
            ctrl->load(file);
        else
        {
            *err << "could not read config file: " << config << std::endl;
            return 1;
        }
    }

    ctrl->activate();

    return app->exec();
}
