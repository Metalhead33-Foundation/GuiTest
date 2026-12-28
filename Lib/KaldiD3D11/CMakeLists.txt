find_package(SpirvCross REQUIRED COMPONENTS Core GLSL HLSL)

set(_kd3d_common "${CMAKE_SOURCE_DIR}/Lib/KaldiD3DCommon")

add_library(KaldiD3D11 SHARED
    KaldiD3D11Device.cpp
    ${_kd3d_common}/D3DSPirvShader.cpp
    ${_kd3d_common}/D3DShaderCompiler.cpp
)
add_library(MhLib::KaldiD3D11 ALIAS KaldiD3D11)
mh_configure_shared_lib(KaldiD3D11 MH_KALDI_IMPL_EXPORT)

target_include_directories(KaldiD3D11 PRIVATE
    "${CMAKE_SOURCE_DIR}/extern/directx-headers"
    "${_kd3d_common}"
)
target_link_libraries(KaldiD3D11 PRIVATE
    MhLib::Kaldi
    SpirvCross::Core
    SpirvCross::GLSL
    SpirvCross::HLSL
)

set(_kd3d11_backend_sources
    D3D11Util.cpp
    D3D11Context.cpp
    D3D11Capabilities.cpp
    D3D11CommandExecutor.cpp
    D3D11ExecutorResources.cpp
    D3D11ExecutorPipelines.cpp
    ${_kd3d_common}/D3DUtil.cpp
)

if(WIN32)
    target_sources(KaldiD3D11 PRIVATE ${_kd3d11_backend_sources})
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_dxvk_install "${CMAKE_SOURCE_DIR}/build/dxvk-native/install")
    if(EXISTS "${_dxvk_install}/include/dxvk/wsi/native_xcb.h"
       AND EXISTS "${_dxvk_install}/lib64/libdxvk_d3d11.so")
        target_compile_definitions(KaldiD3D11 PRIVATE MH_KALDI_D3D_NATIVE DXVK_WSI_XCB)
        target_include_directories(KaldiD3D11 PRIVATE "${_dxvk_install}/include/dxvk")
        target_compile_options(KaldiD3D11 PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-include${_kd3d_common}/NativeWin32Shim.hpp>
        )
        target_sources(KaldiD3D11 PRIVATE ${_kd3d11_backend_sources})
        pkg_check_modules(KD3D11_XCB REQUIRED IMPORTED_TARGET xcb)
        target_link_directories(KaldiD3D11 PRIVATE "${_dxvk_install}/lib64")
        target_link_libraries(KaldiD3D11 PRIVATE dxvk_d3d11 dxvk_dxgi PkgConfig::KD3D11_XCB)
        set_property(TARGET KaldiD3D11 APPEND PROPERTY BUILD_RPATH "${_dxvk_install}/lib64")
    endif()
endif()

mh_install_library(KaldiD3D11)
