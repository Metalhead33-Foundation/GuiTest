\page mod_scripting Scripting

# Scripting

*Canonical `WasmJIT + QuickJS` scripting middleware plugin and `mh.scripting/1` binding architecture*

**Status: Implemented (Phases 0–6 complete).** This plugin builds the shared library
`libMhScripting`. When QuickJS is detected by `QuickJs.pri` (preferring system `quickjs-ng` shared
`libqjs.so`, falling back to `QUICKJS_PREFIX`), it compiles the direct-QuickJS embedding core
(`JsCore`, `JsException`, `JsDelegate`) and binding runtime (`JsBindingCommon.hpp`,
`JsBindingRuntime.{hpp,cpp}`) under `Plugins/Scripting/QuickJS/` (`MH_SCRIPTING_HAS_QUICKJS`).
Phase 5 adds endian-aware scalar/batch/schema binary I/O (`Plugins/Scripting/Binary/`) and all
WasmJIT embedder seams (`Plugins/Scripting/Wasm/`, linked against `WasmJIT/WasmBase` via
`WasmJit.pri`, `MH_SCRIPTING_HAS_WASMJIT`) alongside PhysFS-only Wasm file imports (`mh_io`) and
the backend-neutral delegation bridge (`WasmDelegate`, `WasmItemModel`). Without QuickJS, it still
builds cleanly with the non-QuickJS WasmJIT seams and binary core, exporting
`scriptingPluginVersion()` (`"0.1.0-no-quickjs"`).

The offline `mh.scripting/1` generator lives in `Tools/ScriptingGen` (`\ref mod_scriptinggen`).
`Sandbox/` and `UnitTests` (`[scripting][quickjs]`, `[scripting][quickjs][phase2]`,
`[scripting][generator][phase3]`, `[scripting][generator][phase4]`, `[scripting][io][phase4]`,
`[scripting][binary][phase5]`, `[scripting][wasm][phase5]`, `[scripting][wasm][delegate]`,
`[scripting][generator][wasm][delegate]`, `[scripting][conformance][phase6]`) consume both.

## Build and consumption

| Item | Value |
|---|---|
| CMake targets | `MhScriptingWasm` (`MhLib::ScriptingWasm`, `SHARED`, zero QuickJS/Lua/Ruby/Python dependency), `MhScriptingQuickJs` (`MhLib::ScriptingQuickJs`, `SHARED`, optional when QuickJS is found), backwards-compatible `MhScripting` (`MhLib::Scripting`, `INTERFACE` umbrella combining Wasm + QuickJS), plus optional non-JS Tier-1 plugins `MhScriptingLua` (`MhLib::ScriptingLua`), `MhScriptingRuby` (`MhLib::ScriptingRuby`), and `MhScriptingPython` (`MhLib::ScriptingPython`) |
| Export macros | `MH_SCRIPTING_EXPORT` / `MH_SCRIPTING_API` for `MhScriptingWasm`; `MH_SCRIPTING_QUICKJS_API`, `MH_SCRIPTING_LUA_API`, `MH_SCRIPTING_RUBY_API`, `MH_SCRIPTING_PYTHON_API` for each language plugin |
| Consumer link | `MhLib::ScriptingWasm` for WasmJIT/WASI-only; `MhLib::ScriptingQuickJs` or `MhLib::Scripting` for the canonical `WasmJIT + QuickJS` stack; `MhLib::ScriptingLua`, `MhLib::ScriptingRuby`, or `MhLib::ScriptingPython` for opt-in alternative Tier-1 VMs |
| Optional toggles | `MHLIB_SCRIPTING_LUA=ON` (`MHLIB_LUA_FLAVOR`: `auto`, `luajit`, or `lua5.4`), `MHLIB_SCRIPTING_RUBY=ON` (system CRuby; `mruby` requires vendoring), `MHLIB_SCRIPTING_PYTHON=ON` (restricted CPython 3.x embed) |
| QuickJS detection | Prefers `pkg-config quickjs-ng` (shared `libqjs.so`, defines `MH_SCRIPTING_HAS_QUICKJS` + `MH_SCRIPTING_QUICKJS_NG`); falls back to `-DMHLIB_QUICKJS_PREFIX=...` (`/usr/local`) |
| Link dependencies | `MhLib::Elvavena`, `MhLib::Euphemy`, `WasmJIT::WasmBase`, plus optional `quickjs-ng` (`-lqjs`) or `MHLIB_QUICKJS_PREFIX` (`-lquickjs`) |
| Build wiring | `Plugins/CMakeLists.txt` (`MHLIB_PLUGIN_SCRIPTING=ON`) |

## Implemented

| Area | Files | Surface |
|---|---|---|
| Plugin entry | `ScriptingLib.hpp`, `ScriptingStub.cpp` | `scriptingPluginVersion()`, `scriptingHasQuickJs()` (`"0.1.0-quickjs"` / `"0.1.0-no-quickjs"`) |
| Build config | `QuickJs.pri`, `WasmJit.pri` | Optional `quickjs-ng` (`MH_SCRIPTING_HAS_QUICKJS`); `WasmBase` (`MH_SCRIPTING_HAS_WASMJIT`) |
| QuickJS core | `QuickJS/JsCore.{hpp,cpp}`, `JsException.{hpp,cpp}`, `JsDelegate.hpp` | `JS::Core` (ES/CommonJS loader, `insertRawModule()`, `releaseNativeObjects()`), `JS::Exception`, `JS::Delegate` |
| QuickJS bindings | `QuickJS/JsBindingCommon.hpp`, `JsBindingRuntime.{hpp,cpp}` | `EnumTraits`/`FlagsTraits`, `LockPolicyLike`, `ConnectionBag`, `QjsValueCodec`, `QjsOptionsReader`, `NativeHolder`, `QjsCallbackRoot`, `qjsCall*` |
| Binary I/O | `Binary/SandboxIoGuard.hpp`, `BinaryIo.{hpp,cpp}`, `BinaryQuickJs.{hpp,cpp}` | PhysFS guard, endian-aware `BinaryStream`/`SchemaType` over `Elv::Io::DataStream`, QuickJS `Binary` module |
| Wasm seams & bridges | `Wasm/*` (12 headers, 10 `.cpp` — see §5) | Seams 1–8 plus `WasmDelegate`, header-only `WasmItemModel` and `WasmCompositeWidget`, and PhysFS-only `WasmPhysFsIo` (`mh_io`) |
| Shared engine descriptors | `Host/*.hpp`, `Descriptors/*.json` | Header-only facades and `mh.scripting/1` descriptors for `ElvCore` (logs, cvars, input, profiler), `EuphServices` (localization, config, saves, noise), `SephaWindow` (metrics + policy-gated pointer lock, cursor, rumble, clipboard), `HarukaAudio` (cues, `ModuleTrack`, `SoundTrack`, `EffectSlot`), `LottePresentation` (`.lgui`, `ScreenStack`, `HudLayout`, `WorldHud`, `SceneNode`, `Camera`, picking, animation, named assets, debug draw), `PhysFsIo`, and `Random` |
| WASI 0.1 / 0.2 / 0.3 | `Wasm/Wasi/*` (`wit/preview{1,2,3}/`) | `WasiHost`, `WasiHostCore`, `WasiPolicy` (`PhysFS`-only IO, deny-by-default network whitelist, opt-in terminal sink), `WasiPreview1`, `WasiPreview2`, `WasiPreview3`; see \ref doc_wasi |
| Optional Lua / LuaJIT | `Lua/*` (`LuaCompat.hpp`, `LuaCore.{hpp,cpp}`, `LuaDelegate.{hpp,cpp}`, `LuaItemModel.hpp`, `LuaCompositeWidget.hpp`, `LuaBindingRuntime.hpp`, `LuaHostBridge.{hpp,cpp}`) | Sandboxed `Lua::Core` (LuaJIT 2.1 or Lua 5.4 via one C-API shim; no `io`/`os`/`package`/`debug`/`ffi`/`jit`, bytecode rejected, PhysFS `require()`), `LuaValueCodec`/`LuaNativeHolder`, `Lua::Delegate`, header-only GUI item models & composite widget, and `LuaHostBridge` |
| Optional CRuby | `Ruby/*` (`RubyCompat.hpp`, `RubyCore.{hpp,cpp}`, `RubyDelegate.{hpp,cpp}`, `RubyItemModel.hpp`, `RubyCompositeWidget.hpp`, `RubyBindingRuntime.hpp`, `RubyHostBridge.{hpp,cpp}`) | Process-global CRuby initialized once, isolated anonymous `Module` sandbox with shadowed `Kernel` methods & PhysFS `mh_require()`, `RubyValueCodec`/`RubyNativeHolder`, `Ruby::Delegate`, header-only GUI item models & composite widget, and `RubyHostBridge` (`mruby` noted as optional vendored drop-in) |
| Optional CPython | `Python/*` (`PythonCompat.hpp`, `PythonCore.{hpp,cpp}`, `PythonDelegate.{hpp,cpp}`, `PythonItemModel.hpp`, `PythonCompositeWidget.hpp`, `PythonBindingRuntime.hpp`, `PythonHostBridge.{hpp,cpp}`) | Isolated `PyConfig`, `sys.addaudithook`, restricted `__builtins__`, PhysFS `__import__` allow-list, dunder escape pre-check, `PythonValueCodec`/`PythonNativeHolder`, audit-scoped `Python::Delegate`, header-only GUI item models & composite widget, and `PythonHostBridge` (see caveat below: weaker than QuickJS/WasmJIT/Lua for adversarial untrusted mods) |

## 1. Architectural mandate: why a plugin, why `WasmJIT + QuickJS`

Per [`docs/SDK_ROADMAP.md`](../../docs/SDK_ROADMAP.md) §2.1, scripting is a **game / application
concern**, never a dependency of the core libraries (`Elvavena`, `Euphemy`, `Sepha`, `Kaldi`,
`Lotte`, `Haruka`). Keeping it in `Plugins/Scripting/` gives applications one canonical, opt-in
middleware stack without forcing a script VM onto C++-only consumers:

- **QuickJS** executes TypeScript-compiled native ES modules for UI composition, menus,
  hot-reloaded tooling, and high-level glue.
- **WasmJIT** (`\ref mod_wasmjit`) provides sandboxed, near-native compiled gameplay (`game`,
  `cgame`, `ui` following the Quake 3 QVM precedent), physics hooks, and mod logic.
  **AssemblyScript** is the canonical recommended source language (matching Tier-1 TypeScript
  syntax), alongside full polyglot support for C/C++, Rust, Zig, Go, TinyGo, MoonBit, Kotlin/Wasm,
  C#, Java, and Dart (\ref doc_language_feasibility, \ref languages_index).

## 2. Descriptor-driven binding strategy

Hand-writing and maintaining parallel wrappers across QuickJS C++, TypeScript `.d.ts`, and
WasmJIT host/guest ABIs does not scale: it guarantees signature drift, inconsistent null/error
semantics, and duplicated lifetime/finalizer plumbing. A single validated JSON descriptor
(`mh.scripting/1`, §7) processed offline by `Tools/ScriptingGen` (`\ref mod_scriptinggen`) serves
as the canonical source of truth and lowers deterministically to both runtimes.

## 3. In-repo precedents and ownership boundaries

### 3.1 `WasmJIT/Tools/Bindings/` (`wasmjit-bindings`)

`wasmjit-bindings` establishes the typed IR (`BindingModel.{hpp,cpp}`), strict `wasmjit.binding/2`
`ObjectDescriptor` validation (duplicate members, getter/setter parity, `argNames` alignment,
`handle`/`externref` duality, `destructor` rules), and modular emitter architecture reused by
`Tools/ScriptingGen` for WasmJIT host/guest schemas. `mh.scripting/1` layers C++-specific concepts
on top: `Elv::Util::Signal` subscriptions with argument projectors, options-bag constructors,
reverse delegate interfaces, ownership modes (`unique`/`shared`/`borrowed`), lock policies, and
rich C++/GLM vocabulary types.

### 3.2 `WasmJIT/docs/EMBEDDING_SURFACE.md` (§11–§16)

Four strict owner boundaries govern this plugin:

- **ENG** (`WasmBase/`, `Lib/`): canonical ABI, `TypeId`, `HostBridge`, `GcHeap` — never gains a
  runtime C++ reflection registry (`EN-7`).
- **EMB** (`Plugins/Scripting/`, host game): host object table, lifetime policy, finalizers, event
  loop, `NativeTable`/`HostHandleTable`.
- **TOOL** (`Tools/ScriptingGen/`): build-time code generator; never linked into engine libraries.
- **LANG**: C++ templates, virtual bases, RTTI, and STL layouts never cross a Wasm or JS boundary
  verbatim (`LG-1`–`LG-8`).

| Front-end | Strength | Role in MhLib |
|---|---|---|
| **SWIG** (`--candidates`, XML) | Parses ordinary C/C++ headers | Optional candidate discovery & cross-check only |
| **Glue 1.5** (`--glue-candidates`) | Runtime C++ `DeclarationPrinter` | Optional registration cross-check only |
| **libclang / Clang AST** | Faithful C++20 AST | Optional future extractor for annotated headers |
| **Validated JSON descriptors** | Explicit ownership, signals, locks, options bags, dual-runtime | **Canonical source of truth** (`mh.scripting/1`) |

Host objects stay behind generation-tagged `i64` handles (`HostHandleTable`) or opaque `externref`
/ QuickJS opaque slots; registering `sizeof(T)` or mirroring C++ object images is forbidden
(`EN-8`/`EN-9`).

## 4. Architecture: unified binding IR → dual-runtime emitters

```text
  [Authored Descriptor JSON]   (canonical truth; mh.scripting/1 -> lowers to wasmjit.binding/2)
  [Optional libclang extractor] ─┐
  [SWIG / Glue candidate check] ─┘
                 │
                 ▼
     Typed Binding IR (Tools/ScriptingGen)
     - modules, enums, flags, value structs, GLM math types
     - classes, inheritance, ownership (unique, shared, borrowed)
     - constructors + options bags, properties, methods (defaults, lock policy)
     - signals (+ argument projectors) & delegate interfaces
                 │
     ┌───────────┼───────────────────┬────────────────────┐
     ▼           ▼                   ▼                    ▼
 QuickJS C++   WasmJIT Host      Guest / TS SDK      Conformance
  wrappers      glue tables       (.d.ts + lowered    Catch2 suites
 (JsBinding-   (Wasm::Delegate,    wasmjit.binding/2  (parity, cycles,
  Runtime +     HostObject-        for wasmjit-        stale handles,
  NativeHolder) Registry)          bindings)           traps, signals)
```

## 5. Implemented WasmJIT embedder seams & binary I/O (`Plugins/Scripting/Wasm/`, `Binary/`)

All embedder-owned WasmJIT hooks are implemented inside `Plugins/Scripting/Wasm/` without modifying
`WasmBase/` or any JIT backend (`LibJit/`, `Sljit/`, `Asmjit/`).

| WasmJIT seam / header | Spec reference | Implemented `Mh::Scripting` class | MhLib integration |
|---|---|---|---|
| `WASM::HostBridge` (`WasmHostBridge.hpp`) | [`JS_INTEGRATION.md`](../../WasmJIT/docs/proposals/JS_INTEGRATION.md) §4.3, §6.8 | `QuickJsHostBridge` | QuickJS handle arena, `JS_DupValue`/`JS_FreeValue`, `SameValue`, instance lifecycle |
| `WASM::HostContinuationScheduler::Hooks` (`WasmContinuation.hpp`) | [`STACK_SWITCHING.md`](../../WasmJIT/docs/proposals/STACK_SWITCHING.md) §4.1 | `ContinuationPromiseBridge` | QuickJS `Promise`s, `Elv::Io::PollingEventLoop`, `Lotte::Gui::UiDispatcher` |
| JS-embedding builtins & prototypes | [`JS_INTEGRATION.md`](../../WasmJIT/docs/proposals/JS_INTEGRATION.md) §2.1–§2.4 | `JsWasmBuiltins` | `JS-BigInt`, `wasm:js-string`, `wasm:text-encoder`/`decoder`, `wasm:js-prototypes.configureAll`, JS Types |
| `WASM::HostAgentScheduler` (`WasmConcurrency.hpp`) | [`THREADS.md`](../../WasmJIT/docs/proposals/THREADS.md) §4.3, §4.6 | `ThreadPoolAgentScheduler` | `Elv::Util::ThreadPool`, per-worker `AgentScope`, quiescent `safepoint()` |
| `WASM::ComponentExecutor` (`WasmComponentExecutor.hpp`) | [`COMPONENT_MODEL.md`](../../WasmJIT/docs/proposals/COMPONENT_MODEL.md) §4.3 | `MhComponentExecutor` | Multi-agent async streams/futures/tasks over `Elv::Util::ThreadPool` + continuation parking |
| `WASM::HostType` / `HostObject` / `HostHandleTable` | [`SYNTHETIC_OBJECTS.md`](../../WasmJIT/docs/proposals/SYNTHETIC_OBJECTS.md) §4 | `HostObjectRegistry` | Synthetic GC objects, `NativeTable` `i64` handles, `resourceDrops`, queued `Elv::Util::Signal` dispatch |
| `WASM::DiagnosticSink` (`WasmDiagnostics.hpp`) | [`DIAGNOSTICS.md`](../../WasmJIT/docs/DIAGNOSTICS.md) §4–§5 | `LogBusDiagnosticBridge` | `Elv::Util::LogBus`, `Console`, `CrashReporter`, `env.{info,warn,error,panic,log*}` |
| `WASM::TraceCallback`, `[WasmJit]` config & memory policy | [`CONFIGURATION.md`](../../WasmJIT/docs/proposals/CONFIGURATION.md) | `RuntimeHostConfig` | `Profiler`, `Configuration`, `MemoryAllocationPolicy::Reserved`, `FileWatcher` hot-reload |

### Key contracts and invariants

- **Seam invariants (1–8):** `QuickJsHostBridge` shares one `noexcept` `JS_DupValue`/`JS_FreeValue`
  ownership count with JS `SameValue` equality and drops roots in `instanceDestroying`.
  `ContinuationPromiseBridge` marshals wide `ContinuationValue`s through QuickJS `Promise`s and
  interleaves `scheduler.step()` with `JS_ExecutePendingJob`. `JsWasmBuiltins` implements
  `JS-BigInt`, spec-compliant `wasm:js-string`, `wasm:text-encoder`/`decoder`,
  `wasm:js-prototypes.configureAll`, and JS Types reflection. `ThreadPoolAgentScheduler` and
  `MhComponentExecutor` run one `WASM::Agent` per worker via `AgentScope`, honour quiescent
  `safepoint()` barriers, park on native continuations in `suspendCurrent`, and isolate multi-agent
  Wasm from single-thread JS. `HostObjectRegistry` forbids registering `sizeof(T)` (`EN-8`/`EN-9`).
  `LogBusDiagnosticBridge` and `RuntimeHostConfig` forward `noexcept` diagnostics, profiling
  traces, `[WasmJit]` config, `MemoryAllocationPolicy::Reserved`, and `FileWatcher` hot-reload.
- **`WasmDelegate` (`Wasm/WasmDelegate.{hpp,cpp}`):** Backend-neutral bridge for core
  `WASM::ModuleInstance` and Component Model instances (`ComponentDelegate`). Supports export
  `prefix`, opaque `selfHandle` multiplexing, bounds-checked linear-memory UTF-8/byte staging
  (`DelegateSlice`), optional `alloc`/`free`/destructor hooks, globals, and trap-safe `release()`.
  Missing exports return `found = false`; guest traps propagate as `WASM::Trap`.
- **`WasmItemModel` (`Wasm/WasmItemModel.hpp`):** Header-only adapters (`WasmListModel`,
  `WasmTableModel`, `WasmItemModel`) bridging `Wasm::Delegate` to `Lotte::Gui::AbstractItemModel`
  without linking `Lotte` into `libMhScripting`.
- **`WasmPhysFsIo` (`Wasm/WasmPhysFsIo.{hpp,cpp}`):** Exposes `"mh_io"` guest imports backed
  strictly by `PhysFS::System` (`WasmIoContext`), rejecting traversal paths via
  `validateSandboxPath()` and delegating LE/BE scalar/batch I/O to `Binary::BinaryStream`.
- **`Binary/` (`SandboxIoGuard.hpp`, `BinaryIo.{hpp,cpp}`, `BinaryQuickJs.{hpp,cpp}`):** Shared
  PhysFS guard (`validateSandboxPath()`, `requirePhysFs()`) plus endian-aware (`Little`/`Big`)
  scalar, string, batch, and schema-driven binary I/O over `Elv::Io::DataStream`, exposed to
  QuickJS as `Binary.{Endian,Buffer,Schema}`.

## 6. Settled architectural decisions

| # | Decision | Rationale and enforcement |
|---|---|---|
| 1 | **QuickJS C API directly for generated code** | Generated wrappers target QuickJS directly (`JSContext*`, `JSValue`, explicit `JS_FreeValue`, `NativeHolder` opaque slots, foreground finalizers) via `JsBindingRuntime.hpp`. The legacy `JsCompat` and `JsUtil` bridges have been retired and deleted. |
| 2 | **Cycle-safe ownership via `ScopedConnection` + `dispose()`** | Every generated wrapper owns a `ConnectionBag` / `std::vector<Elv::Util::ScopedConnection>` disconnected immediately in `.dispose()` AND during `Core::releaseNativeObjects()` before `JS_FreeContext()`. Foreground finalization is mandatory for engine-mutating classes. |
| 3 | **Sync by default; `Promise` / continuations for async seams** | Simple accessors and mutators remain synchronous. Async host APIs return QuickJS `Promise`s on JS and suspend/resume through `ContinuationPromiseBridge` or `MhComponentExecutor` on WasmJIT. |
| 4 | **Single boundary error and trap translation** | Generated trampolines catch `std::exception` at the boundary: QuickJS translates to `JS_Throw*` / `JS_EXCEPTION`; WasmJIT translates to `WASM::trap(TrapKind::Internal, msg)` (or `Result<T, E>` if `failable: true`). No C++ exception or `longjmp` crosses a JIT or QuickJS frame. |
| 5 | **Value types by value; engine objects as handles** | Small POD and GLM structs (`vec2`/`vec3`/`vec4`, `quat`, `mat4`, `CanvasRect`, `Colour`) are marshalled by value; engine objects use `"kind": "object"` with explicit ownership (`unique`, `shared`, `borrowed`). |
| 6 | **Incremental vertical-slice `Sandbox` migration** | Slices migrated in order (`Localization`/`Util` → `Io` → `Audio` → `GUI` controls → `Models`/`Delegate`) with headless `state` JSON and `frame` PNG parity checks. |
| 7 | **All WasmJIT embedder seams live in `Plugins/Scripting/Wasm/`** | Games receive a cohesive QuickJS + WasmJIT host without re-implementing `HostBridge`, JSPI, multi-agent `ComponentExecutor`, `HostHandleTable`, or `DiagnosticSink`. |
| 8 | **PhysFS-only sandboxed I/O** | Neither JS nor WasmJIT may expose direct OS file reads or writes (`std::filesystem`, `fopen`, raw `Euph::Io::File`/`Filesystem`). Every script/guest file import MUST go through `PhysFS::System` (`requirePhysFs()`) and reject empty paths, NUL bytes, `\`, `:` prefixes, and `..` traversal (`validateSandboxPath()`). |

## 7. Formal descriptor specification (`mh.scripting/1`)

The `mh.scripting/1` JSON descriptor is the canonical authoring format for MhLib bindings.
`Tools/ScriptingGen` validates it strictly against §7.4 and lowers it deterministically into
QuickJS C++, TypeScript `.d.ts`, WasmJIT host glue, `wasmjit.binding/2` JSON, and Catch2
conformance suites.

### 7.1 Envelope fields

| Field | Type | Required | Purpose |
|---|---|---|---|
| `schema` | string | yes | Must be `"mh.scripting/1"` |
| `module` | string | yes | Script/import module name (e.g., `"GUI"`, `"Audio"`) |
| `cppNamespace` | string | yes | Enclosing C++ namespace for unqualified symbols |
| `headers` | string[] | yes | Headers included by generated C++ wrappers |
| `enums` | object[] | no | Closed string/integer enums (`name`, `cppType`, `values[]`) |
| `flags` | object[] | no | Bitmask enums (`name`, `cppType`, `bits[]`) |
| `values` | object[] | no | By-value POD structs (`name`, `cppType`, `fields[]`) |
| `objects` | object[] | no | Handle/reference-backed classes (§7.3) |
| `delegates` | object[] | no | Reverse C++ → script abstract interfaces (§7.3) |
| `functions` | object[] | no | Free module functions (`name`, `cppName`, `params[]`, `returns`, `lockPolicy?`, `async?`, `failable?`) |

### 7.2 Type vocabulary

| Spelling | QuickJS | TypeScript `.d.ts` | WasmJIT / `wasmjit.binding/2` |
|---|---|---|---|
| `bool` | `bool` | `boolean` | `i32` (0/1) |
| `i8`..`i64`, `u8`..`u64` | integer (`BigInt` for 64-bit) | `number` (`bigint` for 64-bit) | `i32` / `i64` |
| `f32`, `f64` | `float` / `double` | `number` | `f32` / `f64` |
| `string` | UTF-8 `std::string` | `string` | `string` (Canonical ABI) / `ptr+len` |
| `bytes` | `ArrayBuffer` / `Uint8Array` | `Uint8Array` | `externref` (`list<u8>`) |
| `vec2`, `ivec2`, `uvec2` | `glm::vec2` / `ivec2` / `uvec2` | 2-tuple or `{ x, y }` object | `externref` |
| `vec3` | `glm::vec3` | 3-tuple or `{ x, y, z }` object | `externref` |
| `vec4`, `quat` | `glm::vec4` / `glm::quat` | 4-tuple or `{ x, y, z, w }` object | `externref` |
| `mat4` | `glm::mat4` | `readonly number[]` | `externref` |
| `optional<T>` | `null` or `T` | nullable `T` (`null`) | `externref` (`option<T>`) |
| `array<T, N>` | fixed-length JS array | `readonly [T, ...]` | `externref` |
| `vector<T>` | JS `Array` | `T[]` | `externref` (`list<T>`) |
| `map<K, V>` | JS `Map` | `Map<K, V>` | `externref` |
| `set<T>` | JS `Set` | `Set<T>` | `externref` |
| `enum:<Name>` | string literal or int | string union / `enum` | `i32` / WIT `enum` |
| `flags:<Name>` | bitmask int | `number` | `i32` / `u32` |
| `value:<Name>` | plain object / typed array | `interface Name` | `externref` |
| `object:<Name>` | wrapped object (`NativeHolder`) | `class Name` | `i64` handle or `externref` |
| `delegate:<Name>` | JS callback object | `interface Name` | `externref` / `Wasm::Delegate` |
| `promise<T>` | QuickJS `Promise<T>` | `Promise<T>` | `externref` / continuation |

### 7.3 Object and delegate contracts

- **`objects[]`:** `name`, `version` (default `1`), `cppType`, optional `base`, `ownership`
  (`"unique"`, `"shared"`, `"borrowed"`), `wasmSelf` (`"handle"`, `"externref"`, `"both"`),
  `finalize` (`"foreground"`, `"none"`), optional `lockPolicy`, `constructors[]` (positional
  `params[]` or `optionsBag` with optional `postInit`), `properties[]` (`cppGet`, optional `cppSet`),
  `methods[]` (`const`, defaults, `async?`, `failable?`, `lockPolicy?`), and `signals[]`
  (`cppMember`, `cppArgs`, `project`, `jsEventName`).
- **`delegates[]`:** `name`, `cppInterface`, `methods[]` (`name`, `params`, `returns`,
  `optional?`, `defaultReturn?`).

### 7.4 Load-time validation rules

| Rule | Failure condition |
|---|---|
| Schema version | `schema` is not `"mh.scripting/1"` |
| Duplicate names | Two top-level types, or two members (`properties`/`methods`/`signals`/`constructors`) in one object share a name |
| Type resolution | Any type reference (`enum:`, `flags:`, `value:`, `object:`, `delegate:`) is undeclared |
| Ownership vs. handle | `ownership: "shared"` with `wasmSelf: "handle"` without an explicit handle-table policy, or `finalize: "background"` |
| Getter/setter parity | A property's `get` or `set` method is missing or disagrees with the declared property `type` |
| Reserved member names | A member is named `dispose`, `release`, `handle`, or `valid` (owned by wrapper lifetime/ABI) |
| Options-bag defaults | An `optionsBag` field's `default` literal does not match its declared `type` |
| Forbidden layout fields | Any `sizeof`, raw C++ byte offset, or memory-image directive appears in an object descriptor (`EN-8`/`EN-9`) |

### 7.5 Deterministic lowering (`mh.scripting/1` → targets)

| Construct | QuickJS C++ output | TypeScript `.d.ts` | WasmJIT host glue | `wasmjit.binding/2` |
|---|---|---|---|---|
| `objects[]` (`unique`/`shared`) | `JSClassDef` + foreground finalizer + `ConnectionBag` + `.dispose()` | `export class Name { dispose(): void; ... }` | `WasmHostBindings` entry metadata | `objects[]` with `self`, `constructors`, `properties`, `methods`, `destructor` |
| `constructors[]` (`optionsBag`) | `QjsOptionsReader` + default fallback | `constructor(options?: NameOptions)` | Factory import metadata | `constructors[]` with `argNames` |
| `properties[]` | `JS_CGETSET_DEF` trampolines calling `cppGet`/`cppSet` | `get prop(): T; set prop(v: T);` | Property count metadata | `properties[]` referencing accessor `methods[]` |
| `signals[]` | `connectSignal` / `connectProjectedSignal` storing `ScopedConnection` | `onEvent?: (...) => void;` | Signal count metadata | `methods[]` (`subscribe_<name>`, `unsubscribe_<name>`) |
| `delegates[]` | `JS::Delegate` adapter subclass of `cppInterface` | `export interface Name { ... }` | `DelegateMethodEntry`, `DelegateEntry`, `delegates()`, `make<Name>Delegate()` returning `Wasm::Delegate` | `imports[]` (H2G callbacks) |
| `lockPolicy` | RAII guard (`AudioLock lock(host.audio)`) inside trampoline | *(transparent)* | Recorded on object entry metadata | *(host-side only)* |
| `async: true` / `promise<T>` | Returns QuickJS `Promise<T>` settled via `UiDispatcher`/event loop | `Promise<T>` | `HostContinuationScheduler` / `MhComponentExecutor` task | Async annotation / `abi` metadata |

### 7.6 Worked descriptor examples

Maintained, test-validated `mh.scripting/1` descriptors live in the repository rather than duplicated
inline here:

- [`Tools/ScriptingGen/examples/sample_widget.json`](../../Tools/ScriptingGen/examples/sample_widget.json) —
  full feature tour covering enums, flags, value structs, options bags, properties, defaults,
  projected signals, delegates, and free functions.
- [`Sandbox/JS/Descriptors/Localization.json`](../../Sandbox/JS/Descriptors/Localization.json) —
  compact read-only module descriptor.
- [`Sandbox/JS/Descriptors/IO.json`](../../Sandbox/JS/Descriptors/IO.json) —
  PhysFS-sandboxed file I/O descriptor (`mh_io` / `IO.File`).
- [`Sandbox/JS/Descriptors/Audio.json`](../../Sandbox/JS/Descriptors/Audio.json) —
  `unique` handle ownership with `lockPolicy: "AudioLock"` (`Sound`, `Module`).

## 8. 3-tier modding model, WASI boundary, and alternative languages

### 8.1 What WASI already covers (do not duplicate)

Treat \ref doc_wasi (`Plugins/Scripting/Wasm/Wasi/`) as the baseline capability layer. Do **not**
invent parallel `mh_*` imports for capabilities WASI 0.1, 0.2, or 0.3 already express:

| Capability | Already covered by | Notes |
|---|---|---|
| Virtual filesystem & preopens | WASI `filesystem` / `fd_*` / `path_*` | Routed exclusively through `PhysFS::System` with traversal rejection and per-preopen `readOnly`. |
| Monotonic & wall clocks, timezone | WASI `clocks` / `clock_*` | Preview 3 adds async `wait-for` / `wait-until` and `timezone`. |
| CSPRNG & insecure PRNG | WASI `random` / `random_get` | Backed by `Euph::Io::RandomDevice` and seeded `Elv::Util::Rng`. |
| CLI args, env vars, exit | WASI `cli/environment`, `cli/exit`, `args_*`, `environ_*`, `proc_exit` | Trapped cleanly at the host boundary. |
| Opt-in terminal / stdio | WASI `cli/stdin,stdout,stderr,terminal-*` | Disabled by default (`nullptr`); opt-in via `WasiTerminalSink`. |
| Networking (DNS, TCP, UDP, HTTP) | WASI `sockets` / `http` / `sock_*` | Deny-by-default; explicit `WasiNetworkPolicy` allow-list with DNS-rebinding IP checks. |
| Endian-aware binary codecs | `Plugins/Scripting/Binary/` (`Binary` module) | Already shipped for QuickJS over `Elv::Io::DataStream`; guest WASM uses its own linear memory. |

Engine-specific concepts WASI cannot express live in the seven shared `mh.scripting/1` descriptors
under `Plugins/Scripting/Descriptors/`: `ElvCore`, `EuphServices`, `SephaWindow`, `HarukaAudio`,
`LottePresentation`, `PhysFsIo`, and `Random`. Raw GPU commands (`Kaldi`), native OS window
handles, real-time audio callback threads, TLS contexts, worker thread pools, `CrashReporter`, and
`DynamicLib` remain strictly native C++.

### 8.2 Industry and historical precedent

- **Quake 3 / id Tech 3 (`QVM` and `trap_*` syscalls):** Split gameplay/client/UI bytecode
  (`qagame`, `cgame`, `ui`) from the native renderer/mixer/OS core using coarse integer handles
  (`trap_R_RegisterModel`, `trap_S_StartSound`, `trap_Trace`) rather than draw calls or pointers.
- **UnrealScript, Lua/LuaJIT (WoW, Factorio, GMod), Luau (Roblox), ZScript / QuakeC, MSFS WASM:**
  All expose coarse handles, value records, events, and declarative assets while keeping hot inner
  loops, GPU encoding, OS handles, and raw pointers strictly native C++.
- **Creation Engine (Skyrim, Fallout 4, Oblivion):** Pairs a safe VM (`Papyrus`) with an opt-in,
  unsandboxed native DLL extender (`SKSE`/`F4SE`/`OBSE`) for modders who knowingly accept crash
  and security risks.

### 8.3 Engine-vs-game seams

Per \ref doc_sdk_roadmap §2.1, MhLib does **not** own genre-specific simulation:

- **Physics & collision:** `Lotte::Scene::ScenePhysics`
  ([`Lib/Lotte/Scene/LteScenePhysics.hpp`](../../Lib/Lotte/Scene/LteScenePhysics.hpp)) is an
  abstract embedder seam. Exposing rigid bodies, raycasts, triggers, or character controllers is
  the game developer's job using MhLib's shared binding toolchain.
- **World formats, ECS, AI, navmeshes, save schemas, gameplay netcode:** Owned by the game or
  optional plugins (`Plugins/`). A game may also run deterministic physics/gameplay inside Tier 2
  WASM (mirroring Quake 3's `qagame`) and cross into C++ only for coarse traces and transform sync.

### 8.4 Canonical 3-tier scripting and modding architecture

| Tier | Runtime | Typical workload | Trust & sandbox | Performance & portability |
|---|---|---|---|---|
| **Tier 1 — High-level scripting** | **QuickJS** (TypeScript / ES modules) | Menus, HUD glue, quests, dialogue, tools, hot-reloadable UI | Sandboxed, GC-managed, PhysFS-only I/O, no raw OS/GPU access | Fast iteration; portable everywhere |
| **Tier 2 — Sandboxed bytecode** | **WasmJIT** + WASI 0.1/0.2/0.3 | QVM-style `game`/`cgame`/`ui` ticks, AI, physics hooks, data models, community mods (**AssemblyScript** recommended; also C, C++, Rust, Zig, Go, TinyGo, MoonBit, Kotlin/Wasm, C#, Java, Dart — see \ref languages_index) | Linear-memory isolation, PhysFS-only VFS, deny-by-default network whitelist, opt-in terminal sink | Near-native JIT speed; single cross-platform binary |
| **Tier 3 — Trusted native extensions** | Game-owned **`.so` / `.dll` loader** (`Elv::Util::DynamicLib` + versioned C ABI) | SKSE/F4SE/OBSE-style deep engine hooks, native C/C++ libraries | **Unsandboxed** — full process access; accepts crash, ABI-break, and arbitrary-code risks | Full native speed; platform/ABI-specific |

**Security rule for Tier 3:** MhLib never mandates a native mod loader. Any game offering one must
version its C ABI struct (size + magic + API version), make Tier 3 opt-in and disabled by default,
label third-party native plugins as unsandboxed, and never load untrusted remote/server-pushed mods
into Tier 3.

### 8.5 Alternative Tier-1 languages and WasmJIT's `HostBridge`

**`QuickJS + WasmJIT` (`MhLib::Scripting`) is the canonically recommended and officially supported
stack.** It is also 100% opt-in: no core library links a script VM, and WasmJIT's `WASM::HostBridge`
and `WASM::HostContinuationScheduler` are language-agnostic (see \ref prop_js_integration §6.4, §6.8):

| Seam callback | QuickJS | Lua / LuaJIT | CPython | Ruby / MuJS |
|---|---|---|---|---|
| `references.retain` | `JS_DupValue` | `luaL_ref` | `Py_INCREF` | VM handle ref / root |
| `references.release` | `JS_FreeValue` | `luaL_unref` | `Py_DECREF` | VM handle unref |
| `references.equals` | `SameValue` | `rawequal` | pointer / `is` | object identity |
| Thunk dispatch | `JS_Call` | `lua_pcall` | `PyObject_Vectorcall` | VM protected call |
| `HostContinuationScheduler` | `Promise` microtask queue | coroutine resume loop | `asyncio` / task queue | Fiber / event loop |

The optional plugins `MhScriptingLua` (`Plugins/Scripting/Lua/`), `MhScriptingRuby`
(`Plugins/Scripting/Ruby/`), and `MhScriptingPython` (`Plugins/Scripting/Python/`) build on
`MhLib::ScriptingWasm` directly and reuse the same `mh.scripting/1` descriptors via
`Tools/ScriptingGen`. (Caveat: CPython is not an adversarial sandbox; prefer QuickJS, WasmJIT, or
sandboxed Lua for untrusted downloadable mods.)

## 9. Remaining TODOs

Phases 0–6 are implemented. Open follow-ups:

- [x] Expand `Tools/ScriptingGen`'s `emitWasmJitHostGlue()` from object metadata and
      `Wasm::Delegate` factory emission into live callable `WASM::nativeImport` thunk bodies.
- [ ] Optional `libclang` or SWIG/Glue cross-check mode validating `mh.scripting/1` signatures
      against real C++ headers.
- [x] Migrate the remaining hand-written `Sandbox/JS/Wrappers/{GUI,System,Util}/*` direct-QuickJS
      wrappers onto `mh.scripting/1` descriptors (`GUI.json`, `System.json`, `Random.json`) and
      shared host facades (`PhysFsIoHost.hpp`, `RandomHost.hpp`, `HarukaAudioHost.hpp`).
- [ ] Optional standalone plugin test binary (currently tests live in `UnitTests` under
      `[scripting][*]`).
- [x] Shared engine host facades and descriptors (`ElvCore`, `EuphServices`, `SephaWindow`,
      `HarukaAudio`, `LottePresentation`, `PhysFsIo`, `Random`) plus header-only Delegation and
      Composition adapters across WasmJIT, Lua, Ruby, and Python.

## 10. References

- [`Tools/ScriptingGen/README.md`](../../Tools/ScriptingGen/README.md) — `mh.scripting/1` generator (`\ref mod_scriptinggen`).
- [`docs/SCRIPTING.md`](../../docs/SCRIPTING.md), [`docs/WASI.md`](../../docs/WASI.md) (`\ref doc_wasi`), [`docs/tutorials/SCRIPTING_AND_MODS.md`](../../docs/tutorials/SCRIPTING_AND_MODS.md) (`\ref doc_tutorial_scripting`), [`docs/gui/DELEGATION.md`](../../docs/gui/DELEGATION.md), [`docs/PLUGINS.md`](../../docs/PLUGINS.md), [`docs/SDK_ROADMAP.md`](../../docs/SDK_ROADMAP.md).
- QuickJS & Binary headers: [`JsCore.hpp`](QuickJS/JsCore.hpp), [`JsBindingCommon.hpp`](QuickJS/JsBindingCommon.hpp), [`JsBindingRuntime.hpp`](QuickJS/JsBindingRuntime.hpp), [`JsDelegate.hpp`](QuickJS/JsDelegate.hpp), [`JsException.hpp`](QuickJS/JsException.hpp), [`BinaryIo.hpp`](Binary/BinaryIo.hpp), [`SandboxIoGuard.hpp`](Binary/SandboxIoGuard.hpp).
- Wasm headers: [`WasmDelegate.hpp`](Wasm/WasmDelegate.hpp), [`WasmItemModel.hpp`](Wasm/WasmItemModel.hpp), [`WasmPhysFsIo.hpp`](Wasm/WasmPhysFsIo.hpp), and Seams 1–8 (`Wasm/Wasm*.hpp`).
- WasmJIT docs: [`EMBEDDING_SURFACE.md`](../../WasmJIT/docs/EMBEDDING_SURFACE.md), [`THREADSAFETY.md`](../../WasmJIT/docs/THREADSAFETY.md), [`DIAGNOSTICS.md`](../../WasmJIT/docs/DIAGNOSTICS.md), [`BindingModel.hpp`](../../WasmJIT/Tools/Bindings/BindingModel.hpp), [`LANGUAGE_FEASIBILITY.md`](../../WasmJIT/docs/LANGUAGE_FEASIBILITY.md) (\ref doc_language_feasibility), [`languages/index.md`](../../WasmJIT/docs/languages/index.md) (\ref languages_index, \ref lf2_clusters, \ref lf4_arms, \ref lf2_abi), [`COMPONENT_MODEL.md`](../../WasmJIT/docs/proposals/COMPONENT_MODEL.md) (\ref prop_component_model), [`SYNTHETIC_OBJECTS.md`](../../WasmJIT/docs/proposals/SYNTHETIC_OBJECTS.md) (\ref prop_synthetic_objects), and sibling proposals (`JS_INTEGRATION`, `THREADS`, `STACK_SWITCHING`, `CONFIGURATION`, `MEMORY_PROVIDER`, `INSTRUMENT_TRACING`).
