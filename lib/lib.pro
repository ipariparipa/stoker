TEMPLATE = lib
CONFIG += console c++17
CONFIG -= app_bundle
CONFIG -= qt

#QMAKE_CXXFLAGS += -std=c++2a

CONFIG += link_pkgconfig
PKGCONFIG += sdbus-c++

CONFIG(STOKER_STATIC) {
    CONFIG += staticlib
}

TARGET = stoker

isEmpty(PREFIX) {
    PREFIX = /usr/local
}
isEmpty(LIBDIR) {
    LIBDIR = lib
}

!CONFIG(STOKER_STATIC) {
    target.path = $$PREFIX/$$LIBDIR
    INSTALLS += target
}

SOURCES += \
    controller.cpp \
    dbus_service.cpp \
    process.cpp \
    session.cpp

HEADERS += \
    dbus_adaptor.h \
    include/stoker/controller.h \
    include/stoker/dbus_service.h \
    include/stoker/process.h \
    include/stoker/property.h \
    include/stoker/session.h \
    session_internal.h \
    utils.h

INCLUDEPATH += \
    include \
    cpp-httplib/ \
    ../metacall/lib/include \

LIBS += \
    -L../metacall/lib -lmetacall

DBUS_ADAPTOR_IFACE += ../dbus/controller.xml

include("../dbus/dbus.pri")
include("../openapi_cpp_helper/common/openapi_cpp_helper_common.pri")
include("../openapi_cpp_helper/rapidjson_serializer/openapi_cpp_helper_rapidjson_serializer.pri")
