include_guard(GLOBAL)

# Vendored SheenBidi (UAX#9 bidirectional analysis), compiled directly as a unity C unit
# for Lotte (`extern/SheenBidi/Source/SheenBidi.c`).
if(EXISTS "${CMAKE_SOURCE_DIR}/extern/SheenBidi/Source/SheenBidi.c")
    add_library(SheenBidi OBJECT
        "${CMAKE_SOURCE_DIR}/extern/SheenBidi/Source/SheenBidi.c"
    )
    set_target_properties(SheenBidi PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_compile_definitions(SheenBidi PRIVATE SB_CONFIG_UNITY)
    target_include_directories(SheenBidi
        PRIVATE "${CMAKE_SOURCE_DIR}/extern/SheenBidi/Source"
        PUBLIC  "${CMAKE_SOURCE_DIR}/extern/SheenBidi/Headers"
    )
    add_library(MhLib::SheenBidi ALIAS SheenBidi)
endif()

# Vendored NetSurf stack (libcss, libparserutils, libwapcaplet), built into the CMake build
# tree so Lotte and UnitTests share one pinned copy and matching LTE_WITH_LIBCSS define.
add_library(MhLib_NetSurfCss INTERFACE)
add_library(MhLib::NetSurfCss ALIAS MhLib_NetSurfCss)

set(_mh_netsurf_root "${CMAKE_SOURCE_DIR}/extern/netsurf")
set(_mh_netsurf_use_vendored OFF)
if(NOT MHLIB_USE_SYSTEM_CSS AND NOT "$ENV{LOTTE_USE_SYSTEM_CSS}" STREQUAL "1"
   AND EXISTS "${_mh_netsurf_root}/libcss/Makefile")
    set(_mh_netsurf_use_vendored ON)
endif()

if(NOT (MHLIB_BUILD_CORE AND MHLIB_BUILD_GRAPHICS))
    set(MHLIB_HAS_LIBCSS OFF CACHE INTERNAL "Whether Lotte builds with libcss support")
elseif(_mh_netsurf_use_vendored)
    message(STATUS "NetSurf: building vendored libcss from ${_mh_netsurf_root}")
    set(_mh_netsurf_prefix "${CMAKE_BINARY_DIR}/extern/netsurf")
    set(_mh_netsurf_stamp "${_mh_netsurf_prefix}/.installed")
    set(_mh_netsurf_libs
        "${_mh_netsurf_prefix}/lib/libcss.a"
        "${_mh_netsurf_prefix}/lib/libparserutils.a"
        "${_mh_netsurf_prefix}/lib/libwapcaplet.a"
    )

    add_custom_command(
        OUTPUT "${_mh_netsurf_stamp}" ${_mh_netsurf_libs}
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_mh_netsurf_prefix}"
        COMMAND env MAKE=/usr/bin/make sh "${_mh_netsurf_root}/build_vendored.sh" "${_mh_netsurf_prefix}"
        DEPENDS "${_mh_netsurf_root}/build_vendored.sh"
        COMMENT "Building vendored NetSurf libcss into ${_mh_netsurf_prefix}"
        VERBATIM
    )
    add_custom_target(netsurf_vendored DEPENDS "${_mh_netsurf_stamp}" ${_mh_netsurf_libs})

    add_dependencies(MhLib_NetSurfCss netsurf_vendored)
    target_include_directories(MhLib_NetSurfCss INTERFACE "${_mh_netsurf_prefix}/include")
    target_link_libraries(MhLib_NetSurfCss INTERFACE ${_mh_netsurf_libs})
    target_compile_definitions(MhLib_NetSurfCss INTERFACE LTE_WITH_LIBCSS)
    set(MHLIB_HAS_LIBCSS ON CACHE INTERNAL "Whether Lotte builds with libcss support")
else()
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBCSS QUIET IMPORTED_TARGET libcss)
    endif()
    if(LIBCSS_FOUND)
        message(STATUS "NetSurf: falling back to system libcss from pkg-config")
        target_link_libraries(MhLib_NetSurfCss INTERFACE PkgConfig::LIBCSS)
        target_compile_definitions(MhLib_NetSurfCss INTERFACE LTE_WITH_LIBCSS)
        set(MHLIB_HAS_LIBCSS ON CACHE INTERNAL "Whether Lotte builds with libcss support")
    else()
        message(STATUS "NetSurf: no libcss found; LTE_WITH_LIBCSS stays off")
        set(MHLIB_HAS_LIBCSS OFF CACHE INTERNAL "Whether Lotte builds with libcss support")
    endif()
endif()
