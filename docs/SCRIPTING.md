# Scripting the sandbox {#doc_scripting}

*The CommonJS module layer, from `require()` to a widget*

Status: guide (revision 1 — 2026-12-13). Audience: anyone adding a screen, a control or a
handler to the sandbox. It describes the module contract `Sandbox/JS/JsCore.cpp` implements,
the directory layout under `Sandbox/scripts/`, a worked example, and how to run the result
headlessly. The API the modules call is in the headers and in
[`docs/gui/TUTORIAL.md`](gui/TUTORIAL.md); this note is about how the files fit together.

## 1. What runs, and in which realm

`GameSystem::startScript()` builds a `JS::Core`, registers the native modules (`CONFIG`,
`System`, `GUI`, `Audio`, `IO`, `Localization`) and calls `Core::run()`. That executes
`Sandbox/scripts/main.js` as a **classic script**; every other file is loaded through the global
`require()` function.

A module is compiled into the wrapper Node uses:

```js
(function (exports, require, module) { /* the file */ })
```

and the wrapper is called in the **caller's realm**. Two consequences matter:

- a module gets `exports`, `require` and `module` as ordinary parameters, so
  `exports.build = build;` and `module.exports = function ...` both work;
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
| `Sandbox/scripts/main.js` | The composition root: requires the modules and calls their builders in the order the scene expects |
| `Sandbox/scripts/lib/` | Helpers with no state of their own: `localization.js` (`t`, `mnemonic`) and `layout.js` (the `GUI.Layout` canvas and its arithmetic) |
| `Sandbox/scripts/audio/` | The sound state: the click player, the music stream and the three volumes (`sound.js`) |
| `Sandbox/scripts/ui/` | The screens and the chrome: `screens.js` (the shared arrays), `menu.js`, `settings.js`, `menu-bar.js` |

The split is by **lifetime**, not by taste. `sound.js` owns the players and the volume
object because the settings screen mutates them; `screens.js` owns the arrays because two
screens and the menu bar all switch them; `layout.js` owns the canvas because every
coordinate is relative to it.

## 3. Adding a screen: the five steps

The examples assume a "Controls" screen with three faders.

1. **Add the data.** Create `Sandbox/scripts/ui/controls.js` with a `build()` that pushes widgets
   and labels into a screen object. It is a normal module:

   ```js
   const GUI = require('GUI');
   const Layout = require('lib/layout');
   const Screens = require('ui/screens');

   function build() {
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

   exports.build = build;
   ```

2. **Give it a slot.** Add `controls: { widgets: [], labels: [] }` to the `screens` object
   in `screens.js`. `showScreen()` iterates every entry, so no other change is needed.
3. **Give it a way in.** Add an entry to `entries` in `menu.js`
   (`{ key: 'menu_controls', enabled: true, onClick: () => Screens.showScreen('controls') }`).
4. **Add the captions.** A caption is a key, never a literal: add
   `menu_controls:0 "Controls"` and `controls_title:0 "Controls"` to
   `Sandbox/localization/english/menu_l_english.yml`. A missing key renders as the key
   itself, which is visible but ugly - that is the failure mode to look for.
5. **Call the builder.** In `main.js`, `require('ui/controls')` and call `Controls.build()`
   after `Settings.build()` and before `MenuBar.build()` if the bar should paint over the
   screen. Creation order is paint order for same-z widgets.

Rebuild and run (the copy rules in `Sandbox.pro` mirror `scripts/lib`, `scripts/audio` and
`scripts/ui` into the build tree):

```sh
cd build/Desktop-Debug && env MAKE=/usr/bin/make /usr/bin/make -j16
cd Sandbox && env -u DISPLAY \
  LD_LIBRARY_PATH=$PWD/../Elvavena:$PWD/../Euphemy:$PWD/../Lotte:$PWD/../Haruka:$PWD/../Sepha:$PWD/../Kaldi:$PWD/../KaldiVK:$PWD/../KaldiGL:$PWD/../KaldiGLES \
  ./Sandbox --headless --steps ../../../Sandbox/headless/settings.json --out /tmp/out
```

`env -u DISPLAY` is not cosmetic: without it the harness uses the desktop display and a
window appears there. With it, the program starts its own Xvfb and the run is reproducible.

## 4. Module names are root-relative

`getCodeFromJsFile()` tries the name as written, then `/scripts/<name>`,
`/scripts/<name>.js` and `/scripts/<name>.mjs`. A module therefore writes
`require('audio/sound')`, not `require('./sound')`. Root-relative names are also what keeps
the cache keys stable.

Relative specifiers are the one piece of CommonJS the loader does not implement yet. They
are a prerequisite for the TypeScript stage (see §5), not a style choice: use the
root-relative form in every new module today.

## 5. The road to TypeScript, then WasmJIT

The module files are already the shape `tsc --module commonjs` emits: a classic script
whose only boundary is `exports`. The planned stages are:

1. **CommonJS now.** One file per concern, `exports.name = ...`, no ES `import`/`export`.
2. **TypeScript next.** Move the same files to `.ts`, add types for the native modules, and
   feed tsc's CommonJS output to the existing loader. The missing loader features at that
   point are relative specifiers and `__dirname`; both are additions to `JsCore.cpp`, not
   a new runtime.
3. **AssemblyScript/WasmJIT later.** SpiderMonkey is a temporary dependency. The long-term
   runtime is QuickJS plus the project's own WasmJIT, with AssemblyScript as the source
   language. That is deliberately out of scope for the current module split.

The native side is already isolated for it: `Sandbox/JS/Wrappers/` talks to the narrow
`ScriptHost` facade, not to `GameSystem`, so the engine swap touches the wrappers and the
loader, not the menu modules.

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
- [`gui/TUTORIAL.md`](gui/TUTORIAL.md) — the control-side walkthrough the examples call.
- [`gui/CONTROL_MODEL.md`](gui/CONTROL_MODEL.md) — the widget tree, the pop-up surface and
  the theming contract.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) — the note tree and the checks that keep this page
  listed.

