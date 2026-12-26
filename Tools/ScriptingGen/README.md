\page mod_scriptinggen ScriptingGen

# ScriptingGen

*Offline `mh.scripting/1` descriptor-driven binding generator for QuickJS, TypeScript and WasmJIT*

**Status: Implemented.**

`Tools/ScriptingGen` is the build-time code generator specified in
[`Plugins/Scripting/README.md`](../../Plugins/Scripting/README.md) §7. It parses and
strictly validates `mh.scripting/1` JSON descriptors once into a typed C++ IR
(`DescriptorIr.hpp`) and deterministically emits:

- **Direct-QuickJS C++ bindings** (`<Module>QuickJs.{hpp,cpp}`) targeting
  `Plugins/Scripting/QuickJS/JsBindingRuntime.hpp` with zero dependency on deprecated
  `Compat/JsCompat.hpp`;
- **TypeScript ambient declarations** (`<Module>.d.ts`) replacing handwritten `.d.ts` files;
- **Lowered `wasmjit.binding/2` JSON schemas** (`<Module>.wasmjit.json`) validated directly by
  `WasmJIT/Tools/Bindings/wasmjit-bindings`;
- **WasmJIT host-glue scaffold headers** (`<Module>WasmHost.hpp`) for Phase 5 integration;
- **Catch2 conformance test suites** (`<Module>ConformanceTests.cpp`) verifying signature/ABI
  parity, ownership/finalizer teardown, cycle release, stale handles, signal projection/dispatch,
  continuations, multi-agent isolation, and boundary error propagation across both runtimes.

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `ScriptingGen.pro` (`console`, `c++2a`, no Qt) |
| Dependencies | `nlohmann_json` via `pkg-config` (build-time tool only; no library links it) |
| `Project.pro` subdir | `ScriptingGen`, `.subdir = Tools/ScriptingGen` |
| Unit tests | `UnitTests/tests/scripting/ScriptingGenTests.cpp` (`[scripting][generator][phase3]`) |

## Implemented

| File | What it holds |
|---|---|
| `DescriptorIr.hpp` / `.cpp` | Typed IR (`ModuleDescriptor`, `TypeRef`, `ObjectDecl`, `DelegateDecl`, ...), recursive type parser, forbidden layout-key rejection (`EN-8`/`EN-9`), and §7.4 validator |
| `EmitQuickJs.hpp` / `.cpp` | Direct-QuickJS `.hpp`/`.cpp` emitter (`EnumTraits`, `FlagsTraits`, `QjsValueCodec`, `QjsCallbackRoot` delegate adapters, `NativeHolder`, `QjsOptionsReader`, lock-policy & default-arg trampolines) |
| `EmitTypeScript.hpp` / `.cpp` | Deterministic `declare module '<module>'` `.d.ts` emitter |
| `EmitWasmJit.hpp` / `.cpp` | Lowered `wasmjit.binding/2` JSON emitter (handle & externref modes, synthesized getter/setter methods, `fields: []`, signal subscribe/unsubscribe) plus host-glue header scaffold |
| `EmitConformanceTests.hpp` / `.cpp` | Catch2 conformance test emitter (`--emit conformance-tests`) producing standalone tests compiled into `UnitTests` (`[scripting][conformance][phase6]`) |
| `main.cpp` | CLI entry point (`--validate-only`, `--emit`, `--wasm-self`, `--output`, `--out-dir`) |
| `examples/sample_widget.json` | Worked descriptor covering enums, flags, value structs, options bags, properties, defaults, projected signals, delegates and free functions |

## CLI usage

```sh
ScriptingGen <descriptor.json> --validate-only
ScriptingGen <descriptor.json> --emit all --out-dir /tmp/out
ScriptingGen <descriptor.json> --emit wasm-schema --wasm-self externref --output Demo.wasmjit.json
ScriptingGen <descriptor.json> --emit conformance-tests --output DemoConformanceTests.cpp
```

## TODOs and known gaps

- [ ] Optional `libclang` or SWIG/Glue cross-check mode validating descriptor signatures
      against real C++ headers.
- [x] Phase 4: author descriptors for `Localization`, `IO`, and `Audio` and integrate a qmake
      extra-compiler rule in `Sandbox/Sandbox.pro` to regenerate bindings during builds.
- [ ] Phase 5: expand `emitWasmJitHostGlue()` from metadata scaffold into live
      `HostObjectRegistry` / `RegistryImportResolver` thunk bodies.
- [x] Phase 6: emit Catch2 conformance test suites (`EmitConformanceTests.{hpp,cpp}`) and wire
      `sample_widget.json`, `Localization.json`, `IO.json`, and `Audio.json` into `UnitTests`
      via `QMAKE_EXTRA_COMPILERS`.

## References

- [`Plugins/Scripting/README.md`](../../Plugins/Scripting/README.md) — `mh.scripting/1` spec (§7), design decisions (§6) and phased roadmap (§8).
- [`Plugins/Scripting/QuickJS/JsBindingRuntime.hpp`](../../Plugins/Scripting/QuickJS/JsBindingRuntime.hpp) — direct-QuickJS C API target runtime.
- [`WasmJIT/Tools/Bindings/BindingModel.hpp`](../../WasmJIT/Tools/Bindings/BindingModel.hpp) — downstream `wasmjit.binding/2` schema model.
- [`docs/PROCEDURAL.md`](../../docs/PROCEDURAL.md) — JSON parser boundary policy (tools only, never libraries).
