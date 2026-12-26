find_package(SpirvCross REQUIRED COMPONENTS Core GLSL)

set(_kgl_common "${CMAKE_SOURCE_DIR}/Lib/KaldiGLCommon")

add_library(KaldiGLES SHARED
    ../glad/src/egl.c
    ../glad/src/gles2.c
    KaldiGLESDevice.cpp
    ${_kgl_common}/GlContext.cpp
    ${_kgl_common}/GlContextConfig.cpp
    ${_kgl_common}/GlDeviceConfig.cpp
    ${_kgl_common}/EglDisplay.cpp
    ${_kgl_common}/EglContext.cpp
    ${_kgl_common}/GlSpirvShader.cpp
    ${_kgl_common}/GlUtil.cpp
    ${_kgl_common}/GlCapabilities.cpp
    ${_kgl_common}/GlCommandExecutor.cpp
    ${_kgl_common}/GlExecutorResources.cpp
    ${_kgl_common}/GlExecutorPipelines.cpp
    ${_kgl_common}/GlExecutorTransfer.cpp
    ${_kgl_common}/GlProgramCache.cpp
)
add_library(MhLib::KaldiGLES ALIAS KaldiGLES)
mh_configure_shared_lib(KaldiGLES MH_KALDI_IMPL_EXPORT)

target_compile_definitions(KaldiGLES PRIVATE GLES_IMPLEMENTATION)
target_include_directories(KaldiGLES PRIVATE
    "${CMAKE_SOURCE_DIR}/Lib/glad/include"
    "${_kgl_common}"
)
target_link_libraries(KaldiGLES PRIVATE
    MhLib::Kaldi
    MhLib::Elvavena
    SpirvCross::Core
    SpirvCross::GLSL
)

mh_install_library(KaldiGLES)
