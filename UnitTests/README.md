\page mod_unittests UnitTests

# UnitTests

`UnitTests` is the project's automated test suite (`TARGET = UnitTests`), built on **Catch2 v3**. It
verifies data round-trips, binary codecs, graphics pipelines, GUI contracts, audio DSP, networking,
platform wrappers, scripting runtimes, and the documentation tree itself (`[docs]`).

Manual, human-driven scenarios live in [`../Sandbox`](../Sandbox/README.md).

**Status: implemented and passing.** **1,630+ test cases** across **192 hand-written `.cpp` suites**
plus **4 generated conformance suites** (`ScriptingGen --emit conformance-tests`). The exact live
count and tag list come from `./UnitTests/UnitTests --list-tests`, which is authoritative.

## Build and run

```sh
cmake --preset release
cmake --build build/cmake-release --target UnitTests -j16
ctest --test-dir build/cmake-release --output-on-failure
./build/cmake-release/UnitTests/UnitTests "[docs]"
```

(`debug` remains available via `cmake --preset debug && cmake --build build/cmake-debug --target UnitTests -j16`.)

`BUILD_RPATH` resolves every sibling shared library automatically — no `LD_LIBRARY_PATH` is
needed. `KaldiVK` is linked for Vulkan translation tables (`VkUtil`) without creating a device.

### `UnitTests`-only linkage and code generation

- **Executing WasmJIT backend (`WasmJIT/Sljit`):** `UnitTests/CMakeLists.txt` links `WasmJIT::Sljit`
  into `UnitTests` **only** (with `-Wl,--no-as-needed`, not into engine libraries or `Sandbox`) so
  `[scripting][wasm][delegate]` and `[scripting][wasm][phase5]` tests execute guest WebAssembly
  modules directly.
- **`ScriptingGen` conformance suites:** `UnitTests/CMakeLists.txt` runs `ScriptingGen` to emit
  Catch2 conformance tests into `generated/conformance/<Base>ConformanceTests.cpp` for:
  - `Tools/ScriptingGen/examples/sample_widget.json`
  - `Sandbox/JS/Descriptors/Localization.json`
  - `Sandbox/JS/Descriptors/IO.json`
  - `Sandbox/JS/Descriptors/Audio.json`
  - `Sandbox/JS/Descriptors/System.json`
  - `Sandbox/JS/Descriptors/GUI.json`
  - `Plugins/Scripting/Descriptors/{ElvCore,EuphServices,HarukaAudio,LottePresentation,PhysFsIo,Random}.json`
- **Catch2 dependency:** System Catch2 v3 discovered via `find_package(Catch2 3)` with a
  `pkg-config` (`catch2-with-main`) fallback. Nothing is vendored.

## Useful Catch2 filters

Always run narrow filters rather than the full suite when iterating; the suite exits non-zero on
failure.

```sh
./UnitTests/UnitTests --list-tests                         # authoritative names, tags, and count
./UnitTests/UnitTests "[docs]"                             # doc tree, page ids, titles, images
./UnitTests/UnitTests "[docs][reuse]"                      # Elv/Euph inventory + no hand-rolled endian I/O
./UnitTests/UnitTests "[docs][tables]"                     # Markdown table column & delimiter rules
./UnitTests/UnitTests "[roundtrip]"                        # serialization round-trip checks
./UnitTests/UnitTests "[asset][converter]"                 # Tools/AssetConverter import/export
./UnitTests/UnitTests "[bsp]"                              # Plugins/Bsp map, shader & PVS culler
./UnitTests/UnitTests "[jkl]"                              # Plugins/Jkl GOB/JKL/MAT/CMP & portal culler
./UnitTests/UnitTests "[build]"                            # Plugins/Build MAP/ART/PAL & 2.5D portal culler
./UnitTests/UnitTests "[daggerfall]"                       # Plugins/Daggerfall WOODS.WLD grid streaming
./UnitTests/UnitTests "[gltf]"                             # Plugins/Gltf importer
./UnitTests/UnitTests "[assimp]"                           # Plugins/Assimp bridges
./UnitTests/UnitTests "[viseme]"                           # .lvis / .lvmap expansion
./UnitTests/UnitTests "[voice]"                            # Tools/VoiceAnalyser formant/LPC/Rhubarb paths
./UnitTests/UnitTests "[shader]"                           # WGSL/GLSL -> SPIR-V (+ SPIRV-Cross)
./UnitTests/UnitTests "[provenance]"                       # producer matrix (incl. [!shouldfail] findings)
./UnitTests/UnitTests "[shadercache]"                      # shader identity, cache layout, warm run
./UnitTests/UnitTests "[spirv]"                            # SpirvAsm assembler & node graph
./UnitTests/UnitTests "[format]"                           # Vulkan/DXGI format tables
./UnitTests/UnitTests "[backend]"                          # Kaldi backend configuration contract
./UnitTests/UnitTests "[dispatch]"                         # Kaldi dispatch (computed goto + switch)
./UnitTests/UnitTests "[capabilities]"                     # HAL fallbacks + status helpers
./UnitTests/UnitTests "[nativewindow]"                     # SDL/Sepha -> native window handles
./UnitTests/UnitTests "[noise]"                            # Euphemy noise determinism and ranges
./UnitTests/UnitTests "[voronoi]"                          # tile Voronoi distances and cell indices
./UnitTests/UnitTests "[procedural]"                       # GUI atlas, materials, icons, renderer
./UnitTests/UnitTests "[icon]"                             # icon payload, cube, emblems, WODI I/O
./UnitTests/UnitTests "[catalogue]"                        # claude and grok icon sheets
./UnitTests/UnitTests "[widget]"                           # theme-driven widget rendering
./UnitTests/UnitTests "[theme]"                            # theme schema, validation, DefinitionTheme
./UnitTests/UnitTests "[json]"                             # Sandbox theme loader (only JSON consumer)
./UnitTests/UnitTests "[gui]"                              # GUI core, layout, controls, models, a11y
./UnitTests/UnitTests "[text]"                             # fonts, MML, CSS, text rendering
./UnitTests/UnitTests "[audio]"                            # Haruka DSP, effects, HRTF, streamer, budget
./UnitTests/UnitTests "[net]"                              # networking foundation (no OS sockets)
./UnitTests/UnitTests "[net][socket]"                      # localhost UDP transport
./UnitTests/UnitTests "[http]"                             # HTTP parser; "[http][socket]" for TCP/UDP
./UnitTests/UnitTests "[eventloop]"                        # polling loop + epoll/eventfd
./UnitTests/UnitTests "[scripting][quickjs]"               # QuickJS core, binding runtime, exceptions
./UnitTests/UnitTests "[scripting][generator][phase3]"     # ScriptingGen IR and emitters
./UnitTests/UnitTests "[scripting][generator][wasm][delegate]" # Wasm::Delegate host-glue emission
./UnitTests/UnitTests "[scripting][wasm][delegate]"        # Wasm::Delegate, ComponentDelegate, ItemModel
./UnitTests/UnitTests "[scripting][wasm][phase5]"          # all 8 WasmJIT embedder seams
./UnitTests/UnitTests "[scripting][binary][phase5]"        # endian-aware binary I/O + QuickJS module
./UnitTests/UnitTests "[scripting][conformance][phase6]"   # generated conformance suites
./UnitTests/UnitTests "Snappy*" -s                         # one group with passing assertions
```

## Shader assets

Nothing in this tree compiles shaders at run time; the tests inspect build-time artifacts:

- `tests/graphics/shaders/EmbeddedShaderTests.cpp` validates every embedded module produced by
  `ShaderGen` as Vulkan 1.0 SPIR-V with SPIRV-Tools, cross-compiles to GLSL with SPIRV-Cross, and
  checks the required renderer shader names.
- `shaders/*.wgsl` compile at build time via `QMAKE_EXTRA_COMPILERS` when host `naga` is on `PATH`
  (override with `NAGA=/path/to/naga`); `tests/graphics/shaders/ShaderAssetTests.cpp` checks those
  blobs. When `naga` is absent, `KALDI_TEST_HAS_WGSL_SHADERS` disables WGSL-only checks.
- `shaders/provenance/` builds probes in HLSL, GLSL, WGSL, Slang, and LLVM IR with whichever host
  compilers are installed (`DXCPATH`, `GLSLANG`, `SLANGC`, `LLC`, `LLVMSPIRV`). The Rust probe
  (`shaders/provenance/rust/`) is opt-in via `PROVENANCE_RUST=1` (or `RUST_GPU=1`). Expected
  Vulkan 1.0 validator rejections carry Catch2's `[!shouldfail]` tag so they stay green while the
  producer behaviour is unchanged and turn red when fixed (see
  [`docs/graphics/SHADER_PROVENANCE.md`](../docs/graphics/SHADER_PROVENANCE.md)).

## Test suites by directory

All 192 hand-written `.cpp` suites live under `UnitTests/tests/`:

| Directory / files | Count | Primary domains covered |
|---|---:|---|
| `tests/*.cpp` (root) | 4 | `EditorRuntimeTests`, `EngineRuntimeTests`, `EngineServicesTests`, `RendererAdvancedTests` |
| `tests/asset/` | 12 | Asset residency/budget (`AssetRuntimeTests`), `AssetConverter`, glTF/Assimp plugins, BSP/JKL/Build/Daggerfall plugins, canonical records (`.lskel`/`.lskin`/`.lmorph`/`.lanim`), visemes, `VoiceAnalyser` |
| `tests/audio/` | 6 | `Haruka` device contract, effects & spatialization, HRTF/advanced DSP, memory budgets, `RingBufferedStreamer`, sound playback |
| `tests/elvavena/` | 10 | `BitStream`, compression (zstd/Snappy), crash reports, core utilities, FFT, fixed-point strings, `JobGraph`, profiler, spatial math, stream buffers |
| `tests/euphemy/` | 10 | Configuration `.ini`, lossless & lossy image codecs, localization, `NeuronProgram`, noise/Voronoi, `.epak` package archives, save storage, wave metadata, Batch 8E |
| `tests/graphics/` (root) | 37 | Camera, clip space, render targets, forward pass, frame graph, shadows, occlusion/Hi-Z, reflections, fog, grass, ocean, auto-exposure, blur, CLUT, colour grading, god rays, ping-pong, post chain, light clusters, compressed textures/KTX2, scene graph/visibility/seams, shell, transmission, writeable textures, Batch 7/8C/8D |
| `tests/graphics/materials/` | 6 | Material library, detail maps, surface scripts (`.lss`), material seam, procedural material GPU, icon GPU |
| `tests/graphics/mesh/` | 6 | `MeshData`, `.lmesh` format, upload, morph targets, skin palettes, vertex formats |
| `tests/graphics/procedural/` | 3 | Atlas packing, procedural GUI atlas, procedural icons & catalogues |
| `tests/graphics/shaders/` | 5 | Embedded shaders, WGSL shader assets, provenance matrix, `SpirvAsm` modules, SPIR-V node graph |
| `tests/gui/access/` | 1 | Accessibility tree, roles, actions |
| `tests/gui/core/` | 16 | Widget contracts, cursor, binding, controls, DPI scaling, focus/navigation, render tree, signals |
| `tests/gui/input/` | 2 | Keyboard/pointer routing and input contracts |
| `tests/gui/layout/` | 6 | Virtual canvas, anchors, box/grid/splitter layout managers |
| `tests/gui/root/` | 1 | `GuiRoot` / top-level scene dispatch |
| `tests/gui/theming/` | 4 | Theme schema, validation, `DefinitionTheme`, contrast/color modes |
| `tests/gui/widgets/` | 26 | Controls (`Button`, `CheckBox`, `ComboBox`, `Dial`, `Grid`, `GroupBox`, `Label`, `ListBox`, `ListView`, `Menu`, `Slider`, `Tabber`, `TextEditor`, `ToolTip`, `TreeView`), item models, drag-drop, validation, composition |
| `tests/kaldi/` | 10 | Backend config, buffer device, Vulkan/DXGI formats, command buffer, dispatch (computed goto + switch), HAL fallbacks, GUI renderer, parallel recording, `VkPipelineCache` |
| `tests/meta/` | 1 | `DocumentationTests.cpp` (`[docs]`, `[docs][references]`, `[docs][titles]`, `[docs][reuse]`, `[docs][tables]`) |
| `tests/net/` | 11 | Transport, loopback, UDP socket, session/security, snapshots, field deltas, clock/RPC, prediction/interpolation/lockstep, replication pipeline, telemetry/congestion, HTTP client/server |
| `tests/platform/` | 6 | `FileWatcher`, native window handles, epoll/kqueue/io_uring/IOCP/select/`EventLoop`, `Sepha` input contracts & batch tests |
| `tests/scripting/` | 6 | QuickJS core/runtime, `ScriptingGen` IR & emitters, binary I/O + QuickJS module, all 8 WasmJIT embedder seams, `Wasm::Delegate`/`ComponentDelegate`/`WasmItemModel` |
| `tests/text/` | 3 | CSS style resolution, `WODF`/`WODI` font round-trips, `TextRenderer` layout & atlas packing |
| `generated/conformance/` (build tree) | 4 | Generated by `Tools/ScriptingGen --emit conformance-tests` for `sample_widget`, `Localization`, `IO`, `Audio` |

## Documentation checks (`[docs]`)

`tests/meta/DocumentationTests.cpp` reads the repository via `UNITTESTS_SOURCE_ROOT` (ignoring
`extern/` and `build/`). Alongside `doxygen Doxyfile` (`docs/DOCUMENTATION.md` §8), it enforces:

- Every documentation note declares a unique `{#doc_...}` id and appears in its folder index.
- Every `\subpage` row resolves; every index page is listed in `docs/index.md` and has no `##`
  sections of its own.
- Every module README declares `\page mod_<folder>` and appears in `docs/modules/index.md`.
- Every note title is at most 40 characters with no Markdown emphasis.
- `## References` (or `## N. References`) is the last `##` section of every note that has one.
- Every referenced image exists with a unique basename Doxygen can copy without collision.
- **`[docs][reuse]`:** Every `Elvavena` and `Euphemy` header is listed in the reuse inventory.
- **`[docs][tables]`:** Every Markdown table is well formed (blank line before, matching column
  counts, `---` delimiter row, no unescaped pipes breaking columns).
- **`[docs][reuse]`:** No hand-rolled binary endian helpers duplicate `Elv::Io::DataStream` across
  `Lib/`, `Plugins/`, `Sandbox/`, or `UnitTests/`.

## Helpers and conventions

`support/TestSupport.hpp` holds deterministic payload generators and `readToEnd()` (drains
decompressing proxy devices whose `size()` reports compressed bytes).

- Tag every `TEST_CASE` with `[module][topic]` so narrow groups can be filtered.
- Use `CHECK` for independent assertions, `REQUIRE` when later assertions depend on success, and
  `CAPTURE()` inside loops over sizes or variants.
- Keep tests deterministic with in-memory devices (`Euph::Io::MemoryDevice`) and zero hardcoded
  host paths. Interactive/exploratory checks belong in `Sandbox`.
