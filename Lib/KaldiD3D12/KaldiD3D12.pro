TEMPLATE = lib
TARGET = KaldiD3D12
CONFIG += shared c++2a
CONFIG -= qt

INCLUDEPATH += $$PWD/..
INCLUDEPATH += $$PWD/../../extern/directx-headers
DEFINES += MH_KALDI_IMPL_EXPORT
include(../Kaldi/Kaldi.pri)

# D3DUtil (DXGI tables) and D3DSPirvShader (SPIR-V -> HLSL) are shared with
# KaldiD3D11; only the DXGI dependent part is Windows-only.
include(../KaldiD3DCommon/KaldiD3DCommon.pri)

# Shader cross-compilation support (SPIR-V -> HLSL) is a backend concern.
LIBS += -lspirv-cross-core -lspirv-cross-hlsl

# Avoid build errors with no files:
SOURCES +=  \
    KaldiD3D12Device.cpp \
    $$KALDID3D_COMMON_SOURCES
HEADERS += \
    KaldiD3D12Device.hpp \
    KldImplLib.h \
    $$KALDID3D_COMMON_HEADERS

# D3D12Util includes <directx/d3d12.h>, which only exists on Windows hosts.
win32 {
    SOURCES += D3D12Util.cpp D3D12Context.cpp D3D12Capabilities.cpp \
        D3D12CommandExecutor.cpp D3D12ExecutorResources.cpp D3D12ExecutorPipelines.cpp
    HEADERS += D3D12Util.hpp D3D12Context.hpp D3D12Capabilities.hpp \
        D3D12CommandExecutor.hpp D3D12Modern.hpp
}

# vkd3d-proton (`docs/graphics/DIRECT3D_NATIVE.md`): when the meson-built Direct3D 12 headers and
# libraries exist under build/, the same translation units compile and link on Linux against them
# with the Win32 shim force-included and the Wine C ABI enabled, so the ordinary build
# compile-checks the backend instead of leaving it to the manual probe commands. Without those
# build outputs this block is skipped and the library is the portable half only.
linux {
    KALDI_VKD3D_INSTALL = $$PWD/../../build/vkd3d-native/install
    KALDI_DXVK_INSTALL = $$PWD/../../build/dxvk-native/install
    exists($$KALDI_VKD3D_INSTALL/lib64/libvkd3d-proton-d3d12.so):exists($$KALDI_DXVK_INSTALL/include/dxvk/wsi/native_xcb.h) {
        CONFIG += kaldi_d3d_native
        DEFINES += MH_KALDI_D3D_NATIVE KALDI_D3D12_WINE_ABI
        INCLUDEPATH += $$KALDI_DXVK_INSTALL/include/dxvk
        QMAKE_CXXFLAGS += -include $$PWD/../KaldiD3DCommon/NativeWin32Shim.hpp
        SOURCES += D3D12Util.cpp D3D12Context.cpp D3D12Capabilities.cpp \
            D3D12CommandExecutor.cpp D3D12ExecutorResources.cpp D3D12ExecutorPipelines.cpp \
            $$KALDID3D_COMMON_WIN32_SOURCES
        HEADERS += D3D12Util.hpp D3D12Context.hpp D3D12Capabilities.hpp \
            D3D12CommandExecutor.hpp D3D12Modern.hpp
        LIBS += -L$$KALDI_VKD3D_INSTALL/lib64 -lvkd3d-proton-d3d12 -lvkd3d-proton-d3d12core \
            -L$$KALDI_DXVK_INSTALL/lib64 -ldxvk_dxgi -lxcb
        QMAKE_RPATHDIR += $$KALDI_VKD3D_INSTALL/lib64 $$KALDI_DXVK_INSTALL/lib64
    }
}

DISTFILES += \
    README.md
