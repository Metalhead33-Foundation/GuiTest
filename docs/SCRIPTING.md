# Scripting the sandbox {#doc_scripting}

*The TypeScript sources, the CommonJS modules they compile to, and the loader in between*

Status: guide (revision 3 — 2026-12-22). Audience: anyone adding a screen, a control or a
handler to the sandbox. It describes the TypeScript project under `Sandbox/scripts/`, the
QuickJS-backed CommonJS contract `Sandbox/JS/JsCore.cpp` implements, the handwritten `.d.ts`
surface, a worked example, and how to run the result headlessly. The API the modules call is
in the headers and in [`docs/gui/TUTORIAL.md`](gui/TUTORIAL.md); this note is about how the
files fit together.

## 1. What runs, and in which realm

`GameSystem::startScript()` builds a `JS::Core`, registers the native modules (`CONFIG`,
`System`, `GUI`, `Audio`, `IO`, `Localization`) and calls `Core::run()`. That loads
`scripts/main.js` through the same CommonJS path as every other module: tsc compiled
`Sandbox/scripts/main.ts` into it, and `run()` no longer treats the entry point specially.
The runtime is QuickJS; `JS::Core` creates one QuickJS runtime and context, and the
wrappers in `Sandbox/JS/Wrappers/` use the compatibility bridge in `Sandbox/JS/JsCompat`
rather than linking SpiderMonkey.

A module is compiled into the wrapper Node uses:

```js
(function (exports, require, module, __filename, __dirname) { /* the file */ })
```

and the wrapper is called in the **caller's realm**. Two consequences matter:

- a module gets `exports`, `require`, `module`, `__filename` and `__dirname` as ordinary
  parameters, so `exports.build = build;` and `module.exports = function ...` both work;
- a widget created by one module is an ordinary object in the others. The native wrappers
  keep their C++ half in a reserved slot, and a cross-compartment wrapper has none, so a
  fresh global per module would make every property access unsafe. The loader deliberately
  does not create one.

The loader caches a module by its normalized name (`./audio/sound` and `audio/sound` are
the same entry) and registers it **before** running the body. A cyclic `require` therefore
receives the partial `module.exports` instead of recompiling; the script's own graph is a
DAG, which makes that a safety net rather than a technique.

## 2. Where a module goes

| Directory | Owns |
|---|---|
| `Sandbox/scripts/main.ts` | The composition root: imports the modules and calls their builders in the order the scene expects |
| `Sandbox/scripts/lib/` | Helpers with no state of their own: `localization.ts` (`t`, `mnemonic`), `layout.ts` (the `GUI.Layout` canvas and its arithmetic) and `module-path.ts` (the `__dirname`/`__filename` smoke test) |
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
5. **Call the builder.** In `main.ts`, `import * as Controls from 'ui/controls'` and call `Controls.build()`
   after `Settings.build()` and before `MenuBar.build()` if the bar should paint over the
   screen. Creation order is paint order for same-z widgets.

Rebuild and run. `Sandbox.pro` runs `tsc` into `$$OUT_PWD/scripts`; there is no copy rule
left to keep in step. The compiler is an external tool like `dxc`: a local
`npm install` in `Sandbox/` is preferred, a `tsc` on `PATH` is the fallback, and
`qmake Sandbox.pro TSC=/path/to/tsc` overrides both.

```sh
cd build/Desktop-Debug && env MAKE=/usr/bin/make /usr/bin/make -j16
cd Sandbox && env -u DISPLAY \
  LD_LIBRARY_PATH=$PWD/../Elvavena:$PWD/../Euphemy:$PWD/../Lotte:$PWD/../Haruka:$PWD/../Sepha:$PWD/../Kaldi:$PWD/../KaldiVK:$PWD/../KaldiGL:$PWD/../KaldiGLES \
  ./Sandbox --headless --steps ../../../Sandbox/headless/settings.json --out /tmp/out
```

`env -u DISPLAY` is not cosmetic: without it the harness uses the desktop display and a
window appears there. With it, the program starts its own Xvfb and the run is reproducible.

## 4. Module names, relative specifiers and module metadata

`getCodeFromJsFile()` tries the name as written, then `/scripts/<name>`,
`/scripts/<name>.js` and `/scripts/<name>.mjs`. A *bare* name is root-relative and stays
that way (`audio/sound` is `/scripts/audio/sound.js`); `tsconfig.json` maps those names to
the source files for type checking, and tsc emits the same `require()` call.

A specifier that starts with `./` or `../` is resolved against the directory of the module
that issued it. Each executing module is on `Core::moduleStack`, so a nested require cannot
borrow its caller's directory; the resolved name is normalized (`.`/`..`, both slash kinds,
an optional `/scripts/` prefix) and used as the cache key. Escaping the script root with
`..` is an error, not a silent lookup above `/scripts`.

The wrapper also supplies `__filename` (`/scripts/ui/menu.js`) and `__dirname`
(`/scripts/ui`); `module.filename` carries the same virtual path. `lib/module-path.ts` is
the smoke test the sandbox prints on start-up.

## 5. The road to QuickJS, then AssemblyScript and WasmJIT

The TypeScript stage is the current one. `tsc --module node16` emits CommonJS because
`Sandbox/package.json` has no `"type": "module"`; the loader wraps each file in the same
function Node uses, so `import`/`export` in `.ts` becomes `require`/`exports` in `.js`.

1. **CommonJS.** One file per concern, one `build()` per screen, no globals besides the
   documented ones. Done.
2. **TypeScript.** The sources are `.ts`, the native surface is the handwritten
   `scripts/types/*.d.ts` files, and `Sandbox.pro` compiles them with `tsc` into the shadow
   build. Relative specifiers, `__filename` and `__dirname` are in the loader. Done.
3. **QuickJS now, WasmJIT later.** The SpiderMonkey embedding has been removed and the
   Sandbox now links QuickJS. The long-term path still includes the project's own WasmJIT,
   with AssemblyScript as the source language; that is deliberately out of scope for the
   current stage. The `.d.ts` files are the seam a future WIT description would replace.

`Sandbox.pro` expects QuickJS at `/usr/local/include/quickjs` and `/usr/local/lib/quickjs`
(`-lquickjs`). Vendoring [bellard/quickjs](https://github.com/bellard/quickjs) is an option;
[mquickjs](https://github.com/bellard/mquickjs) is the small-subset alternative, and
[quickjs-ng](https://github.com/quickjs-ng/quickjs) is the community fork. Those alternatives
are documented options, not the linked library today.

The native side is already isolated for it: `Sandbox/JS/Wrappers/` talks to the narrow
`ScriptHost` facade, not to `GameSystem`, so an engine swap touches the wrappers and the
loader, not the menu modules. WasmJIT is imported as the top-level
[`WasmJIT/`](../WasmJIT/README.md) module; wiring it into the Sandbox in place of the QuickJS
host remains future work. The broader asset-tooling, canonical-format and Qt form-editor
direction is recorded in [`ASSET_PIPELINE.md`](ASSET_PIPELINE.md) §4; those plans are
directional and explicitly speculative.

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

- [`../Sandbox/README.md`](../Sandbox/README.md) — the sandbox's own manual: build,
  headless options and the feature walkthrough.
- [`../Sandbox/JS/JsCore.cpp`](../Sandbox/JS/JsCore.cpp) — the loader this note describes.
- [`../Sandbox/JS/JsCompat.hpp`](../Sandbox/JS/JsCompat.hpp) — the QuickJS compatibility bridge used by the wrappers.
- [`gui/TUTORIAL.md`](gui/TUTORIAL.md) — the control-side walkthrough the examples call.
- [`gui/CONTROL_MODEL.md`](gui/CONTROL_MODEL.md) — the widget tree, the pop-up surface and
  the theming contract.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) — the note tree and the checks that keep this page
  listed.

