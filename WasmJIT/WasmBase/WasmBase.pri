# WasmBase/WasmBase.pri
INCLUDEPATH += $$PWD/..  # Allows #include <WasmBase/Header.hpp>

# Automatically pull in dependencies (root-level MhLib libraries in the monorepo).
include(../../Elvavena/Elvavena.pri)
include(../../Euphemy/Euphemy.pri)
