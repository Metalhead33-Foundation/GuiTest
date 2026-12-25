TEMPLATE = lib
TARGET = LotteBsp
CONFIG += shared c++2a
CONFIG -= qt

# The IBSP level plugin (`Plugins/Bsp/README.md`, `docs/PLUGINS.md`): a reader for the two
# revisions this tree has map files for, the BSP-tree traversal that culls a frame, and the
# per-frame index list a level draw is built from. Nothing in Lotte links it: the engine's own
# map format is not BSP, and this plugin exists so the sandbox can show a real level.
DEFINES += MH_BSP_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Lotte/Lotte.pri)

SOURCES += \
    LteBspMap.cpp \
    LteBspCull.cpp \
    LteBspShader.cpp

HEADERS += \
    BspLib.hpp \
    LteBspMap.hpp \
    LteBspCull.hpp \
    LteBspShader.hpp

DISTFILES += \
    README.md \
    Bsp.pri
