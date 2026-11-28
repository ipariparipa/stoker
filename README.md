# 🚢 Stoker

## Main Concept
To have a simple, minimized and flexible background process runner independently from systemd.

### Features
- Building a background process as a user (not sudoer, but with the premission delegated by the root) and run it without a logged in user
- Collect the logs or completly hide
- On time log monitoring on more parallel channels
- Start an ad-hoc process (its definition is not stored)
- Easy, lightweight cli remote-control (maybe a GUI in the future)

## Dependencies
- Linux
- C++17, STL
- libsdbus-1
- system d-bus
- rapidjson
- qmake (only for build)

## Build
```bash
git clone https://github.com/ipariparipa/stoker.git
cd stoker
git submodule update --init --recursive .
qmake CONFIG+="STOKER_STATIC METACALL_STATIC"
make -j4
sudo make install
```

### Installing as a systemd unit
```bash
sudo systemctl daemon-reload
sudo systemctl enable stoker
sudo systemctl start stoker
```

### Add permission to your user to create and manage own session
/etc/dbus-1/system.d/io.github.ipariparipa.stoker.conf
```xml
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE busconfig PUBLIC
 "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>

    <policy user="root">
        <allow own="io.github.ipariparipa.stoker"/>
    </policy>

    <policy user="my_user">
        <allow own="io.github.ipariparipa.stoker"/>
    </policy>

    <policy context="default">
        <allow send_destination="io.github.ipariparipa.stoker"
               send_interface="org.freedesktop.DBus.Introspectable"/>

        <allow send_destination="io.github.ipariparipa.stoker"
               send_interface="io.github.ipariparipa.stoker.controller" />
    </policy>

</busconfig>
```

## Examples
### Using a `Stokerfile`
The Stokerfile is a simple json.
"my_long_time_bg_app/Stokerfile"
```json
{
    "user":"my_user",
    "env_var":{},
    "run_dir":"/home/my_user/my_bg_app",
    "starting.policy":"manual",
    "watchdog.restart_delay":600,
    "watchdog.policy":"none",
    "command":["./start.sh"],
    "log_cache.auto_clear_delay":0,
    "log_cache.auto_clear_enabled":false,
    "log_cache.lines":50,
    "logging.file":"",
    "logging.saving_interval":1000,
    "logging.saving_enabled":false
    "stopping.abort":false,
    "stopping.auto_abort_enabled":false,
    "stopping.auto_abort_timeout":5000,
}
```
(Run `stoker info -s` to get more info about the keys.)

### Make a session
```bash
cd my_long_time_bg_app
stoker make my_bg_app
```

### Start an ad-hoc process
```bash
cd my_long_time_bg_app
stoker launch my_bg_app -m ./start.sh --my_arg
```

### Queries
#### Get list of your sessions
```bash
stoker list -v
```

#### Start monitoring of a session
```bash
stoker mon my_bg_app
```
