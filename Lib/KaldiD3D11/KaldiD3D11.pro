TEMPLATE = lib
TARGET = KaldiD3D11 
CONFIG += shared c++2a
CONFIG -= qt

INCLUDEPATH += $$PWD/..
INCLUDEPATH += $$PWD/../../extern/directx-headers
DEFINES += MH_KALDI_IMPL_EXPORT
include(../Kaldi/Kaldi.pri)

# D3DUtil (DXGI tables) and D3DSPirvShader (SPIR-V -> HLSL) are shared with
# KaldiD3D12; only the DXGI dependent part is Windows-only.
include(../KaldiD3DCommon/KaldiD3DCommon.pri)

# Shader cross-compilation support (SPIR-V -> HLSL) is a backend concern.
LIBS += -lspirv-cross-core -lspirv-cross-hlsl

# Avoid build errors with no files:
SOURCES +=  \
    KaldiD3D11Device.cpp \
    $$KALDID3D_COMMON_SOURCES
HEADERS += \
    KaldiD3D11Device.hpp \
    KldImplLib.h \
    $$KALDID3D_COMMON_HEADERS

# D3D11Util includes <d3d11.h>, which only exists on Windows hosts.
win32 {
    SOURCES += D3D11Util.cpp D3D11Context.cpp D3D11Capabilities.cpp \
        D3D11CommandExecutor.cpp D3D11ExecutorResources.cpp D3D11ExecutorPipelines.cpp
    HEADERS += D3D11Util.hpp D3D11Context.hpp D3D11Capabilities.hpp \
        D3D11CommandExecutor.hpp
}

# DXVK Native (`docs/graphics/DIRECT3D_NATIVE.md`): when the meson-built Direct3D 11 headers and
# libraries exist under build/, the same translation units compile and link on Linux against them
# with the Win32 shim force-included, so the ordinary build compile-checks the backend instead of
# leaving it to the manual probe commands. Without those build outputs this block is skipped and
# the library is the portable half only.
linux {
    KALDI_DXVK_INSTALL = $$PWD/../../build/dxvk-native/install
    exists($$KALDI_DXVK_INSTALL/include/dxvk/wsi/native_xcb.h):exists($$KALDI_DXVK_INSTALL/lib64/libdxvk_d3d11.so) {
        CONFIG += kaldi_d3d_native
        DEFINES += MH_KALDI_D3D_NATIVE DXVK_WSI_XCB
        INCLUDEPATH += $$KALDI_DXVK_INSTALL/include/dxvk
        QMAKE_CXXFLAGS += -include $$PWD/../KaldiD3DCommon/NativeWin32Shim.hpp
        SOURCES += D3D11Util.cpp D3D11Context.cpp D3D11Capabilities.cpp \
            D3D11CommandExecutor.cpp D3D11ExecutorResources.cpp D3D11ExecutorPipelines.cpp \
            $$KALDID3D_COMMON_WIN32_SOURCES
        HEADERS += D3D11Util.hpp D3D11Context.hpp D3D11Capabilities.hpp \
            D3D11CommandExecutor.hpp
        LIBS += -L$$KALDI_DXVK_INSTALL/lib64 -ldxvk_d3d11 -ldxvk_dxgi -lxcb
        QMAKE_RPATHDIR += $$KALDI_DXVK_INSTALL/lib64
    }
}

DISTFILES += \
    README.md
