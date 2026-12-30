find_package(SPIRV-Headers CONFIG QUIET)
if(TARGET SPIRV-Headers::SPIRV-Headers)
    set(MHLIB_SPIRV_HEADERS_MODE "config" CACHE INTERNAL "How SPIRV-Headers was found")
    set(_spirv_headers_target SPIRV-Headers::SPIRV-Headers)
else()
    pkg_check_modules(SPIRV_HEADERS REQUIRED IMPORTED_TARGET SPIRV-Headers)
    set(MHLIB_SPIRV_HEADERS_MODE "pkgconfig" CACHE INTERNAL "How SPIRV-Headers was found")
    set(_spirv_headers_target PkgConfig::SPIRV_HEADERS)
endif()

add_library(SpirvAsm STATIC
    ModuleWriter.cpp
    BuiltinModules.cpp
    Graph/NodeRegistry.cpp
    Graph/BuiltinGroups.cpp
    Graph/CodeGen.cpp
)
add_library(MhLib::SpirvAsm ALIAS SpirvAsm)
mh_apply_common_flags(SpirvAsm)
set_target_properties(SpirvAsm PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(SpirvAsm PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Lib>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}/SpirvAsm>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(SpirvAsm PUBLIC ${_spirv_headers_target})

mh_install_library(SpirvAsm)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" SpirvAsm)
