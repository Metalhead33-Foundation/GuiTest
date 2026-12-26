# Consumer-side include for the Scripting middleware plugin: puts `Plugins/` on
# the include path so `<Scripting/ScriptingLib.hpp>`, `<Scripting/QuickJS/...>`,
# `<Scripting/Binary/...>`, and `<Scripting/Wasm/...>` resolve, links `libMhScripting`
# from the build tree, pulls Elvavena in with `Elvavena.pri`, matches the plugin's
# QuickJS detection via `QuickJs.pri`, and wires WasmJIT via `WasmJit.pri`.
INCLUDEPATH += $$quote($$PWD/..)
SCRIPTING_BUILD_DIR = $$shadowed($$PWD)
LIBS += -L$$SCRIPTING_BUILD_DIR -lMhScripting
include($$PWD/../../Lib/Elvavena/Elvavena.pri)
include($$PWD/QuickJs.pri)
include($$PWD/WasmJit.pri)
