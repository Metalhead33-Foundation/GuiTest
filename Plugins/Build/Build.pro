TEMPLATE = lib
TARGET = LotteBuild
CONFIG += shared c++2a
CONFIG -= qt

# The Build Engine (.MAP v7 / .ART v1 / PALETTE.DAT) 2.5D sector-portal plugin
# (`Plugins/Build/README.md`, `docs/PLUGINS.md`): clean-room map/tile decoders, concave/holed
# sector triangulation with slopes, and recursive portal-frustum culling. Nothing in Lotte links it.
DEFINES += MH_BUILD_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Lotte/Lotte.pri)

SOURCES += \
    LteBuildArt.cpp \
    LteBuildMap.cpp \
    LteBuildCull.cpp

HEADERS += \
    BuildLib.hpp \
    LteBuildArt.hpp \
    LteBuildMap.hpp \
    LteBuildCull.hpp

DISTFILES += \
    README.md \
    Build.pri
