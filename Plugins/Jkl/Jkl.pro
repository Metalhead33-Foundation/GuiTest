TEMPLATE = lib
TARGET = LotteJkl
CONFIG += shared c++2a
CONFIG -= qt

# The Sith-engine (.jkl / .gob / .mat / .cmp) 3D sector-portal level plugin (`Plugins/Jkl/README.md`,
# `docs/PLUGINS.md`): clean-room archive, material, level parsers and a recursive 3D portal-frustum
# culler. Nothing in Lotte links it.
DEFINES += MH_JKL_EXPORT
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Lotte/Lotte.pri)

SOURCES += \
    LteJklArchive.cpp \
    LteJklMaterial.cpp \
    LteJklMap.cpp \
    LteJklCull.cpp

HEADERS += \
    JklLib.hpp \
    LteJklArchive.hpp \
    LteJklMaterial.hpp \
    LteJklMap.hpp \
    LteJklCull.hpp

DISTFILES += \
    README.md \
    Jkl.pri
