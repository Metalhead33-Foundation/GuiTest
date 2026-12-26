TEMPLATE = lib
TARGET = MhScripting
CONFIG += shared c++2a
CONFIG -= qt

# Canonical scripting middleware plugin stub (`Plugins/Scripting/README.md`, `docs/PLUGINS.md`).
# Intentionally carries no QuickJS or WasmJIT link dependency until Phase 1 extracts the
# runtime host from `Sandbox/JS/` and the automated binding generator lands.
DEFINES += MH_SCRIPTING_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Elvavena/Elvavena.pri)

SOURCES += \
    ScriptingStub.cpp

HEADERS += \
    ScriptingLib.hpp

DISTFILES += \
    README.md \
    Scripting.pri
