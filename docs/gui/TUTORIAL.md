# GUI tutorial {#doc_gui_tutorial}

*Putting a screen together: the canvas, the two arrays, roles, and the pop-up surface*

Status: guide (revision 1 — 2026-12-13). Audience: someone writing their first screen
against Lotte's GUI through the sandbox. It walks through one settings row and the chrome
around it. The widget contracts are in
[`CONTROL_MODEL.md`](CONTROL_MODEL.md) and the headers under `Lib/Lotte/Gui/`; the module
plumbing (where a file goes, how the ES module loader resolves it) is in
[`../SCRIPTING.md`](../SCRIPTING.md).

## 1. What you need

- A built `Sandbox` and a theme document (`Sandbox/gfx/theme_000.json` is the one the
  default run loads). A missing theme is not fatal, but nothing is styled.
- The localization table under `Sandbox/localization/english/`. Captions are keys; an
  unknown key renders as the key, which is how a missing entry announces itself.
- A working directory of `build/Desktop-Debug/Sandbox`, because the program mounts its
  resource root there.

## 2. The virtual canvas

`new GUI.Layout({ width: 800, height: 600 })` creates a canvas, not a window. Every
coordinate below is in canvas units:

- `y: 160` is 160 units from the top of the canvas;
- `UI.x(0.51)` and `UI.w(0.09)` are the same thing written as fractions of the canvas;
- the engine fits the canvas into the window. At 640x480 the scale is 0.80, and a wider
  window is letterboxed.

A script never reads the window resolution. That is why one screen appears at 640x480 and
1920x1080 without a second code path, and why a headless capture at the default size is a
valid check of the layout.

## 3. Screens are two arrays

A screen is `{ widgets: [], labels: [] }`. The split is not cosmetic:

- a `GUI.Button` draws a themed quad and has **no caption**. The caption is a sibling
  `GUI.Label` placed on the same rectangle. `Screens.addButton()` creates both and pushes
  the button into `widgets` and the caption into `labels`, which is why one visible entry
  is two objects in the scene;
- `showScreen(name)` walks both arrays and flips `hidden`, so the caption disappears with
  its button;
- nothing is destroyed on a switch, so the faders keep their values and going back is
  instant.

Creation order is paint order for widgets with the same z-index. This is why `main.ts`
builds the menu, then the settings screen, then the menu bar, and why the settings footer
is a second `buildFooter()` pass: the bar is global chrome that must stay above the page.

## 4. Roles, not colours

A label's look comes from the theme, selected by `role`:

| Role | Use |
|---|---|
| `heading` | A screen title |
| `label` | A normal caption or readout |
| `placeholder` | Muted text: a hint, or a disabled entry's caption |

The same rule applies to a tooltip (`tooltip`, `tooltipTitle`, `tooltipIcon`,
`showTooltipAlways`): the text is passed in, the box is the theme's. A colour literal in a
screen module is a bug, because it survives the next theme and looks wrong in it.

## 5. One settings row

The row is a caption on the left, a fader in the middle and a readout on the right. The
numbers come from `Sandbox/scripts/lib/layout.ts`, so the row lines up with the title:

```ts
const slider = new GUI.Slider({
    x: Layout.SLIDER_X,
    y: rowY,
    width: Layout.SLIDER_WIDTH,
    height: Layout.ROW_HEIGHT,
    min: 0, max: 1, step: 0.01,
    value: Sound.volumes[row.field],
    look: row.look            // 'gold', 'plain' or 'wedge'
});

slider.onChange = function (value) {
    Sound.volumes[row.field] = value;
    readout.text = `${Math.round(value * 100)}%`;
    Sound.applyVolumes();
    Sound.persistVolumes();
};
```

`look` selects *theme elements*, not a different widget: the gem, the pointer mapping and
the hover state are shared, because a smaller handle on one row reads as a different
control rather than as a different skin. `onChange` is called while the pointer is down,
which is why the readout and the configuration are written there instead of on release.

## 6. Global chrome and the pop-up surface

The menu bar is not in either screen's arrays. It is created once and stays while screens
switch; `onCommand` receives the identifier each row was authored with, not a row index.

Two controls escape their rectangle without a second window:

- a `GUI.ComboBox` is a header; opening it hands a `ListBox` to the scene's pop-up surface
  (`GuiScene::popups()`), which draws it over the page and takes the presses that land on
  it. Nothing below the combo has to reserve space;
- the menu bar hands its menus to the same host, and a submenu is a second level on the
  same stack. Escape peels one level at a time, an outside click dismisses, and moving onto
  another title switches menus instead of merely closing one.

The control model behind both is in [`CONTROL_MODEL.md`](CONTROL_MODEL.md) §3 and §5.

## 7. Capture and compare

The headless runner is the fast feedback loop. A steps document is a list of `move`,
`click`, `drag`, `key`, `press`, `wait`, `state` and `frame` entries; `state` writes a JSON
dump of the scene (widget types, rectangles, flags, captions) and `frame` writes a PNG:

```sh
cd build/Desktop-Debug/Sandbox
env -u DISPLAY LD_LIBRARY_PATH=... \
  ./Sandbox --headless --steps ../../../Sandbox/headless/settings.json --out /tmp/out
```

`env -u DISPLAY` makes the program start its own Xvfb. Running it without that variable
puts a window on the developer's desktop, and a windowed run has no natural end.

Compare the `state` files before and after a layout change; they are the executable record
of what moved. A pixel comparison of the `frame` files is the second check, but the state
dump names the widget that changed, which is what a failing diff needs.

## 8. References

- [`CONTROL_MODEL.md`](CONTROL_MODEL.md) — the control tree, the z-order, the pop-up
  surface, the list model, input routing and the theming contract.
- [`../SCRIPTING.md`](../SCRIPTING.md) — the native ES module layer and the worked
  "Controls" screen.
- [`../../Sandbox/README.md`](../../Sandbox/README.md) — build, headless options and the
  feature walkthrough.
- [`../modules/index.md`](../modules/index.md) — the Lotte module page: what exists and
  what is still a TODO.
- [`../DOCUMENTATION.md`](../DOCUMENTATION.md) — the note tree and the checks that keep this
  page listed.

