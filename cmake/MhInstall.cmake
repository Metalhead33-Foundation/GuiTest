include_guard(GLOBAL)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# Prefix every installed artefact under `MhLib/` so staging or system installs stay isolated.
set(MHLIB_INSTALL_LIBDIR     "${CMAKE_INSTALL_LIBDIR}/MhLib")
set(MHLIB_INSTALL_BINDIR     "${CMAKE_INSTALL_BINDIR}/MhLib")
set(MHLIB_INSTALL_INCLUDEDIR "${CMAKE_INSTALL_INCLUDEDIR}/MhLib")
set(MHLIB_INSTALL_CMAKEDIR   "${CMAKE_INSTALL_LIBDIR}/cmake/MhLib")

file(RELATIVE_PATH MHLIB_INSTALL_BIN_TO_LIB
    "${CMAKE_BINARY_DIR}/${MHLIB_INSTALL_BINDIR}"
    "${CMAKE_BINARY_DIR}/${MHLIB_INSTALL_LIBDIR}")

# Relative hops from the installed pkg-config and QMake files back to the prefix, so both stay
# relocatable (`${pcfiledir}` / `$$PWD` instead of a baked-in CMAKE_INSTALL_PREFIX).
file(RELATIVE_PATH MHLIB_PC_TO_PREFIX
    "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/pkgconfig"
    "${CMAKE_BINARY_DIR}")
string(REGEX REPLACE "/$" "" MHLIB_PC_TO_PREFIX "${MHLIB_PC_TO_PREFIX}")
set(MHLIB_INSTALL_QMAKEDIR "${CMAKE_INSTALL_LIBDIR}/qmake")
file(RELATIVE_PATH MHLIB_PRI_TO_PREFIX
    "${CMAKE_BINARY_DIR}/${MHLIB_INSTALL_QMAKEDIR}"
    "${CMAKE_BINARY_DIR}")
string(REGEX REPLACE "/$" "" MHLIB_PRI_TO_PREFIX "${MHLIB_PRI_TO_PREFIX}")

# Install a library target into `${MHLIB_INSTALL_LIBDIR}` (DLLs into `${MHLIB_INSTALL_BINDIR}`)
# and register it in an export set (default: `MhLibTargets`).
function(mh_install_library target)
    cmake_parse_arguments(ARG "" "EXPORT_SET;EXPORT_NAME" "" ${ARGN})
    if(NOT ARG_EXPORT_SET)
        set(ARG_EXPORT_SET MhLibTargets)
    endif()
    if(ARG_EXPORT_NAME)
        set_target_properties(${target} PROPERTIES EXPORT_NAME "${ARG_EXPORT_NAME}")
    endif()

    get_target_property(_type ${target} TYPE)
    if(NOT "${_type}" STREQUAL "INTERFACE_LIBRARY")
        if(UNIX AND NOT APPLE)
            set_target_properties(${target} PROPERTIES INSTALL_RPATH "$ORIGIN")
        elseif(APPLE)
            set_target_properties(${target} PROPERTIES INSTALL_RPATH "@loader_path")
        endif()
    endif()

    install(TARGETS ${target}
        EXPORT "${ARG_EXPORT_SET}"
        ARCHIVE DESTINATION "${MHLIB_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${MHLIB_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${MHLIB_INSTALL_BINDIR}"
    )
endfunction()

# Install public headers from `src_dir` into `${MHLIB_INSTALL_INCLUDEDIR}/${subdir}`,
# preserving subdirectories and omitting source files and shader sources.
function(mh_install_headers src_dir subdir)
    install(DIRECTORY "${src_dir}/"
        DESTINATION "${MHLIB_INSTALL_INCLUDEDIR}/${subdir}"
        FILES_MATCHING
            PATTERN "*.hpp"
            PATTERN "*.h"
            PATTERN "*.inl"
            PATTERN "*.inc"
            PATTERN "Shaders" EXCLUDE
    )
endfunction()

# Install an executable target into `${MHLIB_INSTALL_BINDIR}` with a relative RPATH
# pointing back to `${MHLIB_INSTALL_LIBDIR}`.
function(mh_install_executable target)
    if(UNIX AND NOT APPLE)
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "$ORIGIN/${MHLIB_INSTALL_BIN_TO_LIB}"
        )
    elseif(APPLE)
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "@loader_path/${MHLIB_INSTALL_BIN_TO_LIB}"
        )
    endif()

    install(TARGETS ${target}
        RUNTIME DESTINATION "${MHLIB_INSTALL_BINDIR}"
    )
endfunction()
