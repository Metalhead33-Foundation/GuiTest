# Graphics {#docs_graphics_index}

*The Kaldi walkthrough, the shader pipeline, and the passes a renderer is built on*

Status: index (revision 17 — 2026-12-19). Seventeen notes cover the graphics stack; the API
itself is in the headers and in the [`Kaldi`](../modules/index.md) and
[`Lotte`](../modules/index.md) module pages. Start with the Kaldi tutorial.

| Note | What it covers |
|---|---|
| \subpage doc_kaldi_tutorial | **Start here.** The raw `GfxOp` command stream and the object-oriented facade side by side, a complete textured triangle, the retirement/lifetime/threading contracts and the per-backend differences. |
| \subpage doc_shaders | The shading-language policy: HLSL or WGSL, one module per stage, compiled **offline** to SPIR-V 1.0 by `dxc`/`naga` (host tools, never vendored), then cross-compiled by SPIRV-Cross. |
| \subpage doc_offline_shaders | Why the frontend has no compiler: what `ShaderGen` embeds, what the experiment measured, what it deleted and what it kept. |
| \subpage doc_shader_cache | What is cached today — the OpenGL/OpenGL ES driver's linked program (`gl/*.bin`) — and what the retired run-time SPIR-V cache taught. |
| \subpage doc_shader_provenance | Every producer of Vulkan SPIR-V measured against the tree's five targets, with the exact diagnostic when it fails. |
| \subpage doc_spirv_asm | Assembling modules in `uint32_t` from code: the writer, three hand-built reference modules, the node-graph model and its JSON round trip. No compiler, no text. |
| \subpage doc_clustered_lights | Projecting light volumes into a cluster grid: the scatter pass, the depth convention, the capacity/drop contract, and the CPU reference with its compute-shader twin. |
| \subpage doc_culling | Bounds in Elvavena, the frustum planes and their depth convention, the ADL culler seam, and the two occlusion sources behind one gate. |
| \subpage doc_frame_graph | What a frame graph is (and why it is not a scene graph), the linear scheduler that proves ordering, and what is deferred on purpose. |
| \subpage doc_materials | One material *and mesh* pipeline with three border dialects — glTF 2.0, Assimp and the Quake-style `.lss` surface script — its nine-example surface-script tutorial, and the divergences each records. |
| \subpage doc_texture_slots | What the forward shader's 29 sampled-texture slots cost, the three ways to fold them (channel packing, array textures, graph-assembled permutations), and what deferred would change. |
| \subpage doc_blur | The blur family and the ping-pong buffer every multi-pass effect needs: the box/Gaussian relation, Kawase downsampling and the bokeh exception. |
| \subpage doc_texture_compression | Block-compressed formats from table to upload: the BCn/ETC/ASTC table, the DDS/PKM/KTX readers, and the per-API coverage matrix. |
| \subpage doc_rendering_roadmap | What the renderer still needs, in the order it can be built, with the seam each family owns and the test that pins it. |
| \subpage doc_mirrors | Straight planar mirrors without ray tracing: the reflected camera, the clip plane, the winding flip, and the pieces already in the tree. |
| \subpage doc_direct3d_native | Running the D3D11 and D3D12 backends on a Linux host through DXVK Native and vkd3d-proton. |
| \subpage doc_backend_matrix | Which HAL command works on which of the five backends, what refuses it, and what proves each "yes". |

The module pages these notes describe:

| Module | Role |
|---|---|
| \ref mod_kaldi | The HAL contract: opcode vocabulary, capabilities, status codes, recording facade |
| \ref mod_kaldigl, \ref mod_kaldigles | The OpenGL/OpenGL ES backends and their shared executor |
| \ref mod_kaldivk | The Vulkan backend |
| \ref mod_kaldid3d11, \ref mod_kaldid3d12 | The Direct3D backends |
| \ref mod_lotte | The renderer, text pipeline and GUI built on the HAL |
