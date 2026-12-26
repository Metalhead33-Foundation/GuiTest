TEMPLATE = lib
TARGET = MhScripting
CONFIG += shared c++2a
CONFIG -= qt

# Canonical scripting middleware plugin (`Plugins/Scripting/README.md`, `docs/PLUGINS.md`).
# Phase 1 compiles the extracted QuickJS embedding core when `QuickJs.pri` detects
# `quickjs-ng` (shared `libqjs.so`) or a Bellard QuickJS prefix via `QUICKJS_PREFIX`.
DEFINES += MH_SCRIPTING_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Elvavena/Elvavena.pri)
include($$PWD/QuickJs.pri)

SOURCES += \
    ScriptingStub.cpp

HEADERS += \
    ScriptingLib.hpp \
    QuickJS/JsBindingCommon.hpp

!isEmpty(MH_SCRIPTING_QUICKJS_FOUND) {
    SOURCES += \
        QuickJS/Compat/JsCompat.cpp \
        QuickJS/JsBindingRuntime.cpp \
        QuickJS/JsCore.cpp \
        QuickJS/JsException.cpp \
        QuickJS/JsUtil.cpp

    HEADERS += \
        QuickJS/Compat/JsCompat.hpp \
        QuickJS/JsBindingRuntime.hpp \
        QuickJS/JsCore.hpp \
        QuickJS/JsDelegate.hpp \
        QuickJS/JsException.hpp \
        QuickJS/JsUtil.hpp
} else {
    message("QuickJS not detected: building MhScripting without QuickJS core (override with QUICKJS_PREFIX=...)")
}

DISTFILES += \
    README.md \
    Scripting.pri \
    QuickJs.pri
