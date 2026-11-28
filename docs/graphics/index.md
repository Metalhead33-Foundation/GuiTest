# Graphics {#docs_graphics_index}

*The Kaldi walkthrough and the shader pipeline*

Status: index (revision 4 — 2026-11-28). Four notes cover the graphics stack: a
hands-on guide to the HAL, the shading-language policy (HLSL first, WGSL supported, both
compiled offline by host tools), the offline-shader experiment that made compilation a
build step, and shader caching - the driver's linked program, which is the one cache that
still runs. The API itself is in the headers and in the [`Kaldi`](../modules/index.md)
module pages; these notes hold the reasoning a header comment cannot carry.

| Note | What it covers |
|---|---|
| \subpage doc_kaldi_tutorial | The raw `GfxOp` command stream and the object-oriented facade side by side, a complete textured triangle, the retirement/lifetime/threading contracts and the per-backend differences. **Start here** before writing a renderer. |
| \subpage doc_shaders | HLSL (primary) or WGSL, authored one module per stage, compiled **offline** to SPIR-V 1.0 for Vulkan 1.0 by `dxc` / `naga` (host tools, never vendored), then cross-compiled by SPIRV-Cross for the other backends; the authoring rules and the history of the three compiler eras. |
| \subpage doc_offline_shaders | The `offline-shaders-experiment`: why the frontend has no compiler, how `ShaderGen` embeds the modules, what it measured, what it deleted and what it kept. |
| \subpage doc_shader_cache | **What is cached today**: the OpenGL/OpenGL ES driver's linked program (`gl/*.bin`, `<driver identity, module words>`-keyed), how it is installed and refused, and what it costs. Plus the record of the retired run-time SPIR-V cache - including the measured answer to "is start-up slow because of the shader compiler?" (it was not). |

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
- [`../../UnitTests/tests/KaldiCommandBufferTests.cpp`](../../UnitTests/tests/KaldiCommandBufferTests.cpp)
  — the facade's behaviour as executable spec.
