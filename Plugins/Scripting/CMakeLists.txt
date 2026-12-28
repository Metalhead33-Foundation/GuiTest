set(_wasi_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/wasi")
set(_wasi_p1_hpp "${_wasi_gen_dir}/wasi_preview1_generated.hpp")
set(_wasi_p2_hpp "${_wasi_gen_dir}/wasi_preview2_generated.hpp")
set(_wasi_p3_hpp "${_wasi_gen_dir}/wasi_preview3_generated.hpp")

add_custom_command(
    OUTPUT "${_wasi_p1_hpp}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_wasi_gen_dir}"
    COMMAND $<TARGET_FILE:wasmjit-bindings>
        --witx "${CMAKE_CURRENT_SOURCE_DIR}/Wasm/Wasi/wit/preview1/wasi_snapshot_preview1.witx"
        --direction g2h
        --module-name wasi_snapshot_preview1
        --emit cpp-typedefs
        --output "${_wasi_p1_hpp}"
    DEPENDS
        wasmjit-bindings
        "${CMAKE_CURRENT_SOURCE_DIR}/Wasm/Wasi/wit/preview1/wasi_snapshot_preview1.witx"
    COMMENT "Generating WASI Preview 1 C++ signatures via wasmjit-bindings"
    VERBATIM
)
add_custom_command(
    OUTPUT "${_wasi_p2_hpp}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_wasi_gen_dir}"
    COMMAND $<TARGET_FILE:wasmjit-bindings>
        --wit "${CMAKE_CURRENT_SOURCE_DIR}/Wasm/Wasi/wit/preview2/wasi-preview2.wit"
        --wit-world mh-wasi-preview2
        --direction g2h
        --module-name wasi_preview2
        --emit cpp-component-signatures
        --output "${_wasi_p2_hpp}"
    DEPENDS
        wasmjit-bindings
        "${CMAKE_CURRENT_SOURCE_DIR}/Wasm/Wasi/wit/preview2/wasi-preview2.wit"
    COMMENT "Generating WASI Preview 2 C++ component signatures via wasmjit-bindings"
    VERBATIM
)
add_custom_command(
    OUTPUT "${_wasi_p3_hpp}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_wasi_gen_dir}"
    COMMAND $<TARGET_FILE:wasmjit-bindings>
        --wit "${CMAKE_CURRENT_SOURCE_DIR}/Wasm/Wasi/wit/preview3/wasi-preview3.wit"
        --wit-world mh-wasi-preview3
        --direction g2h
        --module-name wasi_preview3
        --emit cpp-component-signatures
        --output "${_wasi_p3_hpp}"
    DEPENDS
        wasmjit-bindings
        "${CMAKE_CURRENT_SOURCE_DIR}/Wasm/Wasi/wit/preview3/wasi-preview3.wit"
    COMMENT "Generating WASI Preview 3 C++ component signatures via wasmjit-bindings"
    VERBATIM
)
add_custom_target(MhScriptingWasiGen DEPENDS "${_wasi_p1_hpp}" "${_wasi_p2_hpp}" "${_wasi_p3_hpp}")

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
    Wasm/Wasi/WasiPolicy.cpp
    Wasm/Wasi/WasiHostCore.cpp
    Wasm/Wasi/WasiPreview1.cpp
    Wasm/Wasi/WasiPreview2.cpp
    Wasm/Wasi/WasiPreview3.cpp
    Wasm/Wasi/WasiHost.cpp
)
add_library(MhLib::Scripting ALIAS MhScripting)
mh_configure_shared_lib(MhScripting MH_SCRIPTING_EXPORT)
add_dependencies(MhScripting MhScriptingWasiGen)

target_include_directories(MhScripting
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
        "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_link_libraries(MhScripting
    PUBLIC
        MhLib::Elvavena
        MhLib::Euphemy
        WasmJIT::WasmBase
)
target_compile_definitions(MhScripting PUBLIC MH_SCRIPTING_HAS_WASMJIT)

# QuickJS detection via cmake/FindQuickJS.cmake (matching the retired QuickJs.pri policy).
find_package(QuickJS QUIET)

set(_qjs_mode "none")
set(_qjs_consumer_defines "")
set(_qjs_prefix_resolved "")

if(QuickJS_FOUND)
    target_link_libraries(MhScripting PUBLIC QuickJS::QuickJS)
    set(_qjs_mode "${QuickJS_MODE}")
    if(QuickJS_FLAVOR STREQUAL "ng")
        target_compile_definitions(MhScripting PUBLIC MH_SCRIPTING_HAS_QUICKJS MH_SCRIPTING_QUICKJS_NG)
        set(_qjs_consumer_defines "MH_SCRIPTING_HAS_QUICKJS MH_SCRIPTING_QUICKJS_NG")
    else()
        set(_qjs_prefix_resolved "${QuickJS_PREFIX}")
        target_compile_definitions(MhScripting PUBLIC MH_SCRIPTING_HAS_QUICKJS)
        set(_qjs_consumer_defines "MH_SCRIPTING_HAS_QUICKJS")
    endif()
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

if(QuickJS_FOUND)
    set(MHLIB_INSTALLED_WITH_QUICKJS ON CACHE INTERNAL "Whether MhScripting links QuickJS")
else()
    set(MHLIB_INSTALLED_WITH_QUICKJS OFF CACHE INTERNAL "Whether MhScripting links QuickJS")
endif()

set(MHLIB_QUICKJS_CONSUMER_DEFINES "${_qjs_consumer_defines}" CACHE INTERNAL "QuickJS defines for mhlib-consumer.pri")
set(MHLIB_QUICKJS_CONSUMER_MODE "${_qjs_mode}" CACHE INTERNAL "QuickJS mode for mhlib-consumer.pri")
set(MHLIB_QUICKJS_CONSUMER_PREFIX "${_qjs_prefix_resolved}" CACHE INTERNAL "QuickJS prefix for mhlib-consumer.pri")

mh_install_library(MhScripting EXPORT_SET MhLibScriptingTargets EXPORT_NAME Scripting)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Scripting)
