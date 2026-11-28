# Graphics {#docs_graphics_index}

*The Kaldi walkthrough and the shader pipeline*

Status: index (revision 2 — 2026-11-28). Three notes cover the graphics stack: a
hands-on guide to the HAL, the shading-language policy, and the compiled-shader
cache. The API itself is in the headers and in the [`Kaldi`](../modules/index.md)
module pages; these notes hold the reasoning a header comment cannot carry.

| Note | What it covers |
|---|---|
| \subpage doc_kaldi_tutorial | The raw `GfxOp` command stream and the object-oriented facade side by side, a complete textured triangle, the retirement/lifetime/threading contracts and the per-backend differences. **Start here** before writing a renderer. |
| \subpage doc_shaders | WGSL authored one module per stage, compiled to SPIR-V 1.0 for Vulkan 1.0 by Naga (runtime) and `naga-cli` (build time), then cross-compiled by SPIRV-Cross for the other backends; what the Naga experiment replaced, gained and lost. |
| \subpage doc_shader_cache | Why compiled stages are stored on disk, how a shader gets its 128-bit identity, the per-API directory layout, the failure rules, and the measured answer to "is the start-up slow because of the shader compiler?" (it is not). |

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
- [`../../Lotte/GFX/LtePipeline.cpp`](../../Lotte/GFX/LtePipeline.cpp) — the only place
  in the tree that compiles shaders.
- [`../../UnitTests/tests/KaldiCommandBufferTests.cpp`](../../UnitTests/tests/KaldiCommandBufferTests.cpp)
  — the facade's behaviour as executable spec.
