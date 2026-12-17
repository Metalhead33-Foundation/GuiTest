# Graphics {#docs_graphics_index}

*The Kaldi walkthrough and the shader pipeline*

Status: index (revision 15 — 2026-12-09). Fifteen notes cover the graphics stack: a hands-on
guide to the HAL, the shading-language policy (HLSL first, WGSL supported, both compiled
offline by host tools), the offline-shader experiment that made compilation a build step,
shader caching (the driver's linked program - the one cache that still runs), what it takes to
run our Direct3D backends on a Linux host at all, a measured
survey of every toolchain that can emit Vulkan SPIR-V, the programmatic SPIR-V
assembler that needs no compiler at all, the clustered light assignment that a
compute shader and a CPU reference implement side by side, the culling and frame-graph
seams a renderer is built on, the one material *and mesh* pipeline the glTF importer,
Assimp and the Quake-style surface scripts all feed, the roadmap that orders the
renderer's remaining feature families without writing a line of their code, and the
support matrix that says which of those features the five backends already implement. The API itself is
in the headers and in the [`Kaldi`](../modules/index.md)
module pages; these notes hold the reasoning a header comment cannot carry.

| Note | What it covers |
|---|---|
| \subpage doc_kaldi_tutorial | The raw `GfxOp` command stream and the object-oriented facade side by side, a complete textured triangle, the retirement/lifetime/threading contracts and the per-backend differences. **Start here** before writing a renderer. |
| \subpage doc_shaders | HLSL (primary) or WGSL, authored one module per stage, compiled **offline** to SPIR-V 1.0 for Vulkan 1.0 by `dxc` / `naga` (host tools, never vendored), then cross-compiled by SPIRV-Cross for the other backends; the authoring rules and the history of the three compiler eras. |
| \subpage doc_offline_shaders | The `offline-shaders-experiment`: why the frontend has no compiler, how `ShaderGen` embeds the modules, what it measured, what it deleted and what it kept. |
| \subpage doc_shader_cache | **What is cached today**: the OpenGL/OpenGL ES driver's linked program (`gl/*.bin`, `<driver identity, module words>`-keyed), how it is installed and refused, and what it costs. Plus the record of the retired run-time SPIR-V cache - including the measured answer to "is start-up slow because of the shader compiler?" (it was not). |
| \subpage doc_shader_provenance | Every producer of Vulkan SPIR-V measured against the tree's five targets (Vulkan 1.0, GL 4.5, GLES 3.2, D3D11 SM 5.0, D3D12): glslang (GLSL and its deprecated HLSL mode), `dxc`, Slang, `naga`, `llc`/`llvm-spirv` and Rust, each with the version, the exact diagnostic when it fails, and the measured answer to "does the frontend have to know the API?" Revision 5 moves the ES column to ESSL 3.20 - the version the engine actually requests - and re-measures it with no verdict changing. Revision 4 makes the study executable: the probes are checked in per language and the `[provenance]` tests re-derive the matrix - validity included, through the validator itself - with the four expected failures recorded; Rust is measured too, as an opt-in producer |
| \subpage doc_spirv_asm | Assembling modules in `uint32_t` from code: the writer, the three hand-built milestone modules (compute, vertex reading an SSBO, constant-colour fragment), the node-graph model and its JSON round trip, and the deliberately open design questions for code generation. No compiler, no text. |
| \subpage doc_clustered_lights | Projecting light volumes into a cluster grid: the scatter pass, the clip-space depth convention, the capacity/drop contract, and the two implementations (CPU reference plus a WGSL compute shader compiled offline) with the four legacy defects each repair answers. |
| \subpage doc_culling | Bounds in Elvavena, the frustum-plane extraction and its depth-convention split, the ADL extension point that keeps the culler agnostic about world representation, and the two occlusion sources behind one gate with the conservative depth-pyramid rule. |
| \subpage doc_frame_graph | What a frame graph is (and why it is not a scene graph), the interface and the linear scheduler that proves producer binding, hazard reporting and cycle refusal, and the barrier/aliasing/async features that are deferred on purpose. |
| \subpage doc_materials | **One** material model with three border dialects - glTF 2.0 (opt-in fastgltf), Assimp `aiMaterial` (temporary bridge) and the Quake-style `.lss` surface script - plus the mesh pipeline built on the same channel vocabulary: `MeshData`, the three producers (glTF accessors, `aiMesh`, `.lmesh`), the `.lmesh` binary and its device-level compression story, the divergence table from Quake 3 and Call of Duty, the glTF 1.0 up-conversion plan, the full glTF PBR core/extension coverage matrix (§5.1), the Assimp `AI_MATKEY` accounting table (§5.2) and the animation/skin/instancing/morph plan. |
| \subpage doc_blur | **The blur family, and the two-buffer pattern every multi-pass effect needs.** The implemented ping-pong buffer (`GFX/LtePingPong`), box blur and why the separable form is the same convolution at 95.122 % fewer taps, why repeated boxes approximate a Gaussian (variances add), Gaussian separability and support, Kawase downsampling with bilinear midpoint taps (25 -> 9), and why bokeh is not separable and not a box - plus the order the engine will build them in |
| \subpage doc_texture_compression | **Block-compressed formats from table to upload.** The one format table Euphemy and Kaldi share (BCn aliasing DXTn, ids above the special-type bit, one block layout), the DDS/PKM/ASTC and KTX 2.0 readers with their payload arithmetic, a per-API coverage matrix - including why ETC1 and ASTC are `0` in some backends - and the remaining KTX 2.0 / `KHR_texture_basisu` / KTX-frag gap (container reader landed, Basis Universal transcoder still refused). |
| \subpage doc_rendering_roadmap | **What the renderer still needs, in the order it can be built.** The three seams that unblocked the renderer (camera, a pass that owns a target, a surface function), the six dependency tiers, then each family in turn - surface detail (normal/parallax/shells), the BRDF ladder and area lights, shadows (including the camera-motion shadow-stability study), SSAO and screen-space-only reflections/refraction, radiance cascades, transparency and the honest answer to "does deferred kill OIT?", HDR/tonemap/bloom/DOF/motion blur/AA, instancing, automatic LODs and GPU-driven draws, sky/water/particles - each with the API it stands on, the five-target constraint, and the test it ships with. Ends with the late-1990s feature checklist mapped to modern replacements, the first five pull requests, what is refused (including hardware ray tracing), and §10's seam inventory - one row per non-rejected family naming the header that is its seam and the test that pins it. |
| \subpage doc_direct3d_native | **Direct3D 11 and 12 without Windows.** DXVK Native and vkd3d-proton built by the host compiler, why the XCB WSI beats the SDL2 one (the "HWND" is a five-field struct around Sepha's connection and window id), the four Win32 calls our backends actually need, the measured D3D11 run with pixel readback, the D3D12 device that works and the swap-chain handoff that does not, and the six defects in our own code the exercise found. |
| \subpage doc_backend_matrix | **Which HAL command works on which backend.** Five tables over the whole vocabulary - resources, pipelines and draws, transform feedback, queries and presentation - with every cell labelled *yes*, *yes (extension)*, *API* (the API cannot express it) or *gap* (it can, and we have not written it yet), the exact refusal text behind each gap, and the evidence each backend has: compile-only, run on this host, or run on its own platform. |

The module pages these notes describe:

| Module | Role |
|---|---|
| \ref mod_kaldi | The HAL contract: opcode vocabulary, capabilities, status codes, recording facade |
| \ref mod_kaldigl, \ref mod_kaldigles | The OpenGL/OpenGL ES backends and their shared executor |
| \ref mod_kaldivk | The Vulkan backend |
| \ref mod_kaldid3d11, \ref mod_kaldid3d12 | The Direct3D backends (device ownership; no executor yet) |
| \ref mod_lotte | The renderer, text pipeline and GUI built on the HAL |

## References

- [`../index.md`](../index.md) — the documentation tree this folder is a child of.
- [`../../Kaldi/KldCommandBuffer.hpp`](../../Kaldi/KldCommandBuffer.hpp) — the facade,
  documented in place; the tutorial is its walkthrough.
- [`../../ShaderGen/ShaderGen.cpp`](../../ShaderGen/ShaderGen.cpp) — the only place in
  the tree that runs a shader compiler.
- [`../../Lotte/Shaders/shaders.manifest`](../../Lotte/Shaders/shaders.manifest) — the
  modules a build contains.
- [`../../UnitTests/tests/kaldi/KaldiCommandBufferTests.cpp`](../../UnitTests/tests/kaldi/KaldiCommandBufferTests.cpp)
  — the facade's behaviour as executable spec.
