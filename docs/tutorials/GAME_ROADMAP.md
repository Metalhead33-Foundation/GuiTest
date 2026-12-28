# Roadmap to a game {#doc_tutorial_game_roadmap}

*From an empty qmake target to a windowed, scripted, audio-enabled 3D game — the architecture proven in Sandbox*

Status: guide - Audience: an application or game developer assembling a complete runtime on top
of MhLib. Every step mirrors the exact integration seams proved in \ref mod_sandbox (`main.cpp`,
`AppSystem`, `GameSystem`, `GuiScene`, `GltfSceneView`, and the four level scenes) and links out
to the deeper subsystem tutorials and policy documents.

## 1. Document map and architecture stack

MhLib separates reusable **engine** libraries from opt-in **plugins**, offline **tools**, and
**game** policy (\ref doc_sdk_roadmap §2). A game links only the layers it needs and plugs its
own gameplay, physics, rules, and content in at the top:

```text
+-------------------------------------------------------------------+
|  Your Game (modeled on Sandbox: AppSystem, GameSystem, scenes)    |
|  rules, gameplay state, physics solver, HUD layout, scripts/mods  |
+-------------------------------------------------------------------+
|  Plugins (opt-in)                                                 |
|  Gltf | Assimp | Procedural | Bsp | Jkl | Build | Daggerfall      |
|  Scripting (QuickJS + WasmJIT embedder seams + Binary I/O)        |
+-------------------------------------------------------------------+
|  Lotte (3D renderer, SceneGraph, HDR post, text/MML, in-game GUI) |
+---------------------+---------------------+-----------------------+
|  Kaldi HAL          |  Sepha              |  Haruka               |
|  VK/GL/GLES/D3D11/12|  window/input/IME   |  audio graph/3D/HRTF  |
+---------------------+---------------------+-----------------------+
|  Euphemy (devices, codecs, .epak, TLS/AEAD/STUN, config, saves)   |
+-------------------------------------------------------------------+
|  Elvavena (DataStream, math/BVH, jobs, logging, netcode, InputMap)|
+-------------------------------------------------------------------+
```

| Stage | Question answered | Primary guide |
|---|---|---|
| §2 | How to structure the qmake target, `.pri` hooks, and offline tools | `AGENTS.md`, \ref doc_plugins |
| §3 | How to boot logging, config, PhysFS/`.epak`, localization, and saves | \ref doc_tutorial_foundations |
| §4 | How to open a window, pump events, map input, and run headless checks | \ref doc_tutorial_window_input |
| §5 | How to stand up Kaldi, load meshes, cull a `SceneGraph`, and render HDR | \ref doc_tutorial_rendering_3d |
| §6 | How to mix SFX, music, DSP effects, and 3D spatial audio safely | \ref doc_tutorial_audio |
| §7 | How to layer rich text, themes, HUD anchors, screens, and controls | \ref doc_tutorial_ingame_gui |
| §8 | How to embed TypeScript/QuickJS UI and WasmJIT gameplay or data models | \ref doc_tutorial_scripting |
| §9 | How to ship offline assets, stream worlds, and wire multiplayer | \ref doc_tutorial_assets_net |
| §10 | In what exact order every subsystem must be destroyed | \ref mod_sandbox |
| §11 | References | All guides, policies, and modules |

## 2. Stage 1: Project setup, build hygiene and offline tools

MhLib's core libraries, `WasmJIT/`, plugins, tools, and tests build with **CMake + Ninja** via
`CMakePresets.json`. Never place generated Makefiles, object files, libraries, or executables
outside `build/`:

```sh
cmake --preset release
cmake --build build/cmake-release -j16
ctest --test-dir build/cmake-release --output-on-failure
```

In your CMake game project, link only the `MhLib::*` (and optional `WasmJIT::*`) targets you
consume: `MhLib::Elvavena`, `MhLib::Euphemy`, `MhLib::Sepha`, `MhLib::Haruka`, `MhLib::Kaldi`,
`MhLib::Lotte`, and whichever plugins you enable (`MhLib::Gltf`, `MhLib::Scripting`, etc.).

A game in its **own repository** builds against an installed MhLib, not against this source tree:
`find_package(MhLib 1.0 CONFIG REQUIRED)` from CMake, or `include(<prefix>/<libdir>/qmake/MhLib.pri)`
from QMake (`<libdir>/pkgconfig/mhlib.pc` also exists). The recommended setup is MhLib as a pinned,
editable git submodule (`extern/MhLib`) installed into a project-local prefix by a bootstrap
script; `examples/consumer/` is a working template of exactly that, including the agent rules for
a game repository (`examples/consumer/GAME_AGENTS.md`) and the procedure for propagating engine
fixes back. The shipped game is one directory - executable plus every engine shared object - and
`mhlib_deploy_runtime()` (CMake) or `CONFIG += mhlib_deploy` (QMake) produces it after every build.

\ref mod_sandbox is the in-tree exception: it stays a standalone QMake project that includes
`build/cmake-release/mhlib-consumer.pri`, the uninstalled build-tree bridge. Remember two build
invariants:

- **Do not link `-lKaldi`.** Kaldi is a header-only contract and facade; backends (`libKaldiVK.so`,
  `libKaldiGL.so`, `libKaldiGLES.so`, `libKaldiD3D11.so`, `libKaldiD3D12.so`) are loaded at run
  time via `dlopen`, from the executable's directory first (`Elv::Util::resolveModulePath`).
- **Run compilers offline.** Shaders are compiled at build time by \ref mod_shadergen (`dxc`/`naga`)
  and embedded into `libLotte` (\ref doc_shaders, \ref doc_offline_shaders). Games can ship custom
  precompiled SPIR-V shaders either as `.spv` files (`ShaderGen --spv-only`, loaded from
  `PhysFS::System` / `.epak`) or as custom-namespace embedded C++ tables registered in
  `Lotte::Gfx::ShaderLibrary`. Script bindings are generated at build time by \ref mod_scriptinggen
  from `mh.scripting/1` JSON descriptors (\ref mod_scripting).

At process startup in `main()`, follow `Sandbox/main.cpp`: install an address-space cap with
`RLIMIT_AS` (default 6 GiB, overridable via `--memory-limit=MiB`) so driver reservations fit while
runaway allocations fail loudly instead of starving the host desktop.

## 3. Stage 2: Bootstrapping foundations

Before creating a window or touching the GPU, bring up the headless runtime services in order:

1. **Telemetry and diagnostics:** Register log sinks on `Elv::Util::LogBus`, expose live cvars
   through `Elv::Util::RuntimeSettings` / `Console`, and install `Elv::Util::CrashReporter`
   before running untrusted code or loading drivers.
2. **Configuration:** Parse the game's `.ini` file into `Euph::Conf::Configuration` (for example
   `[Graphics] sBackendLibrary`, `[Audio] sDevice`, `[Game] sLanguage`).
3. **Virtual filesystem:** Initialize `PhysFS::System`, call
   `Euph::Io::registerPackageArchiveArchiver()` so `.epak` archives mount cleanly alongside loose
   directories or `.zip`/`.pk3`/`.grp` packs, and reject raw OS paths from scripts or mods.
4. **Localization:** Load the configured language tables into `Euph::Loc::Localization` (with
   `overlay()` for a fallback language). Never hardcode user-visible strings in C++ or scripts.
5. **User saves:** Resolve writable OS-standard paths with `Euph::Io::resolveUserDataDirectory()`
   and open `Euph::Io::SaveStorage` for crash-safe atomic `ESAV` save slots.

See \ref doc_tutorial_foundations for worked C++ snippets for every item above.

## 4. Stage 3: Window, input loop and headless testing

Follow `Sandbox/AppSystem.hpp` to wrap one `Sph::Window` and one variable-rate frame loop:

1. Construct the window with `Sph::createWindow(descriptor)`. It never returns null: without a
   compositor or backend it returns `NullWindow` (`isValid() == false`), allowing headless tools
   and CI runs to share the same executable.
2. Copy `window->nativeWindowInfo()` into a `Kld::SystemWindowInfo` value while the window is
   alive. This struct is the *only* coupling between \ref mod_sepha and \ref mod_kaldi.
3. Each iteration, clamp wall-clock `deltaTime` (for example `maxDeltaSeconds = 0.25f`) so a
   debugger pause or hitch cannot teleport animations or physics, call `drainEvents()`, run
   `updateLogic(deltaTime)`, and call `render(deltaTime)`.
4. Feed raw keyboard (`Scancode` for gameplay bindings, `KeyCode` for shortcuts, `TextEvent` /
   `TextEditingEvent` for IME text), mouse, and gamepad events into `Elv::Input::InputMap` so
   contexts (`"menu"`, `"gameplay"`, `"vehicle"`) cleanly swap active bindings.
5. Support deterministic scripted replay via `Sph::InputScript` and `window->injectEvent()` —
   the exact mechanism behind `Sandbox --headless --steps`.

See \ref doc_tutorial_window_input for full examples.

## 5. Stage 4: Graphics context and 3D world

Stand up the renderer in the order `GameSystem` and the scene views (`GltfSceneView`, `BspScene`,
`JklScene`, `BuildScene`, `DaggerfallScene`) use:

1. Load the configured Kaldi backend into `Lotte::Gfx::KaldiContext` and obtain its
   `ResourceFactory` and `ClipSpaceConventions` (never hardcode y-flip or depth polarity).
2. Compile no shaders at run time: resolve built-in or custom precompiled SPIR-V through
   `Lotte::Gfx::ShaderLibrary` (in-memory overrides, game-embedded tables, mounted
   `Elv::Io::System`/`PhysFS` roots, and built-in `embeddedShader(name)` fallback), author custom
   materials in `.lss` with `shadingModel custom`, and call `SceneRenderCache::setShaderLibrary()`.
   To drop down to raw `Kld::GfxOp` or OOP proxies, follow \ref doc_kaldi_tutorial.
3. Build a `Lotte::Scene::SceneGraph` holding your transforms (double-precision with
   `FloatingOrigin` for large worlds), `SceneStaticMesh`, `SceneLight`, `SceneCamera`,
   `SceneSkinNode`, and optional `ScenePhysics` hooks (your game owns the physics solver).
4. Per frame, run `updateScene()` and `cullScene()` (optionally paired with `HiZOcclusionConsumer`
   and `ClusterPass`), record directional cascades into `CascadeShadowAtlas`, render sky/IBL
   (`SkyboxPass` + `IblPrefilterPass`), draw opaque, alpha-cutout, `polygonOffset` decal, and
   translucent/WBOIT batches via `ForwardPass` (or Tier-5 `DeferredPass`), and finish with
   `HdrChain::resolve()` (SSAO, bloom, auto-exposure, grading/CLUT, FXAA/SMAA/TAA, dither).
5. To embed a live 3D scene inside a GUI frame (like `Sandbox`'s viewport), expose it through
   `Lotte::Gfx::RenderSurface` and present it with `Lotte::Gui::TextureView` — rendering the 3D
   surface *before* opening the GUI render pass (\ref doc_gui_render_surfaces).

See \ref doc_tutorial_rendering_3d for the complete frame walkthrough and \ref doc_materials for
the glTF, Assimp, and `.lss` material pipeline.

## 6. Stage 5: Audio mix and 3D sound

Create the audio stack *after* configuration so `[Audio] sDevice` is available, and keep
declaration order strictly safe:

1. Create `Hrk::Mixer` at one chosen device sample rate and channel layout, then `Hrk::SoundPlayer`
   right after it (so voices unregister before the mixer dies).
2. Open `Hrk::PortAudioDevice` against the mixer (it safely constructs an invalid no-op device if
   no sound card exists, and reconnects automatically on device loss).
3. Guard every mutating call on `SoundPlayer`, `SoundStreamer`, or `ModuleStreamer` with the
   device lock (modeled on `Sandbox::AudioLock`).
4. Conform decoded SFX upfront with `Euph::Media::Audio::SoundClip::conformTo()`, stream music
   through `Hrk::SoundStreamer` (OGG/WAV/FLAC) or `Hrk::ModuleStreamer` (MOD/XM/IT/S3M), layer
   environment FX via `Hrk::FX::EffectSlot`, and drive 3D positioning, Doppler, cones, `.mhr`
   HRTF, and host-supplied occlusion through `Hrk::AudioScene`.

See \ref doc_tutorial_audio for full snippets.

## 7. Stage 6: In-game GUI, HUD, themes and text

Lotte's GUI is built for real in-game interfaces rather than debug overlays:

1. Load a `DefinitionTheme` (from JSON/CSS or one of the procedural presets: `CrpgStone`,
   `Parchment`, `TacticalMilitary`, `SciFiHolo`), wrap it in `Lotte::Gui::Theme`, and optionally
   attach `ThemeHotReloader` in dev builds for live editing.
2. Initialize `Lotte::Text::FontRepository` (`WODF` v4/v5) and `TextRenderer`, and implement
   `Lotte::Gui::TextPainter` so glyph-atlas uploads happen *before* the render pass opens.
3. Combine two orthogonal layout models in the same frame: a centered virtual canvas
   (`GUI.Layout` / `GuiViewport`) for fixed-composition menus, and `HudLayout`
   (`ViewportAnchor` + `SafeAreaInsets`) for edge-pinned compasses, bars, and minimaps.
4. Manage gameplay vs overlay vs modal states with `ScreenStack` (`InputCaptureMode::GameOnly`,
   `UiOverGame`, `UiOnly`), floating panels with `WindowDesktop`, 3D-projected tags with
   `WorldHud`, and rich UI controls (`ResourceBar`, `ItemSlot`, `RadialMenu`, `CompassStrip`,
   `TacticalMap`, `DialogueView`, `ModelPreview`, `GameOptions`, `NodeGraphCanvas`).
5. Use `CustomShaderEffect` for stylized widgets — the poster child is an SDF/MSDF/MSDFA label
   driven by a custom shader for glowing, metallic, or flame typography. Load custom UI/text SPIR-V
   shaders through `ShaderLibrary` or `Elv::Io::System` via
   `KaldiGuiRenderer::registerNamedCustomEffect()` and `TextRenderer::registerCustomShader()` +
   `pushCustomShader()`/`popCustomShader()`.
6. Wire `AtSpiBridge` if your game ships screen-reader accessibility.

See \ref doc_tutorial_ingame_gui for the C++ in-game toolkit and \ref doc_gui_tutorial for your
first TypeScript screen.

## 8. Stage 7: Scripting, gameplay hooks and mods

\ref mod_scripting gives you both runtimes behind one sandboxed plugin:

- **QuickJS (TypeScript ES modules):** menus, HUD logic, localization glue, hot-reloaded tools,
  and reverse C++ callbacks via `JS::Delegate`.
- **WasmJIT (C, C++, Rust, Zig, AssemblyScript):** sandboxed gameplay loops, mod code, custom
  physics hooks, and Wasm-backed GUI data models via `Wasm::Delegate` and header-only
  `WasmItemModel`.

Author one `mh.scripting/1` JSON descriptor per script module and let \ref mod_scriptinggen emit
QuickJS wrappers, `.d.ts` files, lowered `wasmjit.binding/2` schemas, and Wasm host glue. Every
file import exposed to scripts or guests must go through `PhysFS::System` with
`validateSandboxPath()`.

See \ref doc_tutorial_scripting and \ref doc_gui_delegation for details.

## 9. Stage 8: Asset pipeline, streaming, levels and multiplayer

When moving past prototype content:

- **Offline build pipeline:** convert glTF/Assimp sources into `.lmesh`, `.lmodel`, `.lss`,
  `.lskel`, `.lskin`, `.lmorph`, and `.lanim` with \ref mod_assetconverter; generate `.lvis`
  lip-sync tracks with \ref mod_voiceanalyser; pack deterministic (optionally encrypted) `.epak`
  bundles with \ref mod_assetpacker; resolve GPU texture profiles via `PackageVariantResolver`.
- **Runtime streaming:** drive async CPU loads with `Euph::Asset::StreamingScheduler` and GPU
  uploads/evictions with `Lotte::Asset::GpuAssetStreamer` and `ScenePager`.
- **Worlds and levels:** plug in one of the clean-room level plugins (\ref mod_bsp,
  \ref mod_jkl, \ref mod_build, \ref mod_daggerfall) or build a hybrid cell-grid plus
  sector-portal world following \ref doc_level_formats.
- **Networking:** layer `Elv::Net::Session` over `Euph::Net::UdpTransport` (testing
  deterministically with `LoopbackTransport`), opt in to `AeadSessionSecurity` and
  `StunNatTraversal`, and drive state replication through `ReplicationPipeline` (plus
  `HttpClient` / `HttpServer` for login or patch checks).

See \ref doc_tutorial_assets_net for worked workflows.

## 10. Stage 9: Mandatory teardown and lifetime order

Most hard-to-debug shutdown crashes in a multi-library engine are destruction-order bugs. Follow
the exact reverse-dependency sequence proven in `Sandbox/GameSystem.cpp`:

```text
1. Clear / destroy GUI widgets & SceneStack   (releases JS callback roots & theme refs)
2. jsCore->releaseNativeObjects()             (disconnects signals, runs foreground finalizers)
3. Destroy jsCore, then scriptHost            (no script frame can touch dead engine objects)
4. Destroy themeHotReloader, guiScene,        (all Kaldi proxy handles record destroy ops while
   textRenderer, fontRepository, guiRenderer,  KaldiContext is still alive)
   sceneView, cursors, theme, definitionTheme
5. Destroy kaldi (KaldiContext)               (flushes final destroy commands & destroys device)
6. Destroy audioDevice, then soundPlayer,     (stops callback thread, unregisters voices from
   then mixer                                  mixer before mixer is freed)
7. Destroy window (Sph::Window)               (last; keeps X11 display outliving GL teardown)
```

> **Pitfall:** On X11, calling `dlclose` on `libGL.so` *before* `XCloseDisplay` runs can segfault
> inside the driver's close-display hook (see \ref mod_sepha). Keep the graphics library loaded
> until the window is gone, and always run foreground finalization in QuickJS — never
> `JSCLASS_BACKGROUND_FINALIZE` for engine-mutating wrappers.

## 11. References

- **Sibling tutorials in this folder:** \ref doc_tutorial_foundations,
  \ref doc_tutorial_window_input, \ref doc_tutorial_rendering_3d, \ref doc_tutorial_audio,
  \ref doc_tutorial_ingame_gui, \ref doc_tutorial_scripting, \ref doc_tutorial_assets_net.
- **Pre-existing focused guides:** \ref doc_kaldi_tutorial, \ref doc_materials,
  \ref doc_gui_tutorial, \ref doc_http, \ref doc_writing_a_backend, \ref doc_embedding_surface,
  \ref doc_diagnostics.
- **Roadmaps and policy:** \ref doc_sdk_roadmap, \ref doc_rendering_roadmap,
  \ref doc_gui_roadmap, \ref doc_asset_pipeline, \ref doc_asset_streaming,
  \ref doc_binary_formats, \ref doc_level_formats, \ref doc_plugins, \ref doc_procedural,
  \ref doc_reuse, \ref doc_scripting, \ref doc_documentation, `AGENTS.md`.
- **Module status pages:** \ref mod_elvavena, \ref mod_euphemy, \ref mod_sepha, \ref mod_haruka,
  \ref mod_kaldi, \ref mod_lotte, \ref mod_scripting, \ref mod_scriptinggen, \ref mod_wasmjit,
  \ref mod_assetconverter, \ref mod_assetpacker, \ref mod_voiceanalyser, \ref mod_shadergen,
  \ref mod_sandbox, \ref mod_unittests.
