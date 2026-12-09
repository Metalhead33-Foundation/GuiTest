# The cross-backend support matrix {#doc_backend_matrix}

*What every Kaldi backend implements, what it refuses, and what proves it*

Status: reference (revision 1 — 2026-12-09). One table per HAL area for the five shipped
backends — OpenGL, OpenGL ES, Vulkan, Direct3D 11, Direct3D 12 — with the exact refusal
each gap produces and the evidence behind each "yes". It exists because the answers were
previously spread across five module READMEs, two of which described the same opcode
differently, and because a reviewer of the Direct3D work needs to see at a glance which
rows are *implementation* gaps (fixable here) and which are *API* gaps (never fixable).

## 1. How to read it

Every cell is one of four things:

| Cell | Meaning |
|---|---|
| **yes** | Implemented, and the backend's own code path produces the result. |
| **yes (ext)** | Implemented, but only when the probe found the named extension/feature tier; without it the command returns `UnsupportedBaseline` with a reason that names the extension. |
| **API** | The API cannot express the command at all. The refusal text says why, and no amount of work in this tree changes it. |
| **gap** | The API *can* express it and the backend does not yet. These are the only cells a later change is allowed to turn into **yes**, and each one names the seam it needs. |

`UnsupportedBaseline` is the only status used for "not on this backend": it is a *refusal*
with a message, never a silent no-op and never a false success. `InvalidCommand` and
`InvalidResourceState` mean the caller's stream is wrong, not the backend's coverage.

## 2. Resources and transfer

| Opcode | GL | GLES | VK | D3D11 | D3D12 |
|---|---|---|---|---|---|
| `OpCreateBuffer` | yes | yes | yes | yes | yes |
| `OpCreateTexture2D` | yes | yes | yes | yes | yes |
| `OpCreateTexture2DArray` | yes | yes | yes | yes | yes |
| `OpCreateTexture3D` | yes | yes | yes | yes | yes |
| `OpCreateTextureCube` | yes | yes | yes | yes | yes |
| `OpCreateTexture1D` | yes | API | yes | yes | yes |
| `OpUploadBufferToImage2D` | yes | yes | yes | yes | yes |
| `OpCopyImage2D` / `OpBlitImage2D` | yes | yes | yes | yes | yes |
| `OpReadImage2D` / `...IntoBuffer` | yes | yes | yes | yes | yes |
| `OpResolveImage2D` | yes | yes | yes | yes | yes |
| `OpGenerateMipmaps` | yes | yes | yes | yes | **gap** (§7) |
| `OpCreateSampler` | yes | yes | yes | yes | yes |
| tiled/sparse resources (`OpBindTile`) | yes (ext) | yes (ext) | **gap** (§7) | API | **gap** (§7) |
| sampler feedback map | API | API | **gap** (§7) | API | API |

`OpCreateTexture1D` is `API` on ES because there is no `GL_TEXTURE_1D` target in the ES
dialects at all; desktop GL has it in core.

## 3. Pipelines and draws

| Opcode | GL | GLES | VK | D3D11 | D3D12 |
|---|---|---|---|---|---|
| `OpCreatePipeline` (graphics) | yes | yes | yes | yes | yes |
| `OpCreatePipeline` (compute) | yes | yes (3.1+) | yes | yes | yes |
| `OpDraw` / indexed / instanced | yes | yes | yes | yes | yes |
| base-instance draws | yes | API | yes (ext) | yes | yes |
| `OpDrawIndirect` (incl. count > 1) | yes (4.3) | yes (3.1) | yes | yes | yes |
| `OpDispatch` / indirect | yes | yes | yes | yes | yes |
| `OpDrawPatches` (tessellation) | yes | yes (3.2) | yes (ext) | yes | yes |
| `OpDispatchMesh` | yes (ext) | API | yes (ext) | API | **gap** (§7) |
| conservative rasterisation | yes (ext) | **gap** (§7) | yes (ext) | API | API |
| per-draw shading rate | API | API | yes (ext) | API | API |
| rasterizer-ordered views | API | API | yes (ext) | API | yes (ext) |

`HalCapabilities::supportsTessellation` (HAL 1.3) is the flag that answers "may I record
`OpDrawPatches` on this device" without trying the draw; it is derived from the GL/ES
version gate, the Vulkan `tessellationShader` feature and the Direct3D feature level.

## 4. Transform feedback

| Opcode | GL | GLES | VK | D3D11 | D3D12 |
|---|---|---|---|---|---|
| `OpCreatePipeline` with `streamOutputVaryings` | yes | yes | yes (ignored) | yes | yes |
| `OpBeginStreamOutput` / `OpEndStreamOutput` | yes | yes | yes (ext) | yes | yes |
| `QueryType::TransformFeedbackPrimitives` | yes | yes | yes (ext) | yes | yes |

The declaration lives on the pipeline because the two strictest APIs need it there:
OpenGL has to call `glTransformFeedbackVaryings` *before* the program is linked, and
Direct3D has to pass the list to `CreateGeometryShaderWithStreamOutput` /
`D3D12_STREAM_OUTPUT_DESC`. Vulkan ignores the field because its SPIR-V module already
carries the `XfbBuffer` decorations. The list is a `StreamOutputVarying` array rather than a
list of names because Direct3D captures a *component range* inside each semantic and rejects a
declaration that leaves the count implicit; OpenGL and Vulkan read the name only, since neither
has a partial capture. `streamOutputStride` is pipeline state in Direct3D too, and is derived
from the captured widths when the caller leaves it zero.

The two Direct3D cells are compile-verified only: the stream-out path has not yet been
exercised under DXVK Native or vkd3d-proton, so it is the next thing the `/tmp` probes should
cover (see §6 for what those probes do run).

## 5. Synchronisation, queries and presentation

| Opcode | GL | GLES | VK | D3D11 | D3D12 |
|---|---|---|---|---|---|
| `OpCreateQueryPool` (occlusion, timestamp) | yes | yes (ext) | yes | yes | yes |
| `OpResetQueryPool` / `OpGetQueryResults` | yes | yes | yes | yes | yes |
| `OpBeginFrame` / `OpEndFrame` / `OpPresent` | yes | yes | yes | yes | yes |
| explicit swapchain objects | yes | yes | yes | yes | yes |
| `OpPushDebugLabel` | yes (ext) | yes (ext) | yes (ext) | yes | yes |


## 6. What each backend is verified by

| Backend | Compiled here | Run here | Run on its own platform |
|---|---|---|---|
| OpenGL (`KaldiGL`) | yes, with the whole tree | — | — |
| OpenGL ES (`KaldiGLES`) | yes, with the whole tree | — | — |
| Vulkan (`KaldiVK`) | yes | device and command buffers, in the `[vk]` unit tests | — |
| Direct3D 11 (`KaldiD3D11`) | the portable SPIR-V → HLSL half everywhere, the win32-gated executor against the vendored headers | **yes, under DXVK Native**: clear, draws, and a readback through the executor's own `ReadImage2D` | — (needs a Windows host) |
| Direct3D 12 (`KaldiD3D12`) | same | **yes, headless under vkd3d-proton**: clear + readback, a PSO built from SPIR-V → HLSL → DXIL, a triangle draw, a compute dispatch | — (needs a Windows host) |

The two Direct3D runs are measurements, not supported configurations: they live in
`docs/graphics/DIRECT3D_NATIVE.md` and in `/tmp` probes, never in the shipped tree. What
they prove is that the executor code *executes*, which is strictly more than a compile.

## 7. The open cells

Five cells are `gap` rather than `API`, and each is a design item rather than a missing
line:

| Gap | Why it is not a small change | Seam it needs |
|---|---|---|
| Vulkan tiled/sparse resources | Sparse binding is not a command-buffer operation: the image needs `VK_IMAGE_CREATE_SPARSE_*` and the mapping is submitted through `vkQueueBindSparse`, a queue this context does not acquire. Device memory is allocated per tile. | A sparse queue in `VkContext` plus a `bindTile` that records into a sparse submission rather than the main one. |
| Direct3D 11/12 tiled resources | D3D12 reserved resources need `CreateReservedResource`, `GetResourceTiling` and `UpdateTileMappings` against an upload buffer; D3D11 has no equivalent at all. DXVK and vkd3d refuse reserved resources, so the code could not even be smoke-tested on this host. | A `CreateTexture2D` variant that can produce a reserved resource, plus a Windows shim. |
| Direct3D 12 mip generation | Every other backend has a one-call path (`glGenerateMipmap`, a `vkCmdBlitImage` chain, `GenerateMips`). D3D12 has none, so it needs a compute pass and therefore a helper shader — and Kaldi ships no built-in shaders. The honest alternative is the caller's own mip pass. | A decision about backend helper shaders, or a promise that callers bring theirs. |
| Direct3D 12 mesh shaders | The PSO needs `MS`/`AS` stages and the command list needs `DispatchMesh`, which is `ID3D12GraphicsCommandList6`; the vendored header set stops before it. | Newer headers, a capability tier, and a test host. |
| GLES conservative rasterisation | `NV_conservative_raster` is desktop-only and the ES dialect has no equivalent. It is listed as a gap because the API question ("is there an ES spelling?") is genuinely open, not because work is pending. | Nothing known — it may belong in the `API` column. |

Everything else that returns `UnsupportedBaseline` is `API` or a per-format limit ("this
format cannot be an attachment", "the extent exceeds the texture limit"), not missing
coverage.

## References

- [`docs/modules/index.md`](../modules/index.md) — the module page for every backend
  named in these tables.
- [`docs/graphics/RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) — the feature families
  these cells are ordered behind.
- [`docs/graphics/DIRECT3D_NATIVE.md`](DIRECT3D_NATIVE.md) — how the two Direct3D
  measurements in §6 were taken.
