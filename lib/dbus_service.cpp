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

#include "include/stoker/dbus_service.h"

#include <sdbus-c++/sdbus-c++.h>

#include "metacall/timer.h"

#include <mutex>
#include <condition_variable>
#include <cstdint>
#include <system_error>

#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

#include <string.h>

namespace stoker
{

namespace _dbus
{

constexpr std::chrono::milliseconds BEGIN_RECONNECT_DELAY{ 500 };
constexpr std::chrono::milliseconds INCR_RECONNECT_DELAY{ 500 };
constexpr std::chrono::milliseconds MAX_RECONNECT_DELAY{ 5000 };
constexpr size_t MAX_EVENTS_PER_TICK{ 64 };

class conn_ref_impl final : public dbus_service::conn_ref
{
    sdbus::IConnection & m_connection;
public:
    conn_ref_impl(sdbus::IConnection & connection) : m_connection(connection)
    { }

    ~conn_ref_impl() final = default;

    sdbus::IConnection & get() final
    { return m_connection; }
};

class poll_worker : public metacall::object
{
    METACALL_COPY_PROTECTOR(poll_worker)

    struct poll_config
    {
        int fd = -1;
        int eventFd = -1;
        short events = 0;
        int timeout = -1;
    } m_config;

    int m_wake_pipe[2] = {-1, -1};
    std::mutex m_mutex;
    std::condition_variable m_condition;
    uint64_t m_generation = 0;
    bool m_stopping = false;

    std::unique_ptr<std::thread> m_thread;

    void wake()
    {
        const char byte = 1;

        // EAGAIN is harmless: a pending wakeup already exists.
        auto tmp = ::write(m_wake_pipe[1], &byte, sizeof(byte));
        (void)tmp;
    }

    void drain_wake_pipe()
    {
        char buffer[64];

        while (::read(m_wake_pipe[0], buffer, sizeof(buffer)) > 0);
    }

public:
    explicit poll_worker(const std::shared_ptr<metacall::application> & app)
        : metacall::object(app)
    {
        if (::pipe2(m_wake_pipe, O_NONBLOCK | O_CLOEXEC) < 0)
            throw std::system_error(errno, std::generic_category(), "pipe2 failed" );
    }

    ~poll_worker() override
    {
        stop();

        ::close(m_wake_pipe[0]);
        ::close(m_wake_pipe[1]);
    }

    void poll_data(const sdbus::IConnection::PollData& data)
    {
        {
            std::lock_guard lock(m_mutex);

            m_config.fd = data.fd;
            m_config.eventFd = data.fd;
            m_config.events = data.events;
            m_config.timeout = data.getPollTimeout();

            ++m_generation;
        }

        m_condition.notify_all();
        wake();
    }

    void stop()
    {
        {
            std::lock_guard lock(m_mutex);
            m_stopping = true;
            ++m_generation;
        }

        m_condition.notify_all();
        wake();
        if (m_thread)
        {
            m_thread->join();
            m_thread.release();
        }
    }

    void start()
    {
        m_thread = std::make_unique<std::thread>([this](){
            for (;;)
            {
                poll_config config;
                uint64_t generation;

                {
                    std::lock_guard lock(m_mutex);

                    if (m_stopping)
                        return;

                    config = m_config;
                    generation = m_generation;
                }

                pollfd fds[] = {
                    { config.fd, config.events, 0 },
                    { config.eventFd, POLLIN, 0 },
                    { m_wake_pipe[0], POLLIN, 0 }
                };

                int result;

                do
                {
                    result = ::poll(fds, 3, config.timeout);
                }
                while (result < 0 && errno == EINTR);

                if (result < 0)
                {
                    failed(std::string("poll() failed: ") + strerror(errno));
                    return;
                }

                // Configuration update or shutdown.
                if (fds[2].revents & POLLIN)
                {
                    drain_wake_pipe();
                    continue;
                }

                // Either a bus event, an internal wakeup, or a timeout.
                poll_ready();

                // Do not poll again until the main thread has processed
                // the event and supplied a fresh PollData configuration.

                std::unique_lock lock(m_mutex);

                m_condition.wait(lock, [this, generation](){
                     return m_stopping || m_generation != generation;
                });

                if (m_stopping)
                    return;
            }
        });
    }

//SIGNALS
    void poll_ready()
    { app()->emit(this, &poll_worker::poll_ready); }

    void failed(const std::string & v)
    { app()->emit(this, &poll_worker::failed, v); }
};

class event_loop : public metacall::object
{
    METACALL_COPY_PROTECTOR(event_loop)

    sdbus::IConnection & m_connection;
    std::shared_ptr<poll_worker> m_worker;

    void process_events()
    {
        try
        {
            size_t count = 0;

            while (count < MAX_EVENTS_PER_TICK)
            {
                if (!m_connection.processPendingRequest())
                    break;

                ++count;
            }

            // Refresh poll configuration and release the worker.
            m_worker->poll_data(m_connection.getEventLoopPollData());
        }
        catch (const std::exception & e)
        {
            m_worker->stop();
            failed(e.what());
        }
    }
public:
    event_loop(sdbus::IConnection & connection, const std::shared_ptr<metacall::application> & app)
        : metacall::object(app)
        , m_connection(connection)
        , m_worker(metacall::object::make<poll_worker>(app))
    {
        connect(m_worker.get(), &poll_worker::poll_ready, this, &event_loop::process_events);
        connect(m_worker.get(), &poll_worker::failed, this, [this](const std::string & message){
            m_worker->stop();
            failed(message);
        });

        // Initial poll configuration.
        m_worker->poll_data(m_connection.getEventLoopPollData());
        m_worker->start();
    }

    ~event_loop() override
    {
        m_worker->stop();
    }

//SIGNALS
    void failed(const std::string & message)
    { app()->emit(this, &event_loop::failed, message); }
};

class bus_manager : public metacall::object
{
    dbus_service::space_t m_space;
    std::string m_service_name;
    std::unique_ptr<sdbus::IConnection> m_connection;
    bool m_connected = false;
    std::shared_ptr<event_loop> m_event_loop;
    std::shared_ptr<metacall::timer> m_reconnect_timer;
    std::chrono::milliseconds m_reconnect_delay;

    void on_disconnected()
    {
        if (!m_connected)
            return;

        m_connected = false;

        disconnected();

        m_connection.reset();

        m_reconnect_delay = BEGIN_RECONNECT_DELAY;
        activate_reconnecting();
    }

    void activate_reconnecting()
    {
        m_reconnect_timer->start(m_reconnect_delay, 1);
        m_reconnect_delay = std::min(m_reconnect_delay + INCR_RECONNECT_DELAY, MAX_RECONNECT_DELAY);
    }

    bool try_connect()
    {
        if (m_connection)
            return m_connected;

        try
        {
            m_connection = m_space == dbus_service::space_t::user ? sdbus::createSessionBusConnection(m_service_name) :
                           m_space == dbus_service::space_t::system ? sdbus::createSystemBusConnection(m_service_name) :
                           sdbus::createDirectBusConnection( "/dev/null" );

            m_event_loop = std::make_unique<event_loop>(*m_connection, app());

            connect(m_event_loop.get(), &event_loop::failed, this, [this](const std::string & message){
                if (m_connected)
                {
                    error(message);
                    on_disconnected();
                }
            });

            m_connected = true;
            connected(std::make_shared<_dbus::conn_ref_impl>(*m_connection.get()));

            m_reconnect_delay = BEGIN_RECONNECT_DELAY;
        }
        catch (const sdbus::Error &e)
        {
            error(e.what());
            activate_reconnecting();
            return false;
        }

        return true;
    }

public:
    bus_manager(dbus_service::space_t space, const std::string & serviceName,
                const std::shared_ptr<metacall::application> & app)
        : metacall::object(app)
        , m_space(space)
        , m_service_name(std::move(serviceName))
        , m_reconnect_timer(metacall::object::make<metacall::timer>(app))
    {
        connect(m_reconnect_timer.get(), &metacall::timer::trigger, this, &bus_manager::try_connect);
    }

    ~bus_manager() override
    {
        stop();
    }

    void start()
    {
        m_reconnect_delay = BEGIN_RECONNECT_DELAY;
        try_connect();
    }

    void stop()
    {
        m_connected = false;
        m_event_loop.reset();
        m_connection.reset();
    }

    // bool connected() const
    // { return m_connection && m_connected; }

//SIGNALES
    void connected(const dbus_service::conn_ref::ptr & conn)
    { app()->emit(this, &bus_manager::connected, conn); }

    void disconnected()
    { app()->emit(this, &bus_manager::disconnected); }

    void error(const std::string & str)
    { app()->emit(this, &bus_manager::error, str); }
};

}

struct dbus_service::_private
{
    _private(dbus_service * that, space_t space, const std::string & service_name, const std::shared_ptr<metacall::application> & app)
        : m_bus(metacall::object::make<_dbus::bus_manager>(space, service_name, app))
    {
        that->app()->connect(m_bus.get(), &_dbus::bus_manager::error, that, &dbus_service::error);
        that->app()->connect(m_bus.get(), &_dbus::bus_manager::connected, that, [that](const dbus_service::conn_ref::ptr & conn){
            that->connected(conn);
        });
        that->app()->connect(m_bus.get(), &_dbus::bus_manager::disconnected, that, [that](){
             that->disconnected();
        });
    }

    std::shared_ptr<_dbus::bus_manager> m_bus;
};

dbus_service::dbus_service(space_t space, const std::string & service_name, const std::shared_ptr<metacall::application> & app)
    : metacall::object(app)
    , p(new _private(this, space, service_name, app))
{ }

dbus_service::~dbus_service() = default;

bool dbus_service::start()
{
    p->m_bus->start();
    return true;
}

bool dbus_service::stop()
{
    p->m_bus->stop();
    return true;
}

void dbus_service::error(const std::string & v)
{ app()->emit(this, &dbus_service::error, v); }

}
