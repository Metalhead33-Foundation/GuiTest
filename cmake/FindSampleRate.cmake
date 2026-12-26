# Finds libsamplerate and defines SampleRate::samplerate.

include(FindPackageHandleStandardArgs)

if(TARGET SampleRate::samplerate)
    set(_sr_found TRUE)
    find_package_handle_standard_args(SampleRate REQUIRED_VARS _sr_found)
    return()
endif()

set(_sr_saved_required "${SampleRate_FIND_REQUIRED}")
set(_sr_saved_quietly "${SampleRate_FIND_QUIETLY}")
find_package(SampleRate CONFIG QUIET)
set(SampleRate_FIND_REQUIRED "${_sr_saved_required}")
set(SampleRate_FIND_QUIETLY "${_sr_saved_quietly}")
unset(_sr_saved_required)
unset(_sr_saved_quietly)
if(TARGET SampleRate::samplerate)
    set(_sr_found TRUE)
    find_package_handle_standard_args(SampleRate REQUIRED_VARS _sr_found)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(_SAMPLERATE QUIET IMPORTED_TARGET samplerate)
    if(_SAMPLERATE_FOUND)
        add_library(SampleRate::samplerate INTERFACE IMPORTED)
        target_link_libraries(SampleRate::samplerate INTERFACE PkgConfig::_SAMPLERATE)
        find_package_handle_standard_args(SampleRate REQUIRED_VARS _SAMPLERATE_FOUND)
        return()
    endif()
endif()

find_path(SampleRate_INCLUDE_DIR NAMES samplerate.h)
find_library(SampleRate_LIBRARY NAMES samplerate libsamplerate)

find_package_handle_standard_args(SampleRate
    REQUIRED_VARS SampleRate_LIBRARY SampleRate_INCLUDE_DIR
)

if(SampleRate_FOUND AND NOT TARGET SampleRate::samplerate)
    add_library(SampleRate::samplerate UNKNOWN IMPORTED)
    set_target_properties(SampleRate::samplerate PROPERTIES
        IMPORTED_LOCATION "${SampleRate_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${SampleRate_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(SampleRate_INCLUDE_DIR SampleRate_LIBRARY)
