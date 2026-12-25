TEMPLATE = lib
TARGET = LotteGltf
CONFIG += shared c++2a
CONFIG -= qt

# The glTF 2.0 import plugin (`Plugins/Gltf/README.md`, `docs/PLUGINS.md`). Lotte carried the
# importer until the plugin split; it now lives here, and Lotte links no glTF library at all.
# The importer is still the *runtime* loader: `Sandbox` links this plugin, so importing a glTF
# scene at run time is unchanged.
DEFINES += MH_GLTF_EXPORT
# `Plugins/` on the include path so our own headers resolve as `<Gltf/...>`, the way Lotte's
# headers resolve as `<Lotte/...>` from `Lib/`.
INCLUDEPATH += $$PWD/..
include($$PWD/../../Lib/Lotte/Lotte.pri)

SOURCES += \
    LteGltfIO.cpp \
    LteGltfMesh.cpp

HEADERS += \
    GltfLib.hpp \
    LteGltfIO.hpp \
    LteGltfMesh.hpp

DISTFILES += \
    README.md \
    Gltf.pri

# The parser is [fastgltf](https://github.com/spnda/fastgltf), linked as a static library. It is
# private to `LteGltfIO.cpp` (no fastgltf type appears in a header), so replacing it changes one
# translation unit. The CMake install puts the static library in `/usr/local/lib64`;
# `FASTGLTF_LIBDIR` overrides that on a host which installs it elsewhere.
CONFIG += link_pkgconfig
!isEmpty(FASTGLTF_LIBDIR): LIBS += -L$$FASTGLTF_LIBDIR
else: LIBS += -L/usr/local/lib64
LIBS += -lfastgltf
# fastgltf's own CMake package requires simdjson >= 5.3 and simdutf >= 9.3, and both are
# consumed through pkg-config exactly like every other non-Qt dependency in this tree.
PKGCONFIG += simdjson simdutf
