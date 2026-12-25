# Consumer-side include for the glTF plugin: puts `Plugins/` on the include path so
# `<Gltf/LteGltfIO.hpp>` resolves, links `libLotteGltf` from the build tree, and pulls Lotte
# (and its Elvavena/Euphemy dependencies) in with `Lotte.pri`.
INCLUDEPATH += $$quote($$PWD/..)
GLTF_BUILD_DIR = $$shadowed($$PWD)
LIBS += -L$$GLTF_BUILD_DIR -lLotteGltf
include($$PWD/../../Lib/Lotte/Lotte.pri)
