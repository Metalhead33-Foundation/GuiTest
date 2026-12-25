TEMPLATE = lib
TARGET = LotteProcedural
CONFIG += shared c++2a
CONFIG -= qt

# The procedural-material plugin (`Plugins/Procedural/README.md`, `docs/PLUGINS.md`): the
# natural-material recipe library, its CPU evaluation of the packed compute block, the bridge to
# `Material::MaterialDescription` and the GPU pack pass. Lotte kept what is shared with the rest
# of the engine: the atlas helpers (`LteRectPacking`, `LteShelfPack`, `LteAtlasAllocator`,
# `LteGuiAtlas`), the SDF and the surface canvas (`LteSdf`, `LteSurfaceCanvas`), the GUI palette
# (`LteGuiMaterials`, the theme atlas paints with it) and the packed GPU block with its compute
# passes (`Lotte::Procedural::ProceduralMaterialParams`, `ProceduralMaterialPass`,
# `TerrainMaterialPass` in `Lib/Lotte/Procedural/LteMaterialGpu.hpp`).
DEFINES += MH_PROCEDURAL_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Lotte/Lotte.pri)

SOURCES += \
    LteMaterialLibrary.cpp \
    LteProceduralMaterialEval.cpp \
    LteProceduralMaterial.cpp \
    LteProceduralMaterialTextures.cpp

HEADERS += \
    ProceduralLib.hpp \
    LteMaterialLibrary.hpp \
    LteProceduralMaterialEval.hpp \
    LteProceduralMaterial.hpp \
    LteProceduralMaterialTextures.hpp

DISTFILES += \
    README.md \
    Procedural.pri
