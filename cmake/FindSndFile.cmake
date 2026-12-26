# Finds libsndfile and defines SndFile::sndfile.
# Falls back to pkg-config or find_path/find_library when upstream
# SndFileConfig.cmake is missing or fails transitive find_dependency() checks.

include(FindPackageHandleStandardArgs)

if(TARGET SndFile::sndfile)
    set(_sndfile_found TRUE)
    find_package_handle_standard_args(SndFile REQUIRED_VARS _sndfile_found)
    return()
endif()

# Save and clear caller flags because SndFileConfig.cmake calls find_dependency(),
# which inherits SndFile_FIND_REQUIRED and would turn a missing transitive
# config (e.g. Ogg) into a FATAL_ERROR instead of letting us fall back.
set(_sf_saved_required "${SndFile_FIND_REQUIRED}")
set(_sf_saved_quietly "${SndFile_FIND_QUIETLY}")
set(SndFile_FIND_REQUIRED FALSE)
set(SndFile_FIND_QUIETLY TRUE)
find_package(SndFile CONFIG QUIET)
set(SndFile_FIND_REQUIRED "${_sf_saved_required}")
set(SndFile_FIND_QUIETLY "${_sf_saved_quietly}")
unset(_sf_saved_required)
unset(_sf_saved_quietly)

if(TARGET SndFile::sndfile)
    set(_sndfile_found TRUE)
    find_package_handle_standard_args(SndFile REQUIRED_VARS _sndfile_found)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(_SNDFILE QUIET IMPORTED_TARGET sndfile)
    if(_SNDFILE_FOUND)
        add_library(SndFile::sndfile INTERFACE IMPORTED)
        target_link_libraries(SndFile::sndfile INTERFACE PkgConfig::_SNDFILE)
        find_package_handle_standard_args(SndFile REQUIRED_VARS _SNDFILE_FOUND)
        return()
    endif()
endif()

find_path(SndFile_INCLUDE_DIR NAMES sndfile.h)
find_library(SndFile_LIBRARY NAMES sndfile libsndfile)

find_package_handle_standard_args(SndFile
    REQUIRED_VARS SndFile_LIBRARY SndFile_INCLUDE_DIR
)

if(SndFile_FOUND AND NOT TARGET SndFile::sndfile)
    add_library(SndFile::sndfile UNKNOWN IMPORTED)
    set_target_properties(SndFile::sndfile PROPERTIES
        IMPORTED_LOCATION "${SndFile_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${SndFile_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(SndFile_INCLUDE_DIR SndFile_LIBRARY)
