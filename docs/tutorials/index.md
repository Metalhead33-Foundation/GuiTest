# Tutorials {#docs_tutorials_index}

*Hands-on guides to every MhLib subsystem and the end-to-end roadmap to a game*

Status: index - Eight walkthroughs live in this folder: an end-to-end **Roadmap to a game**
anchored in the proven `Sandbox` architecture, plus one practical guide per subsystem not
already covered by a tutorial in another folder. The headers remain the API reference, and
each `<Module>/README.md` under [Modules](../modules/index.md) tracks what exists and what
is still a TODO.

Start with **Roadmap to a game** for the full integration order and teardown contract, then
jump into the subsystem guide you need.

| Tutorial | What it covers |
|---|---|
| \subpage doc_tutorial_game_roadmap | **Start here.** End-to-end blueprint from an empty qmake target to a windowed, scripted, audio-enabled 3D game, tracing every layer `Sandbox` wires together and its mandatory teardown order. |
| \subpage doc_tutorial_foundations | `Elvavena` and `Euphemy` in practice: `DataStream`, `PhysFS`, `.epak` archives, INI config, runtime cvars, localization, atomic `ESAV` saves, job graphs, logging, profiling and crash reporting. |
| \subpage doc_tutorial_window_input | `Sepha` and `Elv::Input`: native windows, DPI scale, physical `Scancode` vs logical `KeyCode` vs IME text, `InputMap` contexts, gamepads, haptics, relative pointer lock, and scripted replay. |
| \subpage doc_tutorial_rendering_3d | `Lotte` 3D above Kaldi: `KaldiContext`, `MeshData`, materials, custom precompiled shaders (`ShaderLibrary` and `.lss`), `SceneGraph`, culling and Hi-Z, cascaded shadows, skybox/IBL, `ForwardPass`/`DeferredPass`, `HdrChain`, and `RenderSurface`. |
| \subpage doc_tutorial_audio | `Haruka` in practice: pull-based mixing, `SoundClip::conformTo`, SFX and tracker music streamers, `EffectSlot` DSP chains, `AudioScene` 3D sound, `.mhr` HRTF, and `AudioMemoryBudget`. |
| \subpage doc_tutorial_ingame_gui | Full in-game UI and text stack: MML and `FontRepository`, procedural themes, style classes, custom UI shaders (incl. SDF/MSDF labels), `ScreenStack`, `HudLayout`, `WorldHud`, and in-game controls. |
| \subpage doc_tutorial_scripting | Enabling scripting in CMake/QMake, authoring `mh.scripting/1` descriptors, auto-generating wrappers with `Tools/ScriptingGen`, QuickJS/WasmJIT/Lua/Ruby/Python embedding, delegation, and an AI coding-agent checklist. |
| \subpage doc_tutorial_assets_net | Offline `AssetConverter`, `VoiceAnalyser`, and `AssetPacker` `.epak` workflows, CPU/GPU streaming, level plugins (`Bsp`, `Jkl`, `Build`, `Daggerfall`), and `Elv::Net` multiplayer. |

Existing focused tutorials live next to the design notes they teach:

| Existing guide | Folder | What it covers |
|---|---|---|
| \ref doc_kaldi_tutorial | `docs/graphics/` | The raw `GfxOp` command stream and OOP facade side by side, a textured triangle, lifetime/threading rules, and backend differences. |
| \ref doc_materials | `docs/graphics/` | One material and mesh pipeline with glTF 2.0, Assimp, and the nine-surface `.lss` surface-script tutorial. |
| \ref doc_gui_tutorial | `docs/gui/` | Writing your first TypeScript screen in `Sandbox`: virtual canvas, two-array screens, theme roles, pop-ups, and headless captures. |
| \ref doc_http | `docs/networking/` | Minimal HTTP/1.1 client and server over `Euph::Io::Socket` with opt-in TLS/HTTPS, chunked transfer, and keep-alive hooks. |
| \ref doc_writing_a_backend | `WasmJIT/docs/` | Adding a new JIT backend under \ref docs_wasmjit_index. |
| \ref doc_embedding_surface | `WasmJIT/docs/` | Engine/embedder/tool/language ownership boundaries in WasmJIT. |
| \ref doc_diagnostics | `WasmJIT/docs/` | WasmJIT diagnostic sinks, traps, and debugging hooks. |
