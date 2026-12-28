# Scripting boundary & 3-tier modding {#doc_scripting_boundary}

*What to expose above WASI, what stays strictly native C++, industry precedent, and how QuickJS, WasmJIT, native plugins, and alternative languages fit together*

Status: design note — Establishes the recommended engine-API exposure boundary for future
WASM and JavaScript bindings on top of \ref doc_wasi and \ref mod_scripting, surveys historical
precedent (Quake 3 QVM and other scripted/bytecode engines), defines the canonical 3-tier
modding model (QuickJS, WasmJIT, and opt-in trusted native plugins), and explains how
alternative embedded languages reuse WasmJIT's language-agnostic `HostBridge`.

## 1. Document map

| Section | Question it answers |
|---|---|
| §2 | Which platform capabilities are already covered by WASI (and must not be duplicated)? |
| §3 | What precedent do Quake 3 QVM and other scripted/bytecode game engines give us? |
| §4 | What should we expose from `Elvavena`, `Euphemy`, `Sepha`, `Haruka`, and `Lotte` — and what stays native C++? |
| §5 | How do engine-vs-game seams (such as `ScenePhysics`, ECS, and world formats) fit in? |
| §6 | What is the canonical 3-tier architecture (QuickJS + WasmJIT + opt-in SKSE-style native plugins)? |
| §7 | How do alternative Tier 1 languages (Lua, LuaJIT, Ruby, Python, MuJS) fit with WasmJIT's `HostBridge`? |
| §8 | References |

## 2. What WASI already covers (do not duplicate)

Before designing custom engine imports for WASM, treat \ref doc_wasi (`Plugins/Scripting/Wasm/Wasi/`)
as the baseline capability layer. Do **not** invent parallel `mh_*` imports for capabilities
WASI 0.1, 0.2, or 0.3 already express:

| Capability | Already covered by | Notes |
|---|---|---|
| Virtual filesystem & preopens | WASI `filesystem` / `fd_*` / `path_*` | Routed exclusively through `PhysFS::System` with traversal rejection and per-preopen `readOnly`. |
| Monotonic & wall clocks, timezone | WASI `clocks` / `clock_*` | Preview 3 adds async `wait-for` / `wait-until` and `timezone`. |
| CSPRNG & insecure PRNG | WASI `random` / `random_get` | Backed by `Euph::Io::RandomDevice` and seeded `Elv::Util::Rng`. |
| CLI args, env vars, exit | WASI `cli/environment`, `cli/exit`, `args_*`, `environ_*`, `proc_exit` | Trapped cleanly at the host boundary. |
| Opt-in terminal / stdio | WASI `cli/stdin,stdout,stderr,terminal-*` | Disabled by default (`nullptr`); opt-in via `WasiTerminalSink`. |
| Networking (DNS, TCP, UDP, HTTP) | WASI `sockets` / `http` / `sock_*` | Deny-by-default; explicit `WasiNetworkPolicy` allow-list with DNS-rebinding IP checks. |
| Endian-aware binary codecs | `Plugins/Scripting/Binary/` (`Binary` module) | Already shipped for QuickJS over `Elv::Io::DataStream`; guest WASM uses its own linear memory. |

Custom engine bindings should cover only **game-runtime concepts WASI cannot express**: logging,
cvars, localization, atomic saves, input actions, audio playback, GUI/text presentation, and
high-level 3D scene handles.

## 3. Industry and historical precedent

### 3.1 Quake 3 / id Tech 3 (`QVM` and `trap_*` syscalls)

id Tech 3 pioneered the exact separation MhLib aims for: untrusted gameplay/UI bytecode (`.qvm`,
sandboxed inside a virtual machine with isolated memory and compiled to native code or
interpreted) talking to a native engine core through coarse integer-handle syscalls (`trap_*`):

- **Three guest modules** (`qagame`, `cgame`, `ui`) matching gameplay logic, client-side
  presentation, and menus/HUD.
- **Coarse, handle-based syscalls**: registering and reading cvars (`trap_Cvar_*`), printing to
  the console (`trap_Print`), loading models/shaders/sounds by virtual path returning opaque
  handles (`trap_R_RegisterModel`, `trap_R_RegisterShader`, `trap_S_RegisterSound`), playing
  positional audio (`trap_S_StartSound`), submitting a *high-level scene list* (`refdef_t`,
  `refEntity_t`, `poly_t`) rather than draw calls, drawing 2D pics/text (`trap_R_DrawStretchPic`),
  and asking the engine for collision traces (`trap_Trace`, `trap_PointContents`).
- **Strictly native internals**: the BSP renderer, OpenGL/Vulkan commands, audio mixer thread,
  window creation, OS sockets, and memory allocator never crossed the syscall boundary.

Descendants (`ioquake3`, Jedi Academy, Enemy Territory, Xonotic/QuakeC) kept the exact same
boundary — proving that a game can ship rich, portable, fast mods without exposing GPU command
buffers or raw OS pointers.

### 3.2 Precedent from other scripted and bytecode engines

| Engine / game | Scripting / VM layer | Key boundary lesson |
|---|---|---|
| **Unreal Engine 1–3** (`UnrealScript`) | Custom sandboxed bytecode VM (`UnrealVM`) | Game classes, state machines, and high-level actor/audio/FX triggers run in bytecode; rendering, collision, and tick orchestration stay C++. |
| **World of Warcraft / Factorio / Garry's Mod** | Sandboxed `Lua` / `LuaJIT` | Declarative UI frames, event subscriptions, and throttled/sandboxed APIs; engine owns rendering, networking, and deterministic C++ simulation loops. |
| **Roblox** (`Luau`) | Hardened typed `Lua` VM | Capability-gated APIs, immutable value types, no raw OS/GPU access, strict instance lifetime ownership. |
| **Creation Engine / Gamebryo** (Skyrim, Fallout 4, Oblivion) | `Papyrus` scripts + **SKSE / F4SE / OBSE** native extenders | High-level quest/AI scripting lives in a safe VM; when community modders need deep engine hooks or C++ libraries, they *explicitly opt into* an unsandboxed native DLL extender (accepting crash and security risk). |
| **GZDoom** (`ZScript`) / **DarkPlaces** (`QuakeC`) | Domain-specific bytecode | High-level actor state, custom HUD drawing, and math stay scripted while renderer backends and mixers remain native. |
| **Microsoft Flight Simulator / modern WASM-modded engines** | `WASM` + WASI-like host APIs | Cross-platform compiled C/C++/Rust gauges and systems running in isolated linear memory with narrow, versioned host import tables. |

**Recurring lesson across all of them:** expose **coarse handles, value records, events, and
declarative assets**; keep **hot inner loops, GPU command encoding, OS handles, thread pools, and
raw pointers** strictly native C++.

## 4. Engine API exposure matrix

The table below separates what future `Plugins/Scripting` bindings should expose from what WASI
already covers and what should remain strictly native C++.

| Module | Expose (high-level handle / value surface) | Covered by WASI / already shipped | Keep strictly native C++ |
|---|---|---|---|
| **`Elvavena`** | `LogBus` (severity-filtered log emit), `RuntimeSettings` / cvars (read/write with flags & validation), read-only `InputMap` action queries/events, optional `Profiler` scoped markers | Clocks, RNG, basic stdio (opt-in) | `JobGraph` worker threads & affinity, `CrashReporter` signal/SEH handlers, `DynamicLib` loader, raw OS sockets/event pollers, PMR allocator internals |
| **`Euphemy`** | `Localization` (`t()` / key lookup), scoped `Configuration` read/write (game config namespace), `SaveStorage` (`ESAV` atomic slot read/write), optional procedural `Noise` helpers | `PhysFS` VFS/preopens, CSPRNG/PRNG, whitelisted TCP/UDP/DNS/HTTP; `Binary` module already shipped for QuickJS | `FileWatcher` OS handles, raw `TlsDevice`/OpenSSL contexts, `MemoryMapped` files, `WebmStream` decoder internals, `.epak` archiver registration |
| **`Sepha`** | Read-only viewport/DPI/focus metrics; policy-gated requests for relative pointer lock, cursor preset, gamepad rumble, and clipboard | — | Native windows (`X11`/`XCB`/`Wayland`/`Win32`/`Cocoa`), `Kld::SystemWindowInfo`, IME/XIM internals, `AtSpiServer` bridge |
| **`Haruka`** | Handle-based clip loading (by PhysFS path), playback control (`play`/`stop`/volume/pitch/loop), 3D `AudioScene` emitters & listener, music streamers (`SoundStreamer`/`ModuleStreamer`), named `EffectSlot` presets | — | `PortAudioDevice` real-time callback thread, `Mixer` DSP inner loop, `AudioLock` mutex discipline (held inside host trampolines), `.mhr` HRTF internals, `AudioMemoryBudget` internals |
| **`Lotte`** | **2D GUI & Text**: `.lgui` loading, `ScreenStack`, `HudLayout`, `WorldHud`, MML labels, named `CustomShaderEffect` lookup (`findCustomEffect`) + shader params. **3D Scene (Q3 `cgame`-style)**: `SceneNodeId` handles, transforms, animation clips, `.lmesh`/`.lmodel`/`.lss`/custom `ShaderLibrary` names, lights/camera/skybox/debug draw, `LteScenePicking` ray queries | `JS::Delegate`, `Wasm::Delegate`, and header-only `WasmItemModel` already shipped | **All of Kaldi** (`GfxOp`, `CommandBuffer`, `Device`, backends, `ResourceFactory`, `FrameGraphExecutor`, `UploadScheduler`, `RenderPassScope`), raw GPU handles/pointers, `FontAtlas` uploads, `ShaderLibrary` mount setup |

**Boundary rules for any new binding:**

1. Pass opaque generation-tagged integer handles (`HostObjectRegistry` / `i64` handles or
   `externref`), never raw C++ pointers or `sizeof(T)` struct mirrors (\ref doc_embedding_surface
   §11–§16).
2. Accept virtual PhysFS paths validated by `Binary::validateSandboxPath()` — never raw OS paths.
3. Convert every C++ exception or script error at the trampoline boundary (`JS_Throw*` for
   QuickJS, `WASM::trap()` for WasmJIT); never unwind across a JIT or VM frame.
4. Keep bindings declared in `mh.scripting/1` JSON (`Tools/ScriptingGen`) or WIT/WITX
   (`wasmjit-bindings`) so both runtimes stay in lockstep.

## 5. How engine-vs-game seams come into play

Per \ref doc_sdk_roadmap §2.1, MhLib deliberately does **not** own genre-specific simulation:

- **Physics & collision:** `Lotte::Scene::ScenePhysics`
  ([`Lib/Lotte/Scene/LteScenePhysics.hpp`](../Lib/Lotte/Scene/LteScenePhysics.hpp)) is an
  abstract embedder seam (`attach`, `detach`, `step`, `sync`). Exposing rigid bodies, raycasts,
  triggers, or character controllers (Bullet, Jolt, PhysX, or custom math) to scripts/WASM is
  **the game developer's job**, not MhLib's.
- **World formats, ECS, AI, navmeshes, save schemas, gameplay netcode:** Owned by the game or
  optional plugins (`Plugins/`). Each game exposes its own domain APIs using MhLib's shared
  binding toolchain (`Tools/ScriptingGen`, `wasmjit-bindings`, `HostObjectRegistry`,
  `Wasm::Delegate`, `JS::Delegate`).
- **Deterministic simulation inside WASM:** A game can also choose to run its entire physics or
  gameplay simulation *inside* Tier 2 WebAssembly (like Quake 3's `qagame` running `pmove`
  inside `.qvm`) and cross into native C++ only for coarse `ScenePhysics` traces/impulses and
  scene-transform sync.

## 6. The canonical 3-tier scripting and modding architecture

Games built on MhLib can combine three clear trust/performance tiers. Tiers 1 and 2 ship in
`Plugins/Scripting`; Tier 3 is an optional, game-owned escape hatch.

| Tier | Runtime | Typical workload | Trust & sandbox | Performance & portability |
|---|---|---|---|---|
| **Tier 1 — High-level scripting** | **QuickJS** (TypeScript / ES modules) | Menus, HUD glue, quests, dialogue, tools, hot-reloadable UI logic | Sandboxed, GC-managed, PhysFS-only I/O, no raw OS/GPU access | Fast iteration; portable across all platforms |
| **Tier 2 — Sandboxed bytecode** | **WasmJIT** + WASI 0.1/0.2/0.3 | Gameplay ticks, AI, custom physics hooks, data models, community mods (C, C++, Rust, Zig, AssemblyScript) | Linear-memory isolation, PhysFS-only VFS, deny-by-default network whitelist, opt-in terminal sink | Near-native JIT speed; single binary runs cross-platform |
| **Tier 3 — Trusted native extensions** | Game-owned **`.so` / `.dll` loader** (`Elv::Util::DynamicLib` + versioned C ABI table) | **SKSE / F4SE / OBSE-equivalent** deep engine hooks, custom render backends, third-party native C/C++ libraries | **Unsandboxed** — full process access; accepts crash, ABI-break, and arbitrary-code security risks knowingly | Full native speed; platform- and compiler/ABI-specific |

### Security warning for Tier 3 (SKSE-style native plugins)

MhLib provides `Elv::Util::DynamicLib` as a general-purpose loader, but **never mandates** a
native mod loader. A game that opts to ship a Tier 3 extender (mirroring Skyrim's SKSE, Fallout's
F4SE, or Oblivion's OBSE) must treat loaded `.so`/`.dll` files as **fully trusted native code**:

- Version the C ABI struct explicitly (size + magic + API version) and refuse mismatched plugins.
- Make Tier 3 opt-in (disabled by default or behind an explicit user/player flag) and clearly
  label third-party native plugins as unsandboxed.
- Never allow untrusted remote content (e.g., server-pushed multiplayer mods) into Tier 3 — push
  downloadable/untrusted mods to Tier 1 or Tier 2.

## 7. Alternative embedded languages and WasmJIT's language-agnostic `HostBridge`

**`Plugins/Scripting` (`QuickJS` + `WasmJIT`) is the canonically recommended stack — and the
only scripting stack officially supported in-tree.** It is also **100% opt-in and non-mandatory**:
none of `Elvavena`, `Euphemy`, `Sepha`, `Haruka`, `Kaldi`, or `Lotte` links a scripting VM, so a
game built on MhLib is free to embed **Lua, LuaJIT, Luau, Ruby, CPython, MuJS**, or any other
language in place of (or alongside) QuickJS.

Crucially, **WasmJIT's interop layer is already language-agnostic** — it does not depend on
JavaScript or QuickJS at all. As documented in \ref prop_js_integration
([`WasmJIT/docs/proposals/JS_INTEGRATION.md`](../WasmJIT/docs/proposals/JS_INTEGRATION.md)
§6.4 and §6.8), `WASM::HostBridge` and `WASM::HostContinuationScheduler` expose only opaque
`void*` handles, scalar values, and generic lifecycle callbacks:

| Seam callback | QuickJS | Lua / LuaJIT | CPython | Ruby / MuJS |
|---|---|---|---|---|
| `references.retain` | `JS_DupValue` | `luaL_ref` | `Py_INCREF` | VM handle ref / root |
| `references.release` | `JS_FreeValue` | `luaL_unref` | `Py_DECREF` | VM handle unref |
| `references.equals` | `SameValue` | `rawequal` | pointer / `is` | object identity |
| Thunk dispatch | `JS_Call` | `lua_pcall` | `PyObject_Call` | VM protected call |
| `HostContinuationScheduler` | `Promise` microtask queue | coroutine resume loop | `asyncio` / task queue | Fiber / event loop |

Any alternative Tier 1 language plugged into this 3-tier ecosystem reuses:

1. **The same WasmJIT core & WASI 0.1/0.2/0.3 host** (`WasmBase/`, `WasiHost`), with zero changes
   to WasmJIT or any JIT backend.
2. **The same `mh.scripting/1` IR** (`Tools/ScriptingGen`) by adding one emitter targeting that
   language's C API.
3. **The same three safety invariants**: PhysFS-only I/O, trap-never-unwind (`WASM::trap()`), and
   a single owner per bridged reference value.

In-tree optional Tier-1 plugins built on top of `MhLib::ScriptingWasm` (separate from the
canonical `MhScripting` umbrella) demonstrate this architecture directly:

- **`MhScriptingLua`** (`Plugins/Scripting/Lua/`): one C-API codebase targeting either LuaJIT 2.1
  (default when detected) or Lua 5.4 (`-DMHLIB_LUA_FLAVOR=lua5.4`), with `io`/`os`/`package`/
  `debug`/`ffi`/`jit` disabled, binary bytecode rejected, PhysFS-only `require()`, and
  `LuaHostBridge`.
- **`MhScriptingRuby`** (`Plugins/Scripting/Ruby/`): system CRuby (`libruby`) using a
  once-per-process VM, isolated anonymous `Module` evaluation, shadowed `Kernel` methods, PhysFS
  `mh_require()`, and `RubyHostBridge`. (If per-VM isolation without CRuby's process-global VM is
  required, `mruby` can be vendored as a separate drop-in plugin.)
- **`MhScriptingPython`** (`Plugins/Scripting/Python/`): restricted CPython 3.x embed using
  isolated `PyConfig`, `sys.addaudithook`, a safe `__builtins__` subset, PhysFS `__import__`,
  dunder escape scanning, and `PythonHostBridge`. **Caveat:** CPython was never designed as a
  hardened adversarial sandbox, so use it for trusted/semi-trusted game scripts and tooling rather
  than untrusted multiplayer downloads (prefer QuickJS, WasmJIT, or sandboxed Lua for those).

## 8. References

- \ref doc_scripting — current `Sandbox` QuickJS + TypeScript architecture.
- \ref doc_wasi — sandboxed WASI 0.1, 0.2, and 0.3 host implementation.
- \ref doc_sdk_roadmap — settled engine-vs-game boundary (§2.1).
- \ref doc_tutorial_scripting — hands-on guide to `Plugins/Scripting` and `Tools/ScriptingGen`.
- \ref doc_gui_delegation — reverse C++ -> QuickJS / WasmJIT delegation contracts.
- \ref prop_js_integration — WasmJIT's language-agnostic `HostBridge` and `HostContinuationScheduler`
  (§6.4 and §6.8 explicitly cover QuickJS, MuJS, Lua, Python, and Ruby).
- \ref doc_embedding_surface — engine/embedder/tool/language ownership rules.
- \ref mod_scripting, \ref mod_scriptinggen, \ref mod_wasmjit — module pages.
- [`Lib/Lotte/Scene/LteScenePhysics.hpp`](../Lib/Lotte/Scene/LteScenePhysics.hpp) — the abstract
  physics embedder seam.
