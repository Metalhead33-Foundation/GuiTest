add_library(MhScripting SHARED
    ScriptingStub.cpp
    Binary/BinaryIo.cpp
    Wasm/WasmAgentScheduler.cpp
    Wasm/WasmComponentExecutorImpl.cpp
    Wasm/WasmDelegate.cpp
    Wasm/WasmDiagnosticsBridge.cpp
    Wasm/WasmHostObjectRegistry.cpp
    Wasm/WasmPhysFsIo.cpp
    Wasm/WasmRuntimeHostConfig.cpp
)
add_library(MhLib::Scripting ALIAS MhScripting)
mh_configure_shared_lib(MhScripting MH_SCRIPTING_EXPORT)

target_include_directories(MhScripting PUBLIC "${CMAKE_SOURCE_DIR}/Plugins")
target_link_libraries(MhScripting
    PUBLIC
        MhLib::Elvavena
        MhLib::Euphemy
        WasmJIT::WasmBase
)
target_compile_definitions(MhScripting PUBLIC MH_SCRIPTING_HAS_WASMJIT)

# QuickJS detection matching the retired QuickJs.pri policy.
set(_qjs_found OFF)
set(_qjs_mode "none")
set(_qjs_consumer_defines "")
set(_qjs_prefix_resolved "")

if("${MHLIB_QUICKJS_PREFIX}" STREQUAL "")
    pkg_check_modules(QUICKJS_NG QUIET IMPORTED_TARGET quickjs-ng)
    if(QUICKJS_NG_FOUND)
        set(_qjs_found ON)
        set(_qjs_mode "pkgconfig")
        target_link_libraries(MhScripting PUBLIC PkgConfig::QUICKJS_NG)
        target_compile_definitions(MhScripting PUBLIC MH_SCRIPTING_HAS_QUICKJS MH_SCRIPTING_QUICKJS_NG)
        set(_qjs_consumer_defines "MH_SCRIPTING_HAS_QUICKJS MH_SCRIPTING_QUICKJS_NG")
    else()
        set(_qjs_prefix "/usr/local")
    endif()
else()
    set(_qjs_prefix "${MHLIB_QUICKJS_PREFIX}")
endif()

if(NOT _qjs_found AND EXISTS "${_qjs_prefix}/include/quickjs/quickjs.h")
    set(_qjs_found ON)
    set(_qjs_mode "prefix")
    set(_qjs_prefix_resolved "${_qjs_prefix}")
    target_include_directories(MhScripting SYSTEM PUBLIC "${_qjs_prefix}/include/quickjs")
    target_link_directories(MhScripting PUBLIC "${_qjs_prefix}/lib/quickjs")
    target_link_libraries(MhScripting PUBLIC quickjs m ${CMAKE_DL_LIBS} Threads::Threads)
    target_compile_definitions(MhScripting PUBLIC MH_SCRIPTING_HAS_QUICKJS)
    set(_qjs_consumer_defines "MH_SCRIPTING_HAS_QUICKJS")
endif()

if(_qjs_found)
    target_sources(MhScripting PRIVATE
        Binary/BinaryQuickJs.cpp
        QuickJS/JsBindingRuntime.cpp
        QuickJS/JsCore.cpp
        QuickJS/JsException.cpp
        Wasm/WasmContinuationBridge.cpp
        Wasm/WasmJsBuiltins.cpp
        Wasm/WasmQuickJsBridge.cpp
    )
else()
    message(STATUS "QuickJS not detected: building MhScripting without QuickJS core (override with -DMHLIB_QUICKJS_PREFIX=...)")
endif()

set(MHLIB_QUICKJS_CONSUMER_DEFINES "${_qjs_consumer_defines}" CACHE INTERNAL "QuickJS defines for mhlib-consumer.pri")
set(MHLIB_QUICKJS_CONSUMER_MODE "${_qjs_mode}" CACHE INTERNAL "QuickJS mode for mhlib-consumer.pri")
set(MHLIB_QUICKJS_CONSUMER_PREFIX "${_qjs_prefix_resolved}" CACHE INTERNAL "QuickJS prefix for mhlib-consumer.pri")
