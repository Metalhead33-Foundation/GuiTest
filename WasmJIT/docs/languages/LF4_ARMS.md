# LF-4 Component Arm Reports {#lf4_arms}

*Component-model studies for C#, C/C++, Go, TinyGo, Rust, and MoonBit*

Status: `LF-4` consolidated report set — merges the former `LF4_S1_DOTNET.md`,
`LF4_S2_C_CPP.md`, `LF4_S3_GO_TINYGO.md`, `LF4_S4_RUST.md`, and
`LF4_S5_MOONBIT.md` notes into one document. All arms implement the
`docs:adder/add@0.1.0` world (`add: func(x: u32, y: u32) -> u32`), pass
`wasm-tools validate --features all`, and return `add(20, 22) = 42` through
`WASM::Runtime::loadComponentFile` -> `instantiateComponent` ->
`exportedInstance` -> `callValues` after `GAP-20`–`GAP-25` were closed
([`LF4_INDEX.md`](LF4_INDEX.md) §4.4).

> **WASI host note:** In standalone WasmJIT, WASI 0.2 interfaces remain
> host-provided (tested against the hermetic fixture host). In MhLib,
> `Plugins/Scripting/Wasm/Wasi/` (`\ref doc_wasi`) provides sandboxed,
> deny-by-default WASI 0.1, 0.2, and 0.3 hosts over PhysFS.

Audience: embedders loading WIT components from polyglot toolchains, and `LF-3`
reviewers.

## 1. Document map

| Section | Content |
|---|---|
| §2 | Summary comparison of all 8 arms |
| §3 | `S1` — C# (`componentize-dotnet`) |
| §4 | `S2` — C and C++ (`wasi-sdk` 34.0 + `wit-bindgen`) |
| §5 | `S3` — Go (`componentize-go`) and TinyGo (`-target=wasip2`) |
| §6 | `S4` — Rust (`wasm32-wasip2`) |
| §7 | `S5` — MoonBit (`wit-bindgen moonbit`) |
| §8 | Shared open scope |
| §9 | References |

## 2. Summary table

| Arm | Language / toolchain | Size (B) | WIT imports | Verdict |
|---|---|---:|---:|---|
| `S1` | C# (`componentize-dotnet`, NativeAOT-LLVM) | 2,227,102 | 18 (WASI 0.2.6) | 🟩 **Green** (after `GAP-20`, `GAP-21`, `GAP-24`) |
| `S2` | C (`wasi-sdk` 34.0, `wit-bindgen c`, no libc) | 50,626 | 0 | 🟩 **Green** |
| `S2` | C++ (`wasi-sdk` 34.0, `wit-bindgen cpp`, no libc) | 50,670 | 0 | 🟩 **Green** |
| `S2` | C + `printf` (`wasi-sdk` 34.0, wasi-libc) | 274,861 | 13 (WASI 0.2.12) | 🟩 **Green** (after `GAP-20`, `GAP-21`, `GAP-24`) |
| `S3` | Go 1.27.4 (`componentize-go` 0.4.2) | 2,524,500 | 18 (WASI 0.2.12) | 🟩 **Green** (after `GAP-20`, `GAP-22`, `GAP-25`) |
| `S3` | TinyGo 0.40.1 (`-target=wasip2`) | 22,207 | 4 (WASI 0.2.0) | 🟩 **Green** (after `GAP-20`, `GAP-24`) |
| `S4` | Rust 1.99.1 (`wasm32-wasip2`, `wit-bindgen` 0.63.0) | 13,719 | 0 | 🟩 **Green** |
| `S5` | MoonBit 0.1.20261028 (`wit-bindgen moonbit` 0.63.0) | 3,236 | 0 | 🟩 **Green** |

## 3. `S1` — C# through `componentize-dotnet`

- **Build:** `dotnet new componentize.wasi.cli -o adder` with
  `<OutputType>Library</OutputType>` and
  `<Wit Update="wit/component.wit" World="example" />` inside `<Project>`,
  then `dotnet build -c Release`.
- **Guide drift (wit-bindgen 0.58.0):** Implement `AddExportsImpl : IAddExports`
  under `ExampleWorld.wit.Exports.docs.adder.v0_1_0` rather than `AddImpl : IAdd`.
- **Artifact:** `2,227,102 B`, SHA-256
  `9e60c4b176ce290a4e0f186c0da3573da910b862d24cc35cd47d604eb9b03938`,
  1 `canon lift`, 25 `canon lower`s, 6 resource drops.
- **Imports:** 18 WASI 0.2.6 interfaces from the NativeAOT runtime
  (`wasi:io/{poll,error,streams}`, `wasi:clocks/*`, `wasi:cli/*`,
  `wasi:filesystem/{types,preopens}`, `wasi:random/random`).
- **History:** Formerly blocked by `GAP-20` (64-bit flat slot over-count) and
  `GAP-21` (aliased imported functions); now 🟩 **Green** with a WASI 0.2 host.
- **Not tested:** Strings/lists/records/resources beyond `u32`, `wac plug`
  composition of `hostapp`, and size trimming.

## 4. `S2` — C and C++ through wasi-sdk

```sh
wit-bindgen c   wit/component.wit --out-dir gen
wit-bindgen cpp wit/component.wit --out-dir gen
wasm32-wasip2-clang   -mexec-model=reactor -O2 component.c   gen/adder.c   gen/adder_component_type.o -o adder.wasm
wasm32-wasip2-clang++ -mexec-model=reactor -O2 component.cpp gen/adder.cpp gen/adder_component_type.o -o adder.wasm
```

- **Import-free arms:** C (`50,626 B`, SHA-256
  `96d7513337d3c97bb2689d763e38cb9ea7a199690788f7c17c81bf5cb7a0dfd1`) and C++
  (`50,670 B`, SHA-256
  `0d3e5bd137189bd1389c0b0f0c7dcd765b81b5d11f307b4cd369259203673ab7`) emit one
  core module, one memory, and one bare `canon lift` with **0** WIT imports.
- **Control arm (`s2-c-libc`):** Adding one `printf(...)` grows the artifact to
  `274,861 B` and pulls in 13 WASI 0.2.12 interfaces (`wasi:io/*`, `wasi:cli/*`,
  `wasi:clocks/*`). That single change demonstrates why a WASI 0.2 host shim is
  the boundary between import-free and standard-library components.
- **Not tested:** Strings/lists/records/`realloc`, the older
  `wasm32-wasip1` + `wasm-tools component new --adapt` path, and C++ with full
  `libc++`.

## 5. `S3` — Go and TinyGo

### 5.1 Go (`componentize-go` 0.4.2, Go 1.27.4)

```sh
componentize-go --world adder bindings
go mod tidy
componentize-go build
```

- **Artifact:** `2,524,500 B`, SHA-256
  `d53945a962544106113c411e27b527c1d04252fa4912a5131dac406912621d4e`, 18 WASI
  0.2.12 interfaces.
- **Fixes required (closed):** `GAP-20`, `GAP-22` (preview1 adapter memory
  limits comparison: `(memory 0)` vs. 36-page instance), and `GAP-25`
  (eliminated double-marshalling of indirect lowered results, which had called
  Go's non-re-entrant `cabi_realloc` twice).

### 5.2 TinyGo 0.40.1 (`-target=wasip2`)

```sh
tinygo build -target=wasip2 -no-debug -o adder.wasm \
    --wit-package docs:adder@0.1.0.wasm --wit-world adder main.go
```

- **Artifact:** `22,207 B`, SHA-256
  `db22255abdcb6c9ea502e8a9ffc191102bfd49b8ff39bb1132b6a60e6520cb2c`, only 4 WASI
  0.2.0 interfaces (`wasi:io/error`, `wasi:io/streams`, `wasi:cli/stdout`,
  `wasi:random/random`).
- **Toolchain constraints:** The world must include `wasi:cli/imports@0.2.0`
  (with `deps/` copied from TinyGo's `lib/wasi-cli/wit`), and building requires
  `GOTOOLCHAIN=go1.25.6` with the generated `go.mod` downgraded from `1.27.4`.
  Upstream warns that TinyGo's component tooling is currently unmaintained.

## 6. `S4` — Rust through `wasm32-wasip2`

```sh
cargo new --lib adder   # crate-type = ["cdylib"], wit-bindgen = "0.63.0"
cargo build --target wasm32-wasip2 --release
```

- **Artifact:** `13,719 B`, SHA-256
  `94b05bf7e2c721a3d8456565419efdcd53a80c77cd99a43db6c1ac8b5bcd8e96`, **0** WIT
  imports (no `component new` step or adapter needed; supersedes
  `cargo-component`).
- **Snippet note:** Inside `mod bindings { wit_bindgen::generate!(...); }`, add
  `use super::AdderComponent;` before `export!(AdderComponent);` to avoid
  `E0425`.

## 7. `S5` — MoonBit

```sh
wit-bindgen moonbit wit/world.wit --out-dir . --derive-eq --derive-show --derive-error
moon build --release
wasm-tools component embed wit _build/wasm/release/build/gen/gen.wasm --encoding utf16 --output adder.core.wasm
wasm-tools component new adder.core.wasm --output adder.component.wasm
```

- **Artifact:** `3,236 B`, SHA-256
  `662c80a97a43e6b44bd0ce5cd3cca3e2e8f3d48ce89b37a79777344afe5e176f`, **0** WIT
  imports — smallest component artifact in the study.
- **Guide drifts (`wit-bindgen` 0.63.0, MoonBit 0.1.20261028):** Uses
  `moon.mod`/`moon.pkg` (not `.json`), `_build/...` (not `target/...`), and
  declares `pub fn add` in `gen/interface/docs/adder/add/top.mbt` implemented in
  a sibling `stub.mbt`. `--encoding utf16` is MoonBit's WIT convention.

## 8. Shared open scope

- All eight arms test the scalar `(u32, u32) -> u32` `adder` world; Canonical
  ABI lifting of strings, lists, records, options/results, and custom resources
  is tested separately in WasmJIT's component test suite rather than these arms.
- Performance, start-up latency, and binary size trimming are out of scope.

## 9. References

- [`LF4_INDEX.md`](LF4_INDEX.md) — `LF-4` verdicts, protocol, and `GAP-20`–`GAP-25`.
- [`LF4_EVIDENCE.md`](LF4_EVIDENCE.md) — pinned toolchains, transcripts, and runner.
- [`LF2_CLUSTERS.md`](LF2_CLUSTERS.md) — core-module counterpart studies (`S1`–`S5`, `T09`).
- [`../proposals/COMPONENT_MODEL.md`](../proposals/COMPONENT_MODEL.md) — WIT, Canonical ABI, and `CM-*` status.
- [`../ABI.md`](../ABI.md) — host/guest vocabulary and core `Callable` ABI.
- [`../SCOPE.md`](../SCOPE.md) §3 — standalone WasmJIT boundary vs. embedder WASI.
- Upstream guides (retrieved 2026-11-16): [C#](https://component-model.bytecodealliance.org/language-support/building-a-simple-component/csharp.html), [C/C++](https://component-model.bytecodealliance.org/language-support/building-a-simple-component/c.html), [Go](https://component-model.bytecodealliance.org/language-support/building-a-simple-component/go.html), [TinyGo](https://component-model.bytecodealliance.org/language-support/building-a-simple-component/tinygo.html), [Rust](https://component-model.bytecodealliance.org/language-support/building-a-simple-component/rust.html), [MoonBit](https://component-model.bytecodealliance.org/language-support/building-a-simple-component/moonbit.html).
