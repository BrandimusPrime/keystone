QT += core gui qml quick quickcontrols2 dbus network

CONFIG += c++17 release
TARGET = keystone
TEMPLATE = app

HEADERS += \
    src/backend.h \
    src/desk.h \
    src/dex.h \
    src/feed.h \
    src/money.h \
    src/sources.h \
    src/theme.h \
    src/translator.h

SOURCES += \
    src/main.cpp \
    src/backend.cpp \
    src/desk.cpp \
    src/dex.cpp \
    src/feed.cpp \
    src/money.cpp \
    src/sources.cpp \
    src/theme.cpp \
    src/translator.cpp

RESOURCES += src/resources.qrc

LIBS += -lz
