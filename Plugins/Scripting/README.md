\page mod_scripting Scripting

# Scripting

*Empty stub for the canonical `WasmJIT + QuickJS` scripting middleware plugin and design ruminations for automated binding generation*

**Status: Stub.** This plugin builds a minimal shared library (`libMhScripting`) exporting
only `Mh::Scripting::scriptingPluginVersion()` (`"0.0.0-stub"`). It deliberately links no
QuickJS, WasmJIT, Lotte, Haruka or Sepha dependencies yet so every build remains unaffected
while the automated glue-code generator and runtime-migration architecture are planned and
agreed upon.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `MhScripting` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_SCRIPTING_EXPORT` while building, `MH_SCRIPTING_API` for consumers |
| Consumer hook | `include(Plugins/Scripting/Scripting.pri)` adds `Plugins/` to the include path and links `-lMhScripting` + `Elvavena.pri` |
| Current link dependencies | `Elvavena` only (stub) |
| Planned middleware dependencies | `QuickJS` (TypeScript/ES-module UI & orchestration), `WasmJIT` (sandboxed compiled gameplay/mod logic), plus optional binding adapters for `Euphemy`, `Haruka`, `Sepha` and `Lotte` |
| Current files | `ScriptingLib.hpp`, `ScriptingStub.cpp`, `Scripting.pro`, `Scripting.pri`, `README.md` |
| `Project.pro` subdir | `Scripting`, `.subdir = Plugins/Scripting`, `depends = Elvavena` |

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
| `Sandbox/JS/JsCompat.{hpp,cpp}` | `Plugins/Scripting/QuickJS/` (or retired) | SpiderMonkey-shaped shim; decide whether to keep or target QuickJS C API directly (§5) |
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

Closing these eight small gaps in `JsUtil.hpp` shrinks the **generated** QuickJS C++ output
dramatically — the generator emits compact declarative tables and typed trampoline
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

## 5. Open design questions & ruminations

| # | Question | Options / current leaning |
|---|---|---|
| 1 | Keep `JsCompat` (SpiderMonkey-shaped shim) or target QuickJS C API directly? | **Leaning:** target QuickJS directly inside newly generated code (simpler rooting, explicit `JS_FreeValue`, fewer indirections) while keeping `JsCompat` only during gradual migration of `Sandbox/JS/`. |
| 2 | How to prevent `std::shared_ptr` ↔ GC-root cycles across both runtimes? | **Leaning:** keep `Core::releaseNativeObjects()` for hard shutdown, add weak/token signal handles (`ScopedConnection` owned by the wrapper or an explicit `dispose()`), and forbid capturing strong `PersistentRootedObject` inside C++ objects whose lifetime outlives the realm. |
| 3 | How should `UiDispatcher` / async operations map to JS Promises and Wasm tasks? | **Leaning:** keep Phase 1–3 synchronous; add a small host-owned promise/task queue seam matching `EMBEDDING_SURFACE.md` §11.5 item 6 only once a concrete async API (e.g., streaming load, HTTPS) needs it. |
| 4 | How should errors cross C++ ↔ QuickJS ↔ Wasm? | **Leaning:** typed C++ exceptions caught at the single trampoline boundary (`JS_ReportError` / `JS_Throw*` on QuickJS; `WASM::Trap` or `Result<T, E>` status codes on WasmJIT). |
| 5 | Value types (`vec3`, `rect`, `colour`) vs. opaque handles? | **Leaning:** pass small POD value structs by value (JS plain object/array or flat Wasm scalar/record args); never heap-allocate a `HostHandle` for a `vec2`. |
| 6 | How to handle `Sandbox` migration safely? | **Leaning:** migrate one vertical slice at a time (first `Util`/`Localization`, then `Audio`, then a single `GUI` widget such as `CheckBox`) and diff headless `state`/`frame` outputs byte-for-byte before deleting legacy hand-written wrappers. |

## 6. Phased TODO checklist

- [ ] **Phase 0 — Design sign-off & descriptor spec:** agree on the open questions in §5 and
      specify the descriptor format extending `wasmjit.binding/2` (ownership, options bags,
      properties, signals + projectors, delegates, enums/flags, lock policy).
- [ ] **Phase 1 — Extract reusable QuickJS core from `Sandbox/JS/`:** move `JsCore`,
      `JsCompat` (if retained), `JsUtil`, `JsDelegate`, `JsException` into
      `Plugins/Scripting/QuickJS/` behind optional qmake QuickJS detection, keeping
      `Sandbox/` building identically.
- [ ] **Phase 2 — Upgrade `JsUtil.hpp` trampolines:** add `std::shared_ptr<T>` receiver
      unwrapping, getter/setter property wrappers, options-bag readers, enum/bitflag and
      `glm::vec*` `ReturnValueWrapper` specializations, lock-policy hooks, and unified
      exception translation.
- [ ] **Phase 3 — Build the descriptor-driven generator tool (under `Tools/` or
      `WasmJIT/Tools/Bindings/`):** parse/validate the extended descriptor schema (and
      optionally cross-check against `libclang` or SWIG/Glue candidates), emitting:
  - [ ] QuickJS C++ wrapper `.hpp`/`.cpp` calling the Phase 2 `JsUtil` templates;
  - [ ] TypeScript `.d.ts` declarations replacing manual `Sandbox/scripts/types/*.d.ts`;
  - [ ] WasmJIT `HostClass`/`HostHandleTable`/`RegistryImportResolver` host glue and
        lowered `wasmjit.binding/2` schemas for guest SDK emitters (C, C++, Rust,
        AssemblyScript, WIT).
- [ ] **Phase 4 — Migrate `Sandbox` wrappers slice by slice:** regenerate `Localization`,
      `Io`, `Audio` (`Sound`, `AudioPlayer`), `GUI` widgets (`CheckBox` → `Slider` → `Dial`
      → `Models`/`Delegate`), and verify headless `focus.json` / `settings.json` parity.
- [ ] **Phase 5 — Add WasmJIT guest plugin hosting:** wire `WASM::Runtime`,
      `HostHandleTable` and a sample guest module (e.g., AssemblyScript or Rust) exercising
      generated host imports, guest exports, stale-handle rejection and traps.
- [ ] **Phase 6 — Conformance test generation:** emit Catch2 tests verifying signature
      parity, ownership/finalizer teardown, cycle release, stale handles, signal projection
      and error propagation across both runtimes.

## 7. References

- [`docs/SCRIPTING.md`](../../docs/SCRIPTING.md) — current TypeScript/QuickJS ES-module loader guide.
- [`docs/PLUGINS.md`](../../docs/PLUGINS.md) — plugin layout, `.pro`/`.pri` rules and docs registration.
- [`docs/SDK_ROADMAP.md`](../../docs/SDK_ROADMAP.md) — settled game-vs-engine boundary (§2.1).
- [`WasmJIT/docs/EMBEDDING_SURFACE.md`](../../WasmJIT/docs/EMBEDDING_SURFACE.md) — §11–§16 host bindings, SWIG/Glue, GC boundary, `GuestFunction`/`HostClass` and ownership register.
- [`WasmJIT/Tools/Bindings/BindingModel.hpp`](../../WasmJIT/Tools/Bindings/BindingModel.hpp) — typed `wasmjit.binding/1` and `/2` object schema model.
- [`WasmJIT/Tools/Bindings/frontend/cpp/CppFrontend.hpp`](../../WasmJIT/Tools/Bindings/frontend/cpp/CppFrontend.hpp) — SWIG and Glue candidate discovery front-ends.
- [`Sandbox/JS/JsCore.hpp`](../../Sandbox/JS/JsCore.hpp) — QuickJS ES-module/CommonJS runtime and teardown.
- [`Sandbox/JS/JsUtil.hpp`](../../Sandbox/JS/JsUtil.hpp) — `ReturnValueWrapper`, `invokeMemberMethod`, `jsFunctionWrapper`, `ClassCreator` and signal connectors.
- [`Sandbox/JS/JsDelegate.hpp`](../../Sandbox/JS/JsDelegate.hpp) — rooted script-side delegate bridge for C++ abstract classes.
