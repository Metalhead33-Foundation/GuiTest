pkg_check_modules(SPIRV_HEADERS REQUIRED IMPORTED_TARGET SPIRV-Headers)

add_library(SpirvAsm STATIC
    ModuleWriter.cpp
    BuiltinModules.cpp
    Graph/NodeRegistry.cpp
    Graph/CodeGen.cpp
)
add_library(MhLib::SpirvAsm ALIAS SpirvAsm)
mh_apply_common_flags(SpirvAsm)
set_target_properties(SpirvAsm PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(SpirvAsm PUBLIC
    "${CMAKE_SOURCE_DIR}/Lib"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(SpirvAsm PUBLIC PkgConfig::SPIRV_HEADERS)
