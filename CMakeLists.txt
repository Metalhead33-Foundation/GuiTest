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

if(MHLIB_BUILD_TESTS OR MHLIB_BUILD_PLATFORM_TESTS OR MHLIB_BUILD_WASMJIT_TESTS)
    include(CTest)
endif()

# Host build-time tools that core libraries or tests invoke during generation.
if((MHLIB_BUILD_CORE AND MHLIB_BUILD_GRAPHICS) OR MHLIB_BUILD_TOOLS)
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

# Automated Catch2 suite (UnitTests) and optional lean platform suite (PlatformTests).
if(MHLIB_BUILD_TESTS OR MHLIB_BUILD_PLATFORM_TESTS)
    add_subdirectory(UnitTests)
endif()

# Packaging check: build examples/consumer against an installed copy of this build, as a game in
# a separate repository would, and run the installed game directory without the prefix.
option(MHLIB_TEST_CONSUMER "Register the out-of-tree consumer packaging check with CTest" ON)
if(MHLIB_BUILD_TESTS AND MHLIB_TEST_CONSUMER AND UNIX AND NOT APPLE
        AND MHLIB_BUILD_CORE AND MHLIB_BUILD_GRAPHICS AND MHLIB_BUILD_WASMJIT)
    find_program(MHLIB_BASH bash)
    if(MHLIB_BASH)
        add_test(NAME MhLib.consumer
            COMMAND "${MHLIB_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/examples/consumer/check.sh"
                    "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(MhLib.consumer PROPERTIES LABELS "packaging" TIMEOUT 900)
    endif()
endif()

# Generate the QMake consumer bridge for the standalone Sandbox project.
set(MHLIB_CONSUMER_DEFINES "MH_SCRIPTING_HAS_WASMJIT")
set(MHLIB_CONSUMER_SCRIPTING_LIBS "-L$$MHLIB_BUILD_DIR/Plugins/Scripting -lMhScriptingWasm")
set(MHLIB_CONSUMER_SCRIPTING_DEPS "$$MHLIB_BUILD_DIR/Plugins/Scripting/libMhScriptingWasm.so")
set(MHLIB_INSTALLED_SCRIPTING_LIBS "MhScriptingWasm")
if(MHLIB_INSTALLED_WITH_QUICKJS)
    string(APPEND MHLIB_CONSUMER_SCRIPTING_LIBS " -lMhScriptingQuickJs")
    string(APPEND MHLIB_CONSUMER_SCRIPTING_DEPS " \\\n    $$MHLIB_BUILD_DIR/Plugins/Scripting/libMhScriptingQuickJs.so")
    string(APPEND MHLIB_INSTALLED_SCRIPTING_LIBS " MhScriptingQuickJs")
endif()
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

# Installed, relocatable consumer files for projects outside this repository: a QMake include
# (`<prefix>/<libdir>/qmake/MhLib.pri`) and a pkg-config file (`<prefix>/<libdir>/pkgconfig/mhlib.pc`).
# The build-tree `mhlib-consumer.pri` above stays the Sandbox's bridge to an uninstalled build.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/MhLib.pri.in"
    "${CMAKE_CURRENT_BINARY_DIR}/MhLib.pri"
    @ONLY
)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/mhlib.pc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/mhlib.pc"
    @ONLY
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/MhLib.pri"
    DESTINATION "${MHLIB_INSTALL_QMAKEDIR}"
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/mhlib.pc"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig"
)

# Install CMake package exports and config under `${MHLIB_INSTALL_CMAKEDIR}`.
if(MHLIB_BUILD_CORE AND MHLIB_BUILD_GRAPHICS)
    set(MHLIB_HAS_SPIRVASM ON)
else()
    set(MHLIB_HAS_SPIRVASM OFF)
endif()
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
    PATH_VARS MHLIB_INSTALL_LIBDIR MHLIB_INSTALL_BINDIR MHLIB_INSTALL_INCLUDEDIR
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/MhLibConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/MhLibConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/MhLibConfigVersion.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/MhLibDeploy.cmake"
    DESTINATION "${MHLIB_INSTALL_CMAKEDIR}"
)
