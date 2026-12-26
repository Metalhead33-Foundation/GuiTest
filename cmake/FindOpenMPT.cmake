# Finds libopenmpt and defines OpenMPT::OpenMPT.

include(FindPackageHandleStandardArgs)

if(TARGET OpenMPT::OpenMPT)
    set(_openmpt_found TRUE)
    find_package_handle_standard_args(OpenMPT REQUIRED_VARS _openmpt_found)
    return()
endif()

find_package(libopenmpt CONFIG QUIET)
if(TARGET libopenmpt::libopenmpt)
    add_library(OpenMPT::OpenMPT INTERFACE IMPORTED)
    target_link_libraries(OpenMPT::OpenMPT INTERFACE libopenmpt::libopenmpt)
    set(_openmpt_found TRUE)
    find_package_handle_standard_args(OpenMPT REQUIRED_VARS _openmpt_found)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(_OPENMPT QUIET IMPORTED_TARGET libopenmpt)
    if(_OPENMPT_FOUND)
        add_library(OpenMPT::OpenMPT INTERFACE IMPORTED)
        target_link_libraries(OpenMPT::OpenMPT INTERFACE PkgConfig::_OPENMPT)
        find_package_handle_standard_args(OpenMPT REQUIRED_VARS _OPENMPT_FOUND)
        return()
    endif()
endif()

find_path(OpenMPT_INCLUDE_DIR NAMES libopenmpt/libopenmpt.h)
find_library(OpenMPT_LIBRARY NAMES openmpt libopenmpt)

find_package_handle_standard_args(OpenMPT
    REQUIRED_VARS OpenMPT_LIBRARY OpenMPT_INCLUDE_DIR
)

if(OpenMPT_FOUND AND NOT TARGET OpenMPT::OpenMPT)
    add_library(OpenMPT::OpenMPT UNKNOWN IMPORTED)
    set_target_properties(OpenMPT::OpenMPT PROPERTIES
        IMPORTED_LOCATION "${OpenMPT_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${OpenMPT_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(OpenMPT_INCLUDE_DIR OpenMPT_LIBRARY)
