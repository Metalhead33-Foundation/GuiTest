cmake_minimum_required(VERSION 3.22)

project(MhLib
    VERSION 1.0.0
    LANGUAGES C CXX
)

# Shared policy, options, host tool discovery, and vendored extern/ helpers.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(MhOptions)
include(MhInstall)
include(MhExtern)

if(MHLIB_BUILD_TESTS OR MHLIB_BUILD_WASMJIT_TESTS)
    include(CTest)
endif()

# Host build-time tools that core libraries or tests invoke during generation.
if(MHLIB_BUILD_CORE OR MHLIB_BUILD_TOOLS)
    add_subdirectory(Tools/ShaderGen)
endif()
if(MHLIB_BUILD_TOOLS OR MHLIB_BUILD_TESTS)
    add_subdirectory(Tools/ScriptingGen)
endif()

# Layer 1: Core libraries (Elvavena, Euphemy, Kaldi + backends, Haruka, Sepha, Lotte, SpirvAsm).
if(MHLIB_BUILD_CORE)
    add_subdirectory(Lib)
endif()

# Layer 2: Embedded WebAssembly runtime/JIT.
if(MHLIB_BUILD_WASMJIT)
    add_subdirectory(WasmJIT)
endif()

# Layer 3: Optional plugins (glTF, Assimp, Procedural, level formats, Scripting).
if(MHLIB_BUILD_PLUGINS)
    add_subdirectory(Plugins)
endif()

# Layer 4: Remaining offline tools (AssetConverter, AssetPacker, VoiceAnalyser).
if(MHLIB_BUILD_TOOLS)
    add_subdirectory(Tools)
endif()

# Automated Catch2 suite (UnitTests).
if(MHLIB_BUILD_TESTS)
    add_subdirectory(UnitTests)
endif()

# Generate the QMake consumer bridge for the standalone Sandbox project.
set(MHLIB_CONSUMER_DEFINES "MH_SCRIPTING_HAS_WASMJIT")
if(DEFINED MHLIB_QUICKJS_CONSUMER_DEFINES AND NOT "${MHLIB_QUICKJS_CONSUMER_DEFINES}" STREQUAL "")
    string(APPEND MHLIB_CONSUMER_DEFINES " ${MHLIB_QUICKJS_CONSUMER_DEFINES}")
endif()
set(MHLIB_CONSUMER_QUICKJS_BLOCK "")
if("${MHLIB_QUICKJS_CONSUMER_MODE}" STREQUAL "pkgconfig")
    set(MHLIB_CONSUMER_QUICKJS_BLOCK "CONFIG += link_pkgconfig\nPKGCONFIG += quickjs-ng")
elseif("${MHLIB_QUICKJS_CONSUMER_MODE}" STREQUAL "prefix")
    set(MHLIB_CONSUMER_QUICKJS_BLOCK "QMAKE_CXXFLAGS += -isystem ${MHLIB_QUICKJS_CONSUMER_PREFIX}/include/quickjs\nLIBS += -L${MHLIB_QUICKJS_CONSUMER_PREFIX}/lib/quickjs -lquickjs -lm -ldl -lpthread")
endif()

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/mhlib-consumer.pri.in"
    "${CMAKE_CURRENT_BINARY_DIR}/mhlib-consumer.pri"
    @ONLY
)

# Install CMake package exports and config under `${MHLIB_INSTALL_CMAKEDIR}`.
set(MHLIB_HAS_SPIRVASM "${MHLIB_BUILD_CORE}")
if(NOT DEFINED MHLIB_SPIRV_HEADERS_MODE)
    set(MHLIB_SPIRV_HEADERS_MODE "config")
endif()
if(NOT DEFINED MHLIB_INSTALLED_WITH_QUICKJS)
    set(MHLIB_INSTALLED_WITH_QUICKJS OFF)
endif()

if(MHLIB_BUILD_WASMJIT)
    install(EXPORT WasmJITTargets
        FILE WasmJITTargets.cmake
        NAMESPACE WasmJIT::
        DESTINATION "${MHLIB_INSTALL_CMAKEDIR}"
    )
endif()

if(MHLIB_BUILD_CORE OR MHLIB_BUILD_PLUGINS)
    install(EXPORT MhLibTargets
        FILE MhLibTargets.cmake
        NAMESPACE MhLib::
        DESTINATION "${MHLIB_INSTALL_CMAKEDIR}"
    )
endif()

if(MHLIB_BUILD_PLUGINS AND MHLIB_PLUGIN_SCRIPTING)
    install(EXPORT MhLibScriptingTargets
        FILE MhLibScriptingTargets.cmake
        NAMESPACE MhLib::
        DESTINATION "${MHLIB_INSTALL_CMAKEDIR}"
    )
endif()

if(MHLIB_BUILD_PLUGINS AND MHLIB_PLUGIN_SCRIPTING AND MHLIB_INSTALLED_WITH_QUICKJS)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/FindQuickJS.cmake"
        DESTINATION "${MHLIB_INSTALL_CMAKEDIR}/Modules"
    )
endif()

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/MhLibConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/MhLibConfig.cmake"
    INSTALL_DESTINATION "${MHLIB_INSTALL_CMAKEDIR}"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/MhLibConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/MhLibConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/MhLibConfigVersion.cmake"
    DESTINATION "${MHLIB_INSTALL_CMAKEDIR}"
)
