TEMPLATE = app
CONFIG += console c++17
CONFIG -= app_bundle
CONFIG -= qt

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
