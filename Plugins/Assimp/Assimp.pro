TEMPLATE = lib
TARGET = LotteAssimp
CONFIG += shared c++2a
CONFIG -= qt

# The Assimp import plugin (`Plugins/Assimp/README.md`, `docs/PLUGINS.md`). Lotte carried the
# Assimp bridges (`LteAssimpIO`, `LteAssimpMaterial`, `LteAssimpMesh`) and the `-lassimp` link
# until the plugin split. `docs/ASSET_PIPELINE.md` §3 keeps the tooling-first direction: this
# plugin serves the converter and any runtime caller that wants an Assimp-readable file.
DEFINES += MH_ASSIMP_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Lotte/Lotte.pri)

LIBS += -lassimp

SOURCES += \
    LteAssimpIO.cpp \
    LteAssimpMaterial.cpp \
    LteAssimpMesh.cpp

HEADERS += \
    AssimpLib.hpp \
    LteAssimpIO.hpp \
    LteAssimpMaterial.hpp \
    LteAssimpMesh.hpp

DISTFILES += \
    README.md \
    Assimp.pri
