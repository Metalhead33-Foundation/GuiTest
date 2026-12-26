# Delegation {#doc_gui_delegation}

*Implementing a C++ interface in TypeScript: models, composites, and the bridge between a
virtual call and a script method*

Status: guide - Audience: anyone adding a script-driven control or
another abstract class the sandbox should be able to implement. It describes the two
delegation shapes the sandbox ships, the lifetime rules behind them, and the limits a new
implementation has to respect.

## 1. Two shapes of "the script implements it"

| Shape | C++ side | Script side | Example |
|---|---|---|---|
| **Delegation** | a subclass of an abstract class whose virtuals call a rooted script object | an options object with methods (`rowCount`, `data`, ...) | `GUI.ListModel`, `GUI.TableModel`, `GUI.ItemModel` |
| **Composition** | one concrete widget whose children are native widgets and whose click handler is a script function | a `GUI.Widget` with `children: [...]` and an optional `onClick` | the stepper on the **Help > Models** screen |

Delegation is the right shape when the host owns the object and calls *into* it (a list
asks its model for rows). Composition is the right shape when the object only has to be a
widget: the scene already knows how to draw and hit-test its children, so the composite
does not need a painting callback.

## 2. How the bridge works

`Plugins/Scripting/QuickJS/JsDelegate.hpp` is the whole mechanism:

- the constructor takes the `JSContext` and the implementation object and keeps the object
  **rooted** (`JS::PersistentRootedObject`), so the garbage collector cannot reclaim it while
  the native object lives;
- `call(name, args, result)` enters the object's realm, looks the method up, and reports
  `found = false` when it is absent. A missing method is a default answer, not an error;
- a JavaScript exception is rethrown as `JS::Exception`; the model bridge catches it,
  logs `GUI model: ...`, and returns the default (zero rows, invalid data) instead of
  taking the frame down.

The delegate **must not outlive its context**. That is not a convention: `GameSystem::stopScript`
destroys `guiScene` *before* `jsCore`, so every model and widget the scene owns releases its
root while the context is still usable. A new delegate must be owned by the scene (or by a
wrapper object the scene keeps alive) to inherit that rule.

The loader gives every module the *same* realm (see [`../SCRIPTING.md`](../SCRIPTING.md) §1),
so a wrapper object made in one module is an ordinary object in another. A model or a
composite child is therefore never a cross-compartment wrapper, and its reserved slots stay
readable.

## 3. Item models

The three constructors are one implementation with three bases:

| Script constructor | C++ base | Callbacks it must provide |
|---|---|---|
| `GUI.ListModel` | `AbstractListModel` | `rowCount()`, `data(row, column, role, roleName)` |
| `GUI.TableModel` | `AbstractTableModel` | `rowCount()`, `data(...)`, `columns` in the options |
| `GUI.ItemModel` | `AbstractItemModel` | `rowCount()`, `data(...)`, `columns` in the options |

Optional callbacks: `setData(row, column, value, role)`, `flags(row, column)`,
`headerData(section, orientation, role)`. `flags` may return a number or an array of names
(`'selectable'`, `'editable'`, `'enabled'`, ...). The numbers are also exported as
`GUI.ItemFlag`, and the role numbers/pass-through names as `GUI.ItemRole`.

`data` returns one of:

- a string (display text), a number or a boolean;
- `[r, g, b, a]` or `{ colour: [r, g, b, a] }` for a fill;
- `{ checkState: n }` for a check mark;
- `{ text: '...' }` when a boxed value is clearer than a bare string;
- `null`/`undefined` for "no value for this role".

A model emits its own changes:

```ts
model.reset();                                     // every index is invalid
model.dataChanged(0, 0, 3, 1, [GUI.ItemRole.Display]);
```

`GUI.ListBox` is the first consumer. It is a native `Lotte::Gui::ListBox`, so its selection,
scrolling and key handling are the same as any other list; the model is only the row source.
Its `overflow` policy decides what happens when the rows are taller than the box: `scroll`
(the default) clips to the content rectangle and lets the wheel/keys move the viewport (the
partially visible last row keeps its clipped highlight, but its text is withheld because the
text pass has no scissor), `truncate` clips and draws only the rows that fit without moving,
and `expand` is the legacy unclipped mode. The demo's "Truncate to the viewport" check box switches between the first
two, and the `02a-scrolled` / `02b-truncated` captures show the difference. The
**Help > Models** screen in `ui/models.ts` is the worked example.

## 4. Composite widgets

`GUI.Widget` is a real `Lotte::Gui::Widget` in the render tree and the input path:

- its `children` are native widgets created with `attach: false`; without that flag a child
  would also register itself as a top-level scene widget;
- `GuiScene::addWidget(parent)` walks the composite and installs the text measurer, the
  pop-up host and the text painter on the children, because they entered the tree through
  their parent;
- the render list, hover routing and wheel routing already recurse through
  `iterateOverChildren`, and `GuiScene::update` reaches text fields the same way, so the
  children behave exactly as they would as siblings;
- the scene only calls `onClick` on top-level widgets, so `JsCompositeWidget::onClick`
  forwards the press to the topmost child under the pointer and only then calls the
  script's `onClick(offsetX, offsetY, button, state, clicks)` if no child took it.

The stepper on the **Models** screen is a `TextInput` plus two `CheckBox`es used as captioned
buttons; its `onChange` handlers are the only "logic" it has.

The original limits are now closed:

- **Mouse focus crosses the composite.** `Widget::focusTargetAt()` asks a widget for the
  deepest focusable node under a widget-local point; the default returns the widget itself
  when it is selectable, `JsCompositeWidget` recurses into its children, and `SpinBox` does
  the same for its editor and step buttons. `GuiScene::setMouseButton` focuses that target
  before it delivers the press, so a `TextInput` inside a composite takes a click. The
  `05-composite-focus` capture types into the stepper's editor. The composite itself has to carry
  `WidgetStateFlag::Enabled`; the focus router skips a disabled subtree even when
  `focusTargetAt()` names a child in it.
- **The child list is live.** Assigning `widget.children = [...]` replaces the C++ child
  list and `widget.removeChild(child)` removes one entry from the rooted array. The scene
  re-applies its measurer, painter (including list rows) and pop-up host to the new subtree;
  parent pointers are kept in step. The `06-child-removed`/`07-plus-gone` captures remove
  the `+` step and show that the composite no longer responds there.
- **A composite still has no paint callback, by design.** The script composes native
  controls, so the render list, theme, focus and hit-testing stay native. For control-level
  UI the available surface is enough: `GUI.Button` with `colours`, or `texture` + `uv`, is
  a solid fill or an image, `GUI.Label` is text, and any control can be a child. It is not a
  complete primitive set: there is no gradient/line/clip or script arbitrary-quad primitive
  yet. (The C++ renderer has `ColouredTexturedQuadCorners` for internal sprites such as the
  dial needle; it is not part of the script API.) A composite that needs custom geometry still
  gets a small native primitive widget rather than a `render` hook. A live image is the same
  rule: `Gfx::RenderSurface` + `Gui::TextureView` present a produced texture as a native
  widget, not as a script paint callback; see [`RENDER_SURFACES.md`](RENDER_SURFACES.md).

## 5. Adding another delegated class

1. Derive from the Lotte interface in `Sandbox/JS/Wrappers/` (never in `Lotte` itself:
   the library must not link QuickJS or another script engine). Hold a `JS::Delegate` member.
2. Implement each virtual as a `Delegate::call` with natives converted both ways; catch
   `std::exception`, log, and return a safe default.
3. Register a `ClassCreator` wrapper in the same translation unit and add its `Register…`
   function to `GameSystem::startScript()`'s `GUI` module registration.
4. Declare the constructor and its properties in `Sandbox/scripts/types/gui.d.ts`; that file
   is the handwritten contract the TypeScript sources compile against.
5. Add a line to this note's §1 table and a headless capture that exercises it.

`Lotte::Gui::SpinBoxValue` is the next natural candidate: five virtuals, all pure, and a
script can supply a rounding/formatting domain without a new widget class. `Widget` itself
is already covered by the composite shape; the remaining abstract controls (`Renderable`,
`AbstractItemModel`'s tree form) are now unblocked by the focus seam; a custom-paint
widget is the one case that should become a native primitive instead.

## 6. Where this goes

The bridge is intentionally made of the same pieces a Wasm host would need: a rooted
handle, a call with positional arguments, a small value conversion. QuickJS is now the
Sandbox JavaScript runtime; when the project replaces that layer with a WasmJIT/Wasm host,
`JS::Delegate` becomes the Wasm call adapter and the handwritten `.d.ts` surface becomes the
WIT description. Neither the model nor the composite API has to change for that.

The broader tooling, canonical-format and Qt form-editor ideas are recorded in
[`../ASSET_PIPELINE.md`](../ASSET_PIPELINE.md); they are directional and speculative. The
`WasmJIT/` module is now imported, so the Wasm side has a runtime to target; wiring it into
the Sandbox still belongs to that future work. This section only names the delegation seam's
part in that direction: extend the bridge toward JavaScript and WebAssembly, and decide what
non-programmatic control-data file a form editor would emit before designing the editor
itself.

## 7. References

- [`../SCRIPTING.md`](../SCRIPTING.md) — the module layout and the TypeScript build.
- [`CONTROL_MODEL.md`](CONTROL_MODEL.md) — the widget tree, z-order, focus and pop-up rules.
- [`TUTORIAL.md`](TUTORIAL.md) — the first-screen walkthrough.
- [`../../Plugins/Scripting/QuickJS/JsDelegate.hpp`](../../Plugins/Scripting/QuickJS/JsDelegate.hpp) — the rooted call.
- [`../../Sandbox/JS/Wrappers/GUI/JsGuiModels.cpp`](../../Sandbox/JS/Wrappers/GUI/JsGuiModels.cpp) —
  the three models and the list box.
- [`../../Sandbox/JS/Wrappers/GUI/JsGuiWidget.cpp`](../../Sandbox/JS/Wrappers/GUI/JsGuiWidget.cpp) —
  the composite and its click forwarding.
- [`../DOCUMENTATION.md`](../DOCUMENTATION.md) — the note tree and the checks that keep this
  page listed.

