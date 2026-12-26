TEMPLATE = lib
TARGET = MhScripting
CONFIG += shared c++2a
CONFIG -= qt

# Canonical scripting middleware plugin (`Plugins/Scripting/README.md`, `docs/PLUGINS.md`).
# Compiles the direct-QuickJS embedding core when `QuickJs.pri` detects `quickjs-ng`
# or `QUICKJS_PREFIX`, plus the shared endian-aware Binary/Schema I/O layer and all
# WasmJIT embedder seams (`Plugins/Scripting/Wasm/`).
DEFINES += MH_SCRIPTING_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Elvavena/Elvavena.pri)
include($$PWD/QuickJs.pri)
include($$PWD/WasmJit.pri)

SOURCES += \
    ScriptingStub.cpp \
    Binary/BinaryIo.cpp \
    Wasm/WasmAgentScheduler.cpp \
    Wasm/WasmComponentExecutorImpl.cpp \
    Wasm/WasmDelegate.cpp \
    Wasm/WasmDiagnosticsBridge.cpp \
    Wasm/WasmHostObjectRegistry.cpp \
    Wasm/WasmPhysFsIo.cpp \
    Wasm/WasmRuntimeHostConfig.cpp

HEADERS += \
    ScriptingLib.hpp \
    Binary/BinaryIo.hpp \
    Binary/SandboxIoGuard.hpp \
    QuickJS/JsBindingCommon.hpp \
    Wasm/WasmAgentScheduler.hpp \
    Wasm/WasmComponentExecutorImpl.hpp \
    Wasm/WasmDelegate.hpp \
    Wasm/WasmDiagnosticsBridge.hpp \
    Wasm/WasmHostObjectRegistry.hpp \
    Wasm/WasmItemModel.hpp \
    Wasm/WasmPhysFsIo.hpp \
    Wasm/WasmRuntimeHostConfig.hpp

!isEmpty(MH_SCRIPTING_QUICKJS_FOUND) {
    SOURCES += \
        Binary/BinaryQuickJs.cpp \
        QuickJS/JsBindingRuntime.cpp \
        QuickJS/JsCore.cpp \
        QuickJS/JsException.cpp \
        Wasm/WasmContinuationBridge.cpp \
        Wasm/WasmJsBuiltins.cpp \
        Wasm/WasmQuickJsBridge.cpp

    HEADERS += \
        Binary/BinaryQuickJs.hpp \
        QuickJS/JsBindingRuntime.hpp \
        QuickJS/JsCore.hpp \
        QuickJS/JsDelegate.hpp \
        QuickJS/JsException.hpp \
        Wasm/WasmContinuationBridge.hpp \
        Wasm/WasmJsBuiltins.hpp \
        Wasm/WasmQuickJsBridge.hpp
} else {
    message("QuickJS not detected: building MhScripting without QuickJS core (override with QUICKJS_PREFIX=...)")
}

DISTFILES += \
    README.md \
    Scripting.pri \
    QuickJs.pri \
    WasmJit.pri
