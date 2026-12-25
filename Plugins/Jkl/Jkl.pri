# Consumer hook for the Jkl 3D sector-portal plugin (`Plugins/Jkl/README.md`, `docs/PLUGINS.md`).
INCLUDEPATH += $$PWD/..
LIBS += -L$$OUT_PWD/../Plugins/Jkl -lLotteJkl
include($$PWD/../../Lib/Lotte/Lotte.pri)
