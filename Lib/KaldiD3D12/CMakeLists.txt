find_package(SpirvCross REQUIRED COMPONENTS Core GLSL HLSL)

set(_kd3d_common "${CMAKE_SOURCE_DIR}/Lib/KaldiD3DCommon")

add_library(KaldiD3D12 SHARED
    KaldiD3D12Device.cpp
    ${_kd3d_common}/D3DSPirvShader.cpp
    ${_kd3d_common}/D3DShaderCompiler.cpp
)
add_library(MhLib::KaldiD3D12 ALIAS KaldiD3D12)
mh_configure_shared_lib(KaldiD3D12 MH_KALDI_IMPL_EXPORT)

target_include_directories(KaldiD3D12 PRIVATE
    "${CMAKE_SOURCE_DIR}/extern/directx-headers"
    "${_kd3d_common}"
)
target_link_libraries(KaldiD3D12 PRIVATE
    MhLib::Kaldi
    SpirvCross::Core
    SpirvCross::GLSL
    SpirvCross::HLSL
)

set(_kd3d12_backend_sources
    D3D12Util.cpp
    D3D12Context.cpp
    D3D12Capabilities.cpp
    D3D12CommandExecutor.cpp
    D3D12ExecutorResources.cpp
    D3D12ExecutorPipelines.cpp
    ${_kd3d_common}/D3DUtil.cpp
)

if(WIN32)
    target_sources(KaldiD3D12 PRIVATE ${_kd3d12_backend_sources})
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_vkd3d_install "${CMAKE_SOURCE_DIR}/build/vkd3d-native/install")
    set(_dxvk_install "${CMAKE_SOURCE_DIR}/build/dxvk-native/install")
    if(EXISTS "${_vkd3d_install}/lib64/libvkd3d-proton-d3d12.so"
       AND EXISTS "${_dxvk_install}/include/dxvk/wsi/native_xcb.h")
        target_compile_definitions(KaldiD3D12 PRIVATE MH_KALDI_D3D_NATIVE KALDI_D3D12_WINE_ABI)
        target_include_directories(KaldiD3D12 PRIVATE "${_dxvk_install}/include/dxvk")
        target_compile_options(KaldiD3D12 PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-include${_kd3d_common}/NativeWin32Shim.hpp>
        )
        target_sources(KaldiD3D12 PRIVATE ${_kd3d12_backend_sources})
        pkg_check_modules(KD3D12_XCB REQUIRED IMPORTED_TARGET xcb)
        target_link_directories(KaldiD3D12 PRIVATE "${_vkd3d_install}/lib64" "${_dxvk_install}/lib64")
        target_link_libraries(KaldiD3D12 PRIVATE
            vkd3d-proton-d3d12 vkd3d-proton-d3d12core dxvk_dxgi PkgConfig::KD3D12_XCB
        )
        set_property(TARGET KaldiD3D12 APPEND PROPERTY BUILD_RPATH
            "${_vkd3d_install}/lib64" "${_dxvk_install}/lib64"
        )
    endif()
endif()

mh_install_library(KaldiD3D12)
