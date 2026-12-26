pkg_check_modules(SPIRV_TOOLS REQUIRED IMPORTED_TARGET SPIRV-Tools)
find_package(SpirvCross REQUIRED COMPONENTS Core GLSL HLSL)

add_executable(ShaderGen
    ShaderGen.cpp
)
mh_apply_common_flags(ShaderGen)

target_link_libraries(ShaderGen PRIVATE
    PkgConfig::SPIRV_TOOLS
    SpirvCross::Core
    SpirvCross::GLSL
    SpirvCross::HLSL
)

target_compile_definitions(ShaderGen PRIVATE
    SHADERGEN_DXC="${MHLIB_DXC}"
    SHADERGEN_NAGA="${MHLIB_NAGA}"
)

mh_install_executable(ShaderGen)
