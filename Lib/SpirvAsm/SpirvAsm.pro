TEMPLATE = lib
CONFIG += staticlib c++2a warn_on
CONFIG -= qt
TARGET = SpirvAsm

# SPIRV-Headers is header-only: `spirv/1.0/spirv.hpp11` supplies the opcode and
# enumeration vocabulary, and nothing is linked. Asking pkg-config for it keeps a
# non-standard prefix working without a hand-written include path.
CONFIG += link_pkgconfig
PKGCONFIG += SPIRV-Headers

INCLUDEPATH += $$PWD/.. $$PWD

HEADERS += \
    ModuleWriter.hpp \
    BuiltinModules.hpp \
    Graph/Graph.hpp \
    Graph/NodeRegistry.hpp \
    Graph/CodeGen.hpp

SOURCES += \
    ModuleWriter.cpp \
    BuiltinModules.cpp \
    Graph/NodeRegistry.cpp \
    Graph/CodeGen.cpp

DISTFILES += \
    README.md \
    ../docs/graphics/SPIRV_ASM.md \
    ../docs/graphics/SHADER_PROVENANCE.md

# A static library has no headers to install and no ABI to freeze: the experiment
# is consumed by UnitTests today and by nothing else, which is deliberate.
