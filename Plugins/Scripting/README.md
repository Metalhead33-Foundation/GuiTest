\page mod_scripting Scripting

# Scripting

*Canonical `WasmJIT + QuickJS` scripting middleware plugin and design ruminations for automated binding generation*

**Status: Implemented (Phases 0–6 complete).** This plugin builds the shared library
(`libMhScripting`). When QuickJS is detected by `QuickJs.pri` (preferring system `quickjs-ng`
shared `libqjs.so`, falling back to `QUICKJS_PREFIX`), it compiles the direct-QuickJS embedding
core (`JsCore`, `JsException`, `JsDelegate`) and binding runtime (`JsBindingCommon.hpp`,
`JsBindingRuntime.{hpp,cpp}`) under `Plugins/Scripting/QuickJS/` (`MH_SCRIPTING_HAS_QUICKJS`).
The transitional `JsCompat`/`JsUtil` bridges were retired in Phase 4 Slice 3.
Phase 5 adds endian-aware scalar/batch/schema binary I/O (`Plugins/Scripting/Binary/`) and all
eight WasmJIT embedder seams (`Plugins/Scripting/Wasm/`, linked against `WasmJIT/WasmBase` via
`WasmJit.pri`, `MH_SCRIPTING_HAS_WASMJIT`) alongside PhysFS-only Wasm file imports (`mh_io`).
Without QuickJS, it still builds cleanly with the non-QuickJS WasmJIT seams and binary core
exporting `scriptingPluginVersion()` (`"0.1.0-no-quickjs"`). The offline `mh.scripting/1`
generator lives in `Tools/ScriptingGen` (`\ref mod_scriptinggen`). `Sandbox/` and `UnitTests`
(`[scripting][quickjs]`, `[scripting][quickjs][phase2]`, `[scripting][generator][phase3]`,
`[scripting][generator][phase4]`, `[scripting][io][phase4]`, `[scripting][binary][phase5]`,
`[scripting][wasm][phase5]`, `[scripting][conformance][phase6]`) consume both.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `MhScripting` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_SCRIPTING_EXPORT` while building, `MH_SCRIPTING_API` for consumers |
| Consumer hook | `include(Plugins/Scripting/Scripting.pri)` adds `Plugins/` to the include path, links `-lMhScripting`, pulls `Elvavena.pri`, and includes `QuickJs.pri` and `WasmJit.pri` |
| QuickJS detection | `QuickJs.pri`: prefers `pkg-config quickjs-ng` (shared `libqjs.so`, defines `MH_SCRIPTING_HAS_QUICKJS` + `MH_SCRIPTING_QUICKJS_NG`); falls back to `QUICKJS_PREFIX` (`/usr/local`) |
| Current link dependencies | `Elvavena`, `Euphemy`, `WasmJIT/WasmBase` (`-lWasmBase`), plus optional `quickjs-ng` (`-lqjs`) or `QUICKJS_PREFIX` (`-lquickjs`) |
| Planned middleware dependencies | Optional binding adapters for `Haruka`, `Sepha` and `Lotte` |
| Current files | `ScriptingLib.hpp`, `ScriptingStub.cpp`, `Scripting.pro`, `Scripting.pri`, `QuickJs.pri`, `WasmJit.pri`, `Binary/{SandboxIoGuard.hpp,BinaryIo.{hpp,cpp},BinaryQuickJs.{hpp,cpp}}`, `QuickJS/{JsBindingCommon.hpp,JsBindingRuntime.{hpp,cpp},JsCore.{hpp,cpp},JsException.{hpp,cpp},JsDelegate.hpp}`, `Wasm/{WasmQuickJsBridge.{hpp,cpp},WasmContinuationBridge.{hpp,cpp},WasmJsBuiltins.{hpp,cpp},WasmAgentScheduler.{hpp,cpp},WasmComponentExecutorImpl.{hpp,cpp},WasmDelegate.{hpp,cpp},WasmDiagnosticsBridge.{hpp,cpp},WasmHostObjectRegistry.{hpp,cpp},WasmItemModel.hpp,WasmRuntimeHostConfig.{hpp,cpp},WasmPhysFsIo.{hpp,cpp}}`, `README.md` |
| `Project.pro` subdir | `Scripting`, `.subdir = Plugins/Scripting`, `depends = Elvavena Euphemy WasmJIT` |

## Implemented

| File | Surface | Notes |
|---|---|---|
| `ScriptingLib.hpp`, `ScriptingStub.cpp` | `scriptingPluginVersion()`, `scriptingHasQuickJs()` | Reports `"0.1.0-quickjs"` or `"0.1.0-no-quickjs"` |
| `QuickJs.pri` | Optional QuickJS build config | Prefers shared `quickjs-ng` over non-PIC static `libquickjs.a`; exports `MH_SCRIPTING_HAS_QUICKJS` |
| `QuickJS/JsCore.{hpp,cpp}` | `JS::Core`, `ModuleFormat` | Direct-QuickJS ES-module & CommonJS loader, `import.meta.url`, `insertRawModule()`, `insertModule()`, `insertFunctionModule()`, `releaseNativeObjects()` |
| `QuickJS/JsBindingCommon.hpp` | `EnumDescriptor`/`EnumTraits`, `FlagsDescriptor`/`FlagsTraits`, `NoLockPolicy`/`LockPolicyLike`, `AnyScopedConnection`, `ConnectionBag` | Pure C++ header with zero QuickJS dependency |
| `QuickJS/JsBindingRuntime.{hpp,cpp}` | `QjsValueCodec`, `QjsOptionsReader`, `NativeHolder` (`Unique`/`Shared`/`Borrowed`), `QjsCallbackRoot`, `qjsCall*` trampolines, `translateCurrentException` | Direct-QuickJS C API target for generated and hand-written wrappers; hooked into `Core::releaseNativeObjects()` |
| `QuickJS/JsDelegate.hpp` | `JS::Delegate` | Direct-QuickJS rooted script-side delegate bridge for C++ abstract classes |
| `QuickJS/JsException.{hpp,cpp}` | `JS::Exception` | Direct-QuickJS C++ exception carrier for pending runtime errors (Bellard & `quickjs-ng` compatible) |
| `WasmJit.pri` | WasmJIT build config | Links `WasmJIT/WasmBase` (`-lWasmBase`, rpath on Unix) and `Euphemy.pri`; exports `MH_SCRIPTING_HAS_WASMJIT` |
| `Binary/SandboxIoGuard.hpp` | `validateSandboxPath()`, `requirePhysFs()` | Shared PhysFS-only path-traversal rejection and sandbox guard for JS and Wasm |
| `Binary/BinaryIo.{hpp,cpp}` | `BinaryStream`, `SchemaType`, `serializeValue()`, `deserializeValue()` | Endian-aware (`Little`/`Big`) scalar, string, batch, and schema-driven binary I/O over `Elv::Io::DataStream` |
| `Binary/BinaryQuickJs.{hpp,cpp}` | `registerBinaryQuickJsModule()` | Exposes `Binary.Endian`, `Binary.Buffer`, and `Binary.Schema` to QuickJS |
| `Wasm/WasmQuickJsBridge.{hpp,cpp}` | `QuickJsHostBridge` | Seam 1: `WASM::HostBridge` handle arena, `JS_DupValue`/`JS_FreeValue`, `SameValue`, instance lifecycle |
| `Wasm/WasmContinuationBridge.{hpp,cpp}` | `ContinuationPromiseBridge` | Seam 2: `HostContinuationScheduler::Hooks` ↔ QuickJS `Promise`s, wide `ContinuationValue` marshalling, `pump()` |
| `Wasm/WasmJsBuiltins.{hpp,cpp}` | `JsWasmBuiltins` | Seam 3: `JS-BigInt`, `wasm:js-string`, `wasm:text-encoder`/`decoder`, `wasm:js-prototypes.configureAll`, JS Types reflection |
| `Wasm/WasmAgentScheduler.{hpp,cpp}` | `ThreadPoolAgentScheduler` | Seam 4: `WASM::HostAgentScheduler` over `Elv::Util::ThreadPool`, per-worker `AgentScope`, quiescent `safepoint()`, poisoning |
| `Wasm/WasmComponentExecutorImpl.{hpp,cpp}` | `MhComponentExecutor` | Seam 5: Multi-agent `WASM::ComponentExecutor` over `Elv::Util::ThreadPool`, `waitForWork`/`wake`, continuation-aware `suspendCurrent` |
| `Wasm/WasmDelegate.{hpp,cpp}` | `Delegate`, `ComponentDelegate`, `DelegateOptions`, `DelegateSlice` | Backend-neutral WasmJIT delegation bridge paralleling `QuickJS/JsDelegate.hpp` (prefix, `selfHandle`, linear-memory UTF-8 staging, globals, trap-safe `release()`) |
| `Wasm/WasmItemModel.hpp` | `WasmModelOps`, `WasmListModel`, `WasmTableModel`, `WasmItemModel` | Header-only `Lotte::Gui::AbstractItemModel` adapters backed by `Wasm::Delegate` (keeps `libMhScripting` free of `Lotte`) |
| `Wasm/WasmHostObjectRegistry.{hpp,cpp}` | `HostObjectRegistry` | Seam 6: `HostType`/`HostObject`/`HostHandleTable`, generation-tagged `NativeHandleTable`, `resourceDrops`, queued `Elv::Util::Signal` dispatch |
| `Wasm/WasmDiagnosticsBridge.{hpp,cpp}` | `LogBusDiagnosticBridge` | Seam 7: `noexcept` `DiagnosticSink` → `LogBus`, `SubsystemCommands`, `CrashReporter`, guest log imports |
| `Wasm/WasmRuntimeHostConfig.{hpp,cpp}` | `RuntimeHostConfig` | Seam 8: `[WasmJit]` `Configuration`, `MemoryAllocationPolicy::Reserved`, `TraceCallback` → `Profiler`, `FileWatcher` hot-reload |
| `Wasm/WasmPhysFsIo.{hpp,cpp}` | `WasmIoContext`, `registerPhysFsIoImports()` | PhysFS-only `mh_io` guest file and LE/BE scalar/batch binary imports with bounds checks |

## 1. Architectural mandate: why a plugin, why `WasmJIT + QuickJS`

Per [`docs/SDK_ROADMAP.md`](../../docs/SDK_ROADMAP.md) §2.1, scripting is a **game /
application concern**, never a dependency of the core libraries (`Elvavena`, `Euphemy`,
`Sepha`, `Kaldi`, `Lotte`, `Haruka`). Keeping it in `Plugins/Scripting/` gives applications
one canonical, opt-in middleware stack without forcing a script VM onto C++-only consumers:

- **QuickJS** executes TypeScript-compiled native ES modules for UI composition, menus,
  hot-reloaded tooling and high-level glue (the path already proved in `Sandbox/`).
- **WasmJIT** (`\ref mod_wasmjit`) acts as the spiritual successor to Quake 3's QVM for
  sandboxed, near-native compiled gameplay, physics hooks and mod logic written in C, C++,
  Rust, Zig or AssemblyScript.

### Planned extraction from `Sandbox/JS/`

| Currently in `Sandbox/` | Planned destination | Rationale |
|---|---|---|
| `Sandbox/JS/JsCore.{hpp,cpp}` | `Plugins/Scripting/QuickJS/` | Reusable ES-module/CommonJS QuickJS loader, `import.meta.url`, module registry and `releaseNativeObjects()` teardown |
| `Sandbox/JS/JsCompat.{hpp,cpp}` | `Plugins/Scripting/QuickJS/Compat/` (deprecated) | SpiderMonkey-shaped shim retained only while migrating legacy `Sandbox/JS/Wrappers/`, then retired (§6) |
| `Sandbox/JS/JsUtil.{hpp,cpp}` | `Plugins/Scripting/QuickJS/` | Typed `ReturnValueWrapper<T>`, `getNativeArguments`, `setReturnValue`, `jsFunctionWrapper`, `invokeMemberMethod`, `ClassCreator`, `connectSignalToJS` |
| `Sandbox/JS/JsDelegate.hpp` | `Plugins/Scripting/QuickJS/` | Rooted JS implementation object bridging C++ abstract interfaces |
| `Sandbox/JS/JsException.{hpp,cpp}` | `Plugins/Scripting/QuickJS/` | Native C++ exception carrier for QuickJS pending exceptions |
| `Sandbox/JS/Wrappers/{Audio,GUI,Io,Localization,System,Util}/*` | **Generated** into `Plugins/Scripting/Bindings/` | Replace hand-written boilerplate with generator output driven by typed descriptors |
| `Sandbox/scripts/types/*.d.ts` | **Generated** by the same emitter pipeline | Eliminate drift between C++ APIs and TypeScript declarations |
| `Sandbox/ScriptHost.*`, `Sandbox/scripts/*`, `Sandbox/headless/*` | Stays in `Sandbox/` | Application-specific scene wiring, demo screens and headless regression scripts |

## 2. Why hand-written wrappers do not scale (not even with AI aid)

`Sandbox/JS/Wrappers/` already demonstrates the maintenance wall on a tiny subset of the
engine:

- Over **300 KB** of manual wrapper C++ lives under `Sandbox/JS/Wrappers/` (260 KB in `GUI/`
  alone, 40 KB in `Audio/`, plus `Io/`, `Localization/`, `System/` and `Util/`).
- Every wrapper file re-implements the same ad-hoc helpers: `numberProperty()`,
  `boolProperty()`, `stringProperty()`, `*FromThis()`, manual `JS_SetReservedSlot`,
  manual `JSClassOps` zeroing and `JS_NewObjectWithGivenProto` plumbing.
- `Sandbox/scripts/types/*.d.ts` must be updated manually in lockstep with every C++ edit;
  nothing verifies that the TypeScript types match the registered C++ signatures.
- Adding a second runtime (**WasmJIT** + WIT / AssemblyScript / Rust / C++ guest SDKs)
  multiplies the surface area:

  `5 core libraries × (QuickJS C++ + TypeScript .d.ts + WasmJIT host thunks + guest ABI targets)`

Even with AI assistance, hand-writing and auditing that matrix guarantees signature drift,
subtle GC/finalizer races, inconsistent null/error behavior and duplicated boilerplate.
Automation is therefore a prerequisite before moving wrappers into `Plugins/Scripting/`.

## 3. Analysis of in-repo precedents

This repository already contains **three** substantial explorations of the problem. None of
them is complete on its own, and together they nearly specify the right architecture.

### 3.1 Precedent A — `WasmJIT/Tools/Bindings/` (`wasmjit-bindings`)

`WasmJIT/Tools/Bindings/` is a shipped, working, descriptor-driven binding generator built
on a typed model (`BindingModel.{hpp,cpp}`), never on ad-hoc JSON manipulation inside
emitters:

- **Typed IR:** `Direction` (`g2h`, `h2g`, `g2g`, `all`), `EntryKind`, `ValueKind`,
  `HeapKind`, `ValueType`, `FunctionType`, `Entry`, `Schema`.
- **Object descriptors (`wasmjit.binding/2`):** `ObjectDescriptor` carries `name`,
  `version`, `parent`, `interfaces`, `self` (`handle` or `externref`), optional
  `destructor`, `fields`, `properties` (`get`/`set` backed by methods — zero storage
  bytes!), `methods` (with index-aligned `argNames`), and `constructors`.
- **Modular emitters:** `EmitObjects.cpp`, `EmitCpp.cpp`, `EmitWeb.cpp`, `EmitRust.cpp`,
  `EmitManaged.cpp`, `EmitDynamic.cpp`, `EmitShared.{hpp,cpp}` already emit C headers
  (with move-only C++ RAII wrappers), Rust, TypeScript, AssemblyScript, WIT, WITX, Zig,
  Kotlin, Go, Python and more.
- **Optional front-ends:** `frontend/wit/` (`--wit`, `--wit-json`, `--witx`) and
  `frontend/cpp/` (`--candidates` via SWIG XML, `--glue-candidates` via Glue 1.5
  `DeclarationPrinter`, `--frontend-schema` for `VMContext*`-prefixed functions).

**What to reuse directly:** its typed IR philosophy, `ObjectDescriptor` validation rules
(duplicate member checks, getter/setter signature agreement, `argNames` alignment,
`self: handle|externref` duality, `destructor` ownership rule), and its modular emitter
architecture — especially for the WasmJIT host/guest half and WIT/TypeScript output.

**What `wasmjit-bindings` lacks for MhLib C++ wrapping:**

- It has no concept of `Elv::Util::Signal<Args...>` subscriptions or argument projectors.
- It has no concept of options-bag constructors (`new GUI.CheckBox({ text, checked, x, y })`).
- It has no concept of C++ abstract delegate interfaces implemented by a script object.
- It has no concept of `std::shared_ptr<T>` vs. `std::unique_ptr<T>` vs. borrowed receiver
  ownership, lock guards (e.g., `AudioLock`), or QuickJS foreground-finalization flags.
- It models Wasm storage/Canonical ABI types (`i32`, `i64`, `f32`, `f64`, `ref`), not rich
  C++ container/vocabulary types (`std::optional`, `std::vector`, `std::map`, `glm::vec*`,
  enums, bitflags).

### 3.2 Precedent B — `WasmJIT/docs/EMBEDDING_SURFACE.md` (§11–§16)

`EMBEDDING_SURFACE.md` settles several hard architectural boundaries that directly govern
this plugin:

- **Four-owner separation (§15):**
  - **ENG** (`WasmBase/`, `Lib/`): canonical ABI, `TypeId`, `HostBridge`, `GcHeap` — must
    never gain a runtime C++ reflection registry (`EN-7`).
  - **EMB** (`Plugins/Scripting/`, host game): host object table, lifetime policy, finalizers,
    event loop, `NativeTable`/`HostHandleTable`.
  - **TOOL** (build-time generator): consumes schemas/descriptors and emits C++, JS `.d.ts`
    and guest SDK artifacts; never linked into engine libraries.
  - **LANG**: C++ templates, virtual bases, RTTI and STL layouts cannot cross a Wasm or JS
    boundary verbatim (`LG-1`–`LG-8`).
- **Front-end trade-offs (§11.3, §11.10, §14.5):**

| Front-end | Strength | Fatal weakness as sole truth | Role in MhLib |
|---|---|---|---|
| **SWIG** (`--candidates`, XML) | Parses ordinary C/C++ headers out of tree | Weak on C++20 concepts/templates; blind to `Elv::Util::Signal`, ownership, QuickJS GC/finalizers and Wasm Canonical ABI | Optional candidate discovery & cross-check only |
| **Glue 1.5** (`--glue-candidates`) | Runtime C++ `MapValue` + `DeclarationPrinter` | Requires writing registration C++ manually anyway — not a header parser | Optional registration cross-check only |
| **libclang / Clang AST** | Faithful C++20 AST (concepts, defaults, overloads, doc comments) | Large build dependency; still cannot infer ownership, thread locks or signal projectors without annotations | Best optional future C++ extractor for opt-in annotated headers |
| **Authored / validated JSON descriptors** | Explicit, deterministic, zero-magic; captures ownership, signals, locks, options bags and both runtimes | Small up-front descriptor authoring per bound class (much cheaper than writing wrappers) | **Recommended canonical source of truth** (extending `wasmjit.binding/2`) |

- **Never register `sizeof(T)` or copy C++ object images (§12.7.1, §14.4):** host objects
  stay on the host behind generation-tagged `i64` handles (`WASM::HostHandleTable` for non-GC
  Wasm guests) or opaque `externref` / QuickJS reserved slots (for GC runtimes).
- **Compile-time trampolines (§14.2–§14.3):** `GuestFunction<Ret(Args...)>` (host → guest)
  and `HostClass<T, Tag, CtorArgs...>` + `WASM::nativeImport<&Fn>()` (guest → host) mirror
  QuickJS's `jsMemberFunctionWrapper` pattern without runtime reflection.

### 3.3 Precedent C — `Sandbox/JS/JsUtil.hpp` & `JsDelegate.hpp`

`Sandbox/JS/JsUtil.hpp` already solves the hard generic marshalling mechanics for QuickJS:

- **Bidirectional type marshalling:** `ReturnValueWrapper<T>` handles `bool`, `nullptr_t`,
  `monostate`, `nullopt_t`, integrals, floats, `std::basic_string`, `std::basic_string_view`
  (returning an owning `basic_string` from JS so strings never dangle after GC),
  `std::optional<T>`, `std::array<T, N>`, `Elv::Util::IntegralIterable`/`IntegralIterator`,
  and concept-constrained `VectorLike`, `SequentialContainer`, `SetLike` and `MapLike`!
- **Argument/return packs:** `getNativeArguments<Args...>`, `setReturnValue`, `setJSValues`.
- **Call trampolines:** `jsFunctionWrapper` and `detail::invokeMemberMethod` /
  `jsMemberFunctionWrapper` (both mutable and `const` member pointers).
- **Lifecycle & cycle safety:**
  - `ClassCreator` + `clearAllClassPrototypes()` (prevents unrooting after `JS_ShutDown()`).
  - Typed reserved-slot pointers (`setNativePointer`/`getNativePointer`/`finalizeNative`) with
    mandatory **foreground finalization** (never `JSCLASS_BACKGROUND_FINALIZE` for types
    touching mixers, I/O or GUI scenes).
  - `JS::Core::releaseNativeObjects()` tears down native handles before dropping JS roots to
    break C++-signal ↔ JS-object cycles.
- **Signals & delegates:** `connectSignalToJS`, `connectProjectedSignalToJS` (dropping
  redundant `sender*` arguments like `toggled(this, checked)` → `onChange(checked)`), and
  `JS::Delegate` (`JsDelegate.hpp`) for rooting a JS object that implements a C++ abstract
  class.

#### Gaps exposed by real wrappers (`JsGuiCheckBox.cpp`, `JsSound.cpp`)

Reading the actual wrappers reveals *why* they bypassed `jsMemberFunctionWrapper` and wrote
hundreds of lines of raw `executeJSNative` lambdas:

1. **No `std::shared_ptr<T>` receiver unwrapping:** `invokeMemberMethod` assumes slot 0 holds
   `T*`, whereas GUI widgets store `new std::shared_ptr<Widget>(...)` in slot 0 (plus a raw
   `Widget*` base pointer in slot 1).
2. **No property getter/setter trampolines:** `JSPropertySpec` getters/setters have no helper
   equivalent to `jsMemberFunctionWrapper`.
3. **No options-bag constructor binding:** constructors like `new GUI.CheckBox({ text, checked, x, y, width, height, enabled, hidden, attach })` repeat `numberProperty` / `boolProperty` / `stringProperty` in every `.cpp`.
4. **No default-argument or overload dispatch helpers.**
5. **No enum / bitflag `ReturnValueWrapper` specialization** (string ↔ enum and integer ↔
   bitmask tables).
6. **No concurrency-guard hook:** audio wrappers need `AudioLock lock(gHost->audio)` around
   mutating mixer calls (`JsSound.cpp`).
7. **No GLM math specializations** (`glm::vec2/3/4`, `glm::quat`, `glm::mat4`).
8. **No unified error translation** between C++ exceptions, QuickJS pending exceptions and
   `WASM::Trap`.

Closing these eight small gaps in `JsUtil.hpp` (and mirroring them directly against the
QuickJS C API in `JsBindingRuntime.hpp`, Phase 2 complete) shrinks the **generated** QuickJS
C++ output dramatically — the generator emits compact declarative tables and typed trampoline
instantiations instead of pages of brittle `CallArgs` code.

## 4. Proposed architecture: unified binding IR → dual-runtime emitters

```text
  [Authored Descriptor JSON]   (canonical truth; extends wasmjit.binding/2)
  [Optional libclang extractor] ─┐
  [SWIG / Glue candidate check] ─┘
                 │
                 ▼
     Typed Binding IR (Tool)
     - modules / namespaces
     - classes, inheritance, ownership (unique | shared | borrowed | value)
     - constructors + options bags
     - methods (const/mut, defaults, overloads, lock policy)
     - properties (get/set, computed vs. stored)
     - signals (+ argument projectors)
     - delegate interfaces (JS::Delegate / Wasm callback imports)
     - enums, flags, GLM/container value types
                 │
     ┌───────────┼───────────────┬────────────────────┐
     ▼           ▼               ▼                    ▼
 QuickJS C++   WasmJIT Host   Guest / TS SDK     Conformance
  wrappers      glue tables    (reuses wasmjit-   test stubs
 (JsUtil +     (HostClass +    bindings: .d.ts,   (round-trip,
  reserved      HostHandle-    WIT, C/C++, Rust,   stale handle,
  slots)        Table)         AssemblyScript)     trap/lifetime)
```

Key principle: **extend or layer cleanly atop `WasmJIT/Tools/Bindings/`** instead of building
a second disconnected JSON schema and emitter framework. The lower-level `wasmjit.binding/2`
objects/functions already cover the Wasm ABI; an MhLib-facing descriptor layer adds the
high-level C++ concepts (ownership, options bags, signals, delegates, enums, lock policies)
and lowers cleanly into both QuickJS bindings and `wasmjit.binding/2` + `HostClass` glue.

## 5. Full WasmJIT embedder-seam implementations (`Plugins/Scripting/Wasm/`)

`Plugins/Scripting/` commits to implementing **every embedder-owned WasmJIT hook** inside
`Plugins/Scripting/Wasm/` without modifying `WasmBase/` or any JIT backend (`LibJit/`,
`Sljit/`, `Asmjit/`). This strictly honors the `ENG` vs. `EMB` ownership boundary of
[`EMBEDDING_SURFACE.md`](../../WasmJIT/docs/EMBEDDING_SURFACE.md) §15 while giving MhLib
applications a batteries-included QuickJS + WasmJIT host.

| WasmJIT seam / header | Spec reference | Planned `Mh::Scripting` implementation | MhLib integration |
|---|---|---|---|
| `WASM::HostBridge` (`WasmHostBridge.hpp`) | [`JS_INTEGRATION.md`](../../WasmJIT/docs/proposals/JS_INTEGRATION.md) §4.3, §6.8 | `QuickJsHostBridge` | QuickJS handle arena, `JS_DupValue`/`JS_FreeValue`, `SameValue`, per-instance lifecycle |
| `WASM::HostContinuationScheduler::Hooks` + `WASM::HostContinuation` (`WasmContinuation.hpp`) | [`STACK_SWITCHING.md`](../../WasmJIT/docs/proposals/STACK_SWITCHING.md) §4.1; [`JS_INTEGRATION.md`](../../WasmJIT/docs/proposals/JS_INTEGRATION.md) §2.3.1, §4.2.2 | `ContinuationPromiseBridge` | QuickJS `Promise`s, `Elv::Io::PollingEventLoop`, `Lotte::Gui::UiDispatcher` |
| JS-embedding builtins & prototypes | [`JS_INTEGRATION.md`](../../WasmJIT/docs/proposals/JS_INTEGRATION.md) §2.1–§2.4, §4.2.3, §6.6 | `JsWasmBuiltins` | `JS-BigInt`, `wasm:js-string`, `wasm:text-encoder`/`decoder`, `wasm:js-prototypes.configureAll`, JS Types reflection |
| `WASM::HostAgentScheduler` + `WASM::Agent` / `AgentScope` + `ConcurrencyModel::Agents` (`WasmConcurrency.hpp`, `WasmAgent.hpp`) | [`THREADS.md`](../../WasmJIT/docs/proposals/THREADS.md) §4.3, §4.6; [`THREADSAFETY.md`](../../WasmJIT/docs/THREADSAFETY.md) §9–§10 | `ThreadPoolAgentScheduler` | `Elv::Util::ThreadPool`, per-worker `AgentScope`, quiescent `safepoint()` barrier |
| `WASM::ComponentExecutor` (`WasmComponentExecutor.hpp`) | [`THREADS.md`](../../WasmJIT/docs/proposals/THREADS.md) §5.1; [`COMPONENT_MODEL.md`](../../WasmJIT/docs/proposals/COMPONENT_MODEL.md) §4.3 | `MhComponentExecutor` | Multi-agent async streams/futures/tasks over `Elv::Util::ThreadPool` + native-stack continuation parking |
| `WASM::HostType` / `HostObject` / `HostHandleTable` + `ComponentInstanceValue::resourceDrops` (`WasmHostType.hpp`, `WasmHostObject.hpp`) | [`SYNTHETIC_OBJECTS.md`](../../WasmJIT/docs/proposals/SYNTHETIC_OBJECTS.md) §4, Appendix A.14; [`EMBEDDING_SURFACE.md`](../../WasmJIT/docs/EMBEDDING_SURFACE.md) §12–§16 | `HostObjectRegistry` | Synthetic GC objects, `NativeTable` `i64` handles, `externref` JS objects, Component resources, `Elv::Util::Signal` dispatch |
| `WASM::DiagnosticSink` + guest log imports (`WasmDiagnostics.hpp`) | [`DIAGNOSTICS.md`](../../WasmJIT/docs/DIAGNOSTICS.md) §4–§5 | `LogBusDiagnosticBridge` | `Elv::Util::LogBus`, `Elv::Util::Console`, `Elv::Util::CrashReporter`, `env.{info,warn,error,panic,log*}` |
| `WASM::TraceCallback`, `[WasmJit]` config & memory policy (`WasmTracing.hpp`, `WasmRuntime.hpp`, `WasmMemory.hpp`) | [`CONFIGURATION.md`](../../WasmJIT/docs/proposals/CONFIGURATION.md); [`MEMORY_PROVIDER.md`](../../WasmJIT/docs/proposals/MEMORY_PROVIDER.md); [`INSTRUMENT_TRACING.md`](../../WasmJIT/docs/proposals/INSTRUMENT_TRACING.md) | `RuntimeHostConfig` | `Elv::Util::Profiler`, `Euph::Conf::Configuration`, `MemoryAllocationPolicy::Reserved`, `Euph::Platform::FileWatcher` |

### Seam contracts and invariants

1. **`QuickJsHostBridge` (`WASM::HostBridge`):**
   - `ReferenceHooks::isHostReference`: checks membership in the instance's QuickJS handle arena
     so QuickJS `JSValue`/`JSObject*` handles are cleanly distinguished from Wasm GC heap
     pointers, `StringStore` objects and registered `Callable`s.
   - `ReferenceHooks::retain` / `release`: installed as a balanced pair backed by
     `JS_DupValue` / `JS_FreeValue`, sharing **one single ownership count** between QuickJS
     and WasmJIT. Both callbacks are `noexcept`, never trap or throw, and read state through
     `bridge.userData` so global initializers and segments running before `instanceCreated`
     are safe.
   - `ReferenceHooks::equals`: delegates to JS `SameValue` semantics for
     `ModuleInstance::hostReferenceEquals` (leaving Wasm `ref.eq` on `eqref` untouched).
   - `instanceCreated` publishes the per-instance realm and handle arena into
     `VMContext::hostData` before `start`; `instanceDestroying` drops all per-instance roots
     before GC region teardown without re-entering Wasm.

2. **`ContinuationPromiseBridge` (`WASM::HostContinuationScheduler::Hooks` + `WASM::HostContinuation`):**
   - Installs the wide hooks (`onSuspendedEx`, `onCompletedEx`, `onRejected`) plus the legacy
     scalar callbacks (`onSuspended`, `onCompleted`) as fallback.
   - Bridges `HostContinuation::suspendCurrent` and Wasm `suspend` into QuickJS `Promise`
     capabilities (`JS_NewPromiseCapability`), marshalling `ContinuationValue` (`i32`,
     `i64` ↔ `BigInt`, `f32`/`f64`, `externref`/`GcRef`, `v128`).
   - Queues fulfilled results back through `submitEx` and rejected Promises / errors through
     `submitThrow`; copies borrowed callback buffers immediately when retaining past the hook.
   - Drives `scheduler.step()` interleaved with QuickJS microtasks (`JS_ExecutePendingJob`)
     from the host frame/event loop (`Elv::Io::PollingEventLoop` / `Lotte::Gui::UiDispatcher`),
     keeping strict single-thread realm affinity and never resuming one continuation
     concurrently.

3. **`JsWasmBuiltins` (JS-embedding proposals):**
   - **JS-BigInt:** bidirectional `i64` ↔ QuickJS `BigInt` conversions at `Callable`, export
     and global boundaries.
   - **`wasm:js-string` & Encoding:** implements `cast`, `test`, `fromCharCodeArray`,
     `intoCharCodeArray`, `fromCharCode`, `fromCodePoint`, `charCodeAt`, `codePointAt`,
     `length`, `concat`, `substring`, `equals`, `compare` (matching spec null/type traps:
     `equals` accepts `null`, `test` returns `0`, `compare`/`cast` trap on `null`/non-string)
     plus `wasm:text-encoder` / `wasm:text-decoder`.
   - **Custom Descriptors (`JS5` JS half):** implements `wasm:js-prototypes.configureAll`
     using `ModuleInstance::descriptorPrototype(ref)` to wire prototype chains and
     `[[GetPrototypeOf]]`.
   - **JS Types reflection:** builds JS type/signature views from
     `Module::importDescriptors()`, `Module::exportDescriptors()` and `typeView()`.

4. **`ThreadPoolAgentScheduler` (`WASM::HostAgentScheduler` + `WASM::Agent`/`AgentScope`):**
   - Implements `spawn`, `park`, `wake`, `join`, `step` over `Elv::Util::ThreadPool`,
     creating one `WASM::Agent` per worker via `Runtime::createAgent()` and installing it with
     `WASM::AgentScope` before entering any export.
   - Enforces [`THREADSAFETY.md`](../../WasmJIT/docs/THREADSAFETY.md) §9–§10: single
     `ModuleInstance` per `Module`, serialized `load*`/`instantiate` compilation, quiescent
     `Runtime::safepoint()` barriers only after workers join/drain, explicit instance-poisoning
     policy after a trap in a concurrent critical section (§10.1), and strict isolation
     between multi-agent Wasm execution and single-threaded QuickJS realm entry.

5. **`MhComponentExecutor` (`WASM::ComponentExecutor`):**
   - Replaces `SingleAgentExecutor` for multi-agent Component Model async workloads:
     implements `threadIndex()`, `availableParallelism()`, `singleAgent() == false`,
     `push()`, `runUntilIdle()`, `pending()`, `waitForWork()` / `wake()`, and `spawnAgent()`
     (over `Elv::Util::ThreadPool` + `AgentScope`).
   - Overrides `suspendCurrent(resume)` to park onto native-stack continuations rather than
     blocking an OS worker thread or throwing, enabling Component Model `canon thread.suspend`,
     streams, futures and tasks.

6. **`HostObjectRegistry` (`HostType` / `HostObject` / `HostHandleTable` + `resourceDrops`):**
   - Supports both Wasm-expressible synthetic GC objects (`HostType::intern`,
     `HostObject::createStruct`/`createArray`, single-count `HostHandleTable` `i64` slots)
     and opaque C++ host objects (`NativeTable` generation-tagged `i64` handles for non-GC
     guests, `externref` + `QuickJsHostBridge` for GC/JS guests, and
     `ComponentInstanceValue::resourceDrops` for Component Model `own`/`borrow` resources).
   - Strictly forbids registering `sizeof(T)` or mirroring C++ object bytes into linear memory
     (`EN-8`/`EN-9`).
   - Bridges `Elv::Util::Signal` events via the `subscribe`/`unsubscribe` + queued/call-safe
     host dispatcher pattern from
     [`SYNTHETIC_OBJECTS.md`](../../WasmJIT/docs/proposals/SYNTHETIC_OBJECTS.md) §4.7–§4.8
     (respecting `SO19`).

7. **`LogBusDiagnosticBridge` (`WASM::DiagnosticSink` + guest log imports):**
   - Installs a `noexcept` `DiagnosticSink` into `RuntimeConfig::sink` (inherited by every
     `Runtime::createAgent()`), mapping `DiagnosticSeverity::{Note,Warning,Error,Fatal}` to
     `Elv::Util::LogBus` with `id`, `phase`, `location` and `continuation` metadata.
   - Feeds `WASM::diagnosticsToJson()` snapshots into `Elv::Util::Console` commands and
     `Elv::Util::CrashReporter` dumps, and optionally registers
     `WASM::registerDiagnosticImports` (`env.info`/`warn`/`error`/`panic`/`log`/`log_str`/
     `log_as`).

8. **`RuntimeHostConfig` (`TraceCallback`, `[WasmJit]` config, memory policy, hot-reload):**
   - Routes `WASM::setTraceCallback` immediates into `Elv::Util::Profiler`.
   - Loads the `[WasmJit]` section via `WASM::RuntimeConfig::fromConfiguration(Euph::Conf::Configuration&)`.
   - Enables `MemoryAllocationPolicy::Reserved` for bounded memories that benefit from stable
     base pointers.
   - Connects `Euph::Platform::FileWatcher` for development-mode module/script hot-reload.
   - Enforces **PhysFS-only sandboxed I/O** (§6 Decision #8): WasmJIT filesystem imports and
     any host-provided WASI/file adapters must route strictly through `PhysFS::System` with
     path-traversal validation, never direct OS file reads or writes.

## 6. Phase 0 settled architectural decisions

| # | Decision | Rationale and enforcement |
|---|---|---|
| 1 | **QuickJS C API directly for generated code** | Generated wrappers target QuickJS directly (`JSContext*`, `JSValue`, explicit `JS_FreeValue`, `JS_SetOpaque`/`JS_GetOpaque2`, foreground finalizers) for fewer indirections and clearer ownership. `JsCompat` moves to `Plugins/Scripting/QuickJS/Compat/` strictly as a deprecation bridge for unmigrated legacy `Sandbox/JS/Wrappers/` and is deleted after Phase 4. |
| 2 | **Cycle-safe ownership via `ScopedConnection` + `dispose()`** | Every generated wrapper owns a `std::vector<Elv::Util::ScopedConnection>` disconnected immediately in `.dispose()` AND during `Core::releaseNativeObjects()` before `JS_FreeContext()`. Signal callbacks hold a weak/realm-checked token rather than a strong `PersistentRootedObject` that outlives the realm. Foreground finalization is mandatory for engine-mutating classes. |
| 3 | **Sync by default; `Promise` / continuations for async seams** | Simple getters, setters and mutators remain synchronous. Async host APIs (`Elv::Io::Async`, `Lotte::Gui::UiDispatcher`, `Euph::Net` HTTP/STUN, streaming loads) return QuickJS `Promise`s on the JS side and suspend/resume through `ContinuationPromiseBridge` (`HostContinuationScheduler::Hooks`) or `MhComponentExecutor` (`ComponentExecutor`) on the WasmJIT side. |
| 4 | **Single boundary error and trap translation** | Generated trampolines catch `std::exception` at the boundary: QuickJS translates to `JS_Throw*` / `JS_EXCEPTION`; WasmJIT translates to `WASM::trap(TrapKind::Internal, msg)` (or explicit `Result<T, E>` status codes when declared `failable: true`). No C++ exception or `longjmp` may cross a JIT frame or QuickJS C boundary. |
| 5 | **Value types by value; engine objects as handles** | Small POD structs (`glm::vec2/3/4`, `glm::quat`, `CanvasRect`, `Colour`, `Margins`) are declared `"kind": "value"` and marshalled by value (JS plain object/typed array; flat scalar/record fields in Wasm) — never heap-allocated as handles. Engine objects (`CheckBox`, `Sound`, `SceneNode`, `AudioPlayer`) use `"kind": "object"` with explicit ownership (`unique` \| `shared` \| `borrowed`). |
| 6 | **Incremental vertical-slice `Sandbox` migration** | Migrate one slice at a time (`Localization`/`Util` → `Io` → `Audio` → `GUI` controls → `Models`/`Delegate`). Before deleting each legacy wrapper, diff headless `Sandbox` `state` JSON and `frame` PNG outputs against the baseline. |
| 7 | **All WasmJIT embedder seams live in `Plugins/Scripting/Wasm/`** | `Plugins/Scripting/` owns every hook listed in §5 so MhLib games receive a cohesive QuickJS + WasmJIT runtime without each game re-implementing `HostBridge`, JSPI, multi-agent `ComponentExecutor`, `HostHandleTable` or `DiagnosticSink`. |
| 8 | **PhysFS-only sandboxed I/O** | Neither JavaScript nor WasmJIT may ever expose direct OS file reads or writes (`std::filesystem`, `fopen`, raw `Euph::Io::File`/`Filesystem`). Every script- or guest-accessible filesystem import MUST be mediated by `PhysFS::System` (`Sandbox::JsIo::requirePhysFs()` on the JS side, equivalent PhysFS-backed virtual filesystem adapters on the WasmJIT side) and reject empty paths, NUL bytes, `\`, `:` prefixes and `..` traversal segments (`validateSandboxPath()`). |

## 7. Formal descriptor specification (`mh.scripting/1`)

The `mh.scripting/1` JSON descriptor is the **canonical authoring format** for MhLib
bindings. It sits one level above `wasmjit.binding/2`, adding C++ ownership, options bags,
signals, delegates, enums/flags and lock policies, and lowers deterministically into QuickJS
C++, TypeScript `.d.ts`, WasmJIT `HostClass`/`HostHandleTable` glue, and `wasmjit.binding/2`
JSON.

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
| `objects` | object[] | no | Handle/reference-backed classes (see §7.2) |
| `delegates` | object[] | no | Reverse C++ → script abstract interfaces (see §7.3) |
| `functions` | object[] | no | Free module functions (`name`, `cppName`, `params[]`, `returns`, `lockPolicy?`, `async?`, `failable?`) |

### 7.2 Type vocabulary

| Spelling | QuickJS | TypeScript `.d.ts` | WasmJIT / `wasmjit.binding/2` |
|---|---|---|---|
| `bool` | `bool` | `boolean` | `i32` (0/1) |
| `i8`..`i64`, `u8`..`u64` | integer (`BigInt` for 64-bit) | `number` (`bigint` for 64-bit) | `i32` / `i64` |
| `f32`, `f64` | `double` / `float` | `number` | `f32` / `f64` |
| `string` | UTF-8 `std::string` | `string` | `string` (Canonical ABI) / `ptr+len` |
| `bytes` | `ArrayBuffer` / `Uint8Array` | `Uint8Array` | `list<u8>` / `ptr+len` |
| `optional<T>` | `null` \| `T` | `T \| null` | `option<T>` / flag+value |
| `array<T, N>` | fixed-length JS array | `readonly [T, ...]` | `tuple` / `N` flat slots |
| `vector<T>` | JS `Array` | `T[]` | `list<T>` |
| `map<K, V>` | JS `Map` | `Map<K, V>` | `list<tuple<K, V>>` |
| `set<T>` | JS `Set` | `Set<T>` | `list<T>` (unique) |
| `enum:<Name>` | string literal or int | string union / `enum` | `i32` / WIT `enum` |
| `flags:<Name>` | bitmask int | `number` | `u32` / WIT `flags` |
| `value:<Name>` | plain object / typed array | `interface Name` | flattened scalar/record fields |
| `object:<Name>` | wrapped object (opaque slot) | `class Name` | `i64` handle or `externref` |
| `delegate:<Name>` | JS callback object | `interface Name` | imported callback table / resource |
| `promise<T>` | QuickJS `Promise<T>` | `Promise<T>` | `HostContinuationScheduler` / async task |

### 7.3 Object and delegate contracts

**`objects[]` entry fields:**
- `name` (string), `version` (u32, default `1`), `cppType` (string), `base` (optional parent object name).
- `ownership`: `"unique"` \| `"shared"` \| `"borrowed"`.
- `wasmSelf`: `"handle"` \| `"externref"` \| `"both"`.
- `finalize`: `"foreground"` \| `"none"` (must be `"foreground"` for engine-mutating classes).
- `lockPolicy` (optional string, e.g., `"AudioLock"` — emits RAII guard around mutating calls).
- `constructors[]`: either positional `params[]` or `"optionsBag": { "fields": [{ "name", "type", "default", "cppSetter?" }] }` plus optional `postInit` hook tag.
- `properties[]`: `{ "name", "type", "get", "set?", "cppGet", "cppSet?" }` (computed or accessor-backed; zero storage offset).
- `methods[]`: `{ "name", "cppName", "const", "params": [{ "name", "type", "default?" }], "returns", "async?", "failable?", "lockPolicy?" }`.
- `signals[]`: `{ "name", "cppMember", "cppArgs": [...], "project": { "dropArgs"?: number[], "args"?: [...] }, "jsEventName" }`.

**`delegates[]` entry fields:**
- `name` (string), `cppInterface` (string), `methods[]`: `{ "name", "params", "returns", "optional"?: bool, "defaultReturn"?: literal }`.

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
| `objects[]` (`unique`/`shared`) | `JSClassDef` + foreground finalizer + `ScopedConnection` vector + `.dispose()` | `export class Name { dispose(): void; ... }` | `HostClass` + `HostHandleTable` (or `externref` via `QuickJsHostBridge`) | `objects[]` with `self`, `constructors`, `properties`, `methods`, `destructor` |
| `constructors[]` (`optionsBag`) | Typed options reader struct + default fallback | `constructor(options?: NameOptions)` | Factory import taking flattened fields / struct record | `constructors[]` with `argNames` |
| `properties[]` | `JS_CGETSET_DEF` trampolines calling `cppGet`/`cppSet` | `get prop(): T; set prop(v: T);` | Getter/setter `nativeImport` thunks | `properties[]` referencing accessor `methods[]` |
| `signals[]` | `connectSignal` / `connectProjectedSignal` storing `ScopedConnection` | `onEvent?: (...) => void;` | `subscribe`/`unsubscribe` pair + `HostObjectRegistry` dispatcher | `methods[]` (`subscribe_<name>`, `unsubscribe_<name>`) |
| `delegates[]` | `JS::Delegate` adapter subclass of `cppInterface` | `export interface Name { ... }` | Guest callback import table wrapped in C++ adapter | `imports[]` (H2G callbacks) |
| `lockPolicy` | RAII guard (`AudioLock lock(host.audio)`) inside trampoline | *(transparent)* | Same RAII guard inside `nativeImport` thunk | *(host-side only)* |
| `async: true` / `promise<T>` | Returns QuickJS `Promise<T>` settled via `UiDispatcher`/event loop | `Promise<T>` | `HostContinuationScheduler` / `MhComponentExecutor` task | Async annotation / `abi` metadata |

### 7.6 Worked examples

**`GUI.CheckBox` (`shared`, `optionsBag`, projected signal):**
```json
{
  "schema": "mh.scripting/1",
  "module": "GUI",
  "cppNamespace": "Lotte::Gui",
  "headers": ["Lotte/Gui/Controls/LteCheckBox.hpp"],
  "objects": [
    {
      "name": "CheckBox",
      "version": 1,
      "cppType": "Lotte::Gui::CheckBox",
      "base": "Widget",
      "ownership": "shared",
      "wasmSelf": "both",
      "finalize": "foreground",
      "constructors": [
        {
          "name": "create",
          "optionsBag": {
            "fields": [
              { "name": "text", "type": "string", "default": "", "cppSetter": "setCaptionText" },
              { "name": "checked", "type": "bool", "default": false, "cppSetter": "setChecked" },
              { "name": "enabled", "type": "bool", "default": true },
              { "name": "hidden", "type": "bool", "default": false, "cppSetter": "setHidden" },
              { "name": "attach", "type": "bool", "default": true }
            ]
          }
        }
      ],
      "properties": [
        { "name": "checked", "type": "bool", "cppGet": "isChecked", "cppSet": "setChecked" },
        { "name": "text", "type": "string", "cppGet": "captionText", "cppSet": "setCaptionText" }
      ],
      "signals": [
        {
          "name": "toggled",
          "cppMember": "toggled",
          "cppArgs": ["object:Widget", "bool"],
          "project": { "dropArgs": [0] },
          "jsEventName": "onChange"
        }
      ]
    }
  ]
}
```

**`Audio.Sound` (`unique`, `lockPolicy: AudioLock`):**
```json
{
  "schema": "mh.scripting/1",
  "module": "Audio",
  "cppNamespace": "Mh::Scripting::Audio",
  "headers": ["Haruka/Core/HrkSoundPlayer.hpp"],
  "objects": [
    {
      "name": "Sound",
      "version": 1,
      "cppType": "SoundHandle",
      "ownership": "unique",
      "wasmSelf": "handle",
      "finalize": "foreground",
      "lockPolicy": "AudioLock",
      "constructors": [
        {
          "name": "create",
          "params": [{ "name": "path", "type": "string" }],
          "optionsBag": {
            "fields": [{ "name": "volume", "type": "f32", "default": 1.0 }]
          }
        }
      ],
      "properties": [
        { "name": "isValid", "type": "bool", "cppGet": "bufferValid" },
        { "name": "volume", "type": "f32", "cppGet": "volume", "cppSet": "setVolume" },
        { "name": "duration", "type": "f64", "cppGet": "seconds" }
      ],
      "methods": [
        { "name": "play", "cppName": "play", "const": false, "params": [], "returns": "bool", "lockPolicy": "AudioLock" }
      ]
    }
  ]
}
```

**`GUI.ItemModelDelegate` (reverse C++ → script delegate):**
```json
{
  "schema": "mh.scripting/1",
  "module": "GUI",
  "cppNamespace": "Lotte::Gui",
  "headers": ["Lotte/Gui/Models/LteItemModel.hpp"],
  "delegates": [
    {
      "name": "ItemModelDelegate",
      "cppInterface": "Lotte::Gui::AbstractItemModel",
      "methods": [
        { "name": "rowCount", "params": [], "returns": "i32", "optional": false },
        { "name": "columnCount", "params": [], "returns": "i32", "optional": true, "defaultReturn": 1 },
        { "name": "data", "params": [{ "name": "row", "type": "i32" }, { "name": "col", "type": "i32" }, { "name": "role", "type": "i32" }], "returns": "optional<string>", "optional": true, "defaultReturn": null }
      ]
    }
  ]
}
```

## 8. Phased TODO checklist

- [x] **Phase 0 — Design sign-off, WasmJIT embedder-seam matrix & `mh.scripting/1` spec:**
      locked down all open decisions (§6), committed to implementing all WasmJIT embedder seams
      in `Plugins/Scripting/Wasm/` (§5), and formalized the `mh.scripting/1` descriptor format
      extending `wasmjit.binding/2` (§7).
- [x] **Phase 1 — Extract reusable QuickJS core from `Sandbox/JS/`:** move `JsCore`,
      `JsCompat` (deprecated under `Compat/`), `JsUtil`, `JsDelegate`, `JsException` into
      `Plugins/Scripting/QuickJS/` behind optional qmake QuickJS detection (`QuickJs.pri`),
      decouple `JsRandom` back into `Sandbox/GameSystem.cpp`, add `[scripting][quickjs]`
      Catch2 tests, and keep `Sandbox/` building and running identically.
- [x] **Phase 2 — Upgrade `JsUtil.hpp` trampolines & direct-QuickJS binding runtime:** added
      `QuickJS/JsBindingCommon.hpp` (`EnumDescriptor`/`FlagsDescriptor`, `LockPolicyLike`,
      `AnyScopedConnection`/`ConnectionBag`), upgraded `JsUtil.hpp` with `std::shared_ptr<T>`
      receiver unwrapping, getter/setter property wrappers, `OptionsBagReader`, default-arg
      helpers, enum/bitflag and `glm::vec*`/`quat`/`mat4` `ReturnValueWrapper` specializations,
      lock-policy hooks, cycle-safe scoped signal connectors, and unified exception translation
      — and implemented the zero-`JsCompat` direct-QuickJS runtime in
      `QuickJS/JsBindingRuntime.{hpp,cpp}` wired into `Core::releaseNativeObjects()`.
- [x] **Phase 3 — Build the `mh.scripting/1` descriptor-driven generator tool
      (`Tools/ScriptingGen/`):** parses/validates `mh.scripting/1` into a typed IR and emits:
  - [x] QuickJS C++ wrapper `.hpp`/`.cpp` targeting QuickJS C API directly (`JsBindingRuntime.hpp`);
  - [x] TypeScript `.d.ts` declarations replacing manual `Sandbox/scripts/types/*.d.ts`;
  - [x] Lowered `wasmjit.binding/2` schemas validated by `WasmJIT/Tools/Bindings/wasmjit-bindings`
        plus WasmJIT host-glue scaffold headers for Phase 5.
- [x] **Phase 4 — Migrate `Sandbox` wrappers slice by slice:**
  - [x] **Slice 1 (non-GUI + build pipeline):** wired `Tools/ScriptingGen` into
        `Sandbox/Sandbox.pro` (`QMAKE_EXTRA_COMPILERS` into `$$OUT_PWD/generated/`), added
        `Core::insertRawModule()`, `postInit` emission and `isValid()`-aware `qjsValidGetter`,
        migrated `Localization`, `IO`, and `Audio` (`Sound`, `Module`) to `mh.scripting/1`
        descriptors (`Sandbox/JS/Descriptors/`), and rewrote `random` directly on
        `JsBindingRuntime.hpp` (zero `JsCompat` in all four modules).
  - [x] **Slice 2A (`System`, PhysFS-only I/O & 6 GUI controls):** hardened
        `Sandbox/JS/Wrappers/Io/IoHost.hpp` to enforce `PhysFS::System` + path-traversal
        rejection (§6 Decision #8), added `Sandbox/JS/Wrappers/GUI/GuiWidgetBridge.hpp`
        (`JSClassID` widget registry replacing `__isWidget` slot-1 for migrated classes),
        and migrated `System`, `CheckBox`, `ComboBox`, `TextInput`, `Layout`, `Label` and
        `Dial` to direct QuickJS (zero `JsCompat`).
  - [x] **Slice 2B (remaining 6 GUI wrappers + `JsDelegate`):** upgraded
        `QuickJS/JsDelegate.hpp` to direct QuickJS, migrated `Button` (`JsGuiWrappers`),
        `Slider`, `Splitter`, `MenuBar`, `Widget` and `Models`/`ListBox` to direct QuickJS
        (replacing `__isWidget` and `__isItemModel` with explicit `JSClassID` checks), and
        switched `"CONFIG"` and `"GUI"` to `insertRawModule()`.
  - [x] **Slice 3 (retire `JsCompat` & `JsUtil`):** rewrote `JsCore` and `JsException`
        directly on `<quickjs.h>` + `JsBindingRuntime.hpp`, deleted
        `Plugins/Scripting/QuickJS/Compat/JsCompat.{hpp,cpp}` and
        `Plugins/Scripting/QuickJS/JsUtil.{hpp,cpp}`, updated tests and docs, and verified
        headless `focus.json`, `settings.json`, `models.json`, and `nested.json` parity.
- [x] **Phase 5 — Implement all WasmJIT embedder seams (`Plugins/Scripting/Wasm/`):**
  - [x] `QuickJsHostBridge` (`WASM::HostBridge`: `isHostReference`, `retain`/`release`, `equals`, lifecycle callbacks);
  - [x] `ContinuationPromiseBridge` (`WASM::HostContinuationScheduler::Hooks` + `HostContinuation` ↔ QuickJS `Promise`s);
  - [x] `JsWasmBuiltins` (`JS-BigInt`, `wasm:js-string`, `wasm:text-encoder`/`decoder`, `wasm:js-prototypes.configureAll`, JS Types);
  - [x] `ThreadPoolAgentScheduler` (`WASM::HostAgentScheduler`, `Agent`/`AgentScope`, `ConcurrencyModel::Agents` over `Elv::Util::ThreadPool`);
  - [x] `MhComponentExecutor` (`WASM::ComponentExecutor` multi-agent async + native-stack `suspendCurrent`);
  - [x] `HostObjectRegistry` (`HostType`/`HostObject`/`HostHandleTable`, `NativeTable`, `ComponentInstanceValue::resourceDrops`, `Elv::Util::Signal` dispatch);
  - [x] `LogBusDiagnosticBridge` (`WASM::DiagnosticSink` → `LogBus`/`Console`/`CrashReporter` + `registerDiagnosticImports`);
  - [x] `RuntimeHostConfig` (`TraceCallback` → `Profiler`, `[WasmJit]` `Configuration`, `MemoryAllocationPolicy::Reserved`, `FileWatcher` hot-reload).
- [x] **Phase 6 — Conformance test generation:** emit Catch2 tests verifying signature
      parity, ownership/finalizer teardown, cycle release, stale handles, signal projection,
      continuation suspension/rejection, multi-agent isolation and error propagation across
      both runtimes.

## 9. References

### MhLib & Sandbox
- [`Tools/ScriptingGen/README.md`](../../Tools/ScriptingGen/README.md) — offline `mh.scripting/1` binding generator CLI and emitters (`\ref mod_scriptinggen`).
- [`Tools/ScriptingGen/EmitConformanceTests.hpp`](../../Tools/ScriptingGen/EmitConformanceTests.hpp) — automated Catch2 conformance test emitter (`--emit conformance-tests`).
- [`docs/SCRIPTING.md`](../../docs/SCRIPTING.md) — current TypeScript/QuickJS ES-module loader guide.
- [`docs/gui/DELEGATION.md`](../../docs/gui/DELEGATION.md) — script-implemented GUI models and composite widgets (`Delegate` pattern).
- [`docs/PLUGINS.md`](../../docs/PLUGINS.md) — plugin layout, `.pro`/`.pri` rules and docs registration.
- [`docs/SDK_ROADMAP.md`](../../docs/SDK_ROADMAP.md) — settled game-vs-engine boundary (§2.1).
- [`Plugins/Scripting/QuickJS/JsCore.hpp`](QuickJS/JsCore.hpp) — QuickJS ES-module/CommonJS runtime and teardown.
- [`Plugins/Scripting/QuickJS/JsBindingCommon.hpp`](QuickJS/JsBindingCommon.hpp) — QuickJS-free enum/flag descriptors, lock policies and `ConnectionBag`.
- [`Plugins/Scripting/QuickJS/JsBindingRuntime.hpp`](QuickJS/JsBindingRuntime.hpp) — direct-QuickJS C API binding runtime (`QjsValueCodec`, `NativeHolder`, `QjsCallbackRoot`, trampolines).
- [`Plugins/Scripting/QuickJS/JsDelegate.hpp`](QuickJS/JsDelegate.hpp) — direct-QuickJS rooted script-side delegate bridge for C++ abstract classes.
- [`Plugins/Scripting/QuickJS/JsException.hpp`](QuickJS/JsException.hpp) — direct-QuickJS C++ exception carrier.
- [`Plugins/Scripting/Binary/BinaryIo.hpp`](Binary/BinaryIo.hpp) — endian-aware scalar, batch, and schema-driven binary I/O.
- [`Plugins/Scripting/Binary/SandboxIoGuard.hpp`](Binary/SandboxIoGuard.hpp) — shared PhysFS-only path-traversal guard.
- [`Plugins/Scripting/Wasm/WasmQuickJsBridge.hpp`](Wasm/WasmQuickJsBridge.hpp) — Seam 1: `QuickJsHostBridge`.
- [`Plugins/Scripting/Wasm/WasmContinuationBridge.hpp`](Wasm/WasmContinuationBridge.hpp) — Seam 2: `ContinuationPromiseBridge`.
- [`Plugins/Scripting/Wasm/WasmJsBuiltins.hpp`](Wasm/WasmJsBuiltins.hpp) — Seam 3: `JsWasmBuiltins`.
- [`Plugins/Scripting/Wasm/WasmAgentScheduler.hpp`](Wasm/WasmAgentScheduler.hpp) — Seam 4: `ThreadPoolAgentScheduler`.
- [`Plugins/Scripting/Wasm/WasmComponentExecutorImpl.hpp`](Wasm/WasmComponentExecutorImpl.hpp) — Seam 5: `MhComponentExecutor`.
- [`Plugins/Scripting/Wasm/WasmDelegate.hpp`](Wasm/WasmDelegate.hpp) — WasmJIT core & component delegation bridge (`Delegate`, `ComponentDelegate`, `DelegateSlice`).
- [`Plugins/Scripting/Wasm/WasmItemModel.hpp`](Wasm/WasmItemModel.hpp) — header-only `Lotte::Gui::AbstractItemModel` adapters over `Wasm::Delegate`.
- [`Plugins/Scripting/Wasm/WasmHostObjectRegistry.hpp`](Wasm/WasmHostObjectRegistry.hpp) — Seam 6: `HostObjectRegistry`.
- [`Plugins/Scripting/Wasm/WasmDiagnosticsBridge.hpp`](Wasm/WasmDiagnosticsBridge.hpp) — Seam 7: `LogBusDiagnosticBridge`.
- [`Plugins/Scripting/Wasm/WasmRuntimeHostConfig.hpp`](Wasm/WasmRuntimeHostConfig.hpp) — Seam 8: `RuntimeHostConfig`.
- [`Plugins/Scripting/Wasm/WasmPhysFsIo.hpp`](Wasm/WasmPhysFsIo.hpp) — PhysFS-only `mh_io` guest file and binary imports.

### WasmJIT design & proposal documents
- [`WasmJIT/docs/EMBEDDING_SURFACE.md`](../../WasmJIT/docs/EMBEDDING_SURFACE.md) — §11–§16 host bindings, SWIG/Glue, GC boundary, `GuestFunction`/`HostClass` and ownership register.
- [`WasmJIT/docs/THREADSAFETY.md`](../../WasmJIT/docs/THREADSAFETY.md) — agent/instance cardinality, minimum embedder protocol (§9) and `ConcurrencyModel::Agents` contract (§10).
- [`WasmJIT/docs/DIAGNOSTICS.md`](../../WasmJIT/docs/DIAGNOSTICS.md) — structured diagnostic records, ids, sinks and guest log imports (§4–§5).
- [`WasmJIT/docs/ABI.md`](../../WasmJIT/docs/ABI.md) — calling convention, `Callable` ABI, GC heap layout and metadata descriptors.
- [`WasmJIT/docs/SAFETY.md`](../../WasmJIT/docs/SAFETY.md) — trap-versus-exception rules, bounds and untrusted-module safety.
- [`WasmJIT/docs/proposals/JS_INTEGRATION.md`](../../WasmJIT/docs/proposals/JS_INTEGRATION.md) — `JS-BigInt`, `wasm:js-string`, JSPI hooks (§2.3.1, §4.2.2), `js-prototypes` (§4.2.3), `HostBridge` (§4.3) and host-adapter skeleton (§6.8).
- [`WasmJIT/docs/proposals/THREADS.md`](../../WasmJIT/docs/proposals/THREADS.md) — shared memories, atomics, `ConcurrencyModel::Agents` (§4.3, §4.6) and Component Model async executor (§5.1).
- [`WasmJIT/docs/proposals/STACK_SWITCHING.md`](../../WasmJIT/docs/proposals/STACK_SWITCHING.md) — native-stack/host-thread continuation providers and `HostContinuationScheduler` usage (§4.1).
- [`WasmJIT/docs/proposals/SYNTHETIC_OBJECTS.md`](../../WasmJIT/docs/proposals/SYNTHETIC_OBJECTS.md) — host-registered Wasm GC types, `HostHandleTable`, properties/signals (§4.7–§4.9) and Appendix A.14.
- [`WasmJIT/docs/proposals/COMPONENT_MODEL.md`](../../WasmJIT/docs/proposals/COMPONENT_MODEL.md) — Component Model resources (`own`/`borrow`, `resourceDrops`) and async executor seam (§4.3).
- [`WasmJIT/docs/proposals/MEMORY_PROVIDER.md`](../../WasmJIT/docs/proposals/MEMORY_PROVIDER.md) — `MemoryAllocationPolicy::Reserved` and stable base pointers.
- [`WasmJIT/docs/proposals/CONFIGURATION.md`](../../WasmJIT/docs/proposals/CONFIGURATION.md) — `[WasmJit]` `Configuration` keys, budgets and execution limits.
- [`WasmJIT/docs/proposals/INSTRUMENT_TRACING.md`](../../WasmJIT/docs/proposals/INSTRUMENT_TRACING.md) — provisional `instr.trace` callback contract.

### WasmJIT headers & binding tools
- [`WasmJIT/WasmBase/WasmHostBridge.hpp`](../../WasmJIT/WasmBase/WasmHostBridge.hpp) — `WASM::HostBridge` and `ReferenceHooks`.
- [`WasmJIT/WasmBase/WasmContinuation.hpp`](../../WasmJIT/WasmBase/WasmContinuation.hpp) — `WASM::HostContinuation` and `WASM::HostContinuationScheduler::Hooks`.
- [`WasmJIT/WasmBase/WasmComponentExecutor.hpp`](../../WasmJIT/WasmBase/WasmComponentExecutor.hpp) — `WASM::ComponentExecutor` and `SingleAgentExecutor`.
- [`WasmJIT/WasmBase/WasmConcurrency.hpp`](../../WasmJIT/WasmBase/WasmConcurrency.hpp) — `ConcurrencyModel` and `WASM::HostAgentScheduler`.
- [`WasmJIT/WasmBase/WasmHostType.hpp`](../../WasmJIT/WasmBase/WasmHostType.hpp) — `HostTypeDefinition`, `internHostType` and GC allocation helpers.
- [`WasmJIT/WasmBase/WasmHostObject.hpp`](../../WasmJIT/WasmBase/WasmHostObject.hpp) — `HostType`, `HostObject`, `HostHandle` and `HostHandleTable`.
- [`WasmJIT/WasmBase/WasmDiagnostics.hpp`](../../WasmJIT/WasmBase/WasmDiagnostics.hpp) — `DiagnosticSink`, `DiagnosticState` and `registerDiagnosticImports`.
- [`WasmJIT/WasmBase/WasmRuntime.hpp`](../../WasmJIT/WasmBase/WasmRuntime.hpp) — `RuntimeConfig::fromConfiguration`, `Runtime::createAgent` and `safepoint()`.
- [`WasmJIT/WasmBase/WasmTracing.hpp`](../../WasmJIT/WasmBase/WasmTracing.hpp) — `TraceCallback` and `setTraceCallback`.
- [`WasmJIT/Tools/Bindings/BindingModel.hpp`](../../WasmJIT/Tools/Bindings/BindingModel.hpp) — typed `wasmjit.binding/1` and `/2` object schema model.
- [`WasmJIT/Tools/Bindings/frontend/cpp/CppFrontend.hpp`](../../WasmJIT/Tools/Bindings/frontend/cpp/CppFrontend.hpp) — SWIG and Glue candidate discovery front-ends.
