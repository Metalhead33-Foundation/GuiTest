# Scripting with QuickJS and Wasm {#doc_tutorial_scripting}

*Build setup (CMake/QMake), `mh.scripting/1` descriptor authoring, `ScriptingGen` auto-generation, delegation, and an AI coding-agent checklist*

Status: guide - Audience: human developers and AI coding agents integrating
\ref mod_scripting and generating typed bindings with \ref mod_scriptinggen.

## 1. Document map

| Section | What you build |
|---|---|
| §2 | Choosing a runtime, the 3-tier modding model, and what WASI already covers |
| §3 | Enabling scripting and running `ScriptingGen` in CMake and QMake |
| §4 | Authoring a header-only host facade and `mh.scripting/1` descriptor |
| §5 | Writing WebAssembly game modules (Quake 3 QVM model, AssemblyScript, polyglot freedom, Components vs. Synthetic Objects) |
| §6 | Embedding QuickJS, WasmJIT + WASI, Lua, Ruby, Python, and Delegation |
| §7 | Security, layering, and AI coding-agent checklist |
| §8 | References |

## 2. Runtimes, 3-tier modding, and WASI

Core MhLib libraries (`Elvavena`, `Euphemy`, `Sepha`, `Haruka`, `Kaldi`, `Lotte`) never link a
scripting VM (\ref doc_sdk_roadmap §2.1). All scripting lives in the opt-in plugin
\ref mod_scripting, split so WasmJIT and QuickJS stay decoupled:

| Target / Plugin | Workload | Notes |
|---|---|---|
| `MhLib::ScriptingWasm` | WasmJIT + WASI 0.1/0.2/0.3, `Wasm::Delegate`, `WasmPhysFsIo`, `BinaryIo` | Zero QuickJS, Lua, Ruby, Python, `Haruka`, `Sepha`, or `Lotte` dependency |
| `MhLib::ScriptingQuickJs` | Canonical Tier 1: QuickJS ES modules, `JS::Delegate`, `Binary`, `QuickJsHostBridge` | Links `MhLib::ScriptingWasm` + QuickJS (`quickjs-ng` or `MHLIB_QUICKJS_PREFIX`) |
| `MhLib::Scripting` | Backwards-compatible umbrella combining Wasm + optional QuickJS | Recommended default for games |
| `MhLib::ScriptingLua` | Optional Tier 1: LuaJIT 2.1 or Lua 5.4 (`Lua::Core`, `Lua::Delegate`, `LuaHostBridge`) | Disabled `io`/`os`/`package`/`debug`/`ffi`/`jit`; bytecode rejected |
| `MhLib::ScriptingRuby` | Optional Tier 1: system CRuby (`Ruby::Core`, `Ruby::Delegate`, `RubyHostBridge`) | Isolated anonymous `Module`; `mruby` requires vendoring |
| `MhLib::ScriptingPython` | Optional Tier 1: restricted CPython 3.x (`Python::Core`, `Python::Delegate`, `PythonHostBridge`) | Trusted/semi-trusted scripts only (prefer QuickJS/Wasm/Lua for untrusted mods) |
| Game-owned `.so`/`.dll` | Optional Tier 3 (SKSE/F4SE/OBSE-style) via `Elv::Util::DynamicLib` + versioned C ABI | **Unsandboxed**; opt-in only, never for untrusted remote mods |

Do **not** duplicate capabilities WASI 0.1/0.2/0.3 already provide (`filesystem`, `clocks`,
`random`, `cli`, opt-in `terminal-*`, whitelisted `sockets`/`http` — see \ref doc_wasi).
Game-specific simulation seams such as `Lotte::Scene::ScenePhysics`
([`Lib/Lotte/Scene/LteScenePhysics.hpp`](../../Lib/Lotte/Scene/LteScenePhysics.hpp)) stay
game-owned: expose them from your game project using the exact same `ScriptingGen` workflow below.

See \ref mod_scripting §8 for historical precedent (Quake 3 `QVM`, UnrealScript, Lua, SKSE),
the full 3-tier breakdown, and WasmJIT's language-agnostic `HostBridge`.

## 3. Enabling scripting in CMake and QMake

Never emit generated `.hpp`/`.cpp`/`.d.ts`/`.js` files into the source tree. Always generate into
the build directory (`${CMAKE_CURRENT_BINARY_DIR}/generated/` or `$$OUT_PWD/generated/`).

### 3.1 CMake (building MhLib and consuming `ScriptingGen`)

Configure MhLib with the scripting toggles you need:

```sh
cmake --preset release \
  -DMHLIB_PLUGIN_SCRIPTING=ON \
  -DMHLIB_SCRIPTING_LUA=ON \
  -DMHLIB_LUA_FLAVOR=auto \
  -DMHLIB_SCRIPTING_RUBY=ON \
  -DMHLIB_SCRIPTING_PYTHON=ON
cmake --build build/cmake-release -j16
```

Link your game target against `MhLib::Scripting` (or `MhLib::ScriptingWasm` for Wasm-only, plus
any optional `MhLib::Scripting{Lua,Ruby,Python}`) and run `ScriptingGen` via `add_custom_command`:

```cmake
set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/scripting")
set(_desc    "${CMAKE_CURRENT_SOURCE_DIR}/Descriptors/MyGame.json")

add_custom_command(
    OUTPUT
        "${_gen_dir}/MyGameQuickJs.hpp"
        "${_gen_dir}/MyGameQuickJs.cpp"
        "${_gen_dir}/MyGameWasmHost.hpp"
        "${_gen_dir}/MyGame.d.ts"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_gen_dir}"
    COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit quickjs-hpp --output "${_gen_dir}/MyGameQuickJs.hpp"
    COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit quickjs-cpp --output "${_gen_dir}/MyGameQuickJs.cpp"
    COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit wasm-host   --output "${_gen_dir}/MyGameWasmHost.hpp"
    COMMAND $<TARGET_FILE:ScriptingGen> "${_desc}" --emit ts-dts      --output "${_gen_dir}/MyGame.d.ts"
    DEPENDS ScriptingGen "${_desc}"
    COMMENT "Generating bindings for MyGame"
    VERBATIM
)

target_sources(MyGame PRIVATE "${_gen_dir}/MyGameQuickJs.cpp")
target_include_directories(MyGame PRIVATE "${_gen_dir}")
target_link_libraries(MyGame PRIVATE MhLib::Scripting)
```

For optional non-JS targets, replace `--emit quickjs-{hpp,cpp}` with `--emit lua-{hpp,cpp}`,
`--emit ruby-{hpp,cpp}`, or `--emit python-{hpp,cpp}`. Add `--emit conformance-tests` to generate
Catch2 parity tests for your test executable (as `UnitTests/CMakeLists.txt` does).

### 3.2 QMake (standalone consumer like `Sandbox/Sandbox.pro`)

Consume either the uninstalled build tree (`mhlib-consumer.pri`) or an installed prefix
(`MhLib.pri`):

```qmake
# Option A: installed relocatable prefix
MHLIB_MODULES = Lotte Haruka Sepha MhScripting
include(/path/to/mhlib-prefix/lib/qmake/MhLib.pri)

# Option B: uninstalled CMake build tree (used by Sandbox/Sandbox.pro)
isEmpty(MHLIB_BUILD_DIR): MHLIB_BUILD_DIR = $$clean_path($$PWD/../build/cmake-release)
include($$MHLIB_BUILD_DIR/mhlib-consumer.pri)

# Generate QuickJS wrappers from every *.json descriptor into $$OUT_PWD/generated
SCRIPTING_GEN_DIR = $$OUT_PWD/generated
SCRIPTING_DESCRIPTORS = $$files($$PWD/JS/Descriptors/*.json)
SCRIPTING_DESCRIPTORS += $$MHLIB_SOURCE_DIR/Plugins/Scripting/Descriptors/Random.json
INCLUDEPATH += $$SCRIPTING_GEN_DIR

scriptinggen_hpp.name = ScriptingGen header $$QMAKE_FILE_IN
scriptinggen_hpp.input = SCRIPTING_DESCRIPTORS
scriptinggen_hpp.output = $$SCRIPTING_GEN_DIR/${QMAKE_FILE_BASE}QuickJs.hpp
scriptinggen_hpp.commands = $$QMAKE_MKDIR $$SCRIPTING_GEN_DIR && $$SCRIPTING_GEN_CLI ${QMAKE_FILE_IN} --emit quickjs-hpp --output ${QMAKE_FILE_OUT}
scriptinggen_hpp.dependency_type = TYPE_C
scriptinggen_hpp.CONFIG += no_link target_predeps
QMAKE_EXTRA_COMPILERS += scriptinggen_hpp

scriptinggen_cpp.name = ScriptingGen source $$QMAKE_FILE_IN
scriptinggen_cpp.input = SCRIPTING_DESCRIPTORS
scriptinggen_cpp.output = $$SCRIPTING_GEN_DIR/${QMAKE_FILE_BASE}QuickJs.cpp
scriptinggen_cpp.commands = $$QMAKE_MKDIR $$SCRIPTING_GEN_DIR && $$SCRIPTING_GEN_CLI ${QMAKE_FILE_IN} --emit quickjs-cpp --output ${QMAKE_FILE_OUT}
scriptinggen_cpp.variable_out = SOURCES
scriptinggen_cpp.dependency_type = TYPE_C
scriptinggen_cpp.CONFIG += target_predeps
QMAKE_EXTRA_COMPILERS += scriptinggen_cpp
```

To compile TypeScript ES modules into `$$OUT_PWD/scripts` without writing `.js` into your source
tree, add the `QMAKE_EXTRA_TARGETS` rule from `Sandbox/Sandbox.pro`:

```qmake
TSC = tsc
exists($$PWD/node_modules/.bin/tsc): TSC = $$PWD/node_modules/.bin/tsc
SANDBOX_TS_ROOT = $$PWD/scripts
SANDBOX_TS_OUTPUT = $$OUT_PWD/scripts
sandbox_typescript.target = $$SANDBOX_TS_OUTPUT/main.js
sandbox_typescript.depends = $$files($$SANDBOX_TS_ROOT/*.ts, true) $$SANDBOX_TS_ROOT/tsconfig.json
sandbox_typescript.commands = $$QMAKE_MKDIR $$SANDBOX_TS_OUTPUT && cd $$PWD && $$quote($$TSC) -p $$SANDBOX_TS_ROOT/tsconfig.json --outDir $$SANDBOX_TS_OUTPUT
sandbox_typescript.CONFIG += no_link target_predeps
QMAKE_EXTRA_TARGETS += sandbox_typescript
PRE_TARGETDEPS += $$SANDBOX_TS_OUTPUT/main.js
```

Note: on systems where terminal `argv[0]` rewriting affects `make`/`qmake6`, invoke
`/usr/bin/qmake6` and `env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6`.

## 4. Authoring a host facade and `mh.scripting/1` descriptor

### 4.1 Shipped engine descriptors (ready to reuse)

Do not re-author wrappers for engine capabilities already shipped in
`Plugins/Scripting/Descriptors/`:

| Module | Host facade header | Exposed surface |
|---|---|---|
| `ElvCore` | `Scripting/Host/ElvCoreHost.hpp` | `LogBus`, `RuntimeSettings` cvars, read-only `InputMap`, `Profiler` zones/counters |
| `EuphServices` | `Scripting/Host/EuphServicesHost.hpp` | `Localization`, scoped `Configuration`, atomic `SaveStorage`, simplex/fBM `Noise` |
| `SephaWindow` | `Scripting/Host/SephaWindowHost.hpp` | Read-only viewport/DPI/focus metrics; policy-gated pointer lock, cursor, rumble, clipboard |
| `HarukaAudio` | `Scripting/Host/HarukaAudioHost.hpp` | `SoundCue` (volume/pitch/loop/3D), `ModuleTrack`, `SoundTrack`, listener, named `EffectSlot` wet/presets |
| `LottePresentation` | `Scripting/Host/LottePresentationHost.hpp` | `.lgui` layouts, `ScreenStack`, `HudLayout`, `WorldHud`, MML/custom-FX hooks, `SceneNode`, `Camera`, picking, animation, named asset hooks, `DebugDrawBuffer` |
| `PhysFsIo` | `Scripting/Host/PhysFsIoHost.hpp` | PhysFS-only `exists`, `isFile`, `isDirectory`, `FileHandle` (with `validateSandboxPath()`) |
| `Random` | `Scripting/Host/RandomHost.hpp` | Deterministic `Elv::Util::Rng` helpers |

All seven facades are **header-only** so `libMhScripting*.so` never link `Sepha`, `Haruka`, or
`Lotte`.

### 4.2 Worked example: custom game module

1. **Write a thin header-only `*Host.hpp`** exposing plain C++ functions and handle classes with
   no VM headers required (unless you specialize `Mh::Scripting::Qjs::QjsClassHooks<T>` for
   JS-only extensions such as custom property hooks):

   ```cpp
   // MyGame/Descriptors/MyGameHost.hpp
   #pragma once
   #include <string>

   namespace MyGame::Script {
   struct Context { int score = 0; };
   inline Context*& activeHost() noexcept { static Context* h = nullptr; return h; }
   inline void setHost(Context& h) noexcept { activeHost() = &h; }
   inline void clearHost() noexcept { activeHost() = nullptr; }

   inline int addScore(int delta) {
       Context* c = activeHost();
       if (!c) return 0;
       c->score += delta;
       return c->score;
   }

   class TimerHandle {
   public:
       explicit TimerHandle(double duration) : duration_(duration) {}
       void setInitialLabel(std::string s) { label_ = std::move(s); }
       void finalizeInit() {} // optional postInit hook
       double duration() const noexcept { return duration_; }
       void setDuration(double d) noexcept { duration_ = d; }
       std::string label() const { return label_; }
   private:
       double duration_ = 1.0;
       std::string label_;
   };
   } // namespace MyGame::Script
   ```

2. **Author the matching `mh.scripting/1` descriptor JSON** (never include `sizeof` or raw byte
   offsets — `ScriptingGen` rejects them per \ref doc_embedding_surface `EN-8`/`EN-9`):

   ```json
   {
     "schema": "mh.scripting/1",
     "module": "MyGame",
     "cppNamespace": "MyGame::Script",
     "headers": ["MyGame/Descriptors/MyGameHost.hpp"],
     "objects": [
       {
         "name": "Timer",
         "version": 1,
         "cppType": "MyGame::Script::TimerHandle",
         "ownership": "unique",
         "wasmSelf": "handle",
         "finalize": "foreground",
         "constructors": [
           {
             "name": "create",
             "params": [{ "name": "duration", "type": "f64" }],
             "optionsBag": {
               "fields": [
                 { "name": "label", "type": "string", "default": "", "cppSetter": "setInitialLabel" }
               ]
             },
             "postInit": "finalizeInit"
           }
         ],
         "properties": [
           { "name": "duration", "type": "f64", "cppGet": "duration", "cppSet": "setDuration" },
           { "name": "label", "type": "string", "cppGet": "label" }
         ]
       }
     ],
     "functions": [
       { "name": "addScore", "cppName": "addScore", "params": [{ "name": "delta", "type": "i32" }], "returns": "i32" }
     ]
   }
   ```

3. **Validate and emit from the CLI** (full mode list in \ref mod_scriptinggen):

   ```sh
   ./build/cmake-release/Tools/ScriptingGen/ScriptingGen MyGame.json --validate-only
   ./build/cmake-release/Tools/ScriptingGen/ScriptingGen MyGame.json --emit all --out-dir /tmp/gen_out
   ```

   Supported `--emit` modes: `quickjs-hpp`, `quickjs-cpp`, `ts-dts`, `wasm-schema`, `wasm-host`,
   `lua-hpp`, `lua-cpp`, `ruby-hpp`, `ruby-cpp`, `python-hpp`, `python-cpp`, `conformance-tests`,
   and `all`.

## 5. Writing WebAssembly game modules

### 5.1 What to write in WebAssembly — the Quake 3 QVM model

When deciding what belongs in Tier-2 WebAssembly versus Tier-1 QuickJS/TypeScript or native C++,
follow the proven **Quake 3 `QVM` module split**:

| Guest module | Responsibility | Engine seams it consumes |
|---|---|---|
| `game` | Authoritative gameplay simulation: entity ticks, AI, combat rules, inventory, quests, deterministic state machines, and optional in-Wasm physics beside C++ `ScenePhysics` raycasts | `ElvCore`, `EuphServices`, `PhysFsIo`, `Random`, WASI 0.1/0.2/0.3 (\ref doc_wasi), game-owned physics/ECS descriptors |
| `cgame` | Client prediction, camera/view-model logic, VFX triggers, audio cue selection, and feeding `WasmItemModel` / debug overlays | `HarukaAudio`, `LottePresentation` (coarse handles, `DebugDrawBuffer`), `Random` |
| `ui` | Mod menus, settings screens, server browsers, or HUD data models (`WasmListModel`, `WasmTableModel`, `WasmCompositeWidget` via \ref doc_gui_delegation) — or keep UI in Tier-1 QuickJS/TypeScript | `LottePresentation`, `EuphServices` (`Localization`, `Configuration`), `SephaWindow` |

Native C++ keeps raw GPU command encoding (`Kaldi`), OS window creation, real-time audio callback
threads, TLS contexts, worker thread pools, and raw engine pointers.

### 5.2 Canonical recommended language: AssemblyScript (with polyglot freedom)

**MhLib recommends AssemblyScript (`asc`) as the canonical source language for WebAssembly game
modules.** It shares TypeScript syntax with Tier-1 QuickJS scripts (`Sandbox/scripts/`), requires
zero WASI boilerplate with `--runtime stub` (or bundles a guest-side TLSF heap and incremental GC
with `--runtime incremental`), and is 🟩 Green in \ref lf2_clusters (`S3`):

```ts
// game.ts — minimal QVM-style simulation module in AssemblyScript
@external("MyGame", "addScore")
declare function addScore(delta: i32): i32;

let elapsedMs: i32 = 0;

export function tick(dtMs: i32): i32 {
    elapsedMs += dtMs;
    if (elapsedMs >= 1000) {
        elapsedMs -= 1000;
        return addScore(10);
    }
    return 0;
}
```

```sh
# Minimal zero-allocator module (144 B baseline in LF-2 S3), or use --runtime incremental for GC/TLSF
asc game.ts -o build/game.wasm --optimize --runtime incremental
```

That recommendation is a **default, not a lock-in**: WebAssembly's defining advantage is that
authors and modders can write `game`, `cgame`, or `ui` in **any** language that compiles to a
standalone Wasm module or component. See \ref doc_language_feasibility and \ref languages_index
for the full feasibility criteria, engine findings, and ABI rules (\ref lf2_abi):

| Language | Core (`LF-2`, \ref lf2_clusters) | Component (`LF-4`, \ref lf4_arms) | When to pick it / notes |
|---|---|---|---|
| **AssemblyScript** *(recommended)* | 🟩 Green (`S3`) | — | Default choice; TypeScript-like ergonomics, tiny core modules |
| **C / C++** (`clang`, `wasi-sdk`, Emscripten) | 🟩 Green (`S1`) | 🟩 Green (`S2`) | Existing native gameplay code; prefer reactor (`-mexec-model=reactor` / `--no-entry`) |
| **Rust** | 🟩 Green (`S2`) | 🟩 Green (`S4`) | Memory safety, zero-cost abstractions; native `wasm32-wasip2` target |
| **Zig** | 🟩 Green (`S2`) | — | Tiny freestanding modules (`-rdynamic` preserves exports) |
| **TinyGo / Go** | 🟩 Green (`S2`, `T09`) | 🟩 Green (`S3`) | Go ergonomics; call `_initialize` before `//go:wasmexport` (Go ~2.5 MB, TinyGo ~22 KB) |
| **MoonBit** | 🟩 Green (`S4`) | 🟩 Green (`S5`) | Smallest WasmGC / component artifacts (359 B core, 3,236 B component) |
| **C#** | Untested (`L7`) | 🟩 Green (`S1`) | .NET / RimWorld-style mods via `componentize-dotnet` (uses WASI 0.2 host) |
| **Kotlin/Wasm** | 🟩 Green (`wasmWasi`) | — | Use `wasmWasi`; avoid `wasmJs` (696 JS-host imports) |
| **Java** | Untested (`L7`) | — | Standalone `TeaVM` or `JWebAssembly` (`TOOLCHAINS.md`); avoid JS-hosted wrappers |
| **Dart** | 🟨 Yellow (`S4`) | — | `--standalone` currently blocked by canonical-type-ref issue + `dart:*` JS glue |
| **Lua 5.4 (guest VM)** | 🟩 Green (`S5`) | — | Embedding a sandboxed Lua runtime inside Wasm via `wasi-sdk` |

### 5.3 Core modules + Synthetic Objects vs. WIT Component Model

Choose the boundary shape that matches your guest language and mod ecosystem:

- **Core modules + Synthetic Objects (\ref prop_synthetic_objects):** Best for tight QVM-style
  `game`/`cgame`/`ui` modules written in AssemblyScript, C, C++, Rust, or Zig. Engine objects stay
  behind canonical `struct`/`array` `TypeId` identities with dual `(ref $T)` / `i64` handle
  spellings managed by `HostHandleTable` and generated from `mh.scripting/1` -> `wasmjit.binding/2`
  descriptors — no C++ layout, vtable, or `sizeof(T)` ever crosses the boundary.
- **WIT and the Component Model (\ref prop_component_model):** Best for multi-language mod packs
  ("JARs / DLLs in WebAssembly") targeting C#, Go, TinyGo, Rust, MoonBit, or C/C++ with
  `wit-bindgen`. The Canonical ABI marshals strings, records, lists, resources, and WASI 0.2/0.3
  async streams/futures cleanly without custom host-side allocator conventions.

## 6. Embedding runtimes and Delegation

### 6.1 Registering generated modules

```cpp
// QuickJS (ES modules)
#include <MyGameQuickJs.hpp>
#include <Scripting/Binary/BinaryQuickJs.hpp>
#include <Scripting/QuickJS/JsCore.hpp>

JS::Core js(physFs);
js.insertRawModule("MyGame", [](JSContext* cx, JSValueConst m) {
    (void)Mh::Scripting::Generated::MyGame::registerMyGameQuickJsModule(cx, m);
});
js.insertRawModule("Binary", Mh::Scripting::Binary::registerBinaryModule);
js.run(JS::ModuleFormat::ESModules, "/scripts/main.js");
```

- **WasmJIT + WASI:** Include `MyGameWasmHost.hpp`, call `registerImports(imports)` on your
  `WASM::RegistryImportResolver`, and attach `Mh::Scripting::Wasm::WasiHost` for sandboxed
  Preview 1 / 2 / 3 capabilities (\ref doc_wasi). Note: `Wasm::NativeHandleTable` lives separately
  from `VMContext::hostData`, so WASI 0.1 and generated engine thunks coexist cleanly.
- **Lua / Ruby / Python:** Include `MyGame{Lua,Ruby,Python}.hpp` and call
  `registerMyGame{Lua,Ruby,Python}Module(core)`.

### 6.2 Reverse callbacks (Delegation and Composition)

Every scripting runtime ships matching Delegation and Composition primitives with header-only
`Lotte::Gui` adapters (documented in \ref doc_gui_delegation):

- **QuickJS:** `JS::Delegate` (`QuickJS/JsDelegate.hpp`) and generated `<Name>QuickJsAdapter`.
- **WasmJIT:** `Wasm::Delegate`, `Wasm::ComponentDelegate`, header-only `WasmItemModel.hpp`,
  header-only `WasmCompositeWidget.hpp`, and `make<Name>Delegate()`.
- **Lua / Ruby / Python:** `{Lua,Ruby,Python}Delegate.{hpp,cpp}`, header-only
  `{Lua,Ruby,Python}ItemModel.hpp`, header-only `{Lua,Ruby,Python}CompositeWidget.hpp`, and
  generated `<Name>{Lua,Ruby,Python}Adapter`.

```cpp
#include <Scripting/Wasm/WasmItemModel.hpp>

Mh::Scripting::Wasm::DelegateOptions opts;
opts.prefix = "inv_";
opts.selfHandle = modelHandle;
Mh::Scripting::Wasm::WasmTableModel model(moduleInstance, /*fallbackColumns*/ 4, opts);
```

## 7. Security, layering, and AI coding-agent checklist

When adding or modifying a script binding, verify every item in order:

1. **Header-only engine facades:** Never link `Sepha`, `Haruka`, or `Lotte` into any
   `libMhScripting*.so` target. Confirm with `ldd` on the built plugins.
2. **Generated files stay in `build/`:** Never check generated `*QuickJs.{hpp,cpp}`, `*Lua.*`,
   `*Ruby.*`, `*Python.*`, `*WasmHost.hpp`, or `*.js` files into the source tree.
3. **WASI first, no duplication:** Do not add custom imports for filesystem, clocks, random,
   stdio, or sockets already handled by \ref doc_wasi.
4. **PhysFS-only paths:** Call `Mh::Scripting::Binary::validateSandboxPath(path)` before opening
   any virtual path in any host facade. Reject non-PhysFS backends via `requirePhysFs()`.
5. **No hand-rolled binary I/O:** Use `Elv::Io::DataStream<Elv::Util::Endian::Little|Big>` or
   `Binary::{Endian,Buffer,Schema}` (`UnitTests "[docs]"` enforces this rule).
6. **WasmJIT thunk parity:** Prefer scalar, `string`, and opaque handle signatures for functions
   meant to cross all five runtimes (QuickJS, WasmJIT, Lua, Ruby, Python). Avoid `sizeof(T)` or
   raw pointer fields in descriptors.
7. **GCC 15 template rule for `QjsClassHooks`:** Optional JS customization hooks MUST be checked
   inside dependent template helpers (never non-dependent `if constexpr (requires { ... })` in
   generated non-template functions).
8. **Python sandbox rule:** Always enter `Mh::Scripting::Python::AuditScope` during reverse
   C++ -> Python delegate calls, and test `PyBool_Check` before `PyLong_Check`.
9. **Safe teardown order:** Destroy GUI widgets/models/composites holding script roots -> call
   `releaseDelegate()` / `releaseNativeObjects()` -> destroy VM/context -> `clearHost()` ->
   destroy engine subsystems.
10. **Mandatory verification commands:**
    - `cmake --build build/cmake-release --target ScriptingGen MhScriptingWasm MhScriptingQuickJs UnitTests -j16`
    - `timeout 60 ./build/cmake-release/UnitTests/UnitTests "[scripting]"`
    - `timeout 60 ./build/cmake-release/UnitTests/UnitTests "[docs]"`
    - `doxygen Doxyfile` (0 warnings in created/modified files)

## 8. References

- \ref mod_scripting — `Plugins/Scripting` architecture, 3-tier modding model, WASI boundary, and `mh.scripting/1` schema (§7–§8).
- \ref mod_scriptinggen — `Tools/ScriptingGen` CLI flags and emitters.
- \ref doc_scripting — `Sandbox` TypeScript ES modules and `Sandbox.pro` integration.
- \ref doc_wasi — sandboxed WASI 0.1, 0.2, and 0.3 host implementation.
- \ref doc_gui_delegation — reverse C++ -> script Delegation and Composition contracts.
- \ref doc_embedding_surface — engine/embedder/tool/language ownership rules (`EN-8`/`EN-9`).
- \ref prop_component_model — WIT, Canonical ABI, and multi-language Component Model design.
- \ref prop_synthetic_objects — host-registered Synthetic Objects (`TypeId` + `(ref $T)` / `i64` handles).
- \ref doc_language_feasibility — WasmJIT language feasibility criteria and study protocol.
- \ref languages_index — quick language reference, \ref lf2_clusters (`S1`–`S5`, `T09`), \ref lf4_arms (Component Model arms), and \ref lf2_abi (cross-language A/B/C interop matrix).
- \ref docs_wasmjit_index — WasmJIT core, proposals, and \ref prop_js_integration.
