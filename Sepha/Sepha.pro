TEMPLATE = lib
TARGET = Sepha
CONFIG += shared c++2a
CONFIG -= qt

DEFINES += MH_SEPHA_EXPORT

INCLUDEPATH += $$PWD/..

# Window backends are optional and per-platform, gated the way Euphemy gates io_uring and Haruka
# gates PortAudio: the library is probed with pkg-config, and when it is missing the backend is
# compiled out, `Sph::createWindow()` falls back to the null window, and the application still
# runs. The define is the *only* switch, and it is also what the factory branches on.
CONFIG += link_pkgconfig

# XCB, preferred when it is present: the event loop and window management then run without
# Xlib's global state. It still needs libX11, because a `Kld::SystemWindowInfo` for X11 carries a
# `Display*` - that is what GLX and VK_KHR_xlib_surface take (see Platform/SphXcbWindow.hpp).
unix:!macx:system(pkg-config --exists xcb xcb-keysyms x11) {
    PKGCONFIG += xcb xcb-keysyms x11
    DEFINES += MH_SEPHA_HAS_XCB
    SOURCES += Platform/SphXcbWindow.cpp
    HEADERS += Platform/SphXcbWindow.hpp
}

# Xlib. The connection type Kaldi's GLX path and VK_KHR_xlib_surface take, so it is the shortest
# route from a window to a rendered frame - and the fallback when XCB is not installed.
unix:!macx:system(pkg-config --exists x11) {
    PKGCONFIG += x11
    DEFINES += MH_SEPHA_HAS_X11
    SOURCES += Platform/SphX11Window.cpp
    HEADERS += Platform/SphX11Window.hpp
}

# Win32. One file and one message loop; the HWND plus its HINSTANCE is the pair Direct3D, WGL
# and VK_KHR_win32_surface take. No extra library: user32 comes with the platform.
win32 {
    DEFINES += MH_SEPHA_HAS_WIN32
    SOURCES += Platform/SphWin32Window.cpp
    HEADERS += Platform/SphWin32Window.hpp
}

# Cocoa. Objective-C++ (NSWindow and NSEvent), so the file is an `OBJECTIVE_SOURCES` entry and
# the only one in the module that needs a framework.
macx {
    DEFINES += MH_SEPHA_HAS_COCOA
    OBJECTIVE_SOURCES += Platform/SphCocoaWindow.mm
    HEADERS += Platform/SphCocoaWindow.hpp
}

# Android. The activity owns the surface: this backend wraps a borrowed `ANativeWindow` and the
# host forwards `AInputEvent`s to it, so it needs the NDK and nothing else.
android {
    DEFINES += MH_SEPHA_HAS_ANDROID
    SOURCES += Platform/SphAndroidWindow.cpp
    HEADERS += Platform/SphAndroidWindow.hpp
    LIBS += -landroid
}

SOURCES += \
    SphWindowFactory.cpp \
    Platform/SphNullWindow.cpp

HEADERS += \
    SephaLib.hpp \
    SphWindow.hpp \
    SphWindowFactory.hpp \
    Platform/SphWindowState.hpp \
    Platform/SphX11Keysyms.hpp \
    Platform/SphNullWindow.hpp

DISTFILES += \
    Sepha.pri \
    README.md
