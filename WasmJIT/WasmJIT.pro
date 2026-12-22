TEMPLATE = subdirs

# WasmJIT is built as a module of the root project. Elvavena and Euphemy are the
# root-level libraries (the former extern/MhLib submodule in the standalone tree),
# so they are not repeated as subprojects here.
SUBDIRS = WasmBase WasmStub LibJit Asmjit Sljit ExampleBackend Bindings Managed Test

WasmStub.depends = WasmBase
LibJit.depends   = WasmBase
# Both alternative code generators live next to LibJit. `Sljit/` is an
# executing backend: it links the shared core the same way LibJit does,
# registers as `sljit`, and refuses what it does not lower
# (docs/WRITING_A_BACKEND.md §11). `Asmjit/` owns its code generator, executes
# the same generic suite, and registers as `asmjit` (Asmjit/Asmjit.md).
Asmjit.depends   = WasmBase
Sljit.depends    = WasmBase
# The first-party binding schema/emitter tool (docs/EMBEDDING_SURFACE.md §12.8).
# It consumes the public descriptor metadata; it is not an engine library and is
# never linked into WasmBase or a backend.
Bindings.subdir = Tools/Bindings
Bindings.depends = WasmBase
# The container tool: `pack`, `inspect` and `verify` for the managed dialect
# (docs/proposals/MANAGED_WEBASSEMBLY.md `MWA-3`).
Managed.subdir = Tools/Managed
Managed.depends = WasmBase
# A loadable example backend, built in its own directory so `Test` proves the
# plugin ABI against something the frontend was not compiled with
# (docs/BACKEND_PLUGIN_ABI.md BP-3).
ExampleBackend.subdir = Test/ExampleBackend
ExampleBackend.depends = WasmBase
Test.depends     = WasmBase WasmStub LibJit Asmjit Sljit ExampleBackend
