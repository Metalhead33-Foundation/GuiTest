# Shader provenance: which languages can sing in which backend {#doc_shader_provenance}

*Every toolchain that can emit Vulkan SPIR-V, measured against this tree's five targets*

Status: study (revision 1 — 2026-11-28). Audience: anyone choosing an authoring
language, adding a backend, or wondering whether a favourite compiler is viable here.
Every claim below was measured on this machine on that date with the versions in §3;
nothing is quoted from a manual. The probes are in §8 so the study can be re-run.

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
3. SPIRV-Cross can turn it into GLSL 4.50, ESSL 3.10 and HLSL that a D3D front end
   parses — because GL, GLES and D3D cannot consume Vulkan SPIR-V (`SHADERS.md` §2).

A language that fails (1) can still be an authoring language if a build step
downgrades the module; a language that fails (3) cannot reach those backends at all.

## 2. The five targets

| Target | Artefact | Check |
|---|---|---|
| Vulkan 1.0 | the module itself | `spirv-val --target-env vulkan1.0` |
| OpenGL 4.5 | `spirv-cross --version 450` | translation succeeds; `layout(binding = 0)` survives |
| OpenGL ES 3.1 | `spirv-cross --es --version 310` | translation succeeds |
| Direct3D 11 | `spirv-cross --hlsl --shader-model 50` | translation succeeds, then `dxc -T <ps/vs/cs>_5_0` **parses** it |
| Direct3D 12 | the same HLSL, SM 5.1/6.x | the same parse. Per the brief there is no DXIL cross-compilation and no Wine: "is this syntactically valid HLSL?" is the whole D3D check on Linux |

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
| spirv-val / spirv-dis | `/usr/local/bin/` | SPIRV-Tools "v2018.3", 2026-11-15 build — **accepts up to SPIR-V 1.3 / Vulkan 1.1 only**, which matters in §4 |
| spirv-cross | `/usr/local/bin/spirv-cross` | vulkan-sdk-1.4.363.0-62 |

Two naming traps cost time and are worth recording: **dxc profiles are `cs_`/`vs_`/
`ps_`, never `comp_`** (`-T comp_6_0` fails with "unknown shader module: invalid"),
and **Slang stages are `compute`/`vertex`/`fragment`**, never `comp`/`vert`/`frag`.

## 4. The matrix, measured

Five producers × three stages. `ok` means the command exited 0; a `NO` carries the
first diagnostic line. Every probe is the same shape (§8): an SSBO increment, a
vertex read from an SSBO, a constant colour.

| Producer | Stage | Module | vulkan1.0 | GLSL 450 | ESSL 310 | HLSL SM5.0 | dxc parse |
|---|---|---|---|---|---|---|---|
| glslang (GLSL) | comp/vert/frag | 804/1104/364 B, 1.0 | ok | ok | ok | ok | ok |
| glslang (HLSL) | comp/vert/frag | 716/820/384 B, 1.0 | ok | ok | ok | ok | ok |
| dxc (HLSL) | comp/vert/frag | 628/736/352 B, 1.0 | ok | ok | ok | ok | ok |
| slangc (Slang) | comp/vert/frag | 704/860/360 B, **1.5** | **NO**: 1.5 not 1.0 | ok | **NO** on vert (§4.3) | ok | ok |
| naga (WGSL) | comp/vert/frag | 684/796/336 B, 1.0 | ok | ok | ok | ok | ok |

Totals over the 15 producer/stage pairs: **15/15** translate to GLSL 4.50 and to
HLSL 5.0 (and 15/15 of those HLSL texts parse with `dxc`), **14/15** translate to
ESSL 3.10, **12/15** validate as Vulkan 1.0 SPIR-V. The three failures are all
Slang, and all three have the same root: Slang emits SPIR-V 1.5.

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

Slang compiles all three probes, and the *code* is good: `[[vk::binding]]` is
honoured, the HLSL output parses, the GLSL output keeps the binding. What it does not
do is emit a module this tree can accept:

- **It emits SPIR-V 1.5** (`; Version: 1.5`) even with `-profile spirv_1_0`. The
  `spirv_1_0` profile does emit a 1.0 header, but with `SourceLanguage = 11`
  (`Slang`, a 1.6-era enumerator), and the validator rejects that combination:
  `error: 23: Invalid source language operand: 11`.
- **Its vertex module needs `OpCapability DrawParameters`** (it uses `BaseVertex`),
  and SPIRV-Cross refuses that in an ES profile:
  `SPIRV-Cross threw an exception: BaseVertex not supported in ES profile.`
  GLSL 4.50 is fine, ESSL is not.
- `-emit-spirv-via-glsl` routes through glslang but still emits 1.3, so it does not
  produce a 1.0 module either.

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

### 5.6 Rust — `rustc_codegen_spirv` / `cargo-gpu`: not attempted

`cargo-gpu` 0.11.0 is installed, but rust-gpu needs a **pinned nightly toolchain**
(this machine has only `stable`) plus crates from crates.io. Installing those is a
network operation, so it was deliberately not run: the brief asks for a survey, not
for a new toolchain. Nothing in the language discussion depends on the answer —
Rust-to-SPIR-V would be one more producer emitting the same 1.0 modules.

## 6. Consistency: the frontend must not know the API

The brief's real question is not "which compiler works" but "can Lotte write one
shader, hand it one set of textures/UBOs/SSBOs and one vertex stream, and get the same
picture on Vulkan, GL, GLES and D3D?". That decomposes into two measurable claims.

### 6.1 The binding identity survives every hop

For the compute probe (one SSBO), every producer reflects the same pair and every
translation keeps it:

| Producer | `spirv-cross --reflect` | GLSL 4.50 | ESSL 3.10 | HLSL SM 5.0 |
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

`KaldiVK/VkExecutorPipelines.cpp` (file comment) states the mapping: *"Kaldi's slots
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

| Language | Vulkan 1.0 | GL 4.5 / GLES 3.1 | D3D11 SM5.0 | D3D12 | Verdict for this tree |
|---|---|---|---|---|---|
| **HLSL (dxc)** | yes | yes | yes (parse only) | yes | **the primary language** - already `ShaderGen`'s path |
| **WGSL (naga)** | yes | yes | yes (parse only) | yes | **supported** - the second language, `ShaderGen --naga` |
| GLSL (glslang) | yes | yes | yes (parse only) | yes | usable; not used for the tree's own modules (HLSL is the authoring language) |
| HLSL (glslang) | yes | yes | yes (parse only) | yes | **avoid**: the front end is deprecated upstream |
| Slang | **no** (1.5) | yes / **no** on vertex | yes (parse only) | yes | **not a drop-in**: needs a 1.0 down-conversion and avoids `BaseVertex` |
| LLVM IR (`llc`) | **no** (1.4) | - | - | - | **no**: wrong module version |
| LLVM IR (`llvm-spirv`) | **no** (OpenCL flavour) | - | - | - | **no**: Vulkan rejects `OpCapability Addresses` |
| Rust (`rustc_codegen_spirv`) | untested | untested | untested | untested | needs a pinned nightly; not attempted (§5.6) |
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
FsOut main() { FsOut o; o.colour = vec4(1.0, 0.5, 0.25, 1.0); return o; }
```

Slang takes the HLSL probes verbatim once each file carries one `[shader("...")]`
attribute; WGSL uses `@group(0) @binding(0)`; the LLVM probe is the one from the
brief (`spirv-unknown-vulkan1.0-compute` with `"hlsl.numthreads"` attributes). The
commands are in §2-§5; the tool paths and versions in §3.

### What was deliberately not done

- **No DXIL cross-compilation and no Wine.** The D3D column is a parse check only.
- **No HLSL semantic validation.** `dxc -T ...` proves the front end accepted the
  text; it says nothing about a driver, and this note never claims otherwise.
- **No pixel comparison.** The three-backend visual check lives in
  [`../Sandbox/README.md`](../../Sandbox/README.md); this study is about artefacts.
- **No vendored tool.** Installing one of these into the build would undo
  `offline-shaders-experiment` and rule 4 of [`SHADERS.md`](SHADERS.md) §1 in one step.

## References

- [`SHADERS.md`](SHADERS.md) - the authoring policy and the compile pipeline.
- [`../modules/index.md`](../modules/index.md) - `mod_shadergen` and `mod_spirvasm`,
  the two modules that consume the verdicts here.
- [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md) - why the compilers are build-time tools.
- [`SPIRV_ASM.md`](SPIRV_ASM.md) - the hand-assembly route, which is the one producer
  that needs no compiler at all.
- [`SHADER_CACHE.md`](SHADER_CACHE.md) - the driver's program binary, the only cache
  that survives.
- [`../../KaldiVK/VkExecutorPipelines.cpp`](../../KaldiVK/VkExecutorPipelines.cpp) -
  the descriptor model quoted in §6.3.
- [`../../Kaldi/KaldiOperation.hpp`](../../Kaldi/KaldiOperation.hpp) -
  `PipelineBindingLayout` and the flat `slot`.
