# Finds PhysicsFS and defines PhysFS::PhysFS.
# Prefers upstream PhysFSConfig.cmake over CMake's legacy non-target module.

include(FindPackageHandleStandardArgs)

if(TARGET PhysFS::PhysFS)
    set(_physfs_found TRUE)
    find_package_handle_standard_args(PhysFS REQUIRED_VARS _physfs_found)
    return()
endif()

set(_physfs_saved_required "${PhysFS_FIND_REQUIRED}")
set(_physfs_saved_quietly "${PhysFS_FIND_QUIETLY}")
find_package(PhysFS CONFIG QUIET)
set(PhysFS_FIND_REQUIRED "${_physfs_saved_required}")
set(PhysFS_FIND_QUIETLY "${_physfs_saved_quietly}")
unset(_physfs_saved_required)
unset(_physfs_saved_quietly)
if(TARGET PhysFS::PhysFS)
    set(_physfs_found TRUE)
    find_package_handle_standard_args(PhysFS REQUIRED_VARS _physfs_found)
    return()
elseif(TARGET PhysFS::PhysFS-static)
    add_library(PhysFS::PhysFS INTERFACE IMPORTED)
    target_link_libraries(PhysFS::PhysFS INTERFACE PhysFS::PhysFS-static)
    set(_physfs_found TRUE)
    find_package_handle_standard_args(PhysFS REQUIRED_VARS _physfs_found)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(_PHYSFS QUIET IMPORTED_TARGET physfs)
    if(_PHYSFS_FOUND)
        add_library(PhysFS::PhysFS INTERFACE IMPORTED)
        target_link_libraries(PhysFS::PhysFS INTERFACE PkgConfig::_PHYSFS)
        find_package_handle_standard_args(PhysFS REQUIRED_VARS _PHYSFS_FOUND)
        return()
    endif()
endif()

find_path(PhysFS_INCLUDE_DIR NAMES physfs.h)
find_library(PhysFS_LIBRARY NAMES physfs libphysfs)

find_package_handle_standard_args(PhysFS
    REQUIRED_VARS PhysFS_LIBRARY PhysFS_INCLUDE_DIR
)

if(PhysFS_FOUND AND NOT TARGET PhysFS::PhysFS)
    add_library(PhysFS::PhysFS UNKNOWN IMPORTED)
    set_target_properties(PhysFS::PhysFS PROPERTIES
        IMPORTED_LOCATION "${PhysFS_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${PhysFS_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(PhysFS_INCLUDE_DIR PhysFS_LIBRARY)
