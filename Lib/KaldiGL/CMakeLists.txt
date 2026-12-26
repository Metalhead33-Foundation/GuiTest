find_package(SpirvCross REQUIRED COMPONENTS Core GLSL)

set(_kgl_common "${CMAKE_SOURCE_DIR}/Lib/KaldiGLCommon")

add_library(KaldiGL SHARED
    ../glad/src/egl.c
    ../glad/src/gl.c
    ../glad/src/glx.c
    ../glad/src/wgl.c
    GlxContext.cpp
    KaldiGLDevice.cpp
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
if(WIN32)
    target_sources(KaldiGL PRIVATE WglContext.cpp)
endif()

add_library(MhLib::KaldiGL ALIAS KaldiGL)
mh_configure_shared_lib(KaldiGL MH_KALDI_IMPL_EXPORT)

target_compile_definitions(KaldiGL PRIVATE GL_IMPLEMENTATION)
target_include_directories(KaldiGL PRIVATE
    "${CMAKE_SOURCE_DIR}/Lib/glad/include"
    "${_kgl_common}"
)
target_link_libraries(KaldiGL PRIVATE
    MhLib::Kaldi
    MhLib::Elvavena
    SpirvCross::Core
    SpirvCross::GLSL
)
if(UNIX AND NOT APPLE)
    find_package(X11 REQUIRED)
    target_link_libraries(KaldiGL PRIVATE X11::X11)
endif()

mh_install_library(KaldiGL)
