\page mod_sandbox Sandbox

# Sandbox

`Sandbox` is the project's **manual playground**: a plain console application (`TARGET = Sandbox`)
that a human runs and edits while exploring the libraries. It is not an automated test suite - the
automated, regression-checked tests live in [`../UnitTests`](../UnitTests/README.md).

Hardcoded paths (`/home/legacy/vinque.bin`, `/tmp/testImg.png`, ...), debug printing and
work-in-progress experiments are **explicitly allowed here**. Nothing in this module is expected to
be reproducible on another machine, and nothing here gates a change.

**Status: intentional scratch space.** Expect unused or orphaned functions; they are kept around as
starting points for manual experiments (graphics work especially).

## Build and run

```sh
cd build/Desktop-Debug
/usr/bin/qmake6 ../../Project.pro
env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Lib/Haruka:Lib/KaldiVK:Lib/KaldiGL:Lib/KaldiGLES ./Sandbox/Sandbox
```

The sibling shared libraries are not found through an rpath, so the `LD_LIBRARY_PATH` prefix is
required - including the Kaldi backend the graphics context loads at run time (`KaldiVK`, and
`KaldiGL`/`KaldiGLES` when those are selected).

`Sandbox.pro` also compiles `shaders/offline_smoke.hlsl` to SPIR-V with `dxc` (an external
tool on `PATH`, the same compiler `ShaderGen` drives) next to the executable. `main()` reads
`/shaders/offline_smoke.spv` back and prints its size and SPIR-V magic, so the offline
pipeline is visible on every run instead of being a claim in a README. The rest of the
pipeline is described in [`docs/graphics/SHADERS.md`](../docs/graphics/SHADERS.md).

Shaders are **not** compiled at run time any more: Lotte's six GUI and text modules are
compiled by `dxc` at build time and embedded in the library, and `GameSystem` logs them
at start-up (`[shaders] … embedded at build time by …`). What is still cached on disk is
the **driver's** linked program, which Lotte can never produce: on the GL family the
backend keeps it as `overwrite/shadercache/gl/<key>.bin` (or `gles/`), and a warm run
serves the three pipelines from there instead of letting the driver compile them again.

`[Graphics] bShaderCache = false` in `config.ini` turns that backend store off. The
start-up log reports what it did:

```text
[shadercache] linked program served from the cache
[shadercache] 6 hit(s), 0 miss(es), 0 store(s), 0 rejected; compiler ran 0.00 ms, cache I/O 0.09 ms
```

That line is the measurement the cache exists to make possible: on this machine the six stages
compile in under three milliseconds, so the shader compiler is not what makes the sandbox slow
to start. The numbers, and the one ~300 ms cost a cold run pays for probing a mounted USB drive,
are in [`docs/graphics/SHADER_CACHE.md`](../docs/graphics/SHADER_CACHE.md).

## Verifying the three backends

The frame a backend produces can be compared without a compositor and without a GPU:
`Xvfb` keeps the framebuffer in server memory, so capturing the virtual screen returns
what the backend drew, and Mesa's software drivers cover every API at once -
`lavapipe` for Vulkan, `llvmpipe` for OpenGL and OpenGL ES.

```sh
Xvfb :99 -screen 0 1024x768x24 &
# sBackendLibrary lives in overwrite/config.ini; change it per run.
DISPLAY=:99 VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json \
    ./Sandbox/Sandbox &                                   # libKaldiVK.so
DISPLAY=:99 xwd -root -silent | magick xwd:- -crop 640x480+0+0 +repage vk.png

DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1 ./Sandbox/Sandbox &   # libKaldiGL.so
DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1 \
    __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json \
    ./Sandbox/Sandbox &                                   # libKaldiGLES.so

magick compare -metric AE vk.png gl.png null:      # 8 pixels: cursor rounding
magick compare -metric AE vk.png gles.png null:    # the same 8
```

A backend that renders nothing does not fail loudly: it produces a uniform fill and a
handful of distinct colours instead of roughly 4200. That is how the `ARB_gl_spirv`
experiment was caught - every stage specialized and the program linked, and the window
came out near-black (see [`docs/graphics/SHADERS.md`](../docs/graphics/SHADERS.md) §5.1).

**Note.** A capture of a *GPU-backed* window through `XGetImage` is not reliable without a
compositor, for OpenGL and Vulkan alike: the pixels are presented, not copied into the
X server. The virtual display above exists to make the capture trustworthy, so compare
frames that came from it and not from the real screen.


## JavaScript

The Sandbox embeds QuickJS through `Plugins/Scripting` (`\ref mod_scripting`). The old MozJS / SpiderMonkey embedding and the transitional `JsCompat`/`JsUtil` compatibility layers have been removed; every Sandbox module (`Localization`, `IO`, `Audio`, `random`, `System`, `CONFIG`, and `GUI`) now runs directly on the QuickJS C API via `JsBindingRuntime.hpp` and `Tools/ScriptingGen`. All script-accessible file I/O is mediated exclusively by `PhysFS::System` (`Sandbox/JS/Wrappers/Io/IoHost.hpp`) with path-traversal rejection. The ES module loader and native C-module surface live in `Plugins/Scripting/QuickJS/JsCore.cpp`. Native ES modules are the default; the legacy CommonJS loader is available as an opt-in compatibility mode through `Core::run(JS::ModuleFormat::CommonJS)` or `Core::runCommonJs()`.

`Plugins/Scripting/QuickJs.pri` prefers system `quickjs-ng` via `pkg-config` (shared `libqjs.so`) when `QUICKJS_PREFIX` is unset, and falls back to `$$QUICKJS_PREFIX/{include,lib}/quickjs` (`/usr/local` by default, `-lquickjs`). Vendoring [bellard/quickjs](https://github.com/bellard/quickjs) or using [quickjs-ng](https://github.com/quickjs-ng/quickjs) are both supported; [mquickjs](https://github.com/bellard/mquickjs) remains a documented small-subset alternative.

[WasmJIT](https://github.com/Metalhead33-Foundation/Wasmjit/tree/master) is imported as the top-level [`WasmJIT/`](../WasmJIT/README.md) module; a Wasm/WasmJIT host replacing the QuickJS layer remains future work. The related asset-tooling and GUI-editor direction, explicitly marked speculative, is in [`docs/ASSET_PIPELINE.md`](../docs/ASSET_PIPELINE.md).

The script sources are **TypeScript**, compiled offline into the native ES modules
`JS::Core` loads. `scripts/main.ts` is the composition root: it imports the modules under
`scripts/` and calls their builders in the order the scene expects. `lib/` holds the
localization and canvas helpers, `audio/` owns the click sound, the music and the three
volumes, `ui/` builds the menu, the settings screen, the models screen and the menu bar, and
`scripts/types/*.d.ts` is the handwritten declaration of the native surface (`GUI`,
`System`, `Audio`, `CONFIG`, `Localization`, `IO`, `random`, `print`). The main menu (a scene
picker, New Game, Continue Game, Load Game, Settings, Credits, Exit), its localization keys, the
Settings hub (Game, Graphics, Back) with the Game page's three volume sliders, its resolution
drop-down, its fullscreen check box and its player-name field, the Graphics page with its
renderer and texture-quality drop-downs, the persistent Game/View/Help menu bar with submenus,
the tooltip on the Settings button and the splitter are declared in those modules; the engine
half only provides services, and `GameSystem` contains neither a caption nor a demo song path, a
volume or an MML string. The main menu and the paused menu sit on the tiled theme stone
background (`System.setBackground('BACKGROUND')`, drawn behind the widgets and skipped under the
loading cover), and the live scene overlays a smoothed frames-per-second readout top-right
(`hud_fps`), so the picker and the demo controls have a visible home without adding another
screen.

`Game > sScene` stores the scene chosen from the picker. The list comes from `System.scenes()`:
`GltfSceneView::discoverScenes` puts **Sponza Demo** first, then the built-in **Water Viewer**
(`SceneDescription::waterViewer`: no glTF sources at all - just the FFT ocean and the 100-unit
water grid, with the water stage forced on and its own camera floating above the surface), then
the two built-in head demos **Doll Head Demo** and **MetaHuman Lip-Sync Demo** (see *The head
demos* below), and then every mounted `glTF-Sample-Assets/Models` directory that has a `.gltf`
under `glTF/` (or directly in the model folder), parsing each document's buffer list so
multi-buffer and data-URI models load as well as single-buffer ones. `Continue Game` starts disabled and becomes enabled
only after New Game actually creates a scene; Esc pauses the running scene instead of destroying
it, the menu comes back with Continue enabled, and Esc again or Continue resumes it. `New Game`
from the paused menu replaces the parked scene with the newly selected one.

`Sandbox.pro` runs `tsc` into the shadow build's `scripts/` directory; there is no
copy-the-JavaScript rule left. A local `npm install` in this directory installs the pinned
`typescript`, a `tsc` on `PATH` is the fallback, and `qmake Sandbox.pro TSC=/path/to/tsc`
overrides both. `npm run typecheck` runs the same project with `--noEmit`. Module imports
use native ES relative specifiers (`./screens`, `../lib/layout`); the QuickJS loader resolves
them against the importing module and installs each module's `import.meta.url`.

The **Graphics** page stores `[Graphics] sRenderer` (`forward` or `deferred`; deferred currently
logs that it falls back to forward until the G-buffer path lands), `[Graphics] uTextureSize`
(512/1024/2048 decoded texture cap) and `[Graphics] sAntiAliasing` (`off` default, `fxaa`, `smaa`, or `taa`).
All three are read by `GameSystem` when a scene starts; the
headless exit path writes `config.ini` before `_Exit`, so scripted captures persist the same
settings as the interactive run. The Settings fullscreen checkbox is applied live through
`System.setFullscreen`, stored as a typed `bFullscreen`, and requested after the Sepha window is
mapped so the window manager honours it on the next launch. Both pages return to the Settings
hub, whose Back button returns to the main menu.

The **Help > Models** screen is the delegation demo and the range-control gallery. Its list is a
`GUI.ListModel`: a native `AbstractListModel` whose every virtual call lands in the screen's
closures, and whose "Reverse the rows" button mutates the array and calls `model.reset()`. The
list's `overflow` policy is `scroll` by default (clipped rows, wheel/keys scroll); the "Truncate
to the viewport" check box switches it to `truncate`, which clips and shows only the complete
rows without moving the viewport. The same screen shows continuous horizontal and vertical
`GUI.Slider`s, toothed/stopped sliders in both orientations (`values: [1, 5, 15, 100]`), a
continuous `GUI.Dial` and a stopped dial. The sliders and dials all use the same `RangeValue`;
the stopped forms snap only to their explicit stops, and the slider's fallback painter draws a
textured stone detent per stop while the dial draws one SDF tick sprite per stop. Slider fill
indicators are opt-in (`fill: 'wedge'`) and appear only in the Settings volume rows; the Models
sliders are plain. The dial needle is an SDF sprite too, drawn as an angled textured quad. The vertical sliders use
the generated vertical stone tracks; the dials use the generated stone dial face rather than the
horizontal thumb's gem, so both controls share the gesture/value model but not a stretched face. Large integer ranges stay the
floating-point recipe: take the continuous value and scale it on the consumer side.
Below the list is a `GUI.Widget` composed of a `TextInput` and two `CheckBox`es
created with `attach: false`; the scene sees one widget and forwards its clicks to the child
under the pointer. Clicking the stepper's editor focuses it (the `05-composite-focus` capture
types into it), and its `inputMode: 'integer'` rejects ordinary text. The caret follows the click,
so typing appends or inserts at the clicked position and Backspace/Delete edit there; the
`05a-backspace`/`05b-retyped` captures show the same character removed and entered again.
"Remove the + step" exercises the live child list: the check box leaves the composite and the
remaining `-` still works.
[`docs/SCRIPTING.md`](../docs/SCRIPTING.md) is the module/build contract;
[`docs/gui/DELEGATION.md`](../docs/gui/DELEGATION.md) is the model/composite bridge.

The drop-down is the sandbox's proof that a control can escape its rectangle: the combo box is a
30-pixel header, and opening it hands a `ListBox` to the scene's pop-up surface
(`GuiScene::popups()`), which draws it over the page and takes the presses that land on it. Nothing
below the combo is reserved for the list any more - the settings screen is as tall as its controls,
which is the difference between a drop-down and a hole in the layout.

The menu bar goes one step further and proves the surface is a *stack*: its **View > Resolution**
submenu is a second level beside the first, both drawn, both interactive, and Escape peels one
level at a time. The bar owns no drawing of its menus; it hands them to the same host and reads the
press point the host reports when an outside click dismisses them, which is how moving (or clicking)
onto another title switches menus instead of merely closing one.

The captions carry their own keyboard route: `&Game` draws "Game" with an underlined `G`, Alt+G
opens it from anywhere (the scene offers Alt and F10 to the first bar), and a bar whose titles do not
fit reserves a chevron and lists the hidden titles in a normal menu. The Settings button's hint has a
separate title line (`tooltipTitle`) and `showTooltipAlways`, so the demo exercises both halves of
the tooltip title support.

Two rules keep the script honest:

* **No visible string is written in C++ or inline in the script.** Every caption is a
  localization key (`menu_new_game`, `settings_volume_music`) read from `Localization`,
  and an unknown key renders as the key itself rather than as an empty widget.
* **No layout constant pretends to be a theme.** A caption asks the theme for its styling
  (`element: 'button'`, `role: 'heading'`, or a `style` object from `System.textStyle()`), so a
  new theme restyles the menu without touching the script.

### Layout: a virtual canvas, not window pixels

A script lays its GUI out on a **virtual canvas** and never reads the window size to do it.
`new GUI.Layout({width: 800, height: 600})` declares that canvas; every `x`/`y`/`width`/`height`
afterwards is in *canvas units*, and the engine maps the canvas onto whatever the window is:

| Window | Canvas | Scale | Result |
|---|---|---|---|
| 800x600 | 800x600 | 1.00 | identical to the design |
| 640x480 | 800x600 | 0.80 | the whole menu, 20% smaller - nothing clipped |
| 1920x1080 | 800x600 | 1.80 | 1440x1080 of canvas, centred, letterboxed left and right |

Three numbers describe the mapping, and they are all a layout ever needs:

* `UI.scale` - real pixels per canvas unit (what a font size is multiplied by: a 34-unit
  caption is 27.2 real pixels at 0.8x, and the SDF atlas is rasterized at 27.2, not scaled up).
* `UI.aspect` - the canvas's width/height. `UI.resolution` reports the window's, for the rare
  case that truly needs it (a screenshot filename, a debug overlay); a layout should not.
* `UI.visibleWidth` / `UI.visibleHeight` - how much canvas the window shows. Under `mode: 'fit'`
  (the default) this is never smaller than the canvas, so the canvas always fits; when the window
  is wider than 4:3 it is *wider* than the canvas, which is the room a future "big screens get more
  room" policy may grow into. `mode: 'fill'` covers the window instead and crops the overflow.

Two ways to write a coordinate, both resolution-free: canvas units (`y: 160`) or normalized
fractions of the canvas (`UI.x(0.5)`, `UI.w(0.45)`). `uiScale` is the player-facing multiplier on
`scale` - the knob for "the text is too small at 4K"; `minScale`/`maxScale` clamp the result and
are off by default, because clamping trades "the canvas always fits" for "the text is never huge",
and that trade-off is a policy this tree has not decided yet.

A widget created *before* any layout exists lives on a canvas equal to the window, i.e. canvas
units are pixels - which is what an old pixel-based script expects.

Two things a layout must never do, because they reintroduce the resolution the canvas exists to
hide: **storing a pixel rectangle** (a widget's box is kept in canvas units by `Sandbox::GuiScene`
and re-derived on every viewport change) and **branching on the window size** to fake scaling
(`if (width > 1920) { bigger }`). A fraction (`x: UI.x(0.5)`) is the supported way to be
relative; `UI.resolution` is for screenshots and debug overlays, not for layout decisions.

### The script modules

| Module | Surface | Backing engine type |
|---|---|---|
| `System` | `setRichText(mml, {x, y, spacing, wordSpacing, scale})`, `loadTexture(path)` / `new System.Texture(path)`, `textStyle(roleOrElement)`, `setConfig(section, key, number)`, `quit()`, `viewport` (the *real* window size; a layout should use `GUI.Layout` instead) | `Lotte::Text` MML + layout, `Lotte::Gfx::WriteableTexture2D`, `Lotte::Gui::Theme::textStyle()`/`elementTextStyle()`, `Euph::Conf::Configuration` |
| `Localization` | one read-only property per loaded key (`L.menu_exit`), `get(key)` with the key as the fallback, `count` | `Euph::Loc::Localization` |
| `GUI` | `new GUI.Layout({width, height, mode?, uiScale?, minScale?, maxScale?})` with `width`, `height`, `aspect`, `scale`, `visibleWidth`, `visibleHeight`, `mode`, `resolution`, the assignable `uiScale` and the normalized helpers `x(n)`, `y(n)`, `w(n)`, `h(n)`; `new GUI.Button({x, y, width, height, element?, texture?, uv?, colours?, enabled?, hidden?, tooltip?, tooltipTitle?, tooltipIcon?, showTooltipAlways?})`, properties `x`, `y`, `width`, `height`, `enabled`, `hidden`, `hovered`, `pressed`, method `remove()`, and the assignable `onClick`; `new GUI.Slider({x, y, width, height, min?, max?, step?, value?, values?, fill?, orientation?, tickFrequency?, tickStyle?, enabled?, hidden?})` with `value`, `min`, `max`, `values`, `fill` (`none` by default, `wedge` opt-in), `discrete`, `stopCount`, `tickFrequency`, `tickStyle`, `enabled`, `hidden`, `remove()` and the assignable `onChange`; `new GUI.Dial({x, y, width, height, min?, max?, step?, value?, values?, ticks?, startAngle?, endAngle?, enabled?, hidden?})` with the same value/stop properties, `ticks`, `enabled`, `hidden`, `remove()` and `onChange` - a dial uses the same `RangeValue` as a slider, while `values` turns either into the small-enum/gear form; `new GUI.Label({text? / key?, element? / role? / style?, align?, scale?, x, y, width, height, hidden?})` with `text`, `key`, `hidden`, `box(x, y, width, height)` and `remove()`. When a theme is loaded the widget is drawn through `element` (default `button`) and `width`/`height` default to that element's `minimumSize`; `texture`/`uv`/`colours` stay as the unthemed fallback; `new GUI.TextInput({x, y, width, height, text?, placeholder?, multiline?, focused?, hidden?})` with `text`, `placeholder`, `focused`, `hidden` and `remove()` - the first script-visible *Lotte* control; `new GUI.MenuBar({x, y, width, height, titleWidth?, hidden?, menus: [{title, items: [{text, command?, enabled?, separator?, items?}]}]})` with `open`, `index`, `menuCount`, `hidden`, `openMenu(i)`, `closeMenu()`, `remove()` and the assignable `onCommand(command)` - an item with `items` is a submenu, and the wrapper forwards a menu's `(Menu*, index)` commit to the command string each row was authored with; `new GUI.Splitter({x, y, width, height, orientation?, ratio?, position?, minSize?, minExtra?, thickness?, tabStop?, first?, second?, hidden?})` with `ratio`, `position`, `hidden` and `remove()`, where each pane is authored as `{text / key, align?}` and becomes a `Label` (the native splitter accepts any widgets) | `Sandbox::ScriptButton` and the Lotte controls in a `Sandbox::GuiScene` |
| `Audio` | `new Audio.Module(path, {volume, repeating, playing})`, properties `playing`, `paused`, `status`, `volume`, `repeating`, `cursor`, `valid`, method `stop()`; `new Audio.Sound(path, {volume})` with `valid`, `volume`, `duration` and `play()` - a missing file yields `valid === false`, and `play()` is then a no-op | `Hrk::ModuleStreamer` inside the sandbox's `Hrk::Mixer`, and `Hrk::SoundPlayer` for one-shots |
| `IO` | `new IO.File(path, "r"\|"w"\|"a"\|"rw"\|"ra")`, `readString()`, `read(n)`, `writeString(s)`, `seek(offset, "set"\|"cur"\|"end")`, `flush()`, `size`, `tell`, `eof`, `valid`; `IO.exists`, `IO.isFile`, `IO.isDirectory` | `Elv::Io::System` / `Elv::Io::Device` |
| `random`, `CONFIG`, `console`, `print`, `require`, `dofile` | unchanged | `JsRandom`, `Euph::Conf::Configuration` |

A table entry like `colours: {idle, hover, active, disabled}` is an MML colour string
(`'#4a6580ff'`, `'#abc'`, or a web colour name) parsed by `Lotte::Text::parseMarkupColour`, so a
script speaks the same colour language as the text it renders.

### Text painting and the keyboard

A Lotte control draws its own frame but cannot draw text: glyphs come from
`Lotte::Text::TextRenderer`, whose atlases have to be created and uploaded *before* a render pass
opens. The seam is `Lotte::Gui::TextPainter` (`Lib/Lotte/Gui/Controls/LteLabel.hpp`): a control hands the
application a `TextBlock` (text, attributes, rectangle, alignment, optional caret, optional
selection range and its plate colour) instead of pretending to be a text renderer.

The sandbox implements that seam in `GuiScene`:

1. `GuiScene::textPainter()` returns the callback a control is given; it *collects* the block
   (`drawTextBlock`) and draws the selection plate immediately, because a plate is an ordinary
   `GuiRenderer` quad and the frame is still open. The host is the only side that knows where a
   byte offset lands, so the plate belongs to the painter rather than to the control.
2. `GuiScene::beginTextFrame()` (called from `GameSystem::render()` before `prepareText`) turns the
   previous frame's blocks into transient `ScriptLabel`s, so the existing layout service, glyph
   preparation and text pass draw them exactly like the script's own labels.
3. `GuiScene::setTextMeasurer()` installs the host's measure callback (`GameSystem` builds it from
   the same font repository the label layout uses). A text field uses it for click-to-caret; the
   scene uses it to turn a selection's byte range into a plate. One callback, two consumers.

When a popup or tooltip is open, the text pass drops page captions whose **laid-out glyph bounds**
intersect the overlay, not captions whose layout box does. Menu captions use the whole button
rectangle as their box with the text centred inside it, so box-overlap testing made a tooltip
grazing the button edge hide a visibly unobstructed caption (the New Game/Settings-tooltip bug).

The one-frame delay is the price of that ordering, and it is written down where it happens: a
static caption does not care, a caret does. The alternative - creating glyph atlases inside a
render pass - is invalid on Vulkan, so the delay is the correct trade.

`GameSystem` routes the keyboard through the same seam the control documents
(`Lib/Lotte/Gui/Core/LteKeyEvent.hpp`): a `Sph::KeyEvent` becomes a `KeyEvent` (the editing subset -
arrows, Home/End, Backspace/Delete, Enter/Tab/Escape) and a `Sph::TextEvent` becomes
`TextInput::insertText`, so a composed character or a dead key arrives as text rather than as a
key code. The GUI sees an event first and the playground only if no field consumed it; `Tab`
stays the sandbox's (it switches cursors). `Sph::Window::setTextInputEnabled(true)` is asked for
at start-up for the same reason. `GuiScene::focusedTextInput()` walks the renderable tree, so a
text field *inside* a composite (a spin box's editor) is found without the composite knowing
about the keyboard.

The window layer is **Sepha** (`Lib/Sepha/SphWindow.hpp`), which models keys, committed text, IME
pre-edit, pointer motion, buttons, the wheel and the window's own state changes; that is the whole
of what an interactive application here receives. Composition is the one thing that depends on the
session rather than on the build: the X11 backends compose through `XIM` when an input method
answers, and derive text from the keysym when none does, so `supportsTextComposition()` reports
per-session and a headless `Xvfb` run says `false` while typing still works. The pre-edit arrives
as `Sph::TextEditingEvent` and is not drawn yet - the payload is there for the day a field wants
to underline it.

`GUI.TextInput` is the first script-visible Lotte control and exercises all three pieces at once
(widget, painter, events), including `onChange` via `connectProjectedQjsSignal`.

### Threading and lifetime

The script executes **on the frame thread**, once, from `GameSystem::initialize()`. That is a
deliberate simplification: a click handler arrives from the window's event loop and mutates the
same objects the frame draws, so the two cannot be on different threads without a marshalling layer
that a temporary demonstration does not deserve. A script that blocks blocks the frame.

The teardown order in `GameSystem::stopScript()` is the part that matters:

```text
widgets  ->  script context  ->  host  ->  renderer  ->  renderer context
```

- a widget's click callback owns a JavaScript root, so widgets must die while the context is alive;
- the context must die before the renderer, because its finalizers release textures and unlink
  streamers from the mixer;
- the host outlives the context, because those finalizers reach the mixer and the audio device
  through it.

**Leaving the loop.** `System.quit()`, Escape and the window's close button all end up as a
`Sph::EventKind::Quit`: the window manager's close button because Sepha translates it, the other
two because they call `Sph::Window::requestClose()`. `AppSystem::run()` stops on it and touches
nothing else - every destructor runs after it returns. It used to leave through `std::_Exit(0)`:
while Lotte linked glslang and SPIRV-Tools, their process-global tables aborted the teardown with
a corrupted arena on roughly two out of three runs once a Kaldi device had existed.
`offline-shaders-experiment` removed both libraries, and the ordinary return was verified clean
over five consecutive device runs, so the workaround is gone.

Two rules follow for anything added here: a wrapper's finalizer must not set
`JSCLASS_BACKGROUND_FINALIZE` (background finalization runs on a GC helper thread and would race the
audio callback), and every audio mutation goes through the device lock (the `Sandbox::AudioLock`
RAII helper in `AudioLock.hpp`, shared by the module and the one-shot wrappers), because
`Hrk::Mixer`, `Hrk::PlaybackState` and `Hrk::SoundPlayer` are read by the audio thread. The one-shot
voices are also stopped before the widgets are released, because they are registered in the mixer
and the audio callback reads that map independently of the script.

`JsBindingRuntime.hpp` stores each wrapper's native half in QuickJS's opaque pointer as a
`NativeHolder<T, Ownership>` (`Unique`, `Shared`, or `Borrowed`) with foreground finalization,
`.dispose()`, `.valid`, and deterministic context-teardown registration in
`Core::releaseNativeObjects()`. The legacy `shared_ptr<void>` id table and deprecated
`JsCompat`/`JsUtil` bridges are gone.

## Running it safely

A run starts with two guards, both visible in the log's first lines:

- **A memory cap.** `main()` sets `RLIMIT_AS`, so a runaway allocation fails inside this process
  instead of pushing the machine into swap. The default is 6 GiB - far above what the program
  needs, because an address-space cap counts what the graphics driver and the script engine
  *reserve*, not what they touch - and `--memory-limit=<MiB>` overrides it.
- **The OpenGL backend.** `[Graphics] sBackendLibrary` defaults to `libKaldiGL.so`; Vulkan is
  opt-in by naming `libKaldiVK.so`. The `Kaldi HAL ... via OpenGL Renderer` line confirms which
  one a run actually got.

Settings live in `overwrite/config.ini` inside the run directory: written on exit, read on start,
before anything asks for a value. Everything the interface exposes - volumes, video mode, the
player's name - comes from there, so what a session changes is what the next session sees.

## The 3D scene ("New Game")

"New Game" opens the scene selected in the picker. Its default first entry is the **New Sponza
glTF scene** (the `main_sponza.zip` architecture plus
`pkg_a_curtains.zip`) through the asset runtime. The glTF's own 72 PBR textures are used - base
colour, packed metallic/roughness, normal and emissive slots - with decode-target uploads now
generating a mip chain and trilinear filtering. The older `SponzaPBR_textures.zip` is mounted for
compatibility but the New Sponza document does not reference it. The scene also mounts the three
skybox packs under `/skybox/{cloudy,planet,seamless}` and loads
`Cubemap_Sky_21-512x512.png` as a horizontal-cross cube map for the skybox pass. `GltfSceneView::recordEnvironmentIbl()` runs the GPU `IblPrefilterPass` over that cube, producing the six-layer irradiance and prefiltered-radiance `Texture2DArray`s and the split-sum BRDF LUT the forward pass samples through `setEnvironmentIbl`: the sky tints the diffuse and specular ambient terms, the constant
ambient fallback is small, and SSAO (using the MRT geometric-normal and ambient-only attachments,
a world-space falloff radius and a projected tap radius) darkens only the ambient term where
geometry is occluded. The sky intensity is held at 0.3 against a 13.75/13.2/12.1 sun with
`exposure = 0.9`, and the main-light shadow visibility attenuates sky ambient by the frame's
`ambient.w` strength (0.85) so the side aisles and arch recesses darken while sunlit floor and
upper-arch patches stay bright. The composite applies luminance-scaled animated film grain and the 4x4
ordered-dither table before the RGBA8 write. The demo also feeds one warm rectangular area light
(evaluated through the 64 x 64 Heitz LTC table in `ltc_quad.hlsl`), resolves the imported glTF
materials' per-binding samplers for the forward pass, and
the first point light's six-face cube shadow through the forward pass. Every other sample-asset
scene is auto-framed from its bounds, scales the SSAO world radius/bias to its size, uses the
generic sun/sky/exposure balance and one directional shadow cascade instead of Sponza's three.
The Graphics page's `uTextureSize` continues to select the decode cap (512/1024/2048), and
`uSsaoVariant` picks the SSAO estimator (0 the golden-angle spiral, 1 HBAO, 2 SAO, 3 GTAO) for
every `HdrChain` the view creates (`SsaoSettings::variant`). `uShadowQuality` (0 Low 512/2x2,
1 Medium 1024/3x3, 2 High 2048/5x5; default `1`) selects the cascade shadow tier and `uShadowFilter`
(0 PCF, 1 PCSS, 2 VSM) selects the shader shadow filter; Sponza's three cascades therefore use
the 3x3 PCF Medium grid out of the box instead of the undersampled 512/2x2 Low preset.
Transparent (`BLEND`) materials are ordered after the opaque and alpha-tested queues,
back-to-front, so they blend over what is already drawn instead of being overwritten by the
opaque bed behind them. Shadow visibility uses the selected PCF grid (rotated per pixel by a
screen-space interleaved-gradient dither), PCSS blocker/variable penumbra or VSM moment filter
over the cascade atlas and the four-slot spot/point shadow atlases, so shadow edges vary
continuously across texel boundaries rather
than stepping through a nearest grid. The glTF hierarchy is a `Lotte::Scene::SceneGraph` of
`SceneTransform` nodes; node rotation/translation/scale channels and morph-weight clips are
imported into `SceneAnimation` tracks and driven by `SceneAnimationManager`, with affected baked
vertex ranges refreshed when a transform changes. Morph targets are built from the glTF accessor
deltas (`Asset::buildMorphTargetSet`), carried by `SceneMorphNode`/`Gfx::MorphTargetSet`, uploaded
as `UploadedMorphTargets`, and rendered through the morph-capable forward/shadow shaders; arbitrary
target counts are supported, so the Morph Stress Test's eight targets and its `weights` clips
animate (skinning remains unimplemented). `KHR_animation_pointer` `baseColorFactor` channels drive
the material colour as well. On teardown the scene destroys every
`GpuAssetStreamer` handle it owns, and uploaded CPU texture payloads become `Evictable`; the CPU
scheduler evicts under budget pressure, while a GPU upload that runs out of budget automatically
destroys unpinned `Evictable` resources first and reports `BudgetExceeded` only when no candidate
can make room.

| Control | Effect |
|---|---|
| `W` `A` `S` `D` | Move in the camera's own frame (scancodes, so an AZERTY keyboard works) |
| `Q` / `E` | Down / up |
| `Shift` | Move faster |
| mouse | Look; the pitch stops just short of vertical |
| `Esc` | Pause the scene and show the menu (press only - the release does nothing). Press Esc again or click Continue Game to resume |

A left click picks the primitive under the cursor (`GltfSceneView::select`): the hit becomes the
selected item and the HDR chain's outline stage (`HdrChainDescription::outlineEnabled`,
`OutlinePass`) draws an inner silhouette outline around its visible fragments, depth-tested
against the scene depth so occluders are never painted over; a click on empty space clears the
selection and the mask.

The camera flies. There is no collision, no gravity and no step offset: those are a game's job, and
a demo that pretended to have them would be mistaken for one.

The eight-target **Morph Stress Test** capture is scripted in
[`headless/morph_stress.json`](headless/morph_stress.json) (`[Game] sScene=MorphStressTest`). Run
it with `DISPLAY` unset so `--headless` starts its own Xvfb, and compare the three frames: the
`weights` clips raise the blocks over time through `lambert_morph.vert` and the morph shadow
variant. The frames are `/tmp/morph-out/morph-01.png`, `morph-02.png`, `morph-03.png` for
`--out /tmp/morph-out`.

**Rigged glTF models animate.** A primitive whose glTF node carries a `skin` is skinned from
that skin's `Scene::SceneSkinNode` (`Lib/Lotte/Scene/LteSceneSkin.hpp`): the node composes
`jointWorld * inverseBind` per joint whenever an animated joint moved, and the view re-bakes the
affected world-space vertex ranges through that palette. The clip that drives the joints is the
ordinary `SceneAnimationManager` TRS path, so there is no separate skin-keyframe layer, and the
mesh node's own transform is not applied (glTF's rule for a skinned mesh). The capture is
[`headless/rigged_figure.json`](headless/rigged_figure.json) (`[Game] sScene=RiggedFigure`):
three frames 40 ticks apart must differ in pose - in the bind pose the silhouette is static and
the three frames agree to within the film grain. `Fox` (24 joints, animated and textured) and
`RecursiveSkeletons` (84 nested skins, 924 nodes) go through the same path.

The view bakes the skin on the CPU (`Gfx::ForwardPass::createSkinned`'s texture and
dual-quaternion variants exist for the GPU skinned draw, but its vertex modules carry no UV or
tangent yet - `docs/graphics/MATERIALS.md` §7), so the palette it reads is the same
`SceneSkinNode::palette()` a GPU draw would upload.

### The head demos

Two faces that move, both built from the lip-sync tooling of
[`docs/ASSET_PIPELINE.md`](../docs/ASSET_PIPELINE.md) §2.4. Their assets live outside the tree,
in `/home/legacy/blenda` (mounted at `/`) and `/home/legacy/voices/SavedVoices` (mounted at
`/voices`); the converted records are in `/home/legacy/blenda/converted`.

| Scene | Document | What moves |
|---|---|---|
| **Doll Head Demo** | `/doll_ramen_arkit_facial_rig_test.glb` as-is | five of the seven meshes carry 419 unnamed morph targets and the `.glb`'s own 17.5 s `weights` clip; `SceneMorphNode` + `lambert_morph.vert` play it |
| **MetaHuman Lip-Sync Demo** | `/converted/male/male_head.gltf` (+ `.bin`) | the head (51 ARKit targets: `jawOpen`, `mouthUpperUp*`, ...), its teeth (5) and its eyes (4): a `--mode rhubarb` `.lvis` track expanded **at load time** against the face's `.lvmap` maps (see below), and the Dorn voice line the track was analysed from. This FBX's `mouthClose` target duplicates `jawOpen` and its `mouthLowerDown*`/`mouthPress*` are near-empty, so the `.lvmap`s drive the jaw through `jawOpen`, the upper lip through `mouthUpperUp*` and the closed viseme (`A` in the Rhubarb map, `M` in the six-viseme one) through `mouthShrugLower`/`mouthRollLower` |

**The lip-sync is expanded by the runtime, not cooked into a clip.** `SceneDescription::visemes`
names one `.lvis` track and the `.lvmap` of each face mesh; `GltfSceneView::initializeVisemeClips`
reads them beside the document and calls `Lotte::Asset::expandVisemeTrack` against each mesh's own
`MorphTargetSet`, then hands the resulting `MorphWeights` keys to `SceneAnimationManager` exactly
as the glTF channel branch does. The document therefore carries **no** lip-sync animation, and a
game with a hundred thousand voiced lines ships one track and one map per rig instead of one
`.lanim` per line per rig. `AssetConverter expand-visemes` still exists for a cook-time pipeline
that wants a baked `.lanim`; the two produce the same keys (a capture of the demo before and
after the switch is pixel-identical).

The male document is the tooling's output, not a hand edit (the track is the **Rhubarb** one -
`Tools/VoiceAnalyser --mode rhubarb`, its `A`..`H`/`X` shapes bound by
`head_rhubarb.lvmap`/`teeth_rhubarb.lvmap`):

```sh
AssetConverter to-canonical /home/legacy/blenda/metaHumanHead_52shapekeys_01.fbx     /home/legacy/blenda/converted/male                  # .lmesh, .lss, .lmorph (Assimp)
VoiceAnalyser "/home/legacy/voices/.../Dorn ... _m2.mp3"     /home/legacy/blenda/converted/voices/dorn_line_rhubarb.lvis  --mode rhubarb --name dorn_line --rhubarb build/rhubarb/rhubarb
AssetConverter to-gltf converted/male/male_head.gltf <4 .lmesh>     --materials ...lss --morph <4 .lmorph>            # no --clip: the lip-sync is the runtime's
```

The six-viseme spectral track (`dorn_line.lvis`, the default `--mode`) and its maps
(`head.lvmap`, `teeth.lvmap`) are kept beside them; switching the demo to them is the
`SceneDescription::visemes` entry with the other `--track` and `--map` (no reconversion).

`SceneDescription::voice` starts the sound on the same frame the scene becomes `Playing`, so the
mouth and the line are in step; a missing file is logged and stays silent. The rig has more
than the lips: the head mesh's `.lmorph` carries `eyeBlinkLeft`/`eyeBlinkRight` and the eye
meshes four `eyeLook*` shapes each, so an idle face (a blink, a glance, a little head motion)
is extra `Weights` clips on the same meshes plus a `Rotation` track on the head node - the
records and `SceneMorphNode` already play them, the tracks are simply not authored yet. The captures are
[`headless/head_doll.json`](headless/head_doll.json) and
[`headless/head_lipsync.json`](headless/head_lipsync.json) (window 640x480, `[Game] sScene=` the
demo's name, `--fixed-dt 0.0166667`): three frames 60 ticks apart must differ, because the
`MorphWeights` tracks move the face every frame.

### How it is built

| Need | Existing type used |
|---|---|
| colour + depth to draw into | `Gfx::RenderTarget` (offscreen, sampleable) |
| the draw, its pipeline and its depth test | `Gfx::ForwardPass` |
| the floor's vertices and indices | `Gfx::MeshData`, `uploadMesh`, `MeshView` |
| the projection | `Gfx::Camera` + `ClipSpaceConventions` |
| presenting it | `Gfx::RenderSurface` + one `Gui::TextureView` presentation of the final colour image (the root path uses a full-window `TexturedQuad`) |

The shell presents the scene by drawing that colour image as a single quad and then rectangles the
interface on top - the level pass, the quad and the draw order are the whole of it. Because a
render pass in Kaldi is a state change rather than a stack, the shell rebinds the window and turns
the depth test off again before the interface draws; a leftover scissor from the interface's own
flush would otherwise clip a level pass to the last widget's rectangle. `RenderTarget::beginPass`
now records a scissor covering the whole framebuffer before every render pass, the clear included,
so the 1024x1024 shadow maps stay whole even when the menu's last clip rectangle was sized for the
640x480 window.

### Nested surface demo (`F3`)

`F3` creates a second, smaller `SceneView`, wraps it in a `RenderSurfaceView` and puts it in a
`GroupBox` panel. The panel is a normal GUI leaf: the surface's target follows the panel rectangle,
and the panel's z-index is what decides whether it covers the menu. It is the inverse placement of
the full-window scene above, and it is intentionally **not** exposed to TypeScript: the only new
script-visible thing would be a high-level view, not a 3D primitive.

The prepass is explicit. `GameSystem::renderNestedSurface()` calls `RenderSurfaceView::prepare()`
before `GuiScene::render()` and restores the default framebuffer/depth state afterwards; the
view's own `render()` only submits the sampled image. `headless/nested.json` presses `F3` twice and
captures both states.

### A BSP level is a scene

The demonstration reader that used to live here (`BspLevel.cpp`, one legacy BSP flavour, unused)
is gone: the format is read by the BSP plugin now ([`Plugins/Bsp`](../Plugins/Bsp/README.md),
`[bsp]`), which reads both revisions and walks the tree.

`BspScene` ([`BspScene.hpp`](BspScene.hpp)) is the scene view for it, behind the same
`SceneSurface` interface `GltfSceneView` implements (`SceneSurface.hpp`): `main.cpp` mounts the
level archives (`pak0.pk3`, `mp_pak0.pk3`, `mp_pakmaps0.pk3` at `/rtcw`), `discoverScenes` appends
`/rtcw/maps/*.bsp` to the scene list, and `GameSystem::startScene` picks `BspScene` for them.

What it does per level: the vertex array is uploaded once, in the surface pass's channel order
(`Position`, `Normal`, `Tangent`, `Colour0`, `TexCoord0`, `TexCoord1` - the level's Z-up
position, normal and UVs turned into the engine's Y-up space, tangent constant), and the index
buffer is sized once and rewritten each frame from `BspDrawList`. Each frame `BspCuller::cull`
walks the tree against the frustum and the level's visibility matrix; the scene then renders
three camera-following directional shadow cascades (`CascadeShadowAtlas` + `ShadowPass` over a
static full-level shadow index buffer), draws the shared cubemap skybox (`SkyboxPass` +
GPU-prefiltered `IblPrefilterPass`), records one `ForwardPass` PBR draw per `(texture, lightmap)`
batch into `HdrChain::sceneTarget()` with the decoded `.tga`/`.jpg`/`.png` base colour, and
resolves the linear HDR buffer through SSAO, bloom, ACES tonemapping, FXAA and dithering into
the display target. There is no per-node draw and no static whole-level mesh.

The camera starts at the level's player entity: the entity's origin is at the player's feet, so
the view is lifted by `kEyeHeight` (26 level units), and the level's `angle` (degrees
counter-clockwise from +X, Z-up) becomes the engine yaw `90 - angle`.

The camera is free - it flies through walls - so the culler is given both a PVS probe radius
(`kPvsProbeRadius`, 64 units) and a near visibility radius (`kPvsNearRadius`, 192 units): nearby
non-solid leaves union their visibility rows so thin void cells inside walls or along trench rims
do not poison the distant PVS, and leaves within the near radius are always drawn. `BspScene` also
parses `<textureRoot>scripts/*.shader` into a `BspShaderTable` so sky/nodraw shader scripts are
skipped and terrain/shader surfaces resolve to their diffuse images, and uploads `BspCuller::extraVertices()`
(tessellated Bezier patches and origin-shifted brush submodels) right after `BspMap::vertices`.

Two things the level's data does not hand the pass for free. The surface pass reads its per-slot
UV transforms from a material-surface block that is all zeros unless a material fills it, and
zero rows collapse the base-colour UV to `(0, 0)` - every surface drawn as one flat texel - so
the scene sets one from a default `MaterialDescription` (identity, coordinate set 0). And the
format's vertex colour is a *light* value (the lightmap sampled at the vertex), while the pass
multiplies vertex colour into the albedo: written as-is it made the map's wood read as flat
near-black, so the channel goes in white, the parsed colour stays in `BspMap::vertices` for a
real lightmap path, and the ambient term stands in for the missing lightmap at about unit
brightness.

Still open in the scene view, and listed in `Plugins/Bsp/README.md` as plugin gaps: picking
(`select` is a stub, so a click does not hit the level), lightmaps (the pass has no lightmap
binding yet, so the ambient term carries what the sun does not reach), patches, flares and
submodels (never drawn), and the exposure state (`exposureState` is empty).

## Scripted runs (`--headless`)

```sh
cd build/Desktop-Debug/Sandbox
rm -f overwrite/config.ini                 # start from the default 640x480 window
LD_LIBRARY_PATH=../Lib/Elvavena:../Lib/Euphemy:../Lib/Lotte:../Plugins/Gltf:../Plugins/Assimp:../Plugins/Procedural:../Plugins/Bsp:../Lib/Haruka:../Lib/KaldiGL:../Lib/Kaldi \
    ../Sandbox --headless --steps ../../../Sandbox/headless/settings.json --out /tmp/headless-out
```

**The backend is `dlopen`ed by soname.** If `KaldiVK` (or the GL/GLES backend) is missing from
`LD_LIBRARY_PATH`, the run still starts - audio plays, the script runs - but there is no renderer,
so the window stays a blank clear colour and every click is ignored. The log says
`Graphics disabled: KaldiContext: could not load the backend library ...`; that line, not the blank
window, is the diagnosis.

The menu is a runtime artefact, and this is how it can be checked without a person clicking it.
A headless run also switches the focus ring on (`setFocusRingEnabled(true)`): a capture is a debugging
artefact, and where the keyboard is happens to be the first thing a capture is asked about. A normal
run leaves it off.

`--headless` starts an `Xvfb` server when `DISPLAY` is unset (the renderer has no offscreen path,
so "headless" means *unseen*, not *windowless*), then replays `--steps` one step per frame against
the same `GuiScene` the window uses. Each `state` step writes the widget tree as JSON and each
`frame` step captures the window as a PNG, both under `--out`:

```json
{ "steps": [
    { "move": [320, 262] },
    { "wait": 40 },
    { "click": [320, 262] },
    { "drag": [320, 458, 420, 458] },
    { "key": "Ada" },
    { "press": "tab" },
    { "state": "settings" },
    { "frame": "settings" },
    { "wait": 4 } ] }
```

`key` types *text*; `press` sends a *key code* - `tab`, `shift+tab`, `enter`, `space`, `escape`,
`left`, `right`, `up`, `down`, `home`, `end`, `backspace`, `delete`, `f3` - which is the only way to
script what the focus chain does, since Tab and Space cannot be expressed as typed characters.
`drag` is `[fromX, fromY, toX, toY]`: a press, eight interpolated motions and a release, which is
what a divider, a slider thumb or a scroll thumb needs.
`waitScene` blocks until the 3D scene reports `Playing` instead of guessing a frame count; its
optional value is a frame budget (default 120000). `quit` ends the run immediately, and a final
unconsumed list still exits after the frame capture is written. The Sponza example is
`headless/sponza.json`:
A chord names its printable key: `ctrl+a`, `ctrl+c`, `ctrl+x`, `ctrl+v` are the text field's
select-all / copy / cut / paste, and `shift+left` (and the other arrows, Home and End) extend the
selection. `headless/focus.json` is the example: it opens the Settings hub, walks the chain with
Tab and captures what Space activates, then walks it back with Shift+Tab.
`headless/settings.json` also hovers the Settings button long enough for its tooltip, opens the
Settings hub and its Game page, opens the Game menu bar, switches to View, opens its
Resolution submenu and picks 1280 x 720, and drags the splitter divider - the captures show the
hint, the pop-up stack and a live layout change. `headless/nested.json` exercises the C++-only nested surface: F3 shows the panel, F3 again hides it.

A `camera` step sets the active scene camera (`position`, `yaw`, `pitch`, `fov` are all optional),
and `--fixed-dt <seconds>` replaces the wall-clock frame delta for deterministic animations. The
shadow stability capture sets live in `headless/shadow_static.json`,
`headless/shadow_translate.json` and `headless/shadow_rotate.json`; the shadow quality/filter
capture matrix lives in `headless/shadow_quality_{low,medium,high}.json` and
`headless/shadow_filter_{pcf,pcss,vsm}.json` (set `[Graphics] uShadowQuality=0..2` and
`uShadowFilter=0..2` in `overwrite/config.ini` before each run). Run them with `--headless
--fixed-dt 0.0166667`, then analyse their PNG directory without creating a display:

```bash
./Sandbox --shadow-report /tmp/shadow-translate --report /tmp/shadow-translate.json
```

That terminal-only mode decodes the PNG frames through Euphemy and writes
`Gfx::measureShadowStability`'s edge flicker pixels/area, coverage range and mean temporal range as
JSON. The captures themselves stay in `/tmp`, never in the source tree.

The JSON is the half a screenshot cannot give: every widget's rectangle, flags and value
(`value`/`minimum`/`maximum` for sliders, `checked` for check boxes, `text`/`focused` plus
`selectionStart`/`selectionLength` for text fields, `index`/`open` for combo boxes,
`openIndex`/`titles` for a menu bar, `itemCount` for an open menu, `position`/`ratio` for a splitter,
`text`/`shown` for the tooltip), plus every caption the text pass
drew, its box and - when the control reported one - the `selection` byte range the painter was asked
to plate. The step coordinates are **window pixels** at the window's current size, so the example
file assumes the default 640x480 - delete `overwrite/config.ini` (or set `uWidth`/`uHeight`) when a
previous run picked another mode.

Three rules that keep a steps file predictable, all learned the hard way: coordinates are window
pixels, so a step that *changes the window size* (the fullscreen toggle) invalidates every later
step and belongs at the end; a `frame` needs the schedule to stall for two presents, which it does,
so a screenshot shows the state of *its* step and not the next one; `key` needs a field to have the
focus, which a `click` or a `press: "tab"` gives it; and a capture taken while the window is switching modes may be refused
with `XGetImage failed` while the server settles. The process leaves with `_Exit` once the list is exhausted, because this
tree's teardown still trips a glibc arena check now and then - after every artefact has been
written.


## Choosing the audio output (`--audio-devices`, `[Audio]`)

```sh
cd build/Desktop-Debug/Sandbox
LD_LIBRARY_PATH=../Lib/Elvavena:../Lib/Euphemy:../Lib/Lotte:../Plugins/Gltf:../Plugins/Assimp:../Plugins/Procedural:../Plugins/Bsp:../Lib/Haruka ../Sandbox --audio-devices
```

`Hrk::PortAudioDevice` does not trust `Pa_GetDefaultOutputDevice()`. A default answer can be a
PCM that opens, starts, returns `paNoError`, reports itself active and **never calls back** -
silence with nothing to log - and on a desktop the remaining candidates are not equal either:
`sysdefault` and the `hw:` devices reach the card directly and therefore bypass the session's
mixer (PipeWire, PulseAudio, a JACK graph), which sounds exactly like a broken player.

So the constructor scores candidates in this order and keeps the first that *proves* itself by
producing a callback: the system default, then the session mixer's PCMs (`pipewire`, `pulse`,
`jack`, `dmix`), then each host API's own default device (that is how a JACK patchbay is
reached), then `sysdefault`, and last the individual devices. The chosen one is logged:

```text
Audio: 'pipewire (ALSA)' at 48000 Hz, 2 channel(s), 4096 frame(s) per buffer
Audio: 16 callback(s) in the first second on 'pipewire (ALSA)'
```

That second line is the self-check: if the count stays at zero the sink is not being pulled, and
if it is healthy but you hear nothing the sink itself is muted or routed elsewhere. Either way,
name the one you want and stop guessing:

```ini
[Audio]
; a case-insensitive substring of a device name - the portable form
sDevice=pulse
; or the PortAudio index, which is only stable for one session
iDevice=-1
```

A named device is used **exactly as asked** and never silently replaced; when it fails, the log
says why and lists every device this host has. `--audio-devices` prints that list without
opening a window, a GPU or the graph.

## The theme demo (`--theme`)

```sh
cd build/Desktop-Debug/Sandbox
LD_LIBRARY_PATH=../Lib/Elvavena:../Lib/Euphemy:../Lib/Lotte:../Plugins/Gltf:../Plugins/Assimp:../Plugins/Procedural:../Plugins/Bsp:../Lib/Haruka ../Sandbox --theme
```

This path needs no window, no GPU and no audio device, which is what makes it usable from a
terminal or CI. It reads `gfx/theme_000.json` through the PhysFS mount (or an optional virtual
theme path and host output directory: `--theme /gfx/theme_000.json /tmp/theme_out`), parses it
into `Lotte::Gui::ThemeDefinition`, generates the atlas the document asks for
(`Lotte::Procedural::buildGuiAtlas`), writes `theme_out/<alias>.png` and the versioned
`theme_out/<alias>.json` manifest, prints the manifest and finally resolves skins through a
`DefinitionTheme`.

```text
theme 'legacy_crpg': 4 atlas(es), 39 element(s)
atlas 'PROC': 1024x592, 38 part(s) -> theme_out/PROC.png
  parchment           0    0  208  272
  panel               0  274  272  144
  ...
  manifest -> theme_out/PROC.json
DefinitionTheme 'legacy_crpg': 78 skin query(s) resolved
```

The manifest has `format: "lotte.gui-atlas"`, `version: 1`, image dimensions, generator
metadata (`recipe`, `seed`, `scale`, `css`) and a `parts` array of `{ "part": ..., "rect":
[x, y, w, h], "slice": [l, t, r, b] }` plus optional `exportOnly`, `flip`, `tile` and
`sliceMirror` fields. `slice` is the generated recipe's nine-slice hint; the theme recipe
still owns the per-element recipe margins. Two load paths consume it:

- **Cache a generated theme:** add `"cache": "theme_out/PROC"` to the procedural atlas entry
  in `gfx/theme_000.json` (the exported files must be on the PhysFS mount, for example
  `gfx/theme_out/PROC.png` + `.json`). On startup the loader tries the cache first; on a miss
  it falls back to `buildGuiAtlas` and logs the reason.
- **Author a replacement sheet:** use a normal file atlas entry with
  `"filename": "gfx/art/PROC.png"` and `"manifest": "gfx/art/PROC.json"` (or place
  `PROC.json` beside `PROC.png` as a sidecar). The loader decodes the PNG, parses the parts
  and hands both to `GuiScene::addAtlas`, so `part`-based skins resolve for hand-authored art
  exactly like generated sheets; explicit `rect` skins work with or without a manifest.

Unknown part names are reported but ignored, so a sheet can gain elements before the
runtime knows them. `validateGuiAtlas()` rejects empty, duplicate, out-of-bounds or
nine-slice-overflowing parts when exporting, and the manifest parser validates bands
against each rectangle.

**Localization files are YAML, and only this directory links libyaml.** `LocalizationYaml.cpp`
reads a document into the plain `Euph::Loc::Localization` table, exactly like `ThemeJson.cpp` reads a
theme into `Lotte::Gui::ThemeDefinition`; no library ever sees a parser. The accepted shape is the
reference dialect (`menu_new_game:0 "New Game"`), which is *not* valid YAML - a plain scalar may not
contain `": "` - so the loader rewrites those lines into strict quoted pairs before libyaml parses
the structure, and anything nested below a key is skipped with a reported problem. Files live in
`localization/<language>/` and are copied next to the executable by the qmake project.

The rule that reaches further than this directory: **no user-visible string lives in C++.** A
label, caption or menu entry is a key looked up at run time, a missing key renders as the key
itself (never as an empty widget, so the gap is visible), and a new caption is a new line in
`localization/<language>/` - not a string literal next to the widget that shows it.

**JSON is only linked here.** `nlohmann_json` is a dependency of the Sandbox and the
tests, never of a library: `Sandbox/ThemeJson.cpp` is the one loader, it parses into
the plain structs of `Lib/Lotte/Gui/Core/LteThemeDefinition.hpp`, and every fixed vocabulary
(element, text role, atlas source, recipe, atlas part) is resolved through Lotte's own
name tables instead of a string map. The rules are recorded in
[`../docs/PROCEDURAL.md`](../docs/PROCEDURAL.md).

## The icon demo (`--icons`)

```sh
cd build/Desktop-Debug/Sandbox
LD_LIBRARY_PATH=../Lib/Elvavena:../Lib/Euphemy:../Lib/Lotte:../Plugins/Gltf:../Plugins/Assimp:../Plugins/Procedural:../Plugins/Bsp:../Lib/Haruka ../Sandbox --icons
LD_LIBRARY_PATH=../Lib/Elvavena:../Lib/Euphemy:../Lib/Lotte:../Plugins/Gltf:../Plugins/Assimp:../Plugins/Procedural:../Plugins/Bsp:../Lib/Haruka ../Sandbox --icons /tmp/icon_out
LD_LIBRARY_PATH=../Lib/Elvavena:../Lib/Euphemy:../Lib/Lotte:../Plugins/Gltf:../Plugins/Assimp:../Plugins/Procedural:../Plugins/Bsp:../Lib/Haruka ../Sandbox --icons /tmp/icon_out /gfx/theme_000.json
```

The icon port's smoke test, and the same kind of terminal-only path as `--theme`: it reads
nothing, needs no window, GPU or audio device, and writes PNGs into `icon_out` (or the directory
named after the flag). It rebuilds the sheets the two reference generators shipped, so the port
can be compared against `AI_Archives/forceicons2/claude` and `.../grok` by eye:

| Sheet | What it is | Reference |
|---|---|---|
| `claude_cubes.png` | 20 ray-cast stone cubes with a glowing inlay, 128 px | `claude/cubes.png` |
| `claude_flat.png` | the same 20 icons as patterned badges, 128 px | `claude/flat.png` |
| `claude_mini.png` | 120 status icons at 32 px, six rows of twenty | `claude/mini.png` |
| `claude_mini_x3.png` | the mini sheet at three times the size | `claude/mini_x3.png` |
| `claude_atlas.png` | the three sheets stacked on one white 1024x832 sheet | `claude/atlas.png` |
| `grok_sheet.png` | the plate-and-glow set, the flat bolt and the tech diamond | `grok/icon_*.tga` |

The catalogue is claude's sixteen glyph kinds (`pinwheel`, `claw`, `flower`, `bolt`,
`bolt_claw`, `spire`, `cross`, `cross_spikes`, `ring`, `eye`, `star`, `gear`, `wedge`,
`chevrons`, `wedge_stripes`, `bust`) on its four themes, and grok's seven looks. Three kinds
exercise the payload API instead of a new glyph: the pinwheel is the stock flower, the striped
wedge is a stock wedge with a contour-built `Cut` layer, and the bust is an `LteSdf` union
rasterised through `rasteriseIconSdf`.

```text
claude flat: 20 icon(s)
  flat_00_pinwheel_crimson   claude 128 px   83.4% covered
  flat_01_claw_crimson       claude 128 px   89.2% covered
  ...
claude_flat.png         512x640  -> icon_out/claude_flat.png
claude_atlas.png       1024x832  -> icon_out/claude_atlas.png
icon demo: every icon rendered
```

The per-icon coverage line is the smoke test's own gate: a style that draws nothing reports a
low fraction and makes the run exit non-zero. The same catalogue is compiled into `UnitTests`
(`[procedural][icon][catalogue]`), which renders every entry of both sets, so the sheets are a
manual comparison and the data path is an automated one.

### Wearing the GUI theme (`--icons <dir> <theme>`)

The reference palettes are what the port is checked against, which is why the third argument is
opt-in: without it every sheet is byte-for-byte the reference look. With a theme document the
catalogue is rendered **twice more**: once into `<dir>/themed`, wearing the interface's own
colours, and once into `<dir>/textured`, wearing its materials as well (see below) - and the
palette is not a second palette in a second file, it is read out of the atlas the theme's
widgets already wear (`Lotte::Procedural::iconPaletteFromGuiAtlas`):

| Icon palette | Sampled from the generated atlas' part |
|---|---|
| stone light / dark / dish | the panel's lit band, and its ramp (a panel's darkest pixels are a recess, not a stone) |
| plate hi / lo | that same stone: the panel is what an interface is made of, not its buttons |
| plate rim / edge / ornament | the idle button - its metal lip, its outline and its engraved tone |
| glyph gold, accent | the checked box's tick |
| glow | the slider thumb's most saturated pixel (the ruby) |
| detail | the parchment's light tone |

```text
icon demo: dressing the catalogue after '/gfx/theme_000.json' (atlas 1024x586)
    glow         247  56  70
    stone light  105 109 166
    stone dark    65  68 103
    dish          23  24  37
    plate hi     140 145 167
    gold hi      255 255 165
    gold lo      211 159  63
    detail       225 173 110
...
icon demo: the themed set, after '/gfx/theme_000.json'
claude_flat.png         512x640  -> /tmp/icon_out/themed/claude_flat.png
```

Two consequences worth knowing:

- **the CSS reaches the icon.** The document's `border-width` becomes `IconCatalogueTheme::bevelFraction`
  (`borderWidth / iconSize`), so the chamfer `SurfaceCanvas`-less painter carves is the same
  border the widget atlas was carved with; `background-color` reaches the atlas, and the atlas
  reaches the palette.
- **the themed sheet has one badge shape.** claude's flat sheet cycles four plate silhouettes
  because it has four palettes; a theme has one badge, so the themed sheet uses the rounded box
  its buttons are, and the per-kind ornament (contours, diagonals, spokes) is kept but drawn in
  the theme's colour.

Themed entries are named `<reference>_<kind>_theme`, so a themed manifest cannot be confused
with a reference one; the plain set keeps its `_crimson`, `_cobalt`, ... names.

### Wearing the GUI theme's *materials* (`<dir>/textured`)

A palette makes an icon wear the interface's colours; it does not make it wear the interface's
*surface*. The same theme run therefore renders a third set into `<dir>/textured`, where every
non-`Cut` layer's fill is `IconFillMode::Material` - the interface's own `stoneMaterial`,
`goldMaterial`, `gemMaterial` and `parchmentMaterial` from `Lib/Lotte/Procedural/LteGuiMaterials`,
built in the theme's palette by `iconSurfaceMaterial()` and dressed with the role's outline,
rim, glow and chamfer by `iconTexturedLayerStyle()`. The plates become the panel's stone with
its chisel grain and fissures, the glyphs become the theme's gold, and grok's symbols become the
ruby's gem; the palette is still the theme's, so the two half-dressings are independent:

| Look | How to ask for it | Where it lands |
|---|---|---|
| the reference sheets | `--icons <dir>` | `<dir>/*.png` |
| themed palette, flat surfaces | `--icons <dir> <theme>` | `<dir>/themed/*.png` |
| themed palette *and* materials | `--icons <dir> <theme>` | `<dir>/textured/*.png` |
| materials in the icon's own colours | `IconCatalogueTheme::textured`, no palette | the library API |

`IconCatalogueTheme::materialSeed` re-seeds the textures; the catalogue leaves it at zero and
mixes each entry's *name* into the seed instead, so twenty badges are twenty pieces of stone
rather than the same one stamped twenty times.

### The theme drives the sandbox, not only the CLI

`GameSystem::startTheme()` runs the same load path before the script starts: it reads
`gfx/theme_000.json`, generates every procedural atlas, uploads it through
`GuiScene::addAtlas()` (which keeps the manifest), and installs a `DefinitionTheme` on the
scene. `GUI.Button` then asks that theme for the skin of its *current* state, so hover and
press come from `button_hover`/`button_pressed` in the generated atlas. A missing or
invalid theme is logged and the widgets fall back to their own colours, which is what the
headless run shows.

A text style (and a procedural atlas entry) may also carry a `css` key with bare CSS
declarations: libcss resolves them into the text style, the element metrics, and the
generator's bevel and face tint, so one vocabulary styles the words and the stone they sit
on. The demo document uses it for the `heading`/`placeholder` roles and for `PROC`
(`border-width: 5px; background-color: #dfe4ff`).

The theme document is a **generation recipe**: `"recipe"` picks the shape, `"material"` the
palette, and `"variant"`/`"states"` the state-specific recipe; `"slice"` is the recipe's
owned margin (it is still per element, e.g. `bar` is 10 for tool tips and 13 for combo
boxes). It contains no atlas `rect`/pixel placement. The C++ defaults cover every
non-excluded element and the document overrides them; `menu_bar`, `menu`, `menu_item`,
`progress_track` and `progress_fill` are deliberately left out until a future textured
pass. The manifest this command prints is the atlas side of the contract and remains useful
for a hand-authored document or for a visual check.

```text
theme 'legacy_crpg': 4 atlas(es), 39 element(s)
atlas 'PROC': 1024x592, 38 part(s) -> theme_out/PROC.png
  parchment           0    0  208  272
  panel               0  274  272  144
  ...
Theme 'legacy_crpg': 1 atlas(es) uploaded        <- the game loop
Script ready: 1 button(s)                         <- the themed button
DefinitionTheme 'legacy_crpg': 78 skin query(s) resolved   <- the CLI
```

## `GameSystem`: audio, a window and a cursor

`main()` loads `config.ini` (if present, from the working directory), then hands it to a
`GameSystem`, which wires up two independent halves and runs `updateLogic(deltaTime)`/`render(deltaTime)`
on a variable-rate clock until the window is closed or ESC is pressed:

| Half | What it does | Configuration |
|---|---|---|
| Audio | `Hrk::PortAudioDevice` opens one PortAudio output stream and `Hrk::Mixer` feeds it. The device is *verified* before it is accepted (a PCM that opens and starts but never calls back is the failure this guards against) and *routed* sinks are preferred over raw hardware, so the audio enters the session's own mixer. One line a second in reports how many callbacks arrived. A machine with no sound card gets a device whose `isValid()` is false instead of an error. The *script* inserts its `Audio.Module`s with `new Audio.Module(path, opts)` | `[Audio] uSamplerate`, `uChannels`, `uBufferSize`, `sDevice` (name substring) or `iDevice` (index), both optional; the script reads `[Game] sSongPath` and `fModVolume` through `CONFIG` |
| Window | `Sph::createWindow()` picks this build's native backend (XCB, X11, Wayland, Win32, Cocoa or Android) and falls back to a null window that reports `isValid() == false`; `AppSystem::run()` drains `Sph::Event`s into eight callbacks | `[Video] sTitle`, `uWidth`, `uHeight`, `bFullscreen` |
| Graphics | `Lotte::Gfx::KaldiContext` loads a Kaldi backend library, creates its rendering device on the window's `Kld::SystemWindowInfo`, and `render()` clears the window, draws the widgets the script created through `Lotte::Gui::KaldiGuiRenderer`, draws the rich text the script laid out through `Lotte::Text::TextRenderer`, then the cursor | `[Graphics] sBackendLibrary`, `sClearColor`, `sCursor`, `sFont` |

The graphics half is the project's first end-to-end texture path. `KaldiContext` `dlopen`s the
backend, calls `kld_create_rendering_device(window, size)` and reinterprets the handle as the
`Kld::Device` it wraps; it then owns the `CommandBuffer` and the `ResourceFactory` that record
everything else. Startup compiles two WGSL programs with
`Lotte::Gfx::compileShaderProgram`, creates the pipelines/sampler, decodes both cursor PNGs out of
`cursors/`, converts them to RGBA8 (`WriteableTexture2D::fromDecodeTarget`), queues the initial
texture upload and submits that batch. Each frame is:

```text
prepare text -> FontRepository::addFaceFromFile(iosys, path) / TextRenderer::prepare
                (lazy atlas uploads, submitted before the frame when new glyphs appeared)
beginFrame   -> BeginFrame + ClearColorAttachment
KaldiGuiRenderer::beginFrame -> reset the CPU caches
GuiScene::render -> the widgets the script created (textured/coloured quads, in z order)
TextRenderer::beginFrame/render -> per-page glyph runs + decoration quads
Cursor::render -> one tinted textured quad at the mouse position
flush        -> text draws first, then the cursor (viewport/scissor/blend,
                BindPipeline, BindTexture, BindSampler, buffer upload,
                BindVertex/IndexBuffer, DrawIndexed)
endFrame     -> EndFrame + Present, swapBuffers, processCommandQueue
```

The face is loaded from `[Graphics] sFont` through the PhysFS `Elv::Io::System` (mount its
directory, or point `sFont` at a virtual path). The text itself is whatever the script passes to
`System.setRichText(...)`: the menu modules build an MML document from `CONFIG`, so the family/weight
lookup, bold/italic/underline/strike/colour tags and the SDF atlas are all exercised by content that
lives in the script, not in the binary. A missing font logs `Text disabled: ...` and leaves the
cursor path working; a script that calls `setRichText` without a font gets a JavaScript exception it
can catch.

Missing backend, missing GPU or a refused device is not fatal: it logs
`Graphics disabled: ...` and the audio half keeps running. Cursor images are resolved
relative to the working directory; a missing file is logged and skipped, so the SDF text
path still runs when the binary is started from the build directory.

| Input | Effect |
|---|---|
| Mouse motion / click | Moves the cursor; the cursor's origin point (hotspot) is what lands on the pointer. The window system's pointer is hidden while the window is focused, so only the engine cursor is visible. The same position is hit-tested against the script's buttons: hover swaps their visual state and a completed click runs the button's `onClick`. The handlers live in the `ui/` modules; a click plays the click sound and runs the entry's handler, so one click exercises the GUI, the audio and the text path together |
| `Tab` | Cycles the loaded cursors (`wodmouse.png`: upper-left arrow, `hourglass2.png`: center-intended hourglass) |
| `1`-`9` | Sets the active cursor's anchor in enum order: TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight. Each change logs the re-resolved hotspot. The shortcuts are ignored while a text field has focus, so typing a digit never moves the software cursor's origin |
| `Esc` | Quits |

The startup log names the loaded backend and the clip-space y axis it reports, because that
axis is what the pixel transform has to follow:

```text
INFO: Kaldi HAL 1.1.0 via Vulkan Renderer (0.1.0), clip-space y down (Vulkan-style), clearing to 0xFF102030 every frame
INFO: Kaldi HAL 1.1.0 via OpenGL Renderer (0.1.0), clip-space y up (GL/D3D-style), clearing to 0xFF102030 every frame
```

Vulkan's clip space is y-down while OpenGL's and Direct3D's is y-up, so the sign is not
assumed anywhere in the demo: `KaldiGuiRenderer` asks the resource factory for
`conventions()` (which resolves `Kld::HalCapabilities::clipSpaceYAxis` once, when the device
is attached) and applies the matching pixel transform. Assuming either convention
hard-codes a vertically mirrored UI on the other backend.

```ini
; build/Desktop-Debug/config.ini
[Graphics]
sBackendLibrary=libKaldiGL.so
sClearColor=0xFF102030
sCursor=/gfx/wodmouse.png
sFont=vinque.wodf
sRenderer=forward
uTextureSize=1024
sAntiAliasing=off
```

`sFont`, `sCursor` and `sSongPath` are resolved by the Sandbox's PhysFS
`Elv::Io::System`. Mount the physical directories through `[Game] ModPaths` (or put
the files under the base directory) before startup; absolute host paths are not
opened directly by the font loader.

- `sBackendLibrary` is a soname resolved through `LD_LIBRARY_PATH` or an absolute path.
  `libKaldiVK.so`, `libKaldiGL.so` and `libKaldiGLES.so` all work.
- `sRenderer` is `forward` today; `deferred` is stored and logged as a forward fallback until
  the G-buffer renderer exists. The Graphics screen edits it without hard-coding the option list
  in C++.
- `sAntiAliasing` selects `off` (default), `fxaa`, `smaa` (full three-pass SMAA 1x with the
  embedded AreaTex/SearchTex LUTs), or `taa` (pre-bloom temporal resolve with Halton camera jitter
  and history reset on scene/resize); the setting is opt-in and applies when a scene is created.
- `bProceduralMaterial` (default `false`) runs the procedural material compute pass and its
  texture-pack pass each frame, then binds the generated base-colour, metallic-roughness, normal,
  occlusion and emissive textures to the scene's forward draws. `sProceduralRecipe` selects
  `wood` (default), `brick`, `marble`, `granite`, `sand`, `snow`, `water` or `terrain`, and
  `uProceduralSize` sets the generated texture edge (default 128, minimum 16). The `terrain`
  recipe uses `TerrainMaterialPass`, a synthetic elevation field and sand/dirt/snow layers.
  Captures: `Sandbox/headless/procedural_material.json` and `procedural_terrain.json`.
- `bIconCompute` (default `false`) makes the F3 nested panel present the full compute icon
  compositor (`IconGpuRenderer`): flat/material fills, whole-stack shadows/glow, patterns,
  extrusion and the ray-cast stone cube. `sIconStyle` selects `cube` (default) or `flat`, and
  `uIconSize` sets the icon canvas edge (default 128). Capture with
  `Sandbox/headless/icon_compute.json`.
- `bWboit` and `bDof` (default `false`) enable the existing weighted-blended OIT and bounded
  depth-of-field stages in `HdrChainDescription`. With `bWboit` on, the view installs the emit
  pipeline (`wboit_accumulate.frag`, or `wboit_accumulate_layered.frag` past one layer, over
  `lambert.vert`, with the depth weight normalised over the camera's own view-depth range) and routes the
  transparent queue through `WboitPass::recordEmit` instead of blending those draws into the scene
  target; the emit targets share the scene depth, so fragments behind opaque geometry are rejected,
  and the chain's resolve then composites the result. `uWboitLayers` (1..3, default 1) selects the
  stochastic layered variant: each fragment picks a layer from `Material::wboitLayerIndex` seeded by
  the frame index, and the layered resolve sorts the layers by mean depth; a temporal resolve
  (`sAntiAliasing=taa`) is what averages the stochastic layers. Capture with
  `Sandbox/headless/post_effects.json`.
- `bAutoExposure` (default `false`) enables histogram auto exposure in the HDR chain
  (`HdrChainDescription::autoExposure`): the histogram and adapt passes measure the pre-bloom
  colour, the grading pass multiplies the derived exposure in, and the Sandbox reads the 1x1
  state back every frame (`HdrChain::recordExposureReadback` -> `decodeExposureReadback` ->
  `GltfSceneView::exposureState()`), showing EV100 and the exposure multiplier in the HUD
  (`hud_exposure`, next to the FPS counter).
- `bFog` (default `false`) enables the froxel fog pass (`HdrChainDescription::fog`,
  `FroxelFogPass`, `fog.fill` + `fog.comp`): a cluster-grid 3D storage texture is filled with
  per-cell transmittance and phase-free in-scatter, then sampled along a bounded view ray with
  Henyey-Greenstein scattering, ordered before TAA in the chain. Capture with
  `Sandbox/scripts/gpu-fog.json`.
- `bMotionBlur` (default `false`) enables the bounded motion-blur stage; `HdrChain` supplies the
  velocity texture itself (`VelocityPass`, `velocity.comp.hlsl`) from the scene depth and the
  previous view-projection when the caller passes none. Capture with
  `Sandbox/scripts/gpu-motionblur.json` (a static camera writes zero velocity, so the capture
  shows the stage running rather than a blur).
- `bTenBitOutput` (default `false`) is the opt-in for a 10-bit presentation: it travels to the
  backend as `MhRenderingDeviceCreationInfo::tenBitOutput`, and the view uses a ten-bit output
  target (display target `RGB10A2U`, `HdrChainDescription::outputFormat`, `DitherDepth::TenBit`)
  only when the device reports both `HalCapabilities::presentationFormat` = `RGB10A2U` and
  `supportsTenBitStorageImage`. On an 8-bit device - and on the GL backend, whose visual belongs
  to the window - the request degrades to 8-bit and the startup `Presentation:` log line says
  so. The X11 capture decodes through the visual's channel masks, so a 30-bit visual captures
  like a 24-bit one.
- `bProbes` (default `false`) adds an irradiance probe grid: `ProbeUpdatePass` fills a fixed
  8 x 4 x 8 grid over the scene each frame from the frame ambient and the scene's punctual
  lights (`Material::PunctualLight`/`incidentLight`), then runs `[Graphics] uProbeBounces`
  (default `2`) diffuse ping-pong passes over the six grid neighbours capped by `ProbeBudget`;
  the forward shader (`lambert.frag.hlsl`, storage-buffer slot 5, `ForwardPass::setProbeBuffer`)
  samples the final buffer trilinearly for the diffuse ambient term instead of the constant
  `ambient` (or the sky cube's diffuse sample). Capture with `Sandbox/scripts/gpu-probes.json`.
- `bLensFlare` (default `false`) enables the additive image-space lens-flare look in `HdrChain`:
  one projected light sprite feeds `resolveScreenFlares`, and the pass runs the angular
  noise-mask streak and per-ghost chromatic aberration over it. Capture with
  `Sandbox/scripts/gpu-lensflare.json`.
- `bInstanced` (default `true`) honours `EXT_mesh_gpu_instancing`: a node whose document node
  carries the extension (`GltfNode::instancing`) is built once and drawn through
  `ForwardPass::createInstanced` (`lambert_instanced.vert.hlsl`) with one `InstanceRecord` per
  instance (`TRANSLATION`/`ROTATION`/`SCALE` read through `readFloatAccessor`). The records are
  world-space conjugates of the node transform, because the vertex buffer is baked in world space
  like every other Sandbox draw; the item's cull box is the union of every transformed instance
  box. `bInstanced=0` ignores the extension and draws the node once at its own transform - the
  A/B for `Sandbox/scripts/gpu-instancing.json` `sScene=SimpleInstancing` (125 instances).
  The shadow stage has the instanced sibling too: `ShadowPass::createInstanced`
  (`shadow_instanced.vert.hlsl`, sharing `instance_common.hlsl` with the forward module) draws
  every instance into the directional cascades, the spot map and the point atlas, so an
  `EXT_mesh_gpu_instancing` node casts all of its shadows instead of one.
- `bGrass` (default `false`) adds the chunked grass field (`GrassScatterPass` + `GrassDraw`):
  a 64 x 64 procedural field, the chunk cull, the vote/compact passes and one indexed-indirect
  draw per LOD, plus the depth-only `recordShadow` into the directional cascades. Capture with
  `Sandbox/scripts/gpu-grass.json`.
- `bWater` (default `false`) adds the FFT ocean and the water surface: `OceanFftPass` (the six
  dispatches of `ocean_spectrum/evolve/fft/assemble/foam.comp`) recorded at the start of the scene
  pass, then `WaterPass` over a 64 x 64 `waterGridMesh` after the geometry, sampling the cascade
  arrays, the diffused foam array, the sky cube as the environment and the screen-space reflection
  at slot 17. The cascade spectra come from `oceanCascadeSpectra` (`OceanWindSea`: alpha 0.0162,
  peak 2.6x each cascade's lowest band frequency, fade 0.9 / k_nyquist) instead of four identical
  default spectra, the foam thresholds are calibrated to this steeper sea (bias 0.55, threshold
  0.05, add 0.1, decay 0.0175, diffusion 0; the reference scene's bias 0.85 foams 35 % of texels
  here and the sea turns to milk within ~2 s), the vertex stage reads the arrays' mip chain at
  `cascade + vertexLodBias` and the fragment stage samples them at the undisplaced parameter
  coordinates (`surfaceXZ`). Foam combines across cascades as a coverage union
  (`waterFoamCombine`), not a sum. The
  reflection is traced in two steps: `WaterPass::recordSurface` draws the grid's encoded meso
  normal and depth into a small target, then `ScreenSpaceReflectionPass` marches from those water
  pixels against the opaque colour/depth/normal, so the water reflects the scene geometry. The
  resolve runs on the scene's two-channel Hi-Z chain (`HdrChain::recordDepthHierarchy`, one
  dispatch per level; the reflection pass reads its nearest channel, the transmission resolve
  the farthest one, and the water block records it once before both), so the ray skips the tiles
  it passes in front of and the 32-iteration budget reaches the far end of `maxDistance`; the
  resolve is bound as the reflection at slot 17 (a miss keeps the sky cube). Capture with
  `Sandbox/scripts/gpu-water.json`. The built-in **Water Viewer** scene (`sScene=Water Viewer`,
  capture `Sandbox/scripts/gpu-water-viewer.json`) is the same water stage with no glTF model:
  the ocean grid alone under the sky cube, with the sun set to the cube's own bright blob (the
  spot on its +X face, ~14.6 degrees up) and the camera looking across the grid towards it, so
  the GGX glitter path and the sky reflection's sun coincide. Its sky reflection linearizes the
  cube sample (`srgbToLinear`, as the skybox pass does) and picks the larger of the roughness mip
  and a derivative-based mip for the reflection vector - the cube's compact sun otherwise breaks
  into aliased white patches on the ripples.
- `uTextureSize` caps the decoded size of 3D-scene textures (512, 1024 or 2048). The 2K tier
  raises the scene's CPU/GPU budgets so the textures fit; it is a per-scene-launch setting.
- `sClearColor` is a packed `0xAARRGGBB` **string**, not a `u` key: the configuration parses
  numbers in base 10, so a hex literal in a numeric key would silently read as `0`.
- `sCursor` is the first cursor image; `cursors/hourglass2.png` is always loaded second. The
  directory is copied into the build tree by `Sandbox.pro` (`CONFIG += file_copies`), so launching
  from `build/Desktop-Debug/Sandbox` finds it.
- `[Gui] sColorMode` selects the appearance the theme is resolved for: `classic` (default, the
  theme as authored), `system` (follows the preference below) or `dark`; `[Gui] bHighContrast`
  raises the text floor to the WCAG enhanced thresholds and thickens borders and the focus ring.
  The OS colour-scheme query is not wired up yet, so `system` reads `[Gui] bSystemPrefersDark` and
  `bSystemHighContrast` (both default `false`). `Sandbox --theme <path> <out> [classic|system|dark]
  [high]` prints the resolved appearance and a contrast ratio per text role.

Leave `config.ini` out and the defaults apply (`libKaldiGL.so`, `0xFF102030`,
`cursors/wodmouse.png`, 640x480, 48 kHz). The default is GL because it is the backend that runs on
Mesa's software rasteriser with no driver-specific setup; a Vulkan run is one `sBackendLibrary`
line away when a machine's driver is the one being tested. For a forced software run:

```sh
LIBGL_ALWAYS_SOFTWARE=1 ./Sandbox/Sandbox
```

## What `main()` currently runs

| Function | Covers |
|---|---|
| `testAssetRuntime()` | Euphemy `AssetCatalog`, `DependencyGraph`, `ResourceRegistry`, residency transitions, generation-checked handles, placeholders |
| `testGpuAssetStreamer()` | Lotte `GpuAssetStreamer`: request/record/commit/fail, handle visibility, budget accounting, eviction and refcounts; the unit suite's `[asset][gpu][budget]` case pins automatic eviction during upload and `requestDestroyAll` teardown |
| `testAsyncIo()` | Elvavena `Async<ThreadPool>`: read/write/seek/size/flush, `*Then` callbacks, cancellation, error propagation |
| `testTGA()` / `testPNG()` | Euphemy encoders: write a 256x256 test image to `/tmp/testImg.{tga,png}` for visual inspection (no verification) |
| `testMemoryArenas()` | Euphemy `MemoryManager` arenas |
| `testFontRoundTrip()` | Lotte FontPacker `WODF`/`WODI` containers through `Elv::Io::DataStream` |
| `testAudioEffects()` | Haruka effect chain: clamp, crush, dry/wet, planar routing, impulse generation, FFT convolution |
| `testTextPipeline()` | Lotte text pipeline: entities, colours, MML, UTF-8, glyph placement, quads |
| `testSignals()` | Elvavena `Signal`/`Connection`/`ScopedConnection` |
| `testGeometryBatches()` | Lotte `GuiGeometryBatch` and `Gfx::MeshBuilder` against a Kaldi `CommandBuffer` |
| `testNetLoopback()` | Elvavena reference replication pipeline: interest-filtered spawn, ack-gated delta, client parse and jitter buffer (no sockets) |
| `testFontParser()` | Lotte `FontFace` through `FontDataStream`; reads the hardcoded `/home/legacy/vinque.bin`, which must be a FontPacker `WODF` file |

`testFontParser()` is machine-specific on purpose: it prints the metadata of whatever font file the
developer has on disk, and aborts with `Unsupported PreprocessedFontFace magic` when that file is
missing or is not a `WODF` font. That abort is a known property of the playground, not a bug to fix
here - the reproducible round-trip coverage lives in `UnitTests`.

## Tests that exist but are not wired into `main()`

`testCustomAllocator`, `testMapDatastream`, `randomDeviceTest`, `testMemoryAllocator`,
`testIntegralIterable`, `testZstdWithMaps`, `testZstdWithLargeData`, `testEncryptionWithMaps`,
`testEncryptionWithLargeData`, `testCompressionAndEncryptionWithMaps`,
`testCompressionAndEncryptionWithLargeData`, `testMemoryMapped`, `testMemoryMappedTemp`,
`testMemoryMappedTempDlopenNoClose`, `testMemoryMappedTempDlopenClose`, `testConfigFile`,
`testConfiguration`, `testInterpolationFloat`, `testInterpolationFixed`.

## Conventions

- Assertions use `requireCondition()` from `sandbox.hpp`, which throws `std::runtime_error`; a
  failure therefore escapes `main()` and terminates the process via `std::terminate` (SIGABRT).
  That is acceptable here.
- Feel free to add scenarios that open windows, play audio or dump images. Nothing in `Sandbox` is
  built by the unit-test job.
- Do **not** add reusable round-trip/regression checks here; put them in `UnitTests` instead.

## GPU capture smoke scripts

The `scripts/gpu-*.json` files are headless capture templates for the advanced renderer passes:
`gpu-decal-depth.json`, `gpu-tessellation.json`, `gpu-portal.json`, `gpu-hiz-trace.json`,
`gpu-ssr-detail.json`, `gpu-grass.json` and `gpu-water.json`. They follow the `Headless` step format (`waitScene`, `wait`, `frame`,
`quit`) and write a PNG capture under the run's output directory. Run them without touching the
developer display, for example:

```sh
cd build/Desktop-Debug
DISPLAY=:99 VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json \
    timeout 120 ./Sandbox/Sandbox --headless --steps ../../Sandbox/scripts/gpu-ssr-detail.json \
    --out /tmp/gpu-capture
```

Each script captures the scene the Sandbox currently loads; a scenario whose GPU pass is content-
dependent (decals, portals, Hi-Z/SSR) only draws when the loaded scene contains that content, so
capture scripts verify the headless harness and pass wiring rather than every possible effect.

`AtSpiBridge.hpp` maps Lotte's accessible tree onto Sepha's transport-neutral AT-SPI model and routes DoAction back through `AccessibilitySession`; the host is the only layer allowed to include both vocabularies.

Headless capture smoke: all five `scripts/gpu-*.json` templates ran with `--headless` (exit 0, each wrote its named PNG under `/tmp/gpu-smoke-gpu-*`). `waitScene` reported the scene did not reach `Playing` in every run, so these are harness/pass smoke captures rather than scene-content validation.
