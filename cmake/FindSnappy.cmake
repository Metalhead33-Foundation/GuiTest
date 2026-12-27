# Finds Snappy and defines Snappy::snappy.

include(FindPackageHandleStandardArgs)

set(_snappy_found FALSE)

if(TARGET Snappy::snappy)
    set(_snappy_found TRUE)
    find_package_handle_standard_args(Snappy REQUIRED_VARS _snappy_found)
    return()
endif()

find_package(Snappy CONFIG QUIET)
if(TARGET Snappy::snappy)
    set(_snappy_found TRUE)
    find_package_handle_standard_args(Snappy REQUIRED_VARS _snappy_found)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(_SNAPPY QUIET IMPORTED_TARGET snappy)
    if(_SNAPPY_FOUND)
        add_library(Snappy::snappy INTERFACE IMPORTED)
        target_link_libraries(Snappy::snappy INTERFACE PkgConfig::_SNAPPY)
        find_package_handle_standard_args(Snappy REQUIRED_VARS _SNAPPY_FOUND)
        return()
    endif()
endif()

find_path(Snappy_INCLUDE_DIR NAMES snappy.h)
find_library(Snappy_LIBRARY NAMES snappy libsnappy)

find_package_handle_standard_args(Snappy
    REQUIRED_VARS Snappy_LIBRARY Snappy_INCLUDE_DIR
)

if(Snappy_FOUND AND NOT TARGET Snappy::snappy)
    add_library(Snappy::snappy UNKNOWN IMPORTED)
    set_target_properties(Snappy::snappy PROPERTIES
        IMPORTED_LOCATION "${Snappy_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${Snappy_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(Snappy_INCLUDE_DIR Snappy_LIBRARY)
