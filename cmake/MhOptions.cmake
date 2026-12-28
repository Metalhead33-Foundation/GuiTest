include_guard(GLOBAL)

# Default single-config generators to Release when no build type is specified.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING
        "Build type (Release, Debug, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

find_package(PkgConfig QUIET)
find_package(Threads REQUIRED)

# Top-level architectural layer toggles.
option(MHLIB_BUILD_CORE           "Build core libraries under Lib/"                        ON)
option(MHLIB_BUILD_GRAPHICS       "Build Kaldi backends, Lotte, and SpirvAsm under Lib/"   ON)
option(MHLIB_BUILD_WASMJIT        "Build WasmJIT runtime and backends"                     ON)
option(MHLIB_BUILD_PLUGINS        "Build optional plugins under Plugins/"                  ON)
option(MHLIB_BUILD_TOOLS          "Build offline tools under Tools/"                       ON)
option(MHLIB_BUILD_TESTS          "Build UnitTests Catch2 suite and register CTest"        ON)
option(MHLIB_BUILD_PLATFORM_TESTS "Build lean foundation/platform Catch2 suite (PlatformTests)" OFF)
option(MHLIB_BUILD_WASMJIT_TESTS  "Build WasmJIT/Test harness"                             ON)

# Optional behaviour toggles.
option(MHLIB_USE_SYSTEM_CSS      "Prefer system libcss over vendored extern/netsurf"   OFF)
option(MHLIB_SHADER_DEBUG        "Pass --debug-info to ShaderGen"                      OFF)
option(MHLIB_PROVENANCE_RUST     "Enable opt-in rust-gpu shader provenance probe"      OFF)
option(MHLIB_ENABLE_LTO          "Enable link-time optimization (IPO/LTO) in Release"  OFF)
option(MHLIB_NATIVE_ARCH         "Pass -march=native in Release builds"                OFF)

set(_mh_ipo_supported FALSE)
if(MHLIB_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _mh_ipo_supported OUTPUT _mh_ipo_error)
    if(NOT _mh_ipo_supported)
        message(WARNING "MHLIB_ENABLE_LTO requested but IPO/LTO is unsupported: ${_mh_ipo_error}")
    endif()
endif()

# Per-plugin toggles.
option(MHLIB_PLUGIN_GLTF         "Build Plugins/Gltf"                                  ON)
option(MHLIB_PLUGIN_ASSIMP       "Build Plugins/Assimp"                                ON)
option(MHLIB_PLUGIN_PROCEDURAL   "Build Plugins/Procedural"                            ON)
option(MHLIB_PLUGIN_BSP          "Build Plugins/Bsp"                                   ON)
option(MHLIB_PLUGIN_JKL          "Build Plugins/Jkl"                                   ON)
option(MHLIB_PLUGIN_BUILD        "Build Plugins/Build"                                 ON)
option(MHLIB_PLUGIN_DAGGERFALL   "Build Plugins/Daggerfall"                            ON)
option(MHLIB_PLUGIN_SCRIPTING    "Build Plugins/Scripting"                             ON)

# Host build-time tool discovery (never vendored).
find_program(_mh_found_dxc NAMES dxc HINTS /usr/local/bin /opt/dxc/bin)
if(_mh_found_dxc)
    set(MHLIB_DXC "${_mh_found_dxc}" CACHE STRING "Path to dxc HLSL-to-SPIR-V compiler")
elseif(EXISTS "/usr/local/bin/dxc" OR IS_SYMLINK "/usr/local/bin/dxc")
    set(MHLIB_DXC "/usr/local/bin/dxc" CACHE STRING "Path to dxc HLSL-to-SPIR-V compiler")
else()
    set(MHLIB_DXC "dxc" CACHE STRING "Path to dxc HLSL-to-SPIR-V compiler")
endif()
if("${MHLIB_DXC}" MATCHES "-NOTFOUND$")
    set(MHLIB_DXC "/usr/local/bin/dxc" CACHE STRING "Path to dxc HLSL-to-SPIR-V compiler" FORCE)
endif()

find_program(_mh_found_naga NAMES naga HINTS "$ENV{HOME}/.cargo/bin" /usr/local/bin)
if(_mh_found_naga)
    set(MHLIB_NAGA "${_mh_found_naga}" CACHE STRING "Path to naga WGSL-to-SPIR-V compiler")
else()
    set(MHLIB_NAGA "naga" CACHE STRING "Path to naga WGSL-to-SPIR-V compiler")
endif()

find_program(MHLIB_WASM_TOOLS NAMES wasm-tools HINTS "$ENV{HOME}/.cargo/bin" /usr/local/bin)
find_program(MHLIB_GLSLANG NAMES glslang glslangValidator)
find_program(MHLIB_SLANGC NAMES slangc)
find_program(MHLIB_LLC NAMES llc HINTS /usr/lib/llvm/23/bin /usr/lib/llvm/22/bin /usr/lib/llvm/21/bin)
find_program(MHLIB_LLVMSPIRV NAMES llvm-spirv HINTS /usr/lib/llvm/23/bin /usr/lib/llvm/22/bin /usr/lib/llvm/21/bin)
find_program(MHLIB_CARGO_GPU NAMES cargo-gpu HINTS "$ENV{HOME}/.cargo/bin")
find_program(MHLIB_NPX NAMES npx)
find_program(MHLIB_WAYLAND_SCANNER NAMES wayland-scanner)

set(MHLIB_FASTGLTF_LIBDIR "/usr/local/lib64" CACHE PATH "Search path for static libfastgltf")
set(MHLIB_QUICKJS_PREFIX "" CACHE PATH "Optional Bellard QuickJS install prefix (empty prefers quickjs-ng)")
option(MHLIB_SCRIPTING_LUA "Build optional MhScriptingLua plugin (LuaJIT / Lua 5.4)" ON)
set(MHLIB_LUA_FLAVOR "auto" CACHE STRING "Lua runtime flavor: auto (prefers luajit), luajit, lua5.4")
option(MHLIB_SCRIPTING_RUBY "Build optional MhScriptingRuby plugin (CRuby)" ON)
option(MHLIB_SCRIPTING_PYTHON "Build optional MhScriptingPython plugin (sandboxed CPython)" ON)

# Helper for shared compiler settings across every C++ target (mirrors CONFIG += c++2a).
function(mh_apply_common_flags target)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS ON
        BUILD_RPATH_USE_ORIGIN ON
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:-O3>
        )
        if(MHLIB_NATIVE_ARCH)
            target_compile_options(${target} PRIVATE
                $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:-march=native>
            )
        endif()
    elseif(MSVC)
        target_compile_options(${target} PRIVATE
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2;/Ob3>
        )
    endif()
    if(MHLIB_ENABLE_LTO AND _mh_ipo_supported)
        set_target_properties(${target} PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()
endfunction()

# Helper for MhLib shared libraries.
function(mh_configure_shared_lib target export_define)
    mh_apply_common_flags(${target})
    set_target_properties(${target} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
    )
    if(export_define)
        target_compile_definitions(${target} PRIVATE ${export_define})
    endif()
endfunction()
