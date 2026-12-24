TEMPLATE = app
TARGET = AssetConverter
CONFIG += console c++2a link_pkgconfig
CONFIG -= qt

# The asset converter (`docs/ASSET_PIPELINE.md` §3.1): glTF/Assimp to `.lmesh`/`.lss` and back.
# It is the console-tool counterpart of `Tools/ShaderGen`, and like every tool here it is a
# *build-time* program: the engine links none of it and ships none of it.
#
# It links Lotte for the shared model types (`Gfx::MeshData`,
# `Material::MaterialDescription`, the glTF and Assimp bridges) - the permitted case of the
# licence policy in `docs/ASSET_PIPELINE.md` §3.2. Assimp's importer and exporter are used
# directly, so the library is linked here as well; the static fastgltf inside libLotte is
# already contained in that library and needs no entry.
include($$PWD/../../Lib/Lotte/Lotte.pri)

LIBS += -lassimp

SOURCES += \
    main.cpp \
    AssetConvert.cpp \
    GltfWrite.cpp \
    AssimpExport.cpp \
    RecordConvert.cpp

HEADERS += \
    AssetConvert.hpp

DISTFILES += README.md
