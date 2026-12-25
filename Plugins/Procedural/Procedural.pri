# Consumer-side include for the procedural-material plugin: puts `Plugins/` on the include path
# so `<Procedural/LteMaterialLibrary.hpp>` resolves, links `libLotteProcedural` from the build
# tree, and pulls Lotte (and its Elvavena/Euphemy dependencies) in with `Lotte.pri`.
INCLUDEPATH += $$quote($$PWD/..)
PROCEDURAL_BUILD_DIR = $$shadowed($$PWD)
LIBS += -L$$PROCEDURAL_BUILD_DIR -lLotteProcedural
include($$PWD/../../Lib/Lotte/Lotte.pri)
