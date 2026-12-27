# Finds libjpeg-turbo's TurboJPEG API and defines TurboJPEG::TurboJPEG.

include(FindPackageHandleStandardArgs)

if(TARGET TurboJPEG::TurboJPEG)
    set(_tj_found TRUE)
    find_package_handle_standard_args(TurboJPEG REQUIRED_VARS _tj_found)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(_TURBOJPEG QUIET IMPORTED_TARGET libturbojpeg)
    if(_TURBOJPEG_FOUND)
        add_library(TurboJPEG::TurboJPEG INTERFACE IMPORTED)
        target_link_libraries(TurboJPEG::TurboJPEG INTERFACE PkgConfig::_TURBOJPEG)
        find_package_handle_standard_args(TurboJPEG REQUIRED_VARS _TURBOJPEG_FOUND)
        return()
    endif()
endif()

find_package(libjpeg-turbo CONFIG QUIET)
foreach(_cand libjpeg-turbo::turbojpeg libjpeg-turbo::turbojpeg-static)
    if(TARGET "${_cand}")
        add_library(TurboJPEG::TurboJPEG INTERFACE IMPORTED)
        target_link_libraries(TurboJPEG::TurboJPEG INTERFACE "${_cand}")
        set(_tj_found TRUE)
        find_package_handle_standard_args(TurboJPEG REQUIRED_VARS _tj_found)
        return()
    endif()
endforeach()

find_path(TurboJPEG_INCLUDE_DIR NAMES turbojpeg.h)
find_library(TurboJPEG_LIBRARY NAMES turbojpeg libturbojpeg)

find_package_handle_standard_args(TurboJPEG
    REQUIRED_VARS TurboJPEG_LIBRARY TurboJPEG_INCLUDE_DIR
)

if(TurboJPEG_FOUND AND NOT TARGET TurboJPEG::TurboJPEG)
    add_library(TurboJPEG::TurboJPEG UNKNOWN IMPORTED)
    set_target_properties(TurboJPEG::TurboJPEG PROPERTIES
        IMPORTED_LOCATION "${TurboJPEG_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${TurboJPEG_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(TurboJPEG_INCLUDE_DIR TurboJPEG_LIBRARY)
