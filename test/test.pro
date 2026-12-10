TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

CONFIG += c++20 strict_c++

#QMAKE_CXXFLAGS += -std=c++2a

CONFIG += link_pkgconfig
PKGCONFIG += dbus-1

SOURCES += \
        main.cpp \

HEADERS += \

INCLUDEPATH += \
    ../lib/include \
    ../metacall/lib/include \

LIBS += \
    -L../lib -lstoker \
    -L../metacall/lib -lmetacall
