# Finds QuickJS (quickjs-ng via pkg-config, or Bellard QuickJS via prefix)
# and defines QuickJS::QuickJS, QuickJS_FLAVOR, QuickJS_MODE, and QuickJS_PREFIX.

include(FindPackageHandleStandardArgs)

set(_qjs_ng_found FALSE)
set(QuickJS_FLAVOR "")
set(QuickJS_MODE "none")
set(QuickJS_PREFIX "")

if("${MHLIB_QUICKJS_PREFIX}" STREQUAL "")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(_QUICKJS_NG QUIET IMPORTED_TARGET quickjs-ng)
        if(_QUICKJS_NG_FOUND)
            set(_qjs_ng_found TRUE)
            set(QuickJS_FLAVOR "ng")
            set(QuickJS_MODE "pkgconfig")
            set(QuickJS_PREFIX "")
            if(NOT TARGET QuickJS::QuickJS)
                add_library(QuickJS::QuickJS INTERFACE IMPORTED)
                target_link_libraries(QuickJS::QuickJS INTERFACE PkgConfig::_QUICKJS_NG)
            endif()
            find_package_handle_standard_args(QuickJS
                REQUIRED_VARS _QUICKJS_NG_FOUND
            )
            return()
        endif()
    endif()
    set(_qjs_prefix "/usr/local")
else()
    set(_qjs_prefix "${MHLIB_QUICKJS_PREFIX}")
endif()

find_path(QuickJS_INCLUDE_DIR
    NAMES quickjs.h
    PATHS "${_qjs_prefix}/include/quickjs"
    NO_DEFAULT_PATH
)

find_library(QuickJS_LIBRARY
    NAMES quickjs
    PATHS
        "${_qjs_prefix}/lib/quickjs"
        "${_qjs_prefix}/lib64/quickjs"
        "${_qjs_prefix}/lib"
        "${_qjs_prefix}/lib64"
    NO_DEFAULT_PATH
)

find_package_handle_standard_args(QuickJS
    REQUIRED_VARS QuickJS_LIBRARY QuickJS_INCLUDE_DIR
)

if(QuickJS_FOUND)
    set(QuickJS_FLAVOR "bellard")
    set(QuickJS_MODE "prefix")
    set(QuickJS_PREFIX "${_qjs_prefix}")
    if(NOT TARGET QuickJS::QuickJS)
        find_package(Threads REQUIRED)
        add_library(QuickJS::QuickJS UNKNOWN IMPORTED)
        set_target_properties(QuickJS::QuickJS PROPERTIES
            IMPORTED_LOCATION "${QuickJS_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${QuickJS_INCLUDE_DIR}"
            INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${QuickJS_INCLUDE_DIR}"
        )
        set(_qjs_deps Threads::Threads)
        if(CMAKE_DL_LIBS)
            list(APPEND _qjs_deps "${CMAKE_DL_LIBS}")
        endif()
        if(UNIX)
            list(APPEND _qjs_deps m)
        endif()
        set_property(TARGET QuickJS::QuickJS PROPERTY INTERFACE_LINK_LIBRARIES "${_qjs_deps}")
    endif()
endif()

mark_as_advanced(QuickJS_INCLUDE_DIR QuickJS_LIBRARY)
