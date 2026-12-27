# Finds SPIRV-Tools (including SPIRV-Tools-opt) and defines SpirvTools::SpirvTools.
# Prefers upstream CMake config packages (shipped by the LunarG Vulkan SDK), then
# pkg-config (`SPIRV-Tools`), then find_path/find_library.

include(FindPackageHandleStandardArgs)

if(TARGET SpirvTools::SpirvTools)
    set(_spirv_tools_found TRUE)
    find_package_handle_standard_args(SpirvTools REQUIRED_VARS _spirv_tools_found)
    return()
endif()

find_package(SPIRV-Tools CONFIG QUIET)
find_package(SPIRV-Tools-opt CONFIG QUIET)
if(TARGET SPIRV-Tools-opt OR TARGET SPIRV-Tools OR TARGET SPIRV-Tools-static OR TARGET SPIRV-Tools-shared)
    add_library(SpirvTools::SpirvTools INTERFACE IMPORTED)
    if(TARGET SPIRV-Tools-opt)
        target_link_libraries(SpirvTools::SpirvTools INTERFACE SPIRV-Tools-opt)
    endif()
    if(TARGET SPIRV-Tools)
        target_link_libraries(SpirvTools::SpirvTools INTERFACE SPIRV-Tools)
    elseif(TARGET SPIRV-Tools-static)
        target_link_libraries(SpirvTools::SpirvTools INTERFACE SPIRV-Tools-static)
    elseif(TARGET SPIRV-Tools-shared)
        target_link_libraries(SpirvTools::SpirvTools INTERFACE SPIRV-Tools-shared)
    endif()
    find_path(SpirvTools_INCLUDE_DIR
        NAMES spirv-tools/libspirv.hpp
        HINTS "$ENV{VULKAN_SDK}/include" /usr/local/include
    )
    if(SpirvTools_INCLUDE_DIR)
        target_include_directories(SpirvTools::SpirvTools INTERFACE "${SpirvTools_INCLUDE_DIR}")
    endif()
    set(_spirv_tools_found TRUE)
    find_package_handle_standard_args(SpirvTools REQUIRED_VARS _spirv_tools_found)
    mark_as_advanced(SpirvTools_INCLUDE_DIR)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(_SPIRV_TOOLS QUIET IMPORTED_TARGET SPIRV-Tools)
    if(_SPIRV_TOOLS_FOUND)
        add_library(SpirvTools::SpirvTools INTERFACE IMPORTED)
        target_link_libraries(SpirvTools::SpirvTools INTERFACE PkgConfig::_SPIRV_TOOLS)
        find_package_handle_standard_args(SpirvTools REQUIRED_VARS _SPIRV_TOOLS_FOUND)
        return()
    endif()
endif()

find_path(SpirvTools_INCLUDE_DIR
    NAMES spirv-tools/libspirv.hpp
    HINTS "$ENV{VULKAN_SDK}/include" /usr/local/include
)
find_library(SpirvTools_OPT_LIBRARY
    NAMES SPIRV-Tools-opt
    HINTS "$ENV{VULKAN_SDK}/lib" /usr/local/lib64 /usr/local/lib
)
find_library(SpirvTools_LIBRARY
    NAMES SPIRV-Tools SPIRV-Tools-static
    HINTS "$ENV{VULKAN_SDK}/lib" /usr/local/lib64 /usr/local/lib
)

find_package_handle_standard_args(SpirvTools
    REQUIRED_VARS SpirvTools_INCLUDE_DIR SpirvTools_OPT_LIBRARY SpirvTools_LIBRARY
)

if(SpirvTools_FOUND AND NOT TARGET SpirvTools::SpirvTools)
    add_library(SpirvTools::SpirvTools INTERFACE IMPORTED)
    target_include_directories(SpirvTools::SpirvTools INTERFACE "${SpirvTools_INCLUDE_DIR}")
    target_link_libraries(SpirvTools::SpirvTools INTERFACE
        "${SpirvTools_OPT_LIBRARY}"
        "${SpirvTools_LIBRARY}"
    )
endif()

mark_as_advanced(SpirvTools_INCLUDE_DIR SpirvTools_OPT_LIBRARY SpirvTools_LIBRARY)
