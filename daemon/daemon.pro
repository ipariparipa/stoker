TEMPLATE = app
CONFIG += console c++17
CONFIG -= app_bundle
CONFIG -= qt

#QMAKE_CXXFLAGS += -std=c++2a

CONFIG += link_pkgconfig
PKGCONFIG += sdbus-c++

TARGET = stokerd

isEmpty(PREFIX) {
    PREFIX = /usr/local
}
isEmpty(BINDIR) {
    BINDIR = bin
}
isEmpty(SYSTEMDDIR) {
    SYSTEMDDIR = /etc/systemd
}
isEmpty(LOCALSTATEDIR) {
    LOCALSTATEDIR = /var
}
isEmpty(DBUSDIR) {
    DBUSDIR = /etc/dbus-1/system.d
}

isEmpty(WORKINGDIR) {
    WORKINGDIR = "$$LOCALSTATEDIR/lib/stokerd"
}

QMAKE_SUBSTITUTES += ../install/stokerd.service.in

unit.path = "$$SYSTEMDDIR/system"
unit.files = ../install/stokerd.service
INSTALLS += unit

dbus_conf.path = "$$DBUSDIR"
dbus_conf.files = ../install/org.codeberg.ipariparipa.stoker.conf
INSTALLS += dbus_conf

config.path = "$$PREFIX/etc"
config.files = ../install/stokerd.conf
INSTALLS += config

workdir.path = "$$WORKINGDIR"
workdir.commands = mkdir -p "$$WORKINGDIR"
workdir.CONFIG += no_check_exist
INSTALLS += workdir

target.path = "$$PREFIX/$$BINDIR"
INSTALLS += target

SOURCES += \
        main.cpp \

HEADERS += \

INCLUDEPATH += \
    ../lib/include \
    ../metacall/lib/include \

LIBS += \
    -L../lib -lstoker \
    -L../metacall/lib -lmetacall
