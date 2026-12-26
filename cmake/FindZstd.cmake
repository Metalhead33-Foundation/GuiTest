# Finds Zstandard and defines Zstd::Zstd.

include(FindPackageHandleStandardArgs)

set(_zstd_found FALSE)

if(TARGET Zstd::Zstd)
    set(_zstd_found TRUE)
    find_package_handle_standard_args(Zstd REQUIRED_VARS _zstd_found)
    return()
endif()

find_package(zstd CONFIG QUIET)
foreach(_cand zstd::libzstd_shared zstd::libzstd_static zstd::libzstd)
    if(TARGET "${_cand}")
        add_library(Zstd::Zstd INTERFACE IMPORTED)
        target_link_libraries(Zstd::Zstd INTERFACE "${_cand}")
        set(_zstd_found TRUE)
        break()
    endif()
endforeach()

if(_zstd_found)
    find_package_handle_standard_args(Zstd REQUIRED_VARS _zstd_found)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(_ZSTD QUIET IMPORTED_TARGET libzstd)
    if(_ZSTD_FOUND)
        add_library(Zstd::Zstd INTERFACE IMPORTED)
        target_link_libraries(Zstd::Zstd INTERFACE PkgConfig::_ZSTD)
        find_package_handle_standard_args(Zstd REQUIRED_VARS _ZSTD_FOUND)
        return()
    endif()
endif()

find_path(Zstd_INCLUDE_DIR NAMES zstd.h)
find_library(Zstd_LIBRARY NAMES zstd libzstd)

find_package_handle_standard_args(Zstd
    REQUIRED_VARS Zstd_LIBRARY Zstd_INCLUDE_DIR
)

if(Zstd_FOUND AND NOT TARGET Zstd::Zstd)
    add_library(Zstd::Zstd UNKNOWN IMPORTED)
    set_target_properties(Zstd::Zstd PROPERTIES
        IMPORTED_LOCATION "${Zstd_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${Zstd_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(Zstd_INCLUDE_DIR Zstd_LIBRARY)
