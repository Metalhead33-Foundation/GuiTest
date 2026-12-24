# Shader provenance {#doc_shader_provenance}

*Which languages can sing in which backend: every toolchain that can emit Vulkan SPIR-V,
measured against this tree's five targets*

Status: study (revision 5 — 2026-11-30). Audience: anyone choosing an authoring
language, adding a backend, or wondering whether a favourite compiler is viable here.
Every claim below was measured on this machine with the versions in §3; nothing is quoted
from a manual. Revision 2 made the study **executable**: the probes are checked into
`UnitTests/shaders/provenance/`, every producer is re-run at build time, and
`UnitTests/tests/graphics/shaders/ShaderProvenanceTests.cpp` asserts the matrix - including the rows that
fail, on purpose (§9). Revision 3 re-ran everything after the host's SPIRV-Tools and
SPIRV-Cross were rebuilt: validation now happens in the tests, and the validator column
corrected itself from 12/15 to **14/15** because the old validator was rejecting a source
language rather than a module (§5.3). Revision 4 finally **measured Rust** instead of
declining to: `cargo-gpu` works, and the answer is "Vulkan 1.1, not 1.0" (§5.6). Revision 5
corrects the **ES target**: the engine has always asked for an OpenGL ES **3.2** context and
translates to `#version 320 es` (§2), so the study's fourth target is ESSL 3.20, not 3.10. The
column was re-measured at 320 and **every verdict is unchanged** - the one failure is an ES
*profile* restriction (`BaseVertex`), not a version one.

**The rule that frames all of it:** `glslang`, `dxc`, `slangc`, `naga`, `llc`,
`llvm-spirv` and `cargo-gpu` are **host tooling, never vendored**
([`SHADERS.md`](SHADERS.md) §1, rule 4).
No library in this tree links one, and none of them is a build dependency of
anything that ships. This note studies them the way one studies a supplier, not
the way one adopts a dependency.

## 1. The question

Kaldi's HAL hands every backend one thing: a `Kld::ShaderBinaryDescriptor` — a
`uint32_t` array of **Vulkan SPIR-V**, one entry point called `main`. So a language
"can sing" here if and only if:

1. it can emit SPIR-V 1.0 that `spirv-val --target-env vulkan1.0` accepts;
2. the module expresses what the engine needs — a storage buffer at a known
   `(set, binding)`, `VertexIndex` in, `Position`/colour out;
3. SPIRV-Cross can turn it into GLSL 4.50, ESSL 3.20 and HLSL that a D3D front end
   parses — because GL, GLES and D3D cannot consume Vulkan SPIR-V (`SHADERS.md` §2).

A language that fails (1) can still be an authoring language if a build step
downgrades the module; a language that fails (3) cannot reach those backends at all.

## 2. The five targets

| Target | Artefact | Check |
|---|---|---|
| Vulkan 1.0 | the module itself | `spirv-val --target-env vulkan1.0` |
| OpenGL 4.5 | `spirv-cross --version 450` | translation succeeds; `layout(binding = 0)` survives |
| OpenGL ES 3.2 | `spirv-cross --es --version 320` | translation succeeds |
| Direct3D 11 | `spirv-cross --hlsl --shader-model 50` | translation succeeds, then `dxc -T <ps/vs/cs>_5_0` **parses** it |
| Direct3D 12 | the same HLSL, SM 5.1/6.x | the same parse. Per the brief there is no DXIL cross-compilation and no Wine: "is this syntactically valid HLSL?" is the whole D3D check on Linux |

The ES row is **3.2** because that is what this tree asks for: `GlContext.hpp` defaults the GLES
dialect to a 3.2 context (no profile bits, since ES has none), `EglContext` passes the
`MAJOR`/`MINOR` pair to `eglCreateContext` wherever `KHR_create_context` exists, and
`defaultGlslOptions()` emits `#version 320 es` for the dialect. Measuring at 3.10 would describe
a target the engine never requests - and it would understate it, because ESSL 3.20 is where
image atomics, the sample variables and the tessellation stages became core instead of
`#extension`-gated.

The D3D column is deliberately weaker than the others and is labelled so in every
row: a successful `dxc` run proves the HLSL front end accepted the text, nothing
about a driver's behaviour.

## 3. Versions this was measured with

| Tool | Path | Version |
|---|---|---|
| glslang | `/usr/bin/glslang` | 11:16.6.0 (GLSL 4.60, ESSL 3.20) |
| dxc | `/usr/local/bin/dxc` | libdxcompiler 1.9 (1.9.2609.5), with `libdxil.so` 1.8 |
| slangc | `/usr/bin/slangc` | 2026.22.1 |
| naga | `~/.cargo/bin/naga` | 30.0.2 |
| llc / llvm-spirv | `/usr/lib/llvm/23/bin/` | LLVM 23.1.6 |
| cargo-gpu | `~/.cargo/bin/cargo-gpu` | 0.11.0 |
| spirv-val / spirv-dis | `/usr/bin/` | SPIRV-Tools v2026.4.1 (2026-10-12) - accepts the current revisions, and the Slang source-language enumerator (§4) |
| spirv-cross | `/usr/local/bin/spirv-cross` | vulkan-sdk-1.4.363.0-96-g78b75e2d (the same library the tests link) |
| cargo-gpu | `~/.cargo/bin/cargo-gpu` | 0.11.0 (rev 62401280) |
| rust-gpu | `spirv-std` / `rustc_codegen_spirv` | 0.11.0 |
| rust-gpu toolchain | `rustup` | `nightly-2026-08-15`, 1.99.0-nightly (d453bdd8f), components `rust-src`, `rustc-dev`, `llvm-tools` |

Two naming traps cost time and are worth recording: **dxc profiles are `cs_`/`vs_`/
`ps_`, never `comp_`** (`-T comp_6_0` fails with "unknown shader module: invalid"),
and **Slang stages are `compute`/`vertex`/`fragment`**, never `comp`/`vert`/`frag`.

## 4. The matrix, measured

Five producers × three stages. `ok` means the command exited 0; a `NO` carries the
first diagnostic line. Every probe is the same shape (§8): an SSBO increment, a
vertex read from an SSBO, a constant colour.

| Producer | Stage | Module | vulkan1.0 | GLSL 450 | ESSL 320 | HLSL SM5.0 | dxc parse |
|---|---|---|---|---|---|---|---|
| glslang (GLSL) | comp/vert/frag | 804/1104/364 B, 1.0 | ok | ok | ok | ok | ok |
| glslang (HLSL) | comp/vert/frag | 716/820/384 B, 1.0 | ok | ok | ok | ok | ok |
| dxc (HLSL) | comp/vert/frag | 628/736/352 B, 1.0 | ok | ok | ok | ok | ok |
| slangc (Slang) | comp/vert/frag | 640/796/360 B, **1.0 / 1.3 / 1.0** | ok / **NO**: 1.3 on vert / ok | ok | **NO** on vert (§5.3) | ok | ok |
| naga (WGSL) | comp/vert/frag | 684/796/336 B, 1.0 | ok | ok | ok | ok | ok |

Totals over the 15 producer/stage pairs: **15/15** translate to GLSL 4.50 and to
HLSL 5.0 (and 15/15 of those HLSL texts parse with `dxc`), **14/15** translate to
ESSL 3.20, **14/15** validate as Vulkan 1.0 SPIR-V. The two failures are the same module:
Slang's vertex probe, whose 1.3 header and whose `BaseVertex` requirement have one cause
(§5.3).

**Revision 3 re-measured the validator column after the host's SPIRV-Tools was rebuilt.**
The previous build (v2018.3) also rejected the Slang compute and fragment modules with
`Invalid source language operand: 11`, which is why revisions 1 and 2 counted them as
invalid and reported 12/15. They are valid modules: the enumerator is newer than the tool,
not newer than the format. The source-language value stays in §5.3 as a portability hazard,
because a 1.0-era validator - or a strict driver - may still refuse it.

The **Rust** probe (§5.6) is a single compute module, so it sits outside the 15 pairs:
768 bytes, SPIR-V **1.3**, valid at `vulkan1.1` and not at `vulkan1.0`, translating to
GLSL 4.50, ESSL 3.20 and HLSL SM 5.0 unchanged. It is the one row that reaches 1.3 by
*construction* rather than through a capability it could drop: `rustc_codegen_spirv` always
adds the Vulkan memory model.

## 5. What each producer is actually like

### 5.1 glslang — GLSL (supported) and HLSL (deprecated)

The reference front end, and the only one on this list that is part of the Khronos
SPIR-V release itself. `glslang -V --target-env vulkan1.0 -S <stage>` produces a
1.0 module with `OpCapability Shader` and nothing exotic; the SSBO keeps
`set 0 / binding 0` through every translation.

Its HLSL mode (`glslang -D -V ...`) also works for all three probes, but **that front
end is deprecated upstream** (KhronosGroup/glslang issue #4210, April 2026) and this
tree already replaced it with dxc (`SHADERS.md` §3). It is listed here because the
deprecation is a *policy* decision, not a capability one: the mode still compiles
these shaders today.

### 5.2 dxc — HLSL, the tree's primary language

`dxc -spirv -T cs_6_0 -E main -fspv-target-env=vulkan1.0` produces the smallest 1.0
modules of the five (628 B for the compute probe) and the generator field says
`Google spiregg`. Descriptor identity comes from `[[vk::binding(0, 0)]]`, which
becomes the `DescriptorSet`/`Binding` decorations exactly as the tree's HLSL does
today. This is the path `ShaderGen` already drives; nothing in this study changes it.

### 5.3 slangc — Slang: a fine language with a version problem

Slang compiles all three probes, and the *code* is good: `[[vk::binding]]` is honoured,
the HLSL output parses, the GLSL output keeps the binding. What it does not do is emit a
module this tree can accept, for **one** structural reason and one portability hazard:

1. **The vertex module cannot stay at 1.0.** Reading `SV_VertexID` makes Slang use
   `BaseVertex`, which needs `OpCapability DrawParameters`; the header is raised to **1.3**
   even under `-profile spirv_1_0`, and SPIRV-Cross refuses that capability in an ES
   profile: `BaseVertex not supported in ES profile.` GLSL 4.50 and HLSL are fine. Both
   symptoms - the version and the ESSL refusal - are the same cause, which is why §4's two
   failures are one row.
2. **The source language is newer than the format's first revision.** The compute and
   fragment modules are valid Vulkan 1.0 with a current validator, but their `OpSource`
   names language **11** (`Slang`), which did not exist in SPIR-V 1.0. The v2018.3 validator
   this study first used rejected them outright (`Invalid source language operand: 11`);
   SPIRV-Tools v2026.4.1 accepts them. That is a hazard, not a failure: a 1.0-era tool, or a
   strict driver, can still refuse the module, so a pipeline that must run everywhere should
   not rely on it.
3. `-emit-spirv-via-glsl` routes through glslang but still emits 1.3, so it does not
   produce a 1.0 module either. Without `-profile spirv_1_0`, all three modules are
   `; Version: 1.5`.

The history is worth keeping because it changed a verdict twice. Revision 1 measured
without the profile, saw 1.5 everywhere and also recorded the source-language rejection.
Revision 2 added the profile, saw 1.0 headers on two modules, and recorded the enumerator as
a second hard failure. Revision 3 re-ran the validator after the host was rebuilt: the two
modules were valid all along. "Slang emits 1.5" was too narrow, "Slang's source language
fails" was a fact about the tool, and only the vertex module is a fact about the language.

Verdict: **usable as an authoring language only behind a down-conversion step**, or
for a backend that accepts SPIR-V 1.3+ (Vulkan 1.1+). KaldiVK promises Vulkan 1.0,
so Slang is not a drop-in front end here today. It *is* the most interesting
candidate for the node-graph experiment (`SPIRV_ASM.md`), because it accepts a
graph-like, typed, module-oriented style.

### 5.4 naga — WGSL, the second supported language

`naga probe.wgsl out.spv` writes 1.0 SPIR-V that validates; `--keep-coordinate-space`
is the flag that stops it flipping clip space (the same flag `ShaderGen` passes, see
`SHADERS.md`). Its modules carry `SPV_KHR_storage_buffer_storage_class`, exactly like
the hand-written one in `SPIRV_ASM.md`.

### 5.5 LLVM — `llc` and `llvm-spirv`: not for shaders, as shipped

Both were probed with the brief's own example (a `main` that returns, decorated
`"hlsl.numthreads"`/`"hlsl.shader"`):

| Route | Result |
|---|---|
| `llc -mtriple=spirv-unknown-vulkan1.0-compute -filetype=obj` | emits **SPIR-V 1.4** regardless of the `vulkan1.0` triple suffix → rejected by a 1.0 validator |
| `llvm-spirv compute.ll` | emits 1.0, but OpenCL-flavoured: `OpCapability Addresses` is **not allowed by Vulkan 1.0** |
| `llvm-spirv --spirv-target-env=...` | that option only affects the *SPIR-V -> LLVM* direction (values `CL1.2`, `CL2.0`, `SPV-IR`); it cannot make the other direction Vulkan-clean |

So raw LLVM IR is not a shader language here: it is a *lowering* target that would
need a Vulkan-flavoured front end on top (which is what `llc`'s SPIR-V backend is
becoming, but not with this LLVM's output version). The honest verdict is "possible
later, not today" — and not worth pursuing while dxc exists.

### 5.6 Rust — `rust-gpu`: measurable, and it answers "Vulkan 1.1"

Revisions 1-3 said "not attempted": rust-gpu wants a pinned nightly and crates from
crates.io, and the brief asked for a survey. Revision 4 ran it, because a verdict nobody
measured is the weakest thing in a note about measurements. It works - and the answer is
not the one the earlier revisions assumed:

```sh
# fails
cargo-gpu build --shader-crate UnitTests/shaders/provenance/rust \
    --target spirv-unknown-vulkan1.0
# 768-byte module, SPIR-V 1.3
cargo-gpu build --shader-crate UnitTests/shaders/provenance/rust \
    --target spirv-unknown-vulkan1.1
```

| Attempt | Result |
|---|---|
| `--target spirv-unknown-vulkan1.0` | **fails**: `StorageClass.StorageBuffer` needs `SPV_KHR_storage_buffer_storage_class` |
| the same, plus `--extensions SPV_KHR_storage_buffer_storage_class` | **fails**: `SPV_KHR_vulkan_memory_model extension requires SPIR-V version 1.3 or later` |
| `--target spirv-unknown-vulkan1.1` | ok: **SPIR-V 1.3**, `OpCapability VulkanMemoryModel`, `OpExtension "SPV_KHR_vulkan_memory_model"`, `OpMemoryModel Logical Vulkan`, generator `Google rspirv` |
| `spirv-val --target-env vulkan1.0` | **NO**: `Invalid SPIR-V binary version 1.3 ...` |
| `spirv-val --target-env vulkan1.1` | ok |
| GLSL 4.50 / ESSL 3.20 / HLSL SM 5.0 (SPIRV-Cross) | ok / ok / ok |

The blocker is not the toolchain and not the language: `rustc_codegen_spirv` always adds
the Vulkan memory model, which SPIR-V only allows from 1.3, so **Rust cannot emit a 1.0
module at all** in this version. Reaching the tree's 1.0 floor would need the same kind of
down-conversion Slang needs, or a backend that accepts Vulkan 1.1. Between the two, Rust is
the more expensive experiment: Slang at least produces a 1.0 header for two of its three
probes.

Three host traps were hit while measuring, and each costs an hour if it is met cold:

- **`cargo gpu generate` needs a TTY.** It is a `cargo-generate` wrapper that prompts, so in
  a script it dies with `IO error: not a terminal`. The book's own escape hatch is the
  `generated/` directory of the template repository; the probe here is a two-file crate
  instead, which needs neither the template nor a terminal.
- **`cargo-gpu` needs the rustup proxy.** It shells out to `cargo +nightly-…`, and with the
  distribution's `/usr/bin/cargo` first on `PATH` the build dies with
  `no such command: +nightly-2026-08-15`. `~/.cargo/bin` has to come first.
- **The toolchain is a network operation**: a pinned nightly (1.6 GB with `rustc-dev`),
  `rustc_codegen_spirv` built from source on first use, and `spirv-std` resolved from
  crates.io. That is why the suite's rule for this producer is **opt-in**
  (`qmake6 UnitTests.pro PROVENANCE_RUST=1`, §9) rather than part of every build.

Verdict: **usable on a Vulkan 1.1+ backend**; for the Vulkan 1.0 floor this tree promises it
needs a down-conversion, which puts it in the same bracket as Slang - with a heavier
toolchain and no 1.0 header anywhere. The probe's `Cargo.lock` is checked in, so
`spirv-std 0.11.0` and its twelve dependencies are pinned: the recorded module is
reproducible from the tree, and a dependency bump shows up as a lockfile diff rather than
as silently different bytes. Cargo's target tree itself is redirected under `build/`
(`CARGO_TARGET_DIR`) and ignored, because it is 186 MB of codegen artefacts.

## 6. Consistency: the frontend must not know the API

The brief's real question is not "which compiler works" but "can Lotte write one
shader, hand it one set of textures/UBOs/SSBOs and one vertex stream, and get the same
picture on Vulkan, GL, GLES and D3D?". That decomposes into two measurable claims.

### 6.1 The binding identity survives every hop

For the compute probe (one SSBO), every producer reflects the same pair and every
translation keeps it:

| Producer | `spirv-cross --reflect` | GLSL 4.50 | ESSL 3.20 | HLSL SM 5.0 |
|---|---|---|---|---|
| glslang (GLSL) | `Data`, set 0, binding 0 | `layout(binding = 0, std430) buffer Data` | same | `RWByteAddressBuffer _10 : register(u0)` |
| glslang (HLSL) | `values`, set 0, binding 0 | `buffer values` | same | `register(u0)` |
| dxc | `values`, set 0, binding 0 | `buffer type_RWStructuredBuffer_float` | same | `register(u0)` |
| slangc | `RWStructuredBuffer`, set 0, binding 0 | `buffer RWStructuredBuffer` | same | `register(u0)` |
| naga | `_8_7`, set 0, binding 0 | `buffer _8_7` | same | `register(u0)` |

The buffer's *name* differs per producer (`Data`, `values`, `RWStructuredBuffer`,
`_8_7`). That is the finding, not a defect: **nothing in Kaldi refers to a shader
declaration by name**. The engine's `Kld::PipelineBindingLayout` names a numeric
`slot` and a `ShaderStage`, and the module names the same number.

### 6.2 A set index above zero does not survive

Measured with the same probe moved to `set = 1, binding = 3`:

| Target | Result |
|---|---|
| GLSL / ESSL | `layout(binding = 3)` - the set is **gone**; GL has one flat namespace |
| HLSL SM 5.0 (D3D11) | `register(u3)` - the set is **gone**; SM 5.0 has no spaces |
| HLSL SM 5.1 / 6.0 (D3D12) | `register(u3, space1)` - the set survives as `space` |
| Vulkan | set 1 / binding 3 survives, but Kaldi cannot use it (§6.3) |

So a shader may rely on `set = 0` only, with the binding equal to the portable slot.
That is not a limitation introduced by this study: it is the intersection of the four
APIs, and Kaldi already documents and enforces it.

### 6.3 What the HAL does with the number

`Lib/KaldiVK/VkExecutorPipelines.cpp` (file comment) states the mapping: *"Kaldi's slots
are per-kind [...]. The executor maps every kind into set 0 at the portable slot
number"*, and it rejects two different resource kinds claiming one slot. GL and GLES
bind at the same slot with their own binding points; D3D maps the slot to a register
in space 0. In other words:

- the **frontend** (Lotte) writes one module, one `PipelineBindingLayout` and one
  vertex stream, and never asks which API is behind the device;
- the **backend** owns the per-API translation of that number, including SPIRV-Cross
  for the three non-Vulkan families;
- a shader that decorates `set != 0`, a name-based binding, or a resource kind the
  HAL does not have (`texture` and `sampler` split into two slots, for example) breaks
  the contract, and it breaks it *here*, before any backend sees it.

That is why the study's verdicts below are phrased as "can this language emit what
Kaldi's HAL describes", not "can this language compile".

## 7. Verdicts

| Language | Vulkan 1.0 | GL 4.5 / GLES 3.2 | D3D11 SM5.0 | D3D12 | Verdict for this tree |
|---|---|---|---|---|---|
| **HLSL (dxc)** | yes | yes | yes (parse only) | yes | **the primary language** - already `ShaderGen`'s path |
| **WGSL (naga)** | yes | yes | yes (parse only) | yes | **supported** - the second language, `ShaderGen --naga` |
| GLSL (glslang) | yes | yes | yes (parse only) | yes | usable; not used for the tree's own modules (HLSL is the authoring language) |
| HLSL (glslang) | yes | yes | yes (parse only) | yes | **avoid**: the front end is deprecated upstream |
| Slang | yes on comp/frag, **no** on vertex (1.3) | yes / **no** on vertex | yes (parse only) | yes | **not a drop-in**: the vertex stage needs a 1.0 down-conversion and avoids `BaseVertex` |
| LLVM IR (`llc`) | **no** (1.4) | - | - | - | **no**: wrong module version |
| LLVM IR (`llvm-spirv`) | **no** (OpenCL flavour) | - | - | - | **no**: Vulkan rejects `OpCapability Addresses` |
| Rust (`rust-gpu` 0.11) | **no** (1.3) | yes (translated) | yes (translated) | yes (translated) | **Vulkan 1.1+ only**: the codegen always adds the Vulkan memory model (§5.6) |
| **hand-assembled** (`SpirvAsm`) | yes | yes | yes (parse only) | yes | **yes** - see `SPIRV_ASM.md`; this is the only producer with no compiler in the loop at all |

## 8. The probes (so this can be re-run)

Three shaders, written in each language, each using the smallest descriptor path the
engine has: one storage buffer at `set = 0, binding = 0`.

```glsl
// probe.comp.glsl
#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) buffer Data { float values[]; };
void main() { values[gl_GlobalInvocationID.x] += 1.0; }

// probe.vert.glsl
#version 450
layout(set = 0, binding = 0) readonly buffer Vertices { vec2 positions[]; };
void main() { gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0); }

// probe.frag.glsl
#version 450
layout(location = 0) out vec4 colour;
void main() { colour = vec4(1.0, 0.5, 0.25, 1.0); }
```

```hlsl
// probe.comp.hlsl
[[vk::binding(0, 0)]] RWStructuredBuffer<float> values;
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) { values[id.x] += 1.0; }

// probe.vert.hlsl
[[vk::binding(0, 0)]] StructuredBuffer<float2> positions;
struct VsOut { float4 position : SV_Position; };
VsOut main(uint id : SV_VertexID) { VsOut o; o.position = float4(positions[id], 0.0, 1.0); return o; }

// probe.frag.hlsl
struct FsOut { float4 colour : SV_Target0; };
FsOut main() { FsOut o; o.colour = float4(1.0, 0.5, 0.25, 1.0); return o; }
```

Slang takes the HLSL probes verbatim once each file carries one `[shader("...")]`
attribute; WGSL uses `@group(0) @binding(0)`; the LLVM probe is the one from the
brief (`spirv-unknown-vulkan1.0-compute` with `"hlsl.numthreads"` attributes). Rust is the
one language that is not a re-spelling of §8 but a small crate of its own
(`UnitTests/shaders/provenance/rust/`, §5.6): the entry point has to be written the way
`spirv-std` expects, and the crate is what makes the toolchain pin visible. The
commands are in §2-§5; the tool paths and versions in §3.

**These listings are now the checked-in files**, not prose: `UnitTests/shaders/provenance/`
holds all of them (plus the Slang, WGSL and LLVM variants) and `UnitTests.pro` re-compiles
them, so §8 and the tree cannot disagree any more. Writing them down as files immediately
found a defect in this section: the fragment probe used `vec4`, which is the GLSL spelling;
`dxc` rejects it with `use of undeclared identifier 'vec4'`. The checked-in HLSL says
`float4`, and the 352-byte fragment module in §4 was produced from that spelling. The first
line of the file records the mistake so nobody "fixes" it back.

### What was deliberately not done

- **No DXIL cross-compilation and no Wine.** The D3D column is a parse check only.
- **No HLSL semantic validation.** `dxc -T ...` proves the front end accepted the
  text; it says nothing about a driver, and this note never claims otherwise.
- **No pixel comparison.** The three-backend visual check lives in
  [`../Sandbox/README.md`](../../Sandbox/README.md); this study is about artefacts.
- **No vendored tool.** Installing one of these into the build would undo
  `offline-shaders-experiment` and rule 4 of [`SHADERS.md`](SHADERS.md) §1 in one step.

## 9. How this study is checked now

`UnitTests/tests/graphics/shaders/ShaderProvenanceTests.cpp` is the executable form of §4 and §6. It does not
compile anything itself: the build does, once, per probe and per producer, under
`build/.../UnitTests/shaders/provenance/`. Each producer has its own `QMAKE_EXTRA_COMPILERS`
rule, guarded by a `command -v` probe, so a host without `dxc` still builds and runs the rest:

| Producer | Rule | Module suffix |
|---|---|---|
| dxc | `dxc -spirv -T cs_/vs_/ps_6_0 -E main -fspv-target-env=vulkan1.0` | `.dxc.spv` |
| glslang (GLSL) | `glslang -V --target-env vulkan1.0 -S comp/vert/frag` | `.glslang.spv` |
| glslang (HLSL) | `glslang -D -V --target-env vulkan1.0 -S ... -e main` | `.glslanghlsl.spv` |
| naga | `naga --keep-coordinate-space --spirv-version 1.0` | `.naga.spv` |
| slangc | `slangc -target spirv -profile spirv_1_0` | `.slang.spv` |
| llc | `llc -mtriple=spirv-unknown-vulkan1.0-compute -filetype=obj` | `.llc.spv` |
| llvm-spirv | `llvm-spirv probe.comp.ll` | `.llvmspirv.spv` |
| rust-gpu | `cargo-gpu build --target spirv-unknown-vulkan1.1` (**opt-in**) | `.rust.spv` |

The rust-gpu row is the one exception to "runs whenever the tool exists": it resolves crates
from crates.io and builds a codegen backend on first use, so `qmake6 UnitTests.pro PROVENANCE_RUST=1` opts
in, and the matching test row is compiled in only then. Every other producer is a single
short command against a checked-in source.

The rules are the evidence for two things the note could previously only claim: the same
three probes live in **every** measured language (HLSL, GLSL, WGSL, Slang, LLVM IR) under
`UnitTests/shaders/provenance/`, plus the Rust crate in `rust/`, and each one still compiles
today.

The tests then read the artefacts and assert, in process:

- the module header: magic, schema, version and `OpSource` language - exactly the table in
  §4, plus the two LLVM rows of §7;
- **validity**: every module is fed to `spvtools::SpirvTools(SPV_ENV_VULKAN_1_0)`, the same
  library the embedded-module tests use, so the §4 Vulkan column is the validator's own
  answer and a claimed failure has to quote a diagnostic;
- the translations: GLSL 4.50 and ESSL 3.20 through `GL::spirvToGlsl` (the same function the
  GL backends call) and HLSL SM 5.0 through `spirv_cross::CompilerHLSL`, which is why
  `UnitTests.pro` links `-lspirv-cross-hlsl`; the ES column uses the 3.20 that
  `defaultGlslOptions()` hands the ES dialect, so it measures the shipping configuration and
  not a hypothetical one;
- the binding identity of §6.1: the first storage buffer reflects `set 0, binding 0` for every
  producer, and the emitted GLSL still says `binding = 0`;
- §4's headline totals (15/15 GLSL, 15/15 HLSL, 14/15 ESSL, 14/15 Vulkan), re-derived from the
  same table so the prose and the data cannot drift apart.

### Failures are part of the specification

Four cases are **expected to fail**, and they are marked `[!shouldfail]` rather than deleted
or skipped:

| Case | Why it fails today |
|---|---|
| Slang's vertex module validates as Vulkan 1.0 | it is 1.3, because of `DrawParameters` |
| Slang's vertex module translates to ESSL 3.20 | `BaseVertex` is not in the ES profile |
| `llc` emits a Vulkan 1.0 module | it emits 1.4 whatever the triple says |
| `llvm-spirv` emits a graphics shader | it emits OpenCL: `Kernel` and `Addresses` |

`[!shouldfail]` is Catch2's "this must fail" marker: the suite stays green (a suite that is
red by design stops being a signal), the run summary still counts the failures
(`4 failed as expected`), and the case turns **red the day the behaviour is fixed** - which
is the prompt to update this note rather than leave a stale verdict in a table. Run them
with `./UnitTests/UnitTests "[provenance]"`, and `-s` if a known failure hides a second
assertion behind the first.

What stays manual, deliberately:

- **the `dxc` parse of the HLSL column.** The tests emit the HLSL in process but do not feed
  it back to a compiler: that would put a compiler in the loop at test time, which is the
  rule this tree spends `OFFLINE_SHADERS.md` defending. The parse was measured in §4 and is
  reproducible with one command.
- **the visual comparison.** It lives in the Sandbox, as §8 already says.

Overrides, for a host whose tools are not on `PATH`:

```sh
/usr/bin/qmake6 UnitTests.pro DXC=/opt/dxc/bin/dxc GLSLANG=/usr/bin/glslang \
    SLANGC=/usr/bin/slangc LLC=/usr/lib/llvm/23/bin/llc \
    LLVMSPIRV=/usr/lib/llvm/23/bin/llvm-spirv NAGA=~/.cargo/bin/naga
```

## References

- [`SHADERS.md`](SHADERS.md) - the authoring policy and the compile pipeline.
- [`../../UnitTests/tests/graphics/shaders/ShaderProvenanceTests.cpp`](../../UnitTests/tests/graphics/shaders/ShaderProvenanceTests.cpp) -
  the study as tests: header, capabilities, translations, binding identity and the five
  expected failures.
- [`../../UnitTests/shaders/provenance/`](../../UnitTests/shaders/provenance/) - the probes
  themselves, in every language this note measured.
- [`../../UnitTests/README.md`](../../UnitTests/README.md) - how the suite compiles them at
  build time and what `[!shouldfail]` means for the run.
- [`../modules/index.md`](../modules/index.md) - `mod_shadergen` and `mod_spirvasm`,
  the two modules that consume the verdicts here.
- [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md) - why the compilers are build-time tools.
- [`SPIRV_ASM.md`](SPIRV_ASM.md) - the hand-assembly route, which is the one producer
  that needs no compiler at all.
- [`SHADER_CACHE.md`](SHADER_CACHE.md) - the driver's program binary, the only cache
  that survives.
- [`../../KaldiVK/VkExecutorPipelines.cpp`](../../Lib/KaldiVK/VkExecutorPipelines.cpp) -
  the descriptor model quoted in §6.3.
- [`../../Kaldi/KaldiOperation.hpp`](../../Lib/Kaldi/KaldiOperation.hpp) -
  `PipelineBindingLayout` and the flat `slot`.
