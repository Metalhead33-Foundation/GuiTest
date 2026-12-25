TEMPLATE = lib
TARGET = LotteDaggerfall
CONFIG += shared c++2a
CONFIG -= qt

# The Elder Scrolls II: Daggerfall streaming 2D cell-grid plugin (`Plugins/Daggerfall/README.md`,
# `docs/PLUGINS.md`): clean-room `WOODS.WLD` on-demand heightmap streaming, `PAL.PAL` /
# `TEXTURE.XXX` decoders, and a 2D cell-grid residency & frustum culler. Nothing in Lotte links it.
DEFINES += MH_DAGGERFALL_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Lotte/Lotte.pri)

SOURCES += \
    LteDaggerfallTex.cpp \
    LteDaggerfallWoods.cpp \
    LteDaggerfallGrid.cpp

HEADERS += \
    DaggerfallLib.hpp \
    LteDaggerfallTex.hpp \
    LteDaggerfallWoods.hpp \
    LteDaggerfallGrid.hpp

DISTFILES += \
    README.md \
    Daggerfall.pri
