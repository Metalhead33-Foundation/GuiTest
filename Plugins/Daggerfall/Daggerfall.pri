# Consumer hook for the Daggerfall 2D cell-grid plugin (`Plugins/Daggerfall/README.md`, `docs/PLUGINS.md`).
INCLUDEPATH += $$PWD/..
LIBS += -L$$OUT_PWD/../Plugins/Daggerfall -lLotteDaggerfall
include($$PWD/../../Lib/Lotte/Lotte.pri)
