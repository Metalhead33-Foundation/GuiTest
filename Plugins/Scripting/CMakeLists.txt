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

add_library(MhScriptingWasm SHARED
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
add_library(MhLib::ScriptingWasm ALIAS MhScriptingWasm)
mh_configure_shared_lib(MhScriptingWasm MH_SCRIPTING_EXPORT)
add_dependencies(MhScriptingWasm MhScriptingWasiGen)

target_include_directories(MhScriptingWasm
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Plugins>"
        "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_link_libraries(MhScriptingWasm
    PUBLIC
        MhLib::Elvavena
        MhLib::Euphemy
        WasmJIT::WasmBase
)
target_compile_definitions(MhScriptingWasm PUBLIC MH_SCRIPTING_HAS_WASMJIT)

# QuickJS detection via cmake/FindQuickJS.cmake (matching the retired QuickJs.pri policy).
find_package(QuickJS QUIET)

set(_qjs_mode "none")
set(_qjs_consumer_defines "")
set(_qjs_prefix_resolved "")

if(QuickJS_FOUND)
    target_compile_definitions(MhScriptingWasm PRIVATE MH_SCRIPTING_BUILD_HAS_QUICKJS)

    add_library(MhScriptingQuickJs SHARED
        Binary/BinaryQuickJs.cpp
        QuickJS/JsBindingRuntime.cpp
        QuickJS/JsCore.cpp
        QuickJS/JsException.cpp
        Wasm/WasmContinuationBridge.cpp
        Wasm/WasmJsBuiltins.cpp
        Wasm/WasmQuickJsBridge.cpp
    )
    add_library(MhLib::ScriptingQuickJs ALIAS MhScriptingQuickJs)
    mh_configure_shared_lib(MhScriptingQuickJs MH_SCRIPTING_QUICKJS_EXPORT)
    target_link_libraries(MhScriptingQuickJs
        PUBLIC
            MhLib::ScriptingWasm
            QuickJS::QuickJS
    )
    set(_qjs_mode "${QuickJS_MODE}")
    if(QuickJS_FLAVOR STREQUAL "ng")
        target_compile_definitions(MhScriptingQuickJs PUBLIC MH_SCRIPTING_HAS_QUICKJS MH_SCRIPTING_QUICKJS_NG)
        set(_qjs_consumer_defines "MH_SCRIPTING_HAS_QUICKJS MH_SCRIPTING_QUICKJS_NG")
    else()
        set(_qjs_prefix_resolved "${QuickJS_PREFIX}")
        target_compile_definitions(MhScriptingQuickJs PUBLIC MH_SCRIPTING_HAS_QUICKJS)
        set(_qjs_consumer_defines "MH_SCRIPTING_HAS_QUICKJS")
    endif()

    mh_install_library(MhScriptingQuickJs EXPORT_SET MhLibScriptingTargets EXPORT_NAME ScriptingQuickJs)
else()
    message(STATUS "QuickJS not detected: building MhScriptingWasm without MhScriptingQuickJs (override with -DMHLIB_QUICKJS_PREFIX=...)")
endif()

# Backwards-compatible umbrella target combining MhScriptingWasm + optional MhScriptingQuickJs.
add_library(MhScripting INTERFACE)
add_library(MhLib::Scripting ALIAS MhScripting)
target_link_libraries(MhScripting INTERFACE MhLib::ScriptingWasm)
if(QuickJS_FOUND)
    target_link_libraries(MhScripting INTERFACE MhLib::ScriptingQuickJs)
endif()

if(QuickJS_FOUND)
    set(MHLIB_INSTALLED_WITH_QUICKJS ON CACHE INTERNAL "Whether MhScriptingQuickJs links QuickJS")
else()
    set(MHLIB_INSTALLED_WITH_QUICKJS OFF CACHE INTERNAL "Whether MhScriptingQuickJs links QuickJS")
endif()

set(MHLIB_QUICKJS_CONSUMER_DEFINES "${_qjs_consumer_defines}" CACHE INTERNAL "QuickJS defines for mhlib-consumer.pri")
set(MHLIB_QUICKJS_CONSUMER_MODE "${_qjs_mode}" CACHE INTERNAL "QuickJS mode for mhlib-consumer.pri")
set(MHLIB_QUICKJS_CONSUMER_PREFIX "${_qjs_prefix_resolved}" CACHE INTERNAL "QuickJS prefix for mhlib-consumer.pri")

# Optional non-JS Tier-1 scripting plugins (all share MhLib::ScriptingWasm; none enter MhScripting umbrella).
set(_mh_has_lua OFF)
set(_mh_lua_is_luajit OFF)
if(MHLIB_SCRIPTING_LUA AND PkgConfig_FOUND)
    if(MHLIB_LUA_FLAVOR STREQUAL "lua5.4")
        pkg_check_modules(MH_LUA QUIET IMPORTED_TARGET lua5.4)
    elseif(MHLIB_LUA_FLAVOR STREQUAL "luajit")
        pkg_check_modules(MH_LUA QUIET IMPORTED_TARGET luajit)
        if(MH_LUA_FOUND)
            set(_mh_lua_is_luajit ON)
        endif()
    else()
        pkg_check_modules(MH_LUA QUIET IMPORTED_TARGET luajit)
        if(MH_LUA_FOUND)
            set(_mh_lua_is_luajit ON)
        else()
            pkg_check_modules(MH_LUA QUIET IMPORTED_TARGET lua5.4)
            if(NOT MH_LUA_FOUND)
                pkg_check_modules(MH_LUA QUIET IMPORTED_TARGET lua5.3)
            endif()
            if(NOT MH_LUA_FOUND)
                pkg_check_modules(MH_LUA QUIET IMPORTED_TARGET lua)
            endif()
        endif()
    endif()

    if(MH_LUA_FOUND)
        set(_mh_has_lua ON)
        target_compile_definitions(MhScriptingWasm PRIVATE MH_SCRIPTING_BUILD_HAS_LUA)
        add_library(MhScriptingLua SHARED
            Lua/LuaCore.cpp
            Lua/LuaDelegate.cpp
            Lua/LuaHostBridge.cpp
        )
        add_library(MhLib::ScriptingLua ALIAS MhScriptingLua)
        mh_configure_shared_lib(MhScriptingLua MH_SCRIPTING_LUA_EXPORT)
        target_link_libraries(MhScriptingLua
            PUBLIC
                MhLib::ScriptingWasm
                PkgConfig::MH_LUA
        )
        target_compile_definitions(MhScriptingLua PUBLIC MH_SCRIPTING_HAS_LUA)
        if(_mh_lua_is_luajit)
            target_compile_definitions(MhScriptingLua PUBLIC MH_SCRIPTING_LUA_IS_LUAJIT)
        endif()
        mh_install_library(MhScriptingLua EXPORT_SET MhLibScriptingTargets EXPORT_NAME ScriptingLua)
    else()
        message(STATUS "Lua/LuaJIT not detected: skipping MhScriptingLua (flavor=${MHLIB_LUA_FLAVOR})")
    endif()
endif()
set(MHLIB_INSTALLED_WITH_LUA ${_mh_has_lua} CACHE INTERNAL "Whether MhScriptingLua was built")

set(_mh_has_ruby OFF)
if(MHLIB_SCRIPTING_RUBY AND PkgConfig_FOUND)
    foreach(_rb_pkg ruby-3.4 ruby-3.3 ruby-3.2 ruby)
        pkg_check_modules(MH_RUBY QUIET IMPORTED_TARGET ${_rb_pkg})
        if(MH_RUBY_FOUND)
            break()
        endif()
    endforeach()

    if(MH_RUBY_FOUND)
        set(_mh_has_ruby ON)
        target_compile_definitions(MhScriptingWasm PRIVATE MH_SCRIPTING_BUILD_HAS_RUBY)
        add_library(MhScriptingRuby SHARED
            Ruby/RubyCore.cpp
            Ruby/RubyDelegate.cpp
            Ruby/RubyHostBridge.cpp
        )
        add_library(MhLib::ScriptingRuby ALIAS MhScriptingRuby)
        mh_configure_shared_lib(MhScriptingRuby MH_SCRIPTING_RUBY_EXPORT)
        target_link_libraries(MhScriptingRuby
            PUBLIC
                MhLib::ScriptingWasm
                PkgConfig::MH_RUBY
        )
        target_compile_definitions(MhScriptingRuby PUBLIC MH_SCRIPTING_HAS_RUBY)
        mh_install_library(MhScriptingRuby EXPORT_SET MhLibScriptingTargets EXPORT_NAME ScriptingRuby)
    else()
        message(STATUS "CRuby not detected: skipping MhScriptingRuby")
    endif()
endif()
set(MHLIB_INSTALLED_WITH_RUBY ${_mh_has_ruby} CACHE INTERNAL "Whether MhScriptingRuby was built")

set(_mh_has_python OFF)
if(MHLIB_SCRIPTING_PYTHON AND PkgConfig_FOUND)
    foreach(_py_pkg python-3.13-embed python-3.12-embed python-3.14-embed python-3.11-embed python3-embed)
        pkg_check_modules(MH_PYTHON QUIET IMPORTED_TARGET ${_py_pkg})
        if(MH_PYTHON_FOUND)
            break()
        endif()
    endforeach()

    if(MH_PYTHON_FOUND)
        set(_mh_has_python ON)
        target_compile_definitions(MhScriptingWasm PRIVATE MH_SCRIPTING_BUILD_HAS_PYTHON)
        add_library(MhScriptingPython SHARED
            Python/PythonCore.cpp
            Python/PythonDelegate.cpp
            Python/PythonHostBridge.cpp
        )
        add_library(MhLib::ScriptingPython ALIAS MhScriptingPython)
        mh_configure_shared_lib(MhScriptingPython MH_SCRIPTING_PYTHON_EXPORT)
        target_link_libraries(MhScriptingPython
            PUBLIC
                MhLib::ScriptingWasm
                PkgConfig::MH_PYTHON
        )
        target_compile_definitions(MhScriptingPython PUBLIC MH_SCRIPTING_HAS_PYTHON)
        mh_install_library(MhScriptingPython EXPORT_SET MhLibScriptingTargets EXPORT_NAME ScriptingPython)
    else()
        message(STATUS "CPython embed not detected: skipping MhScriptingPython")
    endif()
endif()
set(MHLIB_INSTALLED_WITH_PYTHON ${_mh_has_python} CACHE INTERNAL "Whether MhScriptingPython was built")

mh_install_library(MhScriptingWasm EXPORT_SET MhLibScriptingTargets EXPORT_NAME ScriptingWasm)
mh_install_library(MhScripting EXPORT_SET MhLibScriptingTargets EXPORT_NAME Scripting)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Scripting)
