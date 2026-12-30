\page mod_shadergrapheditor ShaderGraphEditor

# ShaderGraphEditor

*Blender-inspired Qt6 GUI editor for `SpirvAsm` shader node graphs (`lotte-spirv-graph/1` JSON)*

**Status: Implemented.**

`Tools/ShaderGraphEditor` is an opt-in visual authoring tool for `Spirv::Graph::Graph`
material shaders. It reads and writes the canonical `lotte-spirv-graph/1` JSON format via
`Sandbox/SpirvGraphJson.cpp`, live-validates graphs with `Spirv::Graph::validateGraph()`,
assembles Vulkan 1.0 SPIR-V with `Spirv::Graph::generate()`, verifies the binary with
`spirv-val`, previews cross-compiled GLSL via `KaldiGLCommon/GlSpirvShader.cpp`, and
exports `.spv` binaries via `Elv::Io::DataStream<Elv::Util::Endian::Little>`.

## Features

| Component | What it provides |
|---|---|
| `GraphDocument.{hpp,cpp}` | Holds `Spirv::Graph::Graph` plus optional `"editorLayout"` 2D positions (ignored by the engine's strict JSON loader), starter templates (`empty`, `gbuffer`, `lambert_core`, `lambert_core_full`), topological auto-layout, live compile/validate, and `.spv` export |
| `NodeCanvasView.{hpp,cpp}` | Dark Blender-inspired `QGraphicsView` canvas with grid, zoom/pan, category-colored node cards, typed socket colors, interactive cubic Bézier wire dragging, and Delete-key editing |
| `MainWindow.{hpp,cpp}` | Searchable Node Palette dock (all `NodeKind`s and builtin composite groups), parameter Inspector dock, and Validation / Reflection / GLSL Preview dock |
| `main.cpp` | GUI launch (optional `<file.json>` argument) plus headless CLI modes (`--export-template`, `--verify-json`, `--smoke-ui`) |

## Build and CLI

```sh
cmake --preset release
cmake --build build/cmake-release -j16 --target ShaderGraphEditor

# Export a starter template as JSON and verify it headlessly
./build/cmake-release/Tools/ShaderGraphEditor/ShaderGraphEditor --export-template lambert_core /tmp/core.json
./build/cmake-release/Tools/ShaderGraphEditor/ShaderGraphEditor --verify-json /tmp/core.json
```

## References

- [`docs/graphics/SPIRV_ASM.md`](../../docs/graphics/SPIRV_ASM.md)
- [`Lib/SpirvAsm/README.md`](../../Lib/SpirvAsm/README.md)
- [`Sandbox/SpirvGraphJson.hpp`](../../Sandbox/SpirvGraphJson.hpp)
