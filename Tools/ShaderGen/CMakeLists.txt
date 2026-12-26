pkg_check_modules(SPIRV_TOOLS REQUIRED IMPORTED_TARGET SPIRV-Tools)

add_executable(ShaderGen
    ShaderGen.cpp
)
mh_apply_common_flags(ShaderGen)

target_link_libraries(ShaderGen PRIVATE
    PkgConfig::SPIRV_TOOLS
    spirv-cross-core
    spirv-cross-glsl
    spirv-cross-hlsl
)

target_compile_definitions(ShaderGen PRIVATE
    SHADERGEN_DXC="${MHLIB_DXC}"
    SHADERGEN_NAGA="${MHLIB_NAGA}"
)
