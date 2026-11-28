TEMPLATE = app
CONFIG += console c++17
CONFIG -= app_bundle
CONFIG -= qt

#QMAKE_CXXFLAGS += -std=c++2a

CONFIG += link_pkgconfig
PKGCONFIG += sdbus-c++

TARGET = stoker

isEmpty(PREFIX) {
    PREFIX = /usr/local
}
isEmpty(BINDIR) {
    BINDIR = bin
}

target.path = $$PREFIX/$$BINDIR
INSTALLS += target

SOURCES += \
        main.cpp \

HEADERS += \

INCLUDEPATH += \
        ../lib/include \

LIBS += \

DBUS_PROXY_IFACE += ../dbus/controller.xml

include("../dbus/dbus.pri")
include("../openapi_cpp_helper/common/openapi_cpp_helper_common.pri")
