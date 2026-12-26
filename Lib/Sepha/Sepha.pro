TEMPLATE = lib
TARGET = Sepha
CONFIG += shared c++2a
CONFIG -= qt

DEFINES += MH_SEPHA_EXPORT

INCLUDEPATH += $$PWD/..
# Sepha now uses the shared string, file and memory helpers from the two foundation modules.
LIBS += -L$$OUT_PWD/../Elvavena -lElvavena
LIBS += -L$$OUT_PWD/../Euphemy -lEuphemy

# Window backends are optional and per-platform, gated the way Euphemy gates io_uring and Haruka
# gates PortAudio: the library is probed with pkg-config, and when it is missing the backend is
# compiled out, `Sph::createWindow()` falls back to the null window, and the application still
# runs. The define is the *only* switch, and it is also what the factory branches on.
CONFIG += link_pkgconfig

# XCB, preferred when it is present: no Xlib header, no Xlib link, no second connection. The
# descriptor carries the `xcb_connection_t*` itself, which EGL (`EGL_EXT_platform_xcb`) and Vulkan
# (`VK_KHR_xcb_surface`) both take; GLX opens whatever connection it needs inside KaldiGL.
# xkbcommon-compose gives both X11 backends dead-key composition when XIM is absent.
unix:!macx:system(pkg-config --exists xkbcommon) {
    PKGCONFIG += xkbcommon
    DEFINES += MH_SEPHA_HAS_XKBCOMMON
}

unix:!macx:system(pkg-config --exists xcb xcb-keysyms) {
    PKGCONFIG += xcb xcb-keysyms
    DEFINES += MH_SEPHA_HAS_XCB
    SOURCES += Platform/SphXcbWindow.cpp Platform/SphXcbClipboard.cpp Platform/SphXcbXim.cpp
    HEADERS += Platform/SphXcbWindow.hpp Platform/SphXcbClipboard.hpp Platform/SphXcbXim.hpp
}

unix:!macx:system(pkg-config --exists xcb-randr) {
    PKGCONFIG += xcb-randr
    DEFINES += MH_SEPHA_HAS_XCB_RANDR
}

unix:!macx:system(pkg-config --exists xcb-xinput) {
    PKGCONFIG += xcb-xinput
    DEFINES += MH_SEPHA_HAS_XCB_XINPUT
}

unix:!macx:system(pkg-config --exists xi) {
    PKGCONFIG += xi
    DEFINES += MH_SEPHA_HAS_XI2
}

unix:!macx:system(pkg-config --exists xcursor) {
    PKGCONFIG += xcursor
    DEFINES += MH_SEPHA_HAS_XCURSOR
}

unix:!macx:system(pkg-config --exists xcb-cursor) {
    PKGCONFIG += xcb-cursor
    DEFINES += MH_SEPHA_HAS_XCB_CURSOR
}

unix:!macx:system(pkg-config --exists xcb-render) {
    PKGCONFIG += xcb-render
    DEFINES += MH_SEPHA_HAS_XCB_RENDER
}

unix:!macx:system(pkg-config --exists xcb-xkb) {
    PKGCONFIG += xcb-xkb
    DEFINES += MH_SEPHA_HAS_XCB_XKB
}

unix:!macx:system(pkg-config --exists xscrnsaver) {
    PKGCONFIG += xscrnsaver
    DEFINES += MH_SEPHA_HAS_XSS
}

# Xlib. The connection type Kaldi's GLX path and VK_KHR_xlib_surface take, so it is the shortest
# route from a window to a rendered frame - and the fallback when XCB is not installed.
unix:!macx:system(pkg-config --exists x11) {
    PKGCONFIG += x11
    DEFINES += MH_SEPHA_HAS_X11
    SOURCES += Platform/SphX11Window.cpp Platform/SphX11Clipboard.cpp
    HEADERS += Platform/SphX11Window.hpp Platform/SphX11Clipboard.hpp
}

# Win32. One file and one message loop; the HWND plus its HINSTANCE is the pair Direct3D, WGL
# and VK_KHR_win32_surface take. No extra library: user32 comes with the platform.
win32 {
    DEFINES += MH_SEPHA_HAS_WIN32
    SOURCES += Platform/SphWin32Window.cpp Platform/SphWin32Clipboard.cpp Platform/SphWin32Drag.cpp Platform/SphWin32PlatformServices.cpp
    HEADERS += Platform/SphWin32Window.hpp Platform/SphWin32Clipboard.hpp Platform/SphWin32Drag.hpp Platform/SphWin32Text.hpp Platform/SphWin32PlatformServices.hpp
    LIBS += -limm32 -lshell32 -lole32 -luuid -lcomdlg32
}

# Cocoa. Objective-C++ (NSWindow and NSEvent), so the file is an `OBJECTIVE_SOURCES` entry and
# the only one in the module that needs a framework.
macx {
    DEFINES += MH_SEPHA_HAS_COCOA
    OBJECTIVE_SOURCES += Platform/SphCocoaWindow.mm Platform/SphCocoaClipboard.mm Platform/SphCocoaPlatformServices.mm
    HEADERS += Platform/SphCocoaWindow.hpp Platform/SphCocoaClipboard.hpp Platform/SphCocoaPlatformServices.hpp
}

# Android. The activity owns the surface: this backend wraps a borrowed `ANativeWindow` and the
# host forwards `AInputEvent`s to it, so it needs the NDK and nothing else.
android {
    DEFINES += MH_SEPHA_HAS_ANDROID
    SOURCES += Platform/SphAndroidWindow.cpp Platform/SphAndroidClipboard.cpp
    HEADERS += Platform/SphAndroidWindow.hpp Platform/SphAndroidClipboard.hpp
    LIBS += -landroid
}

# Wayland. `xdg-shell` has no ABI-stable C library: its protocol code is generated from the XML by
# `wayland-scanner`, so the build generates it into the build directory rather than vendoring the
# output. `wayland-protocols` is where the XML lives; both come with the Wayland toolchain.
unix:!macx:system(pkg-config --exists wayland-client wayland-egl xkbcommon wayland-protocols) {
    PKGCONFIG += wayland-client wayland-egl xkbcommon
    DEFINES += MH_SEPHA_HAS_WAYLAND
    SOURCES += Platform/SphWaylandWindow.cpp
    HEADERS += Platform/SphWaylandWindow.hpp

    WAYLAND_PROTOCOLS_DIR = $$system(pkg-config --variable=pkgdatadir wayland-protocols)
    XDG_SHELL_XML = $$WAYLAND_PROTOCOLS_DIR/stable/xdg-shell/xdg-shell.xml
    INCLUDEPATH += $$OUT_PWD

    xdgshellheader.input = XDG_SHELL_XML
    xdgshellheader.output = ${QMAKE_FILE_IN_BASE}-client-protocol.h
    xdgshellheader.commands = wayland-scanner client-header ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
    xdgshellheader.CONFIG += no_link target_predeps
    xdgshellheader.variable_out = HEADERS
    QMAKE_EXTRA_COMPILERS += xdgshellheader

    xdgshellcode.input = XDG_SHELL_XML
    xdgshellcode.output = ${QMAKE_FILE_IN_BASE}-protocol.c
    xdgshellcode.commands = wayland-scanner private-code ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
    xdgshellcode.CONFIG += no_link target_predeps
    xdgshellcode.variable_out = SOURCES
    QMAKE_EXTRA_COMPILERS += xdgshellcode

    # Fractional scaling is a staging protocol in wayland-protocols; generate it when the
    # installed protocol set has the XML, otherwise keep integer output scales.
    FRACTIONAL_SCALE_XML = $$WAYLAND_PROTOCOLS_DIR/staging/fractional-scale/fractional-scale-v1.xml
    exists($$FRACTIONAL_SCALE_XML) {
        DEFINES += MH_SEPHA_HAS_FRACTIONAL_SCALE
        fractionalscaleheader.input = FRACTIONAL_SCALE_XML
        fractionalscaleheader.output = ${QMAKE_FILE_IN_BASE}-client-protocol.h
        fractionalscaleheader.commands = wayland-scanner client-header ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
        fractionalscaleheader.CONFIG += no_link target_predeps
        fractionalscaleheader.variable_out = HEADERS
        QMAKE_EXTRA_COMPILERS += fractionalscaleheader

        fractionalscalecode.input = FRACTIONAL_SCALE_XML
        fractionalscalecode.output = ${QMAKE_FILE_IN_BASE}-protocol.c
        fractionalscalecode.commands = wayland-scanner private-code ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
        fractionalscalecode.CONFIG += no_link target_predeps
        fractionalscalecode.variable_out = SOURCES
        QMAKE_EXTRA_COMPILERS += fractionalscalecode
    }

    # Text input works through `zwp_text_input_v3`, an unstable protocol in wayland-protocols;
    # generate it when the installed protocol set carries the XML.
    TEXT_INPUT_XML = $$WAYLAND_PROTOCOLS_DIR/unstable/text-input/text-input-unstable-v3.xml
    exists($$TEXT_INPUT_XML) {
        DEFINES += MH_SEPHA_HAS_TEXT_INPUT
        textinputheader.input = TEXT_INPUT_XML
        textinputheader.output = ${QMAKE_FILE_IN_BASE}-client-protocol.h
        textinputheader.commands = wayland-scanner client-header ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
        textinputheader.CONFIG += no_link target_predeps
        textinputheader.variable_out = HEADERS
        QMAKE_EXTRA_COMPILERS += textinputheader

        textinputcode.input = TEXT_INPUT_XML
        textinputcode.output = ${QMAKE_FILE_IN_BASE}-protocol.c
        textinputcode.commands = wayland-scanner private-code ${QMAKE_FILE_IN} ${QMAKE_FILE_OUT}
        textinputcode.CONFIG += no_link target_predeps
        textinputcode.variable_out = SOURCES
        QMAKE_EXTRA_COMPILERS += textinputcode
    }
}

unix:!macx:!android {
    SOURCES += Platform/SphLinuxPlatformServices.cpp
    HEADERS += Platform/SphLinuxPlatformServices.hpp
    system(pkg-config --exists xrandr) {
        PKGCONFIG += xrandr
        DEFINES += MH_SEPHA_HAS_XRANDR
    }
}

unix:!macx:system(pkg-config --exists xcb-imdkit) {
    PKGCONFIG += xcb-imdkit
    DEFINES += MH_SEPHA_HAS_IMDKIT
}

unix:!macx:system(pkg-config --exists dbus-1) {
    PKGCONFIG += dbus-1
    DEFINES += MH_SEPHA_HAS_DBUS
}

SOURCES += \
    SphInputScript.cpp \
    SphWindowFactory.cpp \
    Platform/SphNullWindow.cpp \
    Platform/SphPlatformServices.cpp \
    Platform/SphPlatformServicesFactory.cpp \
    Platform/SphAndroidPlatformServices.cpp \
    Access/SphAtSpi.cpp \
    Access/SphAtSpiDbus.cpp \
    Platform/SphClipboard.cpp \
    Platform/SphGamepad.cpp \
    Platform/SphPlatformAdapters.cpp

HEADERS += \
    SephaLib.hpp \
    SphInputScript.hpp \
    SphWindow.hpp \
    SphWindowFactory.hpp \
    Platform/SphWindowState.hpp \
    Platform/SphDisplayScale.hpp \
    Platform/SphScancode.hpp \
    Platform/SphTextCompose.hpp \
    Platform/SphX11Keysyms.hpp \
    Platform/SphNullWindow.hpp \
    Platform/SphPlatformServices.hpp \
    Platform/SphAndroidPlatformServices.hpp \
    Access/SphAtSpi.hpp \
    Access/SphAtSpiDbus.hpp \
    Platform/SphClipboard.hpp \
    Platform/SphGamepad.hpp \
    Platform/SphPlatformAdapters.hpp

DISTFILES += \
    Sepha.pri \
    README.md
