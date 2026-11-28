TEMPLATE = lib
TARGET = KaldiGLES
CONFIG += shared c++2a
CONFIG -= qt

INCLUDEPATH += $$PWD/..
INCLUDEPATH += $$PWD/../glad/include
DEFINES += MH_KALDI_IMPL_EXPORT
DEFINES += GLES_IMPLEMENTATION
include(../Kaldi/Kaldi.pri)

# GlUtil and GlSpirvShader are shared with KaldiGL. They are compiled into
# each backend separately so the GLES_IMPLEMENTATION dialect switch works.
include(../KaldiGLCommon/KaldiGLCommon.pri)

# The host attaches its own shader-artefact store through `kld_attach_shader_cache`,
# so the driver's linked-program binaries are written through `Elv::Io::System`
# rather than a backend-private file API. That is the same dependency KaldiVK has.
LIBS += -L$$OUT_PWD/../Elvavena -lElvavena

# Shader cross-compilation support (SPIR-V -> GLSL) is a backend concern.
LIBS += -lspirv-cross-core -lspirv-cross-glsl

# Avoid build errors with no files:
SOURCES += \
    ../glad/src/egl.c \
    ../glad/src/gles2.c \
    KaldiGLESDevice.cpp \
    $$KALDIGL_COMMON_SOURCES
HEADERS += \
    KaldiGLESDevice.hpp \
    KldImplLib.h \
    $$KALDIGL_COMMON_HEADERS

DISTFILES += \
    README.md
