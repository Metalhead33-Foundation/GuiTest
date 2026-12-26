# Optional/canonical WasmJIT core wiring for `Plugins/Scripting`:
# exposes `<WasmBase/...>` headers, links `libWasmBase.so`, pulls `Euphemy.pri`
# (for `PhysFS::System`, `Configuration`, `FileWatcher`, `MemoryDevice`), and
# adds an rpath so consumers resolve `libWasmBase.so` directly from the build tree.
INCLUDEPATH += $$quote($$PWD/../../WasmJIT)
WASMJIT_BUILD_DIR = $$shadowed($$PWD/../../WasmJIT)
LIBS += -L$$WASMJIT_BUILD_DIR/WasmBase -lWasmBase
unix: LIBS += -Wl,-rpath,$$WASMJIT_BUILD_DIR/WasmBase
DEFINES += MH_SCRIPTING_HAS_WASMJIT
include($$PWD/../../Lib/Euphemy/Euphemy.pri)
