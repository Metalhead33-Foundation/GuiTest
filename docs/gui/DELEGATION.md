# Implementing a C++ interface in TypeScript {#doc_gui_delegation}

*Models, composites, and the bridge between a virtual call and a script method*

Status: guide (revision 1 — 2026-12-13). Audience: anyone adding a script-driven control or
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

`Sandbox/JS/JsDelegate.hpp` is the whole mechanism:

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

Known limits, deliberately left for a later step:

- **Mouse focus does not cross the composite.** The scene focuses the top-level widget it
  hit; a `TextInput` inside a composite is reached by Tab (the focus router recurses into
  children) but not by a click. A composite that edits text needs the scene's click path
  to deliver to the deepest widget, or a focus-router seam.
- **The child list is captured at construction.** Mutating the `children` array afterwards
  does not change the C++ side; rebuild the composite instead.
- **There is no paint callback.** A composite draws only its children; a script that needs
  custom geometry should add a native control, not a `render` hook.
- **Removing a child individually is not supported.** Remove or hide the composite; its
  child wrappers stay reachable through the rooted array.

## 5. Adding another delegated class

1. Derive from the Lotte interface in `Sandbox/JS/Wrappers/` (never in `Lotte` itself:
   the library must not link SpiderMonkey). Hold a `JS::Delegate` member.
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
`AbstractItemModel`'s tree form) need the focus and paint seams above before they are
useful.

## 6. Where this goes

The bridge is intentionally made of the same pieces a Wasm host would need: a rooted
handle, a call with positional arguments, a small value conversion. When SpiderMonkey is
replaced by QuickJS and WasmJIT, `JS::Delegate` becomes the Wasm call adapter and the
handwritten `.d.ts` surface becomes the WIT description. Neither the model nor the
composite API has to change for that.

## 7. References

- [`../SCRIPTING.md`](../SCRIPTING.md) — the module layout and the TypeScript build.
- [`CONTROL_MODEL.md`](CONTROL_MODEL.md) — the widget tree, z-order, focus and pop-up rules.
- [`TUTORIAL.md`](TUTORIAL.md) — the first-screen walkthrough.
- [`../../Sandbox/JS/JsDelegate.hpp`](../../Sandbox/JS/JsDelegate.hpp) — the rooted call.
- [`../../Sandbox/JS/Wrappers/GUI/JsGuiModels.cpp`](../../Sandbox/JS/Wrappers/GUI/JsGuiModels.cpp) —
  the three models and the list box.
- [`../../Sandbox/JS/Wrappers/GUI/JsGuiWidget.cpp`](../../Sandbox/JS/Wrappers/GUI/JsGuiWidget.cpp) —
  the composite and its click forwarding.
- [`../DOCUMENTATION.md`](../DOCUMENTATION.md) — the note tree and the checks that keep this
  page listed.

