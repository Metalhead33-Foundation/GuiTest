# Consumer-side include for the BSP plugin: puts `Plugins/` on the include path so
# `<Bsp/LteBspMap.hpp>` resolves, links `libLotteBsp` from the build tree, and pulls Lotte
# (and its Elvavena/Euphemy dependencies) in with `Lotte.pri`.
INCLUDEPATH += $$quote($$PWD/..)
BSP_BUILD_DIR = $$shadowed($$PWD)
LIBS += -L$$BSP_BUILD_DIR -lLotteBsp
include($$PWD/../../Lib/Lotte/Lotte.pri)
