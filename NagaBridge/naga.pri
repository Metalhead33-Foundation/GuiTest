# Consumer side of the NagaBridge subproject: where the Rust artefacts live and
# how to link them. Include this from every project that talks to Naga; the
# subproject itself (`NagaBridge.pro`) is what builds them.
#
# `$$OUT_PWD` is this project's build directory, so `../naga-bridge/release` is
# the build-tree directory the cargo rule writes into whichever subproject
# includes the file. The *release* subdirectory is part of the path: cargo keeps
# the profile between the target root and the artefact. `QMAKE_RPATHDIR` keeps
# the `.so` resolvable without extending the `LD_LIBRARY_PATH` recipe every run -
# the build tree is not relocatable anyway, and a stale absolute rpath is rebuilt
# with the tree.
NAGA_BRIDGE_DIR = $$clean_path($$OUT_PWD/../naga-bridge/release)
NAGA_CLI_DIR = $$clean_path($$OUT_PWD/../naga-cli/release)
win32: NAGA_CLI = $$NAGA_CLI_DIR/naga.exe
else: NAGA_CLI = $$NAGA_CLI_DIR/naga

INCLUDEPATH += $$PWD/include

!win32 {
    LIBS += -L$$NAGA_BRIDGE_DIR -lnaga_bridge
    QMAKE_RPATHDIR += $$NAGA_BRIDGE_DIR
}
win32 {
    # No import library is produced by the cdylib build; keep the DLL next to the
    # executables instead. Unverified: the experiment is developed on Linux.
    LIBS += $$NAGA_BRIDGE_DIR/naga_bridge.dll
}
