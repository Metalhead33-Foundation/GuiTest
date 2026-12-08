TEMPLATE = lib
TARGET = Sepha
CONFIG += shared c++2a
CONFIG -= qt

DEFINES += MH_SEPHA_EXPORT

INCLUDEPATH += $$PWD/..

# No external library is linked: a window backend is added per platform, gated the way Euphemy
# gates io_uring and Haruka gates PortAudio. A block looks like
#
#     unix:!macx:system(pkg-config --exists xcb) {
#         PKGCONFIG += xcb
#         DEFINES += MH_SEPHA_HAS_X11
#         SOURCES += Platform/SphX11Window.cpp
#         HEADERS += Platform/SphX11Window.hpp
#     }
#
# and `SphWindowFactory.cpp` adds the matching branch plus `selectedBackend`. The define is the
# only switch: a host without the headers compiles the branch out, `createWindow()` falls back to
# the null window, and the application still runs. No backend has landed yet.

SOURCES += \
    SphWindowFactory.cpp \
    Platform/SphNullWindow.cpp

HEADERS += \
    SephaLib.hpp \
    SphWindow.hpp \
    SphWindowFactory.hpp \
    Platform/SphNullWindow.hpp

DISTFILES += \
    Sepha.pri \
    README.md
