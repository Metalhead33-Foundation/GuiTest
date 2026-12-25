# Consumer-side include for the Assimp plugin: puts `Plugins/` on the include path so
# `<Assimp/LteAssimpIO.hpp>` resolves, links `libLotteAssimp` from the build tree, and pulls
# Lotte (and its Elvavena/Euphemy dependencies) in with `Lotte.pri`.
INCLUDEPATH += $$quote($$PWD/..)
ASSIMP_BUILD_DIR = $$shadowed($$PWD)
LIBS += -L$$ASSIMP_BUILD_DIR -lLotteAssimp
include($$PWD/../../Lib/Lotte/Lotte.pri)
