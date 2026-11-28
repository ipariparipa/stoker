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

#include "include/stoker/process.h"
#include "metacall/application.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <sys/poll.h>
#include <thread>
#include <iostream>
#include <fstream>
#include <sstream>
#include <set>
#include <filesystem>

#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <pwd.h>
#include <grp.h>

#define _STDIN  0
#define _STDOUT 1
#define _STDERR 2

#define _READ  0
#define _WRITE 1

#define _PIPE_OUT_FLAGS O_NONBLOCK //| O_CLOEXEC
#define _PIPE_IN_FLAGS 0

#define _NOFD -1

#define _READ_POLL_TIMEOUT 2000 //ms

//#define STOKER_NO_ADMIN //tipically for debugging

namespace stoker
{

struct process::_private
{
    _private(process * that)
        : that(that)
    { }

    ~_private()
    {
        if(stdout_thread && stdout_thread->joinable())
            stdout_thread->join();
    }

    class run
    {
        int m_p_fd[3][2] = { {_NOFD, _NOFD}, {_NOFD, _NOFD}, {_NOFD, _NOFD} };
        ::pid_t m_pid = 0;
        std::function<void(const std::string &)> err_func;

        void error(const std::string & str)
        {
            if(err_func)
                err_func(str);
            else
                std::cerr << str << std::endl;
        }

        static
        std::vector<pid_t> get_descendants(pid_t parent_pid)
        {
            namespace fs = std::filesystem;

            std::unordered_map<pid_t, std::vector<pid_t>> children;

            for (const auto & entry : fs::directory_iterator("/proc"))
            {
                if (!entry.is_directory())
                    continue;

                const std::string name = entry.path().filename().string();

                if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos)
                    continue;

                const pid_t pid = static_cast<pid_t>(std::stoi(name));

                std::ifstream stat(entry.path() / "stat");
                if (!stat)
                    continue;

                std::string line;
                std::getline(stat, line);

                const auto pos = line.rfind(')');
                if (pos == std::string::npos)
                    continue;

                std::istringstream iss(line.substr(pos + 2));

                char state;
                pid_t ppid;

                if (!(iss >> state >> ppid))
                    continue;

                children[ppid].push_back(pid);
            }

            std::vector<pid_t> result;
            std::vector<pid_t> pending { parent_pid };

            while (!pending.empty())
            {
                const pid_t current = pending.back();
                pending.pop_back();

                auto it = children.find(current);
                if (it == children.end())
                    continue;

                for (const pid_t child : it->second)
                {
                    result.push_back(child);
                    pending.push_back(child);
                }
            }

            return result;
        }

        std::set<pid_t> m_all_descendants;
        void update_descendants()
        {
            for(auto p : get_descendants(m_pid))
                m_all_descendants.insert(p);
        }

    public:
        run(std::function<void(const std::string &)> err_func)
            : err_func(err_func)
        { }

        ~run()
        {
            close();
        }

        bool open(const std::string & user, const std::map<std::string, std::string> & env, const std::string & run_dir, const std::string & bin, const std::vector<std::string> & args_)
        {
            if(::pipe2(m_p_fd[_STDIN], _PIPE_IN_FLAGS) == -1)
            {
                error("error creating pipes + (" + std::string(strerror(errno)) + ")");
                return false;
            }

            if(::pipe2(m_p_fd[_STDOUT], _PIPE_OUT_FLAGS) == -1)
            {
                ::close(m_p_fd[_STDIN][_READ]); ::close(m_p_fd[_STDIN][_WRITE]); m_p_fd[_STDIN][_READ] = m_p_fd[_STDIN][_WRITE] = _NOFD;

                error("error creating pipes + (" + std::string(strerror(errno)) + ")");
                return false;
            }

            if(::pipe2(m_p_fd[_STDERR], _PIPE_OUT_FLAGS) == -1)
            {
                ::close(m_p_fd[_STDIN][_READ]);  ::close(m_p_fd[_STDIN][_WRITE]);  m_p_fd[_STDIN][_READ] =  m_p_fd[_STDIN][_WRITE]  = _NOFD;
                ::close(m_p_fd[_STDOUT][_READ]); ::close(m_p_fd[_STDOUT][_WRITE]); m_p_fd[_STDOUT][_READ] = m_p_fd[_STDOUT][_WRITE] = _NOFD;

                error("error creating pipes + (" + std::string(strerror(errno)) + ")");
                return false;
            }

            m_pid = 0;
            switch(m_pid = ::fork())
            {
            case -1:
                ::close(m_p_fd[_STDIN][_READ]);  ::close(m_p_fd[_STDIN][_WRITE]);  m_p_fd[_STDIN][_READ] =  m_p_fd[_STDIN][_WRITE]  = _NOFD;
                ::close(m_p_fd[_STDOUT][_READ]); ::close(m_p_fd[_STDOUT][_WRITE]); m_p_fd[_STDOUT][_READ] = m_p_fd[_STDOUT][_WRITE] = _NOFD;
                ::close(m_p_fd[_STDERR][_READ]); ::close(m_p_fd[_STDERR][_WRITE]); m_p_fd[_STDERR][_READ] = m_p_fd[_STDERR][_WRITE] = _NOFD;

                error("error creating child process + (" + std::string(strerror(errno)) + ")");
                return false;
            case 0:
            { //run in child proc

                ::close(m_p_fd[_STDIN][_WRITE]); m_p_fd[_STDIN][_WRITE] = _NOFD;
                ::close(m_p_fd[_STDOUT][_READ]); m_p_fd[_STDOUT][_READ] = _NOFD;
                ::close(m_p_fd[_STDERR][_READ]); m_p_fd[_STDERR][_READ] = _NOFD;

                ::dup3(m_p_fd[_STDIN][_READ],   STDIN_FILENO,  0);
                ::dup3(m_p_fd[_STDOUT][_WRITE], STDOUT_FILENO, 0);
                ::dup3(m_p_fd[_STDERR][_WRITE], STDERR_FILENO, 0);

                if(!user.empty())
                {
                    struct passwd *pw = getpwnam(user.c_str());
                    if (!pw)
                    {
                        std::cerr << "no such user: " << user << std::endl;
                        exit(-1);
                    }
#ifndef STOKER_NO_ADMIN
                    if (initgroups(user.c_str(), pw->pw_gid) != 0)
                    {
                        std::cerr << "unexpected: initgroups " << strerror(errno) << std::endl;
                        exit(-1);
                    }

                    if (setgid(pw->pw_gid) != 0)
                    {
                        std::cerr << "unexpected: setgid " << strerror(errno) << std::endl;
                        exit(-1);
                    }

                    if (setuid(pw->pw_uid) != 0)
                    {
                        std::cerr << "unexpected: setuid " << strerror(errno) << std::endl;
                        exit(-1);
                    }
#endif
                    setenv("HOME", pw->pw_dir, 1);
                    setenv("USER", pw->pw_name, 1);
                    setenv("LOGNAME", pw->pw_name, 1);
                    setenv("SHELL", pw->pw_shell, 1);

                    if(run_dir.empty())
                    {
                        if (chdir(pw->pw_dir) != 0)
                            setenv("PWD", pw->pw_dir, 1);
                        else
                            std::cerr << "unexpected: chdir " << strerror(errno) << " : " << pw->pw_dir << std::endl;
                    }
                }

                ::setpgid(m_pid, 0);

                if(!run_dir.empty())
                {
                    if(chdir(run_dir.c_str()) == 0)
                        setenv("PWD", run_dir.c_str(), 1);
                    else
                    {
                        std::cerr << "could not change directory of child process: " << strerror(errno) << std::endl;
                        exit(1);
                    }
                }

                for(const auto & e : env)
                {
                    if(setenv(e.first.c_str(), e.second.c_str(), 1) == -1)
                    {
                        std::cerr << "could not set environment variable of child process: " << strerror(errno) << std::endl;
                        exit(1);
                    }
                }

                auto args = args_;

                std::vector<char *> ptr_args;
                for(auto & a : args)
                    ptr_args.push_back(a.data());
                ptr_args.push_back(nullptr); //ending zero

                ::execvp(bin.c_str(), ptr_args.data());

                ::close(m_p_fd[_STDIN][_READ]);   m_p_fd[_STDIN][_READ]   = _NOFD;
                ::close(m_p_fd[_STDOUT][_WRITE]); m_p_fd[_STDOUT][_WRITE] = _NOFD;
                ::close(m_p_fd[_STDERR][_WRITE]); m_p_fd[_STDERR][_WRITE] = _NOFD;

                ::abort();
            }
            }

            ::close(m_p_fd[_STDIN][_READ]);   m_p_fd[_STDIN][_READ]   = _NOFD;
            ::close(m_p_fd[_STDOUT][_WRITE]); m_p_fd[_STDOUT][_WRITE] = _NOFD;
            ::close(m_p_fd[_STDERR][_WRITE]); m_p_fd[_STDERR][_WRITE] = _NOFD;

            setpgid(m_pid, m_pid);

            return true;
        }

        bool read(std::vector<std::pair<int, std::vector<std::byte>>> & ret)
        {
            std::vector<pollfd> pfd;
            for(auto & r : ret)
                pfd.push_back({ m_p_fd[r.first][_READ], POLLIN, 0 });

            if(auto res = poll(pfd.data(), pfd.size(), _READ_POLL_TIMEOUT); res < 0)
                return false;
            else
            {
                bool has_error = false;
                for(size_t i = 0, l = pfd.size(); i < l; ++i)
                    if(auto & r = ret[i]; pfd[i].revents & POLLHUP)
                        has_error = true;
                    else if(pfd[i].revents & POLLIN)
                        for(;;)
                        {
                            std::byte buff[1024];
                            if(auto n = ::read(pfd[i].fd, buff, sizeof(buff)); n == 0)
                                break;
                            else if(n < 0)
                            {
                                if(errno != EAGAIN)
                                    has_error = true;

                                break;
                            }
                            else
                                r.second.insert(r.second.end(), buff, buff +n);
                        }
                return !has_error;
            }

            return true;
        }

        bool read(int idx /*_STDOUT, _STDERR*/, std::vector<std::byte> & ret)
        {
            if(!m_p_fd[idx][_READ])
                return false;

            char buff[1024];
            auto s = ::read(m_p_fd[idx][_READ], buff, sizeof(buff));
            if(s > 0)
            {
                ret.resize(static_cast<size_t>(s));
                memcpy(ret.data(), buff, static_cast<size_t>(s));
                return true;
            }

            return false;
        }

        bool write(const std::vector<std::byte> & data)
        {
            if(!m_p_fd[_STDIN][_WRITE])
                return false;

            return ::write(m_p_fd[_STDIN][_WRITE], data.data(), data.size()) == static_cast<ssize_t>(data.size());
        }

        bool signal(int sig, bool recursive)
        {
            if(m_pid == 0)
                return false;

            if(::kill(m_pid, 0) == 0)
                update_descendants();

            if(recursive)
            {
                for (pid_t pid : m_all_descendants)
                    ::kill(pid, sig);

                ::kill(m_pid, sig);
            }
            else if(::kill(m_pid, sig) == -1)
            {
                error("could not send signal to child process group + (" + std::string(strerror(errno)) + ")");
                return false;
            }

            return true;
        }

        int wait()
        {
            int stat = 0;
            while (waitpid(m_pid, &stat, 0) == -1)
            {
                if (errno != EINTR)
                {
                    stat = -1;
                    break;
                }
            }

            return WEXITSTATUS(stat);
        }

        void close()
        {
            ::close(m_p_fd[_STDIN][_READ]);  ::close(m_p_fd[_STDIN][_WRITE]);  m_p_fd[_STDIN][_READ] =  m_p_fd[_STDIN][_WRITE]  = _NOFD;
            ::close(m_p_fd[_STDOUT][_READ]); ::close(m_p_fd[_STDOUT][_WRITE]); m_p_fd[_STDOUT][_READ] = m_p_fd[_STDOUT][_WRITE] = _NOFD;
            ::close(m_p_fd[_STDERR][_READ]); ::close(m_p_fd[_STDERR][_WRITE]); m_p_fd[_STDERR][_READ] = m_p_fd[_STDERR][_WRITE] = _NOFD;
        }

        void detach()
        {
            m_all_descendants.clear();
            m_pid = 0;
        }

    } run{ [this](const std::string & err) { that->error(err); } };

    process * that;
    std::timed_mutex mut;
    std::unique_ptr<std::thread> stdout_thread;
};

process::process(const std::shared_ptr<metacall::application> & app)
    : metacall::object(app)
    , p(new _private(this))
{
    app->connect(this, &process::ended, this, [this](int){ p->run.detach(); });
    app->connect(this, &process::aborted, this, [this](){ p->run.detach(); });
}

process::~process() = default;

bool process::start(const std::string & user, const std::map<std::string, std::string> & env, const std::string & run_dir, const std::string & bin, const std::vector<std::string> & args)
{
    if(!p->mut.try_lock())
        return false;

    if(!p->run.open(user, env, run_dir, bin, args))
        return false;

    if(p->stdout_thread && p->stdout_thread->joinable())
        p->stdout_thread->join();

    p->stdout_thread.reset(new std::thread([this](){
            std::unique_lock __locker__(p->mut);

            std::vector<std::pair<int, std::vector<std::byte>>> ret{
                { _STDOUT, std::vector<std::byte>{ 0 } },
                { _STDERR, std::vector<std::byte>{ 0 } },
            };
            for(;;)
            {
                ret[0].second.resize(0);
                ret[1].second.resize(0);
                bool stat = p->run.read(ret);

                if(const auto & d = ret[0].second; d.size())
                    read_stdout(d);
                if(const auto & d = ret[1].second; d.size())
                     read_stderr(d);

                if(!stat)
                    break;
            }

            p->run.close();
            if(auto ret = p->run.wait(); ret != -1)
                ended(ret);
            else
                aborted();
        }));

    p->mut.unlock();

    return true;
}

bool process::wait(std::chrono::milliseconds timeout)
{
   if(!p->mut.try_lock_for(timeout))
       return false;

   p->mut.unlock();

   if(p->stdout_thread)
       p->stdout_thread->join();

   p->stdout_thread.reset();

   return true;
}

bool process::terminate()
{
    return std::max(p->run.signal(SIGTERM, false), p->run.signal(SIGINT, false));
}

bool process::kill()
{
    p->run.signal(SIGKILL, true);
    if(p->mut.try_lock())
    {
        if(p->stdout_thread && p->stdout_thread->joinable())
        {
            p->stdout_thread->join();
            p->stdout_thread.reset();
        }

        aborted();
        p->mut.unlock();
    }
    return true;
}

bool process::write(const std::vector<std::byte> & ba)
{
    if(!p->run.write(ba))
    {
        std::cerr << "could not write data" << std::endl;
        return false;
    }

    return true;
}

void process::read_stdout(const std::vector<std::byte> & ba)
{ app()->emit(this, &process::read_stdout, ba); }

void process::read_stderr(const std::vector<std::byte> & ba)
{ app()->emit(this, &process::read_stderr, ba); }

void process::ended(int retval)
{ app()->emit(this, &process::ended, retval); }

void process::aborted()
{ app()->emit(this, &process::aborted); }

void process::error(const std::string & str)
{ app()->emit(this, &process::error, str); }

}
