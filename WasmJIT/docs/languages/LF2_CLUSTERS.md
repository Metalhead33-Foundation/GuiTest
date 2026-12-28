# LF-2 Cluster Reports {#lf2_clusters}

*Core-module studies across `S1`–`S5` and `L6`–`L12` coverage*

Status: `LF-2` consolidated report set — merges the former `LF2_S1_C_CPP.md`,
`LF2_S2_LLVM.md`, `LF2_S3_AS.md`, `LF2_S4_WASMGC.md`, `LF2_S5_GUEST_VMS.md`, and
`LF2_L6_L12.md` notes into one document. Engine commit: `9a7b539` (with `F1`,
`F2`/`LE-8`, and `F3a`–`F3d` subsequently closed). Toolchains, hashes, and full
transcripts live in [`LF2_EVIDENCE.md`](LF2_EVIDENCE.md); cross-language calling
and scalar-to-GC rules live in [`LF2_ABI_INTEROP.md`](LF2_ABI_INTEROP.md).

Audience: embedders choosing a core-module Wasm language, and `LF-3` reviewers.

## 1. Document map

| Section | Content |
|---|---|
| §2 | `S1` — C and C++ toolchains (`T01`–`T05`) |
| §3 | `S2` — LLVM-family languages (`T06`, `T07`, `T10`, `T33`) |
| §4 | `S3` — AssemblyScript and TypeScript (`T15`, `T30`) |
| §5 | `S4` — WasmGC languages (`T53`, `T20`, `T86`, `T70`) |
| §6 | `S5` — Guest scripting VMs (`T26`) |
| §7 | `L6`–`L12` — Go (`T09`), untested rows, and completeness roll-up |
| §8 | References |

## 2. `S1` — C/C++ Toolchain and ABI (`L1`)

All five arms pass the charter bar (exports through `Callable`, native host
import, single-agent contract, stated memory layout) after `F1` and `F2`/`LE-8`.

| Row | Arm | Size | Imports | Start-up | Verdict |
|---|---|---:|---:|---|---|
| `T02` | C, clang 23.1.4, `--target=wasm32`, `-nostdlib` | 468 B | 1 (`env.host_add`) | none | 🟩 **Green** |
| `T03` | C, wasi-sdk 34.0, `-mexec-model=reactor` | 60,189 B | 4 (`env.host_add` + 3 WASI) | `_initialize` | 🟩 **Green** |
| `T01` | C, Emscripten 6.0.13, `-sSTANDALONE_WASM=1`, `-O2` | 1,742 B | 3 (`env.host_add`, `proc_exit`, `fd_write`) | `_start` | 🟩 **Green** (after `F1`; was 🟨 yellow at `-O1`) |
| `T04` | C++, Emscripten 6.0.13, `--no-entry`, `-O2` | 11,613 B | 2 (`proc_exit`, `fd_write`) | `_initialize` | 🟩 **Green** (after `F1`) |
| `T05` | C++, wasi-sdk 34.0 with libc++ / `-fwasm-exceptions` | ~336 KB | 6 WASI + `env.host_add` | `_initialize` | 🟩 **Green** (after `F2`/`LE-8`) |

### Key findings

- **Reactor vs. command:** Embedders that call exports repeatedly should pick
  `-mexec-model=reactor` (wasi-sdk) or `--no-entry` (Emscripten) so
  `_initialize` runs constructors once without exiting through `proc_exit`.
- **Memory policy:** `T03`/`T05` declare a 4 GiB max so
  `MemoryAllocationPolicy::Reserved` keeps `memoryBase` stable. `T01`/`T04` emit
  a fixed 258-page memory (non-growable, never moves). `T02` is unbounded.
- **Cross-module linking (`T02`):** `t02_dep.wasm` exports `add`;
  `t02_caller.wasm` imports `dep.add` and returns `43` for `(19, 23)`.
- **`F1` (closed):** LibJIT's level-1 optimizer aborted on `-O2` Emscripten
  `_start`. LibJIT now defaults to level 0 (`WASMJIT_LIBJIT_OPT` opt-in) and
  reports `WASM.COMPILE.FUNCTION_FAILED` instead of aborting
  ([`LF2_DEEP_F1_BACKEND.md`](LF2_DEEP_F1_BACKEND.md)).
- **`F2` / `LE-8` (closed):** Default `clang++ -fwasm-exceptions` emits a
  skipping legacy `delegate` that the parser now rewrites via an escape block
  and one `exnref` local (`WASM.DECODE.LEGACY_EXCEPTIONS_REWRITTEN`);
  `-mllvm -wasm-use-legacy-eh=false` remains a smaller-output preference
  ([`LF2_DEEP_F2_EH.md`](LF2_DEEP_F2_EH.md)).
- **ABI note:** Scalar/pointer args are **A/B**; `exnref`/GC/resources are **C**.
  `T36` (`c4wa`) and `T94` (`xcc`) are fixture generators, not embedder
  toolchains.

## 3. `S2` — LLVM-Family Languages (`L2`)

| Row | Arm | Build flags | Size | Imports | Init / heap | Verdict |
|---|---|---|---:|---:|---|---|
| `T06` | Rust 1.99.1 (`wasm32-unknown-unknown`) | `-O --crate-type=cdylib` | 1,653,586 B | 1 (`env.host_add`) | none / `dlmalloc` (18 pages) | 🟩 **Green** |
| `T07` | Rust 1.99.1 (`wasm32-wasip1`) | `-O --crate-type=cdylib` | 2,167,021 B | 5 (1 `env` + 4 WASI) | `_start` optional / `dlmalloc` (17 pages) | 🟩 **Green** |
| `T10` | TinyGo 0.40.1 (`-target=wasi`) | `-opt=0` (avoids container `/tmp` `wasm-opt` bug) | 1,571,287 B | 7 WASI | exports work before `_start` (2 pages) | 🟩 **Green** |
| `T33` | Zig 0.15.2 (`wasm32-freestanding`) | `-O ReleaseSmall -fno-entry -rdynamic` | 108 B | 0 | none / no allocator (16 pages) | 🟩 **Green** |

- **Load-bearing flags:** Zig requires `-rdynamic` (without it `export fn` is
  stripped to a 36-byte empty module). TinyGo requires Go <= 1.25 for its driver.
- **Rust caveats:** Tested with `panic=abort`; `panic=unwind` was not run and
  would exercise the EH rewrite path. All four arms declare a 4 GiB max
  (`MemoryAllocationPolicy::Reserved` usable) and need zero engine patches.
- **ABI note:** **A/B** for scalars and linear-memory pointers; language runtime
  ownership stays guest-side. `T34` (Ada), `T38` (Crystal), `T39` (D), `T56`
  (Pascal), `T72` (Swift), and `T88` (Nim) share this cluster and are untested
  (see §7).

## 4. `S3` — AssemblyScript and TypeScript (`L3`)

| Row | Arm | Verdict |
|---|---|---|
| `T15` | AssemblyScript 0.28.19 (`asc --runtime stub --optimize`) | 🟩 **Green** |
| `T30` | TypeScript via AssemblyScript | 🟩 **Green** (by inheritance from `T15`) |

```sh
asc index.ts -o t15_as.wasm --optimize --runtime stub --noAssert --initialMemory 1
```

- **Minimal artifact:** `t15_as.wasm` is **144 bytes**, 1 import
  (`env.host_add`), 5 exports, 1 initial page (4 GiB max, `Reserved` usable),
  no start function. Real game modules typically use `--runtime incremental`
  (default), bundling a guest-side TLSF allocator and incremental collector —
  still zero host services required.
- **Harness coverage:** `WasmJIT/Test/wasm/*.ts` exercises UTF-16 string, array,
  and cached-handle marshalling against native imports on every test run.
- **MhLib recommendation:** AssemblyScript is MhLib's canonical recommended
  source language for QVM-style WebAssembly game modules because it shares
  TypeScript syntax with Tier-1 QuickJS scripts while compiling to tiny
  standalone core modules (see `\ref doc_tutorial_scripting`).
- **ABI note:** **A** at scalars, **B** at UTF-16 strings/arrays (host must know
  the guest allocator convention); AS-managed objects are linear-memory objects,
  not WasmGC references.

## 5. `S4` — WasmGC Languages (`L4`)

| Row | Arm | Size | Imports | Verdict |
|---|---|---:|---:|---|
| `T53` | Kotlin/Wasm 2.4.21, `wasmWasi` | 614,799 B | 3 WASI (`fd_write`, `poll_oneoff`, `random_get`) | 🟩 **Green** (after `F3a`–`F3d`) |
| `T53` | Kotlin/Wasm 2.4.21, `wasmJs` | 620,331 B | 696 (`js_code`, `wasm:js-string`, externref globals) | 🟥 **Red** (JS-host contract by construction) |
| `T20` | Dart 3.13.7, `dart compile wasm --standalone` | 15,768 B | 10 (`dart:*` JS-glue imports) | 🟨 **Yellow** (`F3a` & `F2` passed; blocked by canonical-type-ref issue + JS glue) |
| `T86` | MoonBit 0.1.20261028, `--target wasm-gc --release` | 359 B | 1 (`spectest.print_char`) | 🟩 **Green** (after `F3a`–`F3d`) |
| `T70` | Scheme (Guile Hoot) | — | — | Not run (no toolchain) |

- **Kotlin/Wasm (`wasmWasi`):** Declares `(memory 0)` with 0 initial pages and a
  start function (`$_initializeModule`); exports (`add`, `answer`, `throwCatch`)
  and guest `try`/`catch` run cleanly once `F3` is fixed. Use `wasmWasi`, never
  `wasmJs`, for non-browser hosts (hosting `wasmJs`'s 696 JS-string imports is a
  non-goal per [`../proposals/JS_INTEGRATION.md`](../proposals/JS_INTEGRATION.md) `JS3`).
- **Dart (`T20`):** User code cannot declare arbitrary exports
  (`@pragma('wasm:export')` is internal-only); `$invokeMain` is the lone export.
  After `F3a` and legacy-EH rewriting, loading hits
  `canonical type reference is not declared by this module`
  ([`LF2_DEEP_F3_GC.md`](LF2_DEEP_F3_GC.md) §8), and `dart:*` string interop
  remains a substantial shim.
- **MoonBit (`T86`):** 359-byte `wasm-gc` module; `_start` prints `Hello` via
  `spectest.print_char` with no start-up allocation overhead.
- **`F3` (`F3a`–`F3d`, closed):** Fixed missing bottom-type subtyping
  (`nullref <: (ref null $b)`), dormant `memberIndex` equality in
  `CanonHeapType::operator==`, packed `struct.new` operand typing, and reference
  parameter ownership (`LF2_DEEP_F3_GC.md`).
- **ABI note:** Scalar exports stay simple, but managed WasmGC objects, strings,
  `externref`, and exceptions are **C** adapters.

## 6. `S5` — Guest Scripting VMs (`L5`)

| Row | Arm | Size | Imports | Verdict |
|---|---|---:|---:|---|
| `T26` | Lua 5.4.8, wasi-sdk 34.0 (reactor) | 602,204 B | 18 (`env.host_add` + 17 WASI) | 🟩 **Green** |

- **Build flags:** `--target=wasm32-wasip1 -O2 -mexec-model=reactor -D_WASI_EMULATED_SIGNAL -D_WASI_EMULATED_PROCESS_CLOCKS -fwasm-exceptions -mllvm -wasm-enable-sjlj`
  plus two libc stubs (`tmpfile` -> `NULL`, `system` -> `-1`).
- **Error path:** `setjmp`/`longjmp` lowers through legacy `try`, accepted by
  default recovery (`WASM.DECODE.LEGACY_EXCEPTIONS_REWRITTEN`).
- **Verified calls:** `lua_answer` -> `42`, `lua_run("return 6*7")` -> `42`,
  `lua_host` (Lua calling registered `env.host_add`) -> `42`, `lua_print` ->
  `hello from Lua Lua 5.4`. Memory starts at 2 pages, max 4 GiB (`Reserved`
  usable).
- **Untested siblings:** `T35` (Berry), `T43` (Janet), `T60` (MicroPython),
  `T67` (mruby) — see §7.

## 7. `L6`–`L12` — Go (`T09`), Untested Rows, and Roll-Up

### 7.1 `L8` — `T09` Go 1.27.3 on `wasip1` (🟩 Green)

```sh
GOOS=wasip1 GOARCH=wasm go build -o t09_go.wasm .                          # command (_start)
GOOS=wasip1 GOARCH=wasm go build -buildmode=c-shared -o t09_go_lib.wasm .  # reactor (_initialize)
```

- **Reactor contract:** `_initialize` **must** run before any
  `//go:wasmexport` call (otherwise Go aborts with
  `runtime: wasmexport function called before runtime initialization`).
- **Measured shape:** 16 WASI imports, 45 initial pages (**2.9 MB**) after
  `_initialize`, 4 GiB max (`Reserved` usable). `via_host(19, 23)` -> `42` and
  cross-module `call_dep(19, 23)` -> `43` both pass.
- **`T08` (`GOOS=js`)** remains `K2` killed (`wasm_exec.js` is the runtime).

### 7.2 Untested rows and clusters without charters

No row below carries a verdict. Install sites and emitted module shapes
(`wasip1`, `bare`, `js-host`) are catalogued in [`TOOLCHAINS.md`](TOOLCHAINS.md).

| Group | Rows | Reason not run | What would start it |
|---|---|---|---|
| `L1` fixtures | `T36` (`c4wa`), `T94` (`xcc`) | Fixture generators, not embedder toolchains | A `T3` requester |
| `L2` untested | `T34` (Ada), `T38` (Crystal), `T39` (D), `T56` (Pascal), `T72` (Swift), `T88` (Nim) | Toolchains absent (`T38` Crystal is a POC PR / suspected kill) | Install toolchain, then a `C3` arm |
| `L4` untested | `T70` (Guile Hoot) | Toolchain absent | Install Hoot |
| `L5` untested | `T35` (Berry), `T43` (Janet), `T60` (MicroPython), `T67` (mruby) | Not built (`T60` cheapest after Lua) | wasi-sdk source build (~1 day) |
| `L6` JS-hosted | 15 rows (`T47`, `T49`, `T50`, `T54`, `T57`, `T58`, `T61`, `T62`, `T64`–`T66`, `T68`, `T69`, `T71`, `T73`) | No charter/toolchain; `S4` `wasmJs` shows the cost | Charter + shim budget |
| `L7` .NET / Java | `T14`, `T44` (TeaVM), `T45` (JWebAssembly), `T48` (+ `K2` kills `T11`–`T13`, `T46`) | No .NET/Java toolchain installed for `LF-2` (C# was later tested as a component in [`LF4_ARMS.md`](LF4_ARMS.md)) | Toolchain + `C3` arm; avoid JS-hosted wrappers (GraalVM Web Image, CheerpJ) |
| `L9` thread-heavy | `T83` (GHC), `T84` (Julia), `T89` (OCaml) | `Single` contract + no toolchain | Toolchain + single-agent mode |
| `L10` small/self-hosted | 20 rows | No `T3` requester | Requester |
| `L11` domain-specific | 9 rows (`T23` LabVIEW suspected kill) | Intended-use mismatch | Domain requester |
| `L12` emitters/interpreters | 17 rows (`T42` Elixir suspected kill) | Emit/interpret rather than compile user code | Maintained release |

### 7.3 Completeness roll-up

| Count | Meaning |
|---:|---|
| 97 | Non-killed triage rows (102 minus 5 `K2` kills) |
| 15 | Rows with a colour verdict (`T01`–`T07`, `T09`, `T10`, `T15`, `T20`, `T26`, `T33`, `T53`, `T86`) |
| 16 | Arms run (`T53` Kotlin built for both `wasmWasi` and `wasmJs`) |
| 82 | Rows with named dispositions (81 above + `T30` TypeScript tested by inheritance from `T15`) |

## 8. References

- [`LF2_INDEX.md`](LF2_INDEX.md) — `LF-2` commissioning, bar, and verdict summary.
- [`LF2_EVIDENCE.md`](LF2_EVIDENCE.md) — pinned toolchains, SHA-256 hashes, and raw transcripts.
- [`LF2_ABI_INTEROP.md`](LF2_ABI_INTEROP.md) — A/B/C interop matrix and call directions.
- [`LF2_DEEP_F1_BACKEND.md`](LF2_DEEP_F1_BACKEND.md), [`LF2_DEEP_F2_EH.md`](LF2_DEEP_F2_EH.md), [`LF2_DEEP_F3_GC.md`](LF2_DEEP_F3_GC.md) — engine findings `F1`–`F3`.
- [`TOOLCHAINS.md`](TOOLCHAINS.md) — install map for untested rows (including Java/TeaVM/JWebAssembly).
- [`LF4_ARMS.md`](LF4_ARMS.md) — WIT Component Model counterpart.
- [`TRIAGE.md`](TRIAGE.md), [`CLUSTERING.md`](CLUSTERING.md), [`CHARTERS.md`](CHARTERS.md) — `LF-1` inputs.
- [`../EMBEDDING_SURFACE.md`](../EMBEDDING_SURFACE.md) §11, [`../SAFETY.md`](../SAFETY.md), [`../proposals/MEMORY_PROVIDER.md`](../proposals/MEMORY_PROVIDER.md).
