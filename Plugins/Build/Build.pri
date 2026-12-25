# Consumer hook for the Build Engine 2.5D sector-portal plugin (`Plugins/Build/README.md`, `docs/PLUGINS.md`).
INCLUDEPATH += $$PWD/..
LIBS += -L$$OUT_PWD/../Plugins/Build -lLotteBuild
include($$PWD/../../Lib/Lotte/Lotte.pri)
