# Finds WebP components (webp, webpdecoder, webpdemux, webpmux) and defines
# WebP::<component> imported targets.

include(FindPackageHandleStandardArgs)

if(NOT WebP_FIND_COMPONENTS)
    set(WebP_FIND_COMPONENTS webp)
endif()

set(_webp_saved_required "${WebP_FIND_REQUIRED}")
set(_webp_saved_quietly "${WebP_FIND_QUIETLY}")
set(_webp_saved_components "${WebP_FIND_COMPONENTS}")
find_package(WebP CONFIG QUIET)
set(WebP_FIND_REQUIRED "${_webp_saved_required}")
set(WebP_FIND_QUIETLY "${_webp_saved_quietly}")
set(WebP_FIND_COMPONENTS "${_webp_saved_components}")
unset(_webp_saved_required)
unset(_webp_saved_quietly)
unset(_webp_saved_components)
find_package(PkgConfig QUIET)

foreach(_comp ${WebP_FIND_COMPONENTS})
    set(WebP_${_comp}_FOUND FALSE)

    if(TARGET WebP::${_comp})
        set(WebP_${_comp}_FOUND TRUE)
        continue()
    endif()

    if(PkgConfig_FOUND)
        string(TOUPPER "${_comp}" _uc)
        pkg_check_modules(_WEBP_${_uc} QUIET IMPORTED_TARGET "lib${_comp}")
        if(_WEBP_${_uc}_FOUND)
            add_library(WebP::${_comp} INTERFACE IMPORTED)
            target_link_libraries(WebP::${_comp} INTERFACE PkgConfig::_WEBP_${_uc})
            set(WebP_${_comp}_FOUND TRUE)
            continue()
        endif()
    endif()

    find_path(WebP_INCLUDE_DIR NAMES webp/decode.h)
    find_library(WebP_${_comp}_LIBRARY NAMES "${_comp}" "lib${_comp}")
    if(WebP_INCLUDE_DIR AND WebP_${_comp}_LIBRARY)
        add_library(WebP::${_comp} UNKNOWN IMPORTED)
        set_target_properties(WebP::${_comp} PROPERTIES
            IMPORTED_LOCATION "${WebP_${_comp}_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${WebP_INCLUDE_DIR}"
        )
        set(WebP_${_comp}_FOUND TRUE)
    endif()
    mark_as_advanced(WebP_${_comp}_LIBRARY)
endforeach()

mark_as_advanced(WebP_INCLUDE_DIR)

find_package_handle_standard_args(WebP
    HANDLE_COMPONENTS
)
