# Finds SPIRV-Cross components (Core, GLSL, HLSL) and defines
# SpirvCross::Core, SpirvCross::GLSL, SpirvCross::HLSL.
# Ensures the parent include directory containing `spirv_cross/` is exported,
# since upstream configs export `<prefix>/include/spirv_cross`.

include(FindPackageHandleStandardArgs)

if(NOT SpirvCross_FIND_COMPONENTS)
    set(SpirvCross_FIND_COMPONENTS Core)
endif()

foreach(_comp ${SpirvCross_FIND_COMPONENTS})
    string(TOLOWER "${_comp}" _lc)
    set(SpirvCross_${_comp}_FOUND FALSE)

    if(TARGET SpirvCross::${_comp})
        set(SpirvCross_${_comp}_FOUND TRUE)
        continue()
    endif()

    if(_comp STREQUAL "HLSL" AND NOT TARGET spirv-cross-glsl)
        find_package(spirv_cross_glsl CONFIG QUIET)
    endif()
    find_package(spirv_cross_${_lc} CONFIG QUIET)
    if(TARGET spirv-cross-${_lc})
        add_library(SpirvCross::${_comp} INTERFACE IMPORTED)
        target_link_libraries(SpirvCross::${_comp} INTERFACE spirv-cross-${_lc})

        set(_parent_includes "")
        get_target_property(_sc_inc spirv-cross-${_lc} INTERFACE_INCLUDE_DIRECTORIES)
        if(_sc_inc)
            foreach(_dir ${_sc_inc})
                if(_dir MATCHES "/spirv_cross/?$")
                    get_filename_component(_parent "${_dir}" DIRECTORY)
                    list(APPEND _parent_includes "${_parent}")
                endif()
            endforeach()
        endif()
        if(NOT _parent_includes)
            find_path(SpirvCross_INCLUDE_DIR
                NAMES spirv_cross/spirv_cross.hpp
                HINTS /usr/local/include
            )
            if(SpirvCross_INCLUDE_DIR)
                list(APPEND _parent_includes "${SpirvCross_INCLUDE_DIR}")
            endif()
        endif()
        if(_parent_includes)
            list(REMOVE_DUPLICATES _parent_includes)
            target_include_directories(SpirvCross::${_comp} INTERFACE ${_parent_includes})
        endif()
        set(SpirvCross_${_comp}_FOUND TRUE)
    else()
        find_path(SpirvCross_INCLUDE_DIR
            NAMES spirv_cross/spirv_cross.hpp
            HINTS /usr/local/include
        )
        find_library(SpirvCross_${_comp}_LIBRARY
            NAMES spirv-cross-${_lc}
            HINTS /usr/local/lib64 /usr/local/lib
        )
        if(SpirvCross_INCLUDE_DIR AND SpirvCross_${_comp}_LIBRARY)
            add_library(SpirvCross::${_comp} UNKNOWN IMPORTED)
            set_target_properties(SpirvCross::${_comp} PROPERTIES
                IMPORTED_LOCATION "${SpirvCross_${_comp}_LIBRARY}"
                INTERFACE_INCLUDE_DIRECTORIES "${SpirvCross_INCLUDE_DIR}"
            )
            if(NOT _comp STREQUAL "Core" AND TARGET SpirvCross::Core)
                set_property(TARGET SpirvCross::${_comp} PROPERTY INTERFACE_LINK_LIBRARIES SpirvCross::Core)
            endif()
            set(SpirvCross_${_comp}_FOUND TRUE)
        endif()
        mark_as_advanced(SpirvCross_${_comp}_LIBRARY)
    endif()
endforeach()

mark_as_advanced(SpirvCross_INCLUDE_DIR)

set(_sc_found_any TRUE)
foreach(_comp ${SpirvCross_FIND_COMPONENTS})
    if(NOT SpirvCross_${_comp}_FOUND)
        set(_sc_found_any FALSE)
    endif()
endforeach()

find_package_handle_standard_args(SpirvCross
    REQUIRED_VARS _sc_found_any
    HANDLE_COMPONENTS
)
