# MhLibDeploy.cmake - the shipped-game runtime layout for CMake consumers of an installed MhLib.
#
# Included by MhLibConfig.cmake, so `find_package(MhLib CONFIG)` provides:
#
#   mhlib_deploy_runtime(<target> [INSTALL_DESTINATION <dir>])
#
# The layout is Unreal's (1998) and Unreal Tournament's (1999): every engine shared object - the
# linked libraries, the dlopen-ed Kaldi backends (libKaldiVK.so, libKaldiGL.so, ...) and the
# WasmJIT code generators - lives in the game executable's own directory, and the engine looks
# there first (`Elv::Util::resolveModulePath`). The function
#
#   * copies every shared object of the MhLib prefix next to <target> after each build;
#   * gives <target> an RPATH of `$ORIGIN` (plus the prefix, so an undeployed build still runs);
#   * with INSTALL_DESTINATION, also installs those shared objects into <dir> beside the game.
#
# A runtime dependency scan cannot find the backends - nothing links them - so the whole runtime
# directory is copied rather than a computed closure.
#
# This file is also its own copy script: run with -DMHLIB_DEPLOY_SRC=... -DMHLIB_DEPLOY_DST=...
# it performs the copy and returns.

if(DEFINED MHLIB_DEPLOY_SRC AND DEFINED MHLIB_DEPLOY_DST)
    file(GLOB _mhlib_runtime LIST_DIRECTORIES false
        "${MHLIB_DEPLOY_SRC}/*.so" "${MHLIB_DEPLOY_SRC}/*.so.*"
        "${MHLIB_DEPLOY_SRC}/*.dylib" "${MHLIB_DEPLOY_SRC}/*.dll")
    if(_mhlib_runtime)
        # `file(COPY)` keeps symlinks as symlinks and skips files whose timestamp is unchanged.
        file(COPY ${_mhlib_runtime} DESTINATION "${MHLIB_DEPLOY_DST}")
    endif()
    return()
endif()

include_guard(GLOBAL)

set(_MHLIB_DEPLOY_SCRIPT "${CMAKE_CURRENT_LIST_FILE}")

function(mhlib_deploy_runtime target)
    cmake_parse_arguments(ARG "" "INSTALL_DESTINATION" "" ${ARGN})
    if(NOT TARGET ${target})
        message(FATAL_ERROR "mhlib_deploy_runtime: '${target}' is not a target")
    endif()
    if(NOT MHLIB_RUNTIME_DIR OR NOT IS_DIRECTORY "${MHLIB_RUNTIME_DIR}")
        message(FATAL_ERROR "mhlib_deploy_runtime: MHLIB_RUNTIME_DIR ('${MHLIB_RUNTIME_DIR}') "
            "is not a directory; call find_package(MhLib CONFIG) on an installed prefix first")
    endif()

    if(UNIX AND NOT APPLE)
        set_target_properties(${target} PROPERTIES
            BUILD_RPATH "$ORIGIN;${MHLIB_RUNTIME_DIR}"
            INSTALL_RPATH "$ORIGIN"
        )
    elseif(APPLE)
        set_target_properties(${target} PROPERTIES
            BUILD_RPATH "@loader_path;${MHLIB_RUNTIME_DIR}"
            INSTALL_RPATH "@loader_path"
        )
    endif()

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}"
            "-DMHLIB_DEPLOY_SRC=${MHLIB_RUNTIME_DIR}"
            "-DMHLIB_DEPLOY_DST=$<TARGET_FILE_DIR:${target}>"
            -P "${_MHLIB_DEPLOY_SCRIPT}"
        COMMENT "Deploying MhLib runtime beside ${target}"
        VERBATIM
    )

    if(ARG_INSTALL_DESTINATION)
        install(DIRECTORY "${MHLIB_RUNTIME_DIR}/"
            DESTINATION "${ARG_INSTALL_DESTINATION}"
            USE_SOURCE_PERMISSIONS
            FILES_MATCHING
                PATTERN "*.so"
                PATTERN "*.so.*"
                PATTERN "*.dylib"
                PATTERN "*.dll"
        )
    endif()
endfunction()
