# WasmBase/WasmBase.pri
INCLUDEPATH += $$PWD/..  # Allows #include <WasmBase/Header.hpp>

# Automatically pull in dependencies (root-level MhLib libraries in the monorepo).
include(../../Lib/Elvavena/Elvavena.pri)
include(../../Lib/Euphemy/Euphemy.pri)
