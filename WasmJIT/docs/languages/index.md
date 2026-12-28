# Language Support {#languages_index}

*The `LF-1` Screen and the `LF-2` Studies*

Status: study report set. The notes without an `LF2_`
prefix are the **output of `LF-1`**, the pre-feasibility / scoping study defined in
[`LANGUAGE_FEASIBILITY.md`](../LANGUAGE_FEASIBILITY.md) §7: they screen the whole
canonical candidate list on three axes, cluster the candidates by shared blocker,
record trigger conditions, write one charter per recommended cluster, and list what
is deliberately **not** studied. The `LF2_*` notes are the commissioned full
studies of [`CHARTERS.md`](CHARTERS.md), and the `LF4_*` notes are their
component-model counterpart.

**The `LF-1` notes carry no verdict.** No `LF-1` row is 🟩 green, 🟨 yellow or 🟥 red, no
language is declared supported or unsupported, and nothing in the screen is a
promise to an embedder. Colour is a full-study (`LF-2`) output, and it lives in
the `LF2_*` notes now in this folder; support is a milestone decision (`LF-3`).
What the screen does say, per candidate, is which architectural friction is most
likely to bite, which other languages share it, what a full study would have to
answer, what it would cost, and what would make it worth running — which is
`LF-1`'s acceptance sentence
([`LANGUAGE_FEASIBILITY.md`](../LANGUAGE_FEASIBILITY.md) §2.1).

Audience: anyone asking "can I write this in language X?" and wanting the honest
state of the evidence; anyone commissioning or reviewing an `LF-2` charter; and
the next person who is tempted to answer the question from a blog post.

## 1. Document map

| Section | Question it answers |
|---|---|
| §2 | Which notes make up the set, and in what order are they read? |
| §3 | What was the screen measured against, and what is the evidence base? |
| §4 | What may a reader *not* conclude from this folder? |
| §5 | Where do the study rows sit in the plan, and what is next? |
| §6 | References |

## 2. The notes

| Note | What it holds |
|---|---|
| \subpage lf_triage | **The screen.** The method, the evidence tiers, the bottleneck vocabulary, and one evidence-tiered row per *(language, toolchain)* pair — with its axes, cost, cluster and trigger. |
| \subpage lf_clustering | **The map.** `L1`–`L12`: why each group is one study (or is not), the trigger conditions (`T1`–`T3`), the five-cluster shortlist and the "don't study" list. |
| \subpage lf_charters | **The commissionable units.** One charter per shortlisted cluster: scope, pinned candidates, questions, the bar for "feasible", the budget cap, the deliverable, the stop conditions, owner and date. |
| \subpage lf_evidence | **The receipts.** Every external source with its retrieval date and tier, the in-repo evidence it leans on, and — explicitly — what was *not* verified. |
| \subpage lf2_index | **The `LF-2` set.** The commissioned full studies: the verdict table, the three engine findings, the budget, and the reading order for the reports below. |
| \subpage lf2_clusters | **The `LF-2` cluster reports (`S1`–`S5`, `L6`–`L12`).** Consolidated core-module reports for C/C++, Rust/TinyGo/Zig, AssemblyScript, Kotlin/Dart/MoonBit, Lua, and Go (`T09`), plus untested dispositions. |
| \subpage lf2_abi | **Cross-language ABI amendment.** The two call directions, synthetic host modules, core `Callable` versus component Canonical ABI, and the scalar-to-GC difficulty matrix per language. |
| \subpage lf2_toolchains | The acquisition map: the producer that emits a module and where it is obtained, with the three module shapes (`wasip1`, `bare`, `js-host`). |
| \subpage lf2_evidence | The `LF-2` evidence log: toolchains, module hashes, transcripts, and `F1`–`F3` with their reproductions. |
| \subpage lf2_deep_f1 | `F1` deep study: the libjit optimizer bug, the minimal repro, and the backend fix (`WASM.COMPILE.FUNCTION_FAILED`, level-0 default, context poisoning). |
| \subpage lf2_deep_f2 | `F2` deep study: the `delegate`-skips-a-catch shape, the verified `wasm-opt --translate-to-exnref` workaround, and the escape-block translation that made the workaround optional. |
| \subpage lf2_deep_f3 | `F3` deep study and fix: the bottom-type rule, the three defects it exposed, and the one still open (`F3d`). |
| \subpage lf4_index | **The `LF-4` set.** The component-model counterpart of `LF-2`: the arms, the bar, the four verdict tables, the `GAP-20`–`GAP-25` findings, and the reading order. |
| \subpage lf4_arms | **The `LF-4` component arm reports (`S1`–`S5`).** Consolidated component reports for C#, C/C++, Go, TinyGo, Rust, and MoonBit — all 🟩 Green after `GAP-20`–`GAP-25`. |
| \subpage lf4_evidence | The `LF-4` evidence log: toolchains, hashes, transcripts from all four runs, the findings' reproductions, the reference-host cross-check, and what wasi-sdk 34.0 contains. |

### Quick Language Reference

| Language | Core (`LF-2`) | Component (`LF-4`) | Runtime / WASI shape | Notes |
|---|---|---|---|---|
| **AssemblyScript** *(recommended)* | 🟩 Green (`S3`) | — | Linear memory (`--runtime stub` or `incremental`) | MhLib's canonical Wasm game language; TypeScript syntax matching Tier-1 QuickJS |
| **C / C++** (`clang`, `wasi-sdk`, Emscripten) | 🟩 Green (`S1`) | 🟩 Green (`S2`) | Bare, reactor `wasip1`, or `wasip2` | Use reactor (`-mexec-model=reactor` / `--no-entry`); `F1` & `F2`/`LE-8` fixed |
| **Rust** | 🟩 Green (`S2`) | 🟩 Green (`S4`) | `unknown-unknown`, `wasip1`, or `wasip2` | Native `wasm32-wasip2` component target; `panic=abort` tested |
| **Zig** | 🟩 Green (`S2`) | — | `wasm32-freestanding` (108 B) | Pass `-rdynamic` to keep exports |
| **TinyGo** | 🟩 Green (`S2`) | 🟩 Green (`S3`) | `wasip1` or `wasip2` (22 KB, 4 imports) | Upstream marks component tooling unmaintained |
| **Go** | 🟩 Green (`L8` `T09`) | 🟩 Green (`S3`) | `wasip1` (`-buildmode=c-shared`) or `componentize-go` | Call `_initialize` before `//go:wasmexport`; ~2.5–2.9 MB runtime |
| **MoonBit** | 🟩 Green (`S4`) | 🟩 Green (`S5`) | `wasm-gc` (359 B) or component (3,236 B) | Smallest component artifact in the study |
| **C#** | Untested (`L7`) | 🟩 Green (`S1`) | `componentize-dotnet` (2.2 MB, 18 WASI 0.2 imports) | Requires WASI 0.2 host (`\ref doc_wasi` in MhLib) |
| **Kotlin/Wasm** | 🟩 Green (`wasmWasi`) / 🟥 Red (`wasmJs`) | — | `wasmWasi` (3 WASI imports) | Avoid `wasmJs` (696 JS-host imports) |
| **Dart** | 🟨 Yellow (`S4`) | — | `--standalone` (`dart:*` JS glue) | Canonical-type-ref issue + JS-glue imports |
| **Java** | Untested (`L7`) | — | `TeaVM` / `JWebAssembly` (standalone) | Avoid JS-hosted wrappers (GraalVM Web Image, CheerpJ) — see [`TOOLCHAINS.md`](TOOLCHAINS.md) |
| **Lua 5.4** | 🟩 Green (`S5`) | — | Guest VM via `wasi-sdk` (17 WASI imports) | `setjmp`/`longjmp` handled by legacy-EH rewrite |

Reading order for a decision: `TRIAGE.md` §5 (is my language on the list, and
what is its blocker?) → `CLUSTERING.md` §3/§6 (which study would answer it?) →
`CHARTERS.md` (what would that study cost and prove?) → `LF2_INDEX.md` §4 (was
it run, and what was the verdict?) → the cluster report. `EVIDENCE.md` and
`LF2_EVIDENCE.md` are read whenever a claim in the others is about to be relied
on. A **component** question — “will this `componentize`/`wit-bindgen` output
load?” — starts at [`LF4_INDEX.md`](LF4_INDEX.md) §4 instead: the artifact is a
different one, and its verdicts are scoped to `wasm-tools` + the component
surface, not to the core `Callable` ABI.

The charter's five required outputs
([`LANGUAGE_FEASIBILITY.md`](../LANGUAGE_FEASIBILITY.md) §7.2) are all here, in
one place each:

| Required output | Where it is |
|---|---|
| 1. The triage table | [`TRIAGE.md`](TRIAGE.md) §5 — with §2–§4 defining how to read a row |
| 2. The dependency / abstraction map | [`CLUSTERING.md`](CLUSTERING.md) §3 — with §2 the principle and §4 the comparison against the commissioning examples |
| 3. The trigger conditions | A `Trigger` column per row, and [`CLUSTERING.md`](CLUSTERING.md) §5 per cluster |
| 4. One charter per recommended cluster | [`CHARTERS.md`](CHARTERS.md) §3 (`S1`–`S5`) |
| 5. The explicit "don't study" list | [`CLUSTERING.md`](CLUSTERING.md) §7 |

## 3. The basis

The screen's inputs are pinned, and it does not re-derive the engine:

| Input | What it is | Where |
|---|---|---|
| **Candidate set** | `appcypher/awesome-wasm-langs`, README at commit `98da486` (2026-05-22), fetched 2026-10-30: **84 language entries** in five maturity bands | [`TRIAGE.md`](TRIAGE.md) §2.1, [`EVIDENCE.md`](EVIDENCE.md) `E-1` |
| **Pinned engine snapshot** | `RG1`–`RG6` all `Pinned`; the one recorded limitation (`RA4`, the memory provider) is now a *priced, partly closed* item rather than an open gap (`MP-1` shipped, `MP-2` has no requester) | [`READINESS_AUDIT.md`](../READINESS_AUDIT.md) §5.4, §8 `RA-2` |
| **The ABI the screen measures against** | `VMContext*` as arg0, `Callable`, the multi-result buffer, `v128`/reference passing, the trap boundary, and the named limits (no step budget, process-wide allocation budget, one instance per module) | [`ABI.md`](../ABI.md) |
| **Parser policy** | `ParseOptions` translates the superseded Phase-3 exception form at load — `try`/`catch`, `rethrow`, `delegate` including a skip past an intervening catch (`LE-8`), and bodies that mix it with `try_table` (`LE-9`); recovery is the default and reports itself, with strict and unconditional rewriting as opt-ins | [`proposals/LEGACY_EXCEPTIONS.md`](../proposals/LEGACY_EXCEPTIONS.md) §4.6 |
| **Memory policy** | `MemoryAllocationPolicy::Reserved` reserves a memory's declared maximum and keeps `memoryBase` stable, so 'the runtime wants its own heap' is a policy an embedder selects, not an engine limitation (`MP-1`) | [`proposals/MEMORY_PROVIDER.md`](../proposals/MEMORY_PROVIDER.md) §4.7 |
| **Feature surface** | GC, exceptions (`exnref`), SIMD, reference types, function references, multi-memory, memory64, tail calls: 100%; threads: 100% of the encodable surface with `ConcurrencyModel::Single` as the default and `Agents` opt-in and implemented | [`READINESS_AUDIT.md`](../READINESS_AUDIT.md) §5.2, [`proposals/THREADS.md`](../proposals/THREADS.md) |

The screen is measured at the tree of this branch on 2026-10-30. It expires the
same way the audit does: when an engine-owned surface moves
([`LANGUAGE_FEASIBILITY.md`](../LANGUAGE_FEASIBILITY.md) §6.5,
[`READINESS_AUDIT.md`](../READINESS_AUDIT.md) §6.5), or when the canonical list
changes materially.

The `LF-4` component set is measured separately, at `6164c53` (first run) and
`1ec91f8` (re-run after `GAP-20`–`GAP-22` were closed) on 2026-11-16, with the
toolchains pinned in [`LF4_EVIDENCE.md`](LF4_EVIDENCE.md) §2. It does not re-open
the `LF-1` screen: it asks a different question (a component artifact, not a core
module) and its conclusions expire with the component surface and with the host
imports the engine does not ship.

## 4. What this folder is not

- **Not a support list.** An entry's presence, a cluster's charter, and even a
  🟩 green `LF-2` verdict imply nothing about *support*. `LF-3` may reject every
  verdict, and that is a successful outcome.
- **The `LF-1` notes are not a study of any language.** No toolchain was
  installed, no module was compiled, and no PoC was run *for the screen*. Its
  evidence is documentation plus the pinned engine; `TRIAGE.md` §2.4 states
  exactly what that buys and what it does not. (The `LF2_*` notes **are** the
  study: 15 arms built and run, [`LF2_INDEX.md`](LF2_INDEX.md).)
- **Not an engine change.** Nothing under `WasmBase/`, `LibJit/` or the build
  moved. The screen's gaps and the studies' three findings were written down;
  fixing any of them is `LF-3` work.
- **Not the entry-gate audit.** [`READINESS_AUDIT.md`](../READINESS_AUDIT.md)
  audits *WasmJit*; this folder screens *languages* against it.

## 5. Plan position

| Row | State |
|---|---|
| `LF-0` — define the studies and the gate | `✅` [`LANGUAGE_FEASIBILITY.md`](../LANGUAGE_FEASIBILITY.md) |
| `LF-0a` — entry-gate readiness audit | `✅` 2026-10-30, [`READINESS_AUDIT.md`](../READINESS_AUDIT.md) |
| `LF-1` — pre-feasibility / scoping study | `✅` **this folder**, 2026-10-30, and **re-screened** the same day after `LE-1`…`LE-6` landed ([`TRIAGE.md`](TRIAGE.md) §6.9) |
| `LF-2` — full feasibility studies | `✅` **run** 2026-10-30 by the repository owner's commission (`T3` recorded in [`LF2_INDEX.md`](LF2_INDEX.md)): five chartered clusters, **16 arms** built and run, three engine findings (`F1`–`F3`); **not exhaustive** — 82 non-killed rows remain untested or inherited with a named condition ([`LF2_CLUSTERS.md`](LF2_CLUSTERS.md) §7.3) |
| `LF-4` — component-model feasibility | `✅` **run** 2026-11-16 by the same owner's commission: **7 arms** over C#, C/C++, Go, TinyGo, Rust and MoonBit, run four times; **every arm 🟩 Green** after `GAP-20`–`GAP-25` were closed (the last one found only because a 🟥 Red that blamed Go's toolchain did not reproduce on wasmtime); [`LF4_INDEX.md`](LF4_INDEX.md) |
| `LF-3` — the support decision | **Not started.** `F1`–`F3` and the WASI 0.2 shim question are its input; it may reject every verdict. |

## 6. References

- [`LANGUAGE_FEASIBILITY.md`](../LANGUAGE_FEASIBILITY.md) — the charter this
  folder discharges: the two studies, the three axes, the evidence tiers, the
  kill criteria, the outputs and the budgets.
- [`READINESS_AUDIT.md`](../READINESS_AUDIT.md) — the pinned snapshot the screen
  cites instead of re-deriving the engine.
- [`ABI.md`](../ABI.md), [`SAFETY.md`](../SAFETY.md),
  [`EMBEDDING_SURFACE.md`](../EMBEDDING_SURFACE.md) — the host ABI, the budget a
  runtime has to fit inside, and the embedding surface a PoC is written against.
- [`../index.md`](../index.md) — the documentation tree this folder is a child
  of.
