# Scripting the sandbox {#doc_scripting}

*The TypeScript sources, the native ES modules they import, and the QuickJS loader in between*

Status: guide - Audience: anyone adding a screen, a control or a
handler to the sandbox. It describes the TypeScript project under `Sandbox/scripts/`, the
QuickJS-backed native ES module contract `Plugins/Scripting/QuickJS/JsCore.cpp` implements, the handwritten
`.d.ts` surface, a worked example, and how to run the result headlessly. The API the modules
call is in the headers and in [`docs/gui/TUTORIAL.md`](gui/TUTORIAL.md); this note is about
how the files fit together.

## 1. What runs, and in which realm

`GameSystem::startScript()` builds a `JS::Core`, registers the native modules (`CONFIG`,
`System`, `GUI`, `Audio`, `IO`, `Binary`, `Localization`, `random`) and calls `Core::run()`. That
loads `scripts/main.js` as an ES module: `tsc` compiled `Sandbox/scripts/main.ts` into it, and the
entry point uses the same `import`/`export` path as every other module. The runtime is
direct QuickJS via \ref mod_scripting (`Plugins/Scripting/QuickJS/JsBindingRuntime.hpp`):
`Audio`, `GUI`, `IO`, `Localization`, `System`, and `random` are all generated at build time from
`mh.scripting/1` descriptors by \ref mod_scriptinggen (`Tools/ScriptingGen`), and `Binary` is the
shared endian-aware scalar, batch and schema module from `Plugins/Scripting/Binary/`. Zero
hand-written wrapper `.cpp` files remain under `Sandbox/JS/Wrappers/`.

There are two kinds of module in the graph:

- **Native modules** are QuickJS C modules populated through `JS::Core::insertRawModule()`
  (or `insertModule()`/`insertFunctionModule()`), exposing named ES exports (`GUI.Button`,
  `System.scenes`, `Binary.Buffer`, `CONFIG.Game`, ...).
- **Script modules** are ordinary ES modules emitted by `tsc`. QuickJS resolves imports
  through `Core::JsModuleNormalize()` and loads each file through `Core::JsModuleLoader()`;
  `JS::Core` installs the loader on the runtime with `JS_SetModuleLoaderFunc()`.

All modules share the one QuickJS realm. A widget created by one module is an ordinary
object in every other module: the native wrappers keep their C++ half in a reserved slot,
and a fresh context per module would make every property access unsafe. QuickJS caches a
module by its canonical name, so `./audio/sound` and `audio/sound` resolve to one instance;
cyclic imports follow the standard ES module live-binding rules.

`import.meta` is supported too: the loader installs `import.meta.url` as the virtual
`/scripts/...` path of the module (for example `/scripts/ui/menu.js`). The compiled script
graph is a DAG in practice, so the cycle support is a safety net rather than a technique.

## 2. Where a module goes

| Directory | Owns |
|---|---|
| `Sandbox/scripts/main.ts` | The composition root: imports the modules and calls their builders in the order the scene expects |
| `Sandbox/scripts/lib/` | Helpers with no state of their own: `localization.ts` (`t`, `mnemonic`), `layout.ts` (the `GUI.Layout` canvas and its arithmetic) and `module-path.ts` (the `import.meta.url` smoke test) |
| `Sandbox/scripts/audio/` | The sound state: the click player, the music stream and the three volumes (`sound.ts`) |
| `Sandbox/scripts/ui/` | The screens and the chrome: `screens.ts` (the shared arrays), `menu.ts`, `settings.ts`, `models.ts` (the delegation demo) and `menu-bar.ts` |
| `Sandbox/scripts/types/` | The handwritten `.d.ts` declarations for the native modules |

The split is by **lifetime**, not by taste. `sound.ts` owns the players and the volume
object because the settings screen mutates them; `screens.ts` owns the arrays because three
screens and the menu bar all switch them; `layout.ts` owns the canvas because every
coordinate is relative to it.

## 3. Adding a screen: the five steps

The examples assume a "Controls" screen with three faders.

1. **Add the data.** Create `Sandbox/scripts/ui/controls.ts` with a `build()` that pushes widgets
   and labels into a screen object. It is a normal module:

   ```ts
   import * as GUI from 'GUI';
   import * as Layout from '../lib/layout';
   import * as Screens from './screens';

   export function build(): void {
       const screen = Screens.screens.controls;
       Screens.addLabel(screen, {
           key: 'controls_title', role: 'heading', align: 'centre',
           x: Layout.COLUMN_X, y: 56,
           width: Layout.BUTTON_WIDTH, height: 64
       });
       let y = 160;
       for (const look of ['gold', 'plain', 'wedge']) {
           const slider = new GUI.Slider({
               x: Layout.SLIDER_X, y, width: Layout.SLIDER_WIDTH,
               height: Layout.ROW_HEIGHT, min: 0, max: 1, step: 0.01,
               value: 0.5, look
           });
           screen.widgets.push(slider);
           y += Layout.SETTINGS_ROW_PITCH;
       }
       Screens.addButton(screen, 'menu_back',
           { x: Layout.COLUMN_X, y: y + 32,
             width: Layout.BUTTON_WIDTH, height: Layout.BUTTON_HEIGHT },
           { enabled: true, onClick: () => Screens.showScreen('menu') });
   }

   ```

2. **Give it a slot.** Add `controls: { widgets: [], labels: [] }` to the `screens` object
   in `screens.ts`. `showScreen()` iterates every entry, so no other change is needed.
3. **Give it a way in.** Add an entry to `entries` in `menu.ts`
   (`{ key: 'menu_controls', enabled: true, onClick: () => Screens.showScreen('controls') }`).
4. **Add the captions.** A caption is a key, never a literal: add
   `menu_controls:0 "Controls"` and `controls_title:0 "Controls"` to
   `Sandbox/localization/english/menu_l_english.yml`. A missing key renders as the key
   itself, which is visible but ugly - that is the failure mode to look for.
5. **Call the builder.** In `main.ts`, `import * as Controls from './ui/controls'` and call `Controls.build()`
   after `Settings.build()` and before `MenuBar.build()` if the bar should paint over the
   screen. Creation order is paint order for same-z widgets.

Rebuild and run. `Sandbox.pro` runs `tsc` into `$$OUT_PWD/scripts`; there is no copy rule
left to keep in step. The compiler is an external tool like `dxc`: a local
`npm install` in `Sandbox/` is preferred, a `tsc` on `PATH` is the fallback, and
`qmake Sandbox.pro TSC=/path/to/tsc` overrides both.

```sh
cd build/Desktop-Debug && env MAKE=/usr/bin/make /usr/bin/make -j16
cd Sandbox && env -u DISPLAY \
  LD_LIBRARY_PATH=$PWD/../Lib/Elvavena:$PWD/../Lib/Euphemy:$PWD/../Lib/Lotte:$PWD/../Plugins/Gltf:$PWD/../Plugins/Assimp:$PWD/../Plugins/Procedural:$PWD/../Plugins/Bsp:$PWD/../Plugins/Jkl:$PWD/../Plugins/Build:$PWD/../Plugins/Daggerfall:$PWD/../Plugins/Scripting:$PWD/../WasmJIT/WasmBase:$PWD/../Lib/Haruka:$PWD/../Lib/Sepha:$PWD/../Lib/KaldiVK \
  ./Sandbox --headless --steps ../../../Sandbox/headless/settings.json --out /tmp/out
```

`env -u DISPLAY` is not cosmetic: without it the harness uses the desktop display and a
window appears there. With it, the program starts its own Xvfb and the run is reproducible.

## 4. Module names, relative specifiers and module metadata

A *bare* specifier names a native C module (`GUI`, `System`, `Audio`, `CONFIG`,
`Localization`, `IO`, `Binary`, `random`, plus `print`, `dofile` and `console`) or a root-relative
script path. `tsconfig.json` maps the bare names to `.d.ts` files for type
checking, and `tsc` emits the same bare specifier in the module's `import` statement.

A specifier that starts with `./` or `../` is resolved against the canonical name of the
module that issued it by `Core::JsModuleNormalize()`. The resolved name is normalized
(`.`/`..`, both slash kinds, an optional `/scripts/` prefix) and gets a `.js` extension when
it is a file specifier without one; the result is the cache key QuickJS uses. Escaping the
script root with `..` is an error, not a silent lookup above `/scripts`.

`Core::JsModuleLoader()` reads the canonical path with `getCodeFromJsFile()` (which tries
the name as written, then `/scripts/<name>`, `/scripts/<name>.js` and `/scripts/<name>.mjs`),
compiles it as a QuickJS module, and installs `import.meta.url` as the virtual
`/scripts/...` path (`/scripts/ui/menu.js`). `lib/module-path.ts` prints that URL and its
directory on start-up as the loader smoke test. `dofile()` still evaluates a classic global
script for ad-hoc file execution; it is not part of the module graph.

## 5. The road to QuickJS, then AssemblyScript and WasmJIT

The TypeScript stage is the current one. `tsc --module ESNext --moduleResolution bundler`
emits native ES modules; `import`/`export` in `.ts` stays `import`/`export` in `.js`, and
QuickJS loads the output through its module loader. The old CommonJS wrapper, `require()`
global, `module` object and `__filename`/`__dirname` injection are gone from the default
path.

The CommonJS loader is retained as an **opt-in compatibility mode** for callers that still
ship `require()`/`module.exports` scripts: `Core::run(ModuleFormat::CommonJS)` (or the
`Core::runCommonJs()` convenience wrapper) installs `require` and wraps the entry point in
the same `(function (exports, require, module, __filename, __dirname) { ... })` factory as
before. It resolves bare specifiers against the native module registry and relative
specifiers against the executing CommonJS module, just as the old loader did. Native ES
modules remain the default; `Core::run()` does not install `require`, and the two loaders do
not replace one another.

1. **Native ES modules.** One file per concern, one `build()` per screen, no globals
   besides the documented ones. Native surfaces are QuickJS C modules. Done.
2. **TypeScript.** The sources are `.ts`, the native surface is the handwritten
   `scripts/types/*.d.ts` files, and `Sandbox.pro` compiles them with `tsc` into the shadow
   build. Relative specifiers and `import.meta.url` are handled by the loader. Done.
3. **QuickJS + WasmJIT.** The SpiderMonkey embedding has been removed, and `\ref mod_scripting`
   now ships both QuickJS and WasmJIT (with sandboxed WASI 0.1/0.2/0.3, \ref doc_wasi). For
   QVM-style `game`/`cgame`/`ui` WebAssembly modules, **AssemblyScript** is the canonical
   recommended source language (matching TypeScript syntax across both tiers), while WasmJIT runs
   polyglot modules and components from C/C++, Rust, Zig, Go, TinyGo, MoonBit, Kotlin/Wasm, C#,
   Java, and Dart — see \ref doc_tutorial_scripting §5, \ref doc_language_feasibility,
   \ref languages_index, \ref prop_component_model, and \ref prop_synthetic_objects.

`Plugins/Scripting/QuickJs.pri` prefers `pkg-config quickjs-ng` (shared `libqjs.so`) when
`QUICKJS_PREFIX` is unset and falls back to `$$QUICKJS_PREFIX/{include,lib}/quickjs`
(`/usr/local` by default, `-lquickjs`). Vendoring [bellard/quickjs](https://github.com/bellard/quickjs)
or building against [quickjs-ng](https://github.com/quickjs-ng/quickjs) are both supported by
the plugin; [mquickjs](https://github.com/bellard/mquickjs) remains a documented small-subset
alternative.

The native side is already isolated for it: `Sandbox/JS/Wrappers/` talks to the narrow
`ScriptHost` facade, not to `GameSystem`, so an engine swap touches the wrappers and the
loader, not the menu modules. \ref mod_scripting (`Plugins/Scripting/`, `MhScripting`) is now
**implemented** across three layers:

- **`QuickJS/`**: direct-QuickJS `JsCore`, `JsException`, `JsDelegate`, `JsBindingCommon` and
  `JsBindingRuntime` (the former transitional compatibility bridge has been retired).
- **`Binary/`**: `SandboxIoGuard`, endian-aware `BinaryIo` (scalar/batch/schema over
  `Elv::Io::DataStream`) and `BinaryQuickJs` (`"Binary"` native module).
- **`Wasm/`**: all WasmJIT embedder seams (`WasmQuickJsBridge`, `WasmContinuationBridge`,
  `WasmJsBuiltins`, `WasmAgentScheduler`, `WasmComponentExecutorImpl`, `WasmDelegate`,
  header-only `WasmItemModel`, `WasmHostObjectRegistry`, `WasmDiagnosticsBridge`,
  `WasmRuntimeHostConfig`, PhysFS-only `WasmPhysFsIo`, and sandboxed WASI 0.1/0.2/0.3 under
  `Wasm/Wasi/`, documented in \ref doc_wasi).

\ref mod_scriptinggen (`Tools/ScriptingGen`) compiles `mh.scripting/1` descriptors (used by
`Sandbox/JS/Descriptors/{Audio,GUI,IO,Localization,System}.json` and
`Plugins/Scripting/Descriptors/Random.json`) into direct-QuickJS C++ wrappers, TypeScript `.d.ts`
declarations, lowered `wasmjit.binding/2` JSON schemas, live WasmJIT host thunks, and optional
Lua/Ruby/Python bindings. The broader asset-tooling and editor direction is recorded in
[`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §4.

## 6. Verifying a change

- `UnitTests "[docs]"` checks the note tree and every Markdown table.
- `doxygen Doxyfile` must render without warnings; the output stays under
  `build/doxygen/`.
- The headless `state` files are the GUI's executable record: compare them before and
  after a refactor (the module split was verified by a byte-for-byte comparison of every
  `state` and `frame` file).
- A narrow Catch2 filter (`"[docs]"`, `"[bsp]"`) is the right level for a suite this size;
  the whole binary is not meant to be run casually.

## 7. References

- \ref mod_sandbox — the sandbox's own manual: build, headless options and feature walkthrough.
- \ref mod_scripting — `Plugins/Scripting` (`QuickJS/`, `Binary/`, `Wasm/`), 3-tier modding model, WASI boundary, and alternative languages.
- \ref doc_wasi — sandboxed WASI 0.1, 0.2, and 0.3 host implementation.
- \ref doc_tutorial_scripting — QVM module split, AssemblyScript + polyglot Wasm guide, descriptor authoring, `ScriptingGen`, and CMake/QMake setup.
- \ref mod_scriptinggen — `Tools/ScriptingGen` (`mh.scripting/1` binding generator).
- \ref prop_component_model — WIT and the Component Model (`WasmJIT/docs/proposals/COMPONENT_MODEL.md`).
- \ref prop_synthetic_objects — host-registered Synthetic Objects (`WasmJIT/docs/proposals/SYNTHETIC_OBJECTS.md`).
- \ref doc_language_feasibility and \ref languages_index — WasmJIT language feasibility charter, core studies (\ref lf2_clusters), component arms (\ref lf4_arms), and ABI matrix (\ref lf2_abi).
- [`../Plugins/Scripting/QuickJS/JsCore.cpp`](../Plugins/Scripting/QuickJS/JsCore.cpp) — the QuickJS module loader.
- [`../Plugins/Scripting/QuickJS/JsBindingRuntime.hpp`](../Plugins/Scripting/QuickJS/JsBindingRuntime.hpp) — the direct-QuickJS binding runtime targeted by generated and hand-written wrappers.
- [`gui/TUTORIAL.md`](gui/TUTORIAL.md) — the control-side walkthrough the examples call.
- [`gui/CONTROL_MODEL.md`](gui/CONTROL_MODEL.md) — the widget tree, the pop-up surface and
  the theming contract.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) — the note tree and the checks that keep this page
  listed.

