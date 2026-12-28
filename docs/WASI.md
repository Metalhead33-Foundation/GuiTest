# WASI Support {#doc_wasi}

*Sandboxed WASI 0.1 (`wasi_snapshot_preview1`), 0.2 (Preview 2), and 0.3 (Preview 3) in `Plugins/Scripting`*

Status: reference — Implemented in `Plugins/Scripting/Wasm/Wasi/` over WasmJIT's core runtime
and Component Model engine, with all binding signatures generated at build time from checked-in
WITX and WIT definitions using `wasmjit-bindings`.

## 1. Security Model (Deny-by-Default)

All three WASI previews share one `Mh::Scripting::Wasm::WasiHostCore` configured by `WasiConfig`:

| Capability | Default | How an embedder opts in |
|---|---|---|
| Filesystem / IO | Empty (no preopens) | Supply a `PhysFS::System*` (`Binary::requirePhysFs` rejects any non-PhysFS `Elv::Io::System`) and explicit `WasiPreopen` entries mapping guest paths to PhysFS roots with per-preopen `readOnly` flags. Path traversal (`..`) and escapes outside the preopen root are rejected across 0.1, 0.2, and 0.3. |
| Networking (DNS, TCP, UDP, HTTP) | Deny all | Populate `WasiNetworkPolicy` with explicit `WasiNetworkRule` entries (host, wildcard suffix `*.example.com`, IP literal, or CIDR), port ranges, protocol flags, and DNS allow-list patterns (or loopback convenience helpers). Both hostname and resolved IP address are checked to defend against DNS rebinding. |
| Terminal / stdio | Disabled | Pass a concrete `std::shared_ptr<WasiTerminalSink>` (for example `WasiBufferTerminalSink`) in `WasiConfig::terminalSink`. When null, `stdin`/`stdout`/`stderr` and `wasi:cli/terminal-*` APIs are disabled and never touch host stdio. |

## 2. Architecture

| Layer | Files | Purpose |
|---|---|---|
| Policy | `Plugins/Scripting/Wasm/Wasi/WasiPolicy.{hpp,cpp}` | `WasiTerminalSink`, `WasiBufferTerminalSink`, `WasiNetworkRule`, `WasiNetworkPolicy`, `WasiPreopen`, `WasiConfig`. |
| Shared core | `Plugins/Scripting/Wasm/Wasi/WasiHostCore.{hpp,cpp}` | PhysFS virtual filesystem (with `MemoryDevice` buffering for writable files), whitelisted TCP/UDP/DNS/HTTP (TLS via `Euph::Io::TlsConfig`), monotonic/wall clocks and timezone, OS CSPRNG (`Euph::Io::RandomDevice`) + `Elv::Util::Rng`, opt-in terminal sink, and exit state tracking. |
| Preview 1 | `Plugins/Scripting/Wasm/Wasi/WasiPreview1.{hpp,cpp}` | Full `wasi_snapshot_preview1` C-ABI host imports using `Elv::Io::DataStream<Elv::Util::Endian::Little>` over `ConstBufferDevice`/`StaticBufferWrapper`, registered via generated `wasmjit_wasi_snapshot_preview1_register_imports`. |
| Preview 2 | `Plugins/Scripting/Wasm/Wasi/WasiPreview2.{hpp,cpp}` | Component Model host covering `wasi:io/{error,poll,streams}`, `wasi:clocks/*`, `wasi:random/*`, `wasi:cli/*`, `wasi:filesystem/{types,preopens}`, `wasi:sockets/*`, and `wasi:http/{types,outgoing-handler}` with canonical version aliases (`""`, `@0.2.0`..`@0.2.6`) and `wasi:preview2/<iface>@0.2.0`. |
| Preview 3 | `Plugins/Scripting/Wasm/Wasi/WasiPreview3.{hpp,cpp}` | Async Component Model host with host-owned stream/future endpoints covering `wasi:clocks/{monotonic-clock,wall-clock,timezone}`, `wasi:random/*`, `wasi:cli/*`, `wasi:filesystem/{types,preopens}`, `wasi:sockets/{types,ip-name-lookup}`, and `wasi:http/{types,client}` with aliases (`""`, `@0.3.0`, `@0.3.0-rc-2025-09-16`) and `wasi:preview3/<iface>@0.3.0`. |
| Facade | `Plugins/Scripting/Wasm/Wasi/WasiHost.{hpp,cpp}` | Single embedder object exposing `attachPreview1()`, `attachPreview2()`, `attachPreview3()`, and `attachAllComponents()`. |

## 3. Build-Time Binding Generation (`wasmjit-bindings`)

`Plugins/Scripting/CMakeLists.txt` runs `wasmjit-bindings` as part of `MhScriptingWasiGen` into
`${CMAKE_CURRENT_BINARY_DIR}/generated/wasi/`:

| Preview | Source | Emitter | Generated Header |
|---|---|---|---|
| 0.1 | `Plugins/Scripting/Wasm/Wasi/wit/preview1/wasi_snapshot_preview1.witx` | `cpp-typedefs` | `wasi_preview1_generated.hpp` |
| 0.2 | `Plugins/Scripting/Wasm/Wasi/wit/preview2/wasi-preview2.wit` | `cpp-component-signatures` | `wasi_preview2_generated.hpp` |
| 0.3 | `Plugins/Scripting/Wasm/Wasi/wit/preview3/wasi-preview3.wit` | `cpp-component-signatures` | `wasi_preview3_generated.hpp` |

Single-file `.witx`/`.wit` specifications keep `wasm-tools component wit --json` fully offline.
`WasiPreview2Host::verifyBindings()` and `WasiPreview3Host::verifyBindings()` call each generated
header's `verifyInterfaceBindings()` helper to guarantee every declared function is registered.

## 4. Guest Languages and the Component Model

WASI Preview 1 (`wasi_snapshot_preview1`) targets core linear-memory modules, while Preview 2 and
Preview 3 target WIT components (\ref prop_component_model). **AssemblyScript** is MhLib's
canonical recommended language for game modules, though any Wasm-targeting toolchain works
(\ref doc_language_feasibility, \ref languages_index):

| WASI target | Recommended / verified guest toolchains | Evidence |
|---|---|---|
| Preview 1 (core) | AssemblyScript (recommended), C/C++ (`clang`, `wasi-sdk`, Emscripten), Rust (`wasm32-wasip1`), TinyGo, Go (`-buildmode=c-shared`), Zig (freestanding), Kotlin/Wasm (`wasmWasi`), Lua 5.4 | \ref lf2_clusters |
| Preview 2 / 3 (component) | Rust (`wasm32-wasip2`), C/C++ (`wit-bindgen`), C# (`componentize-dotnet`), Go (`componentize-go`), TinyGo (`-target=wasip2`), MoonBit (`wit-bindgen moonbit`) | \ref lf4_arms |

For engine concepts WASI does not cover (GUI, audio, scenes, input, cvars), pair WASI with
`mh.scripting/1` descriptors and host-registered Synthetic Objects (\ref prop_synthetic_objects);
see \ref doc_tutorial_scripting §5 for the Quake 3 QVM (`game` / `cgame` / `ui`) split.

## 5. Verification

`UnitTests/tests/scripting/ScriptingWasiTests.cpp` covers:

- `[scripting][wasi]`: PhysFS-only enforcement, deny-by-default networking, wildcard DNS, port
  ranges, and opt-in terminal sink behavior.
- `[scripting][wasi][preview1]`: live `.wasm` execution via `WASM::Runtime::create("sljit")`
  covering args, environment, clocks, random, `proc_exit` trap, nested PhysFS VFS lifecycle,
  traversal escape rejection, and whitelisted loopback TCP sockets.
- `[scripting][wasi][preview2]`: `verifyBindings()`, CLI/clocks/random/io streams, nested PhysFS
  directories, traversal rejection, denied TCP connect, and whitelisted loopback HTTP requests.
- `[scripting][wasi][preview3]`: `verifyBindings()`, async clocks (`wait-for`, `timezone`),
  random, opt-in stdout streams, PhysFS streams + traversal rejection, denied DNS, and whitelisted
  loopback HTTP requests.

## References

- \ref mod_scripting — `Plugins/Scripting` (`QuickJS/`, `Binary/`, `Wasm/`, `Wasm/Wasi/`), 3-tier modding model, WASI boundary, and language-agnostic `HostBridge`.
- \ref doc_tutorial_scripting — QVM module split, AssemblyScript + polyglot Wasm guide, and `ScriptingGen` setup.
- \ref doc_scripting — scripting architecture and verification commands.
- \ref mod_wasmjit — WasmJIT runtime, Component Model engine, and `wasmjit-bindings`.
- \ref prop_component_model — WIT, Canonical ABI, and Component Model design.
- \ref prop_synthetic_objects — host-registered Synthetic Objects for non-WASI engine APIs.
- \ref doc_language_feasibility and \ref languages_index — feasibility charter, core studies (\ref lf2_clusters), and component arms (\ref lf4_arms).
- [`../Plugins/Scripting/Wasm/Wasi/WasiHost.hpp`](../Plugins/Scripting/Wasm/Wasi/WasiHost.hpp) —
  unified WASI host facade.
- [`../Plugins/Scripting/Wasm/Wasi/WasiPolicy.hpp`](../Plugins/Scripting/Wasm/Wasi/WasiPolicy.hpp) —
  security policies and opt-in terminal sink.
