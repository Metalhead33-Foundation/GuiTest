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

Five sibling bridges implement the same call-and-fallback contract across the scripting
runtimes in `Plugins/Scripting/`:

- **QuickJS:** `Plugins/Scripting/QuickJS/JsDelegate.hpp` (`JS::Delegate`)
- **WasmJIT:** `Plugins/Scripting/Wasm/WasmDelegate.hpp` (`Mh::Scripting::Wasm::Delegate`
  and `ComponentDelegate`)
- **Lua / LuaJIT:** `Plugins/Scripting/Lua/LuaDelegate.hpp` (`Mh::Scripting::Lua::Delegate`)
- **CRuby:** `Plugins/Scripting/Ruby/RubyDelegate.hpp` (`Mh::Scripting::Ruby::Delegate`)
- **CPython:** `Plugins/Scripting/Python/PythonDelegate.hpp` (`Mh::Scripting::Python::Delegate`)

In `JS::Delegate`:

- the constructor takes the `JSContext*` and implementation object and keeps the object
  **rooted** via `JS_DupValue` (released via `JS_FreeValueRT`), so the garbage collector
  cannot reclaim it while the native object lives;
- `call(name, argc, argv, result, found)` looks the method up on the target object and
  reports `found = false` when it is absent. A missing method is a default answer, not an
  error;
- a JavaScript exception is rethrown as `JS::Exception`; the model bridge catches it,
  logs `GUI model: ...`, and returns the default (zero rows, invalid data) instead of
  taking the frame down.

In `Mh::Scripting::Wasm::Delegate`, the same contract maps onto WebAssembly exports and
linear memory:

- the constructor borrows a `WASM::ModuleInstance&` (or `WASM::ComponentInstanceHandle&`
  for `ComponentDelegate`) and caches exports via `WASM::ModuleCallCache` /
  `WASM::ComponentCallCache`;
- `callValues(name, args, results, found)` (and typed `tryCall`/`tryCallVoid`/`callOr`)
  report `found = false` when an export is absent rather than throwing;
- guest traps propagate as `WASM::Trap` at the host boundary, and the model bridge
  (`Plugins/Scripting/Wasm/WasmItemModel.hpp`) catches `std::exception`, forwards it to
  an optional `onError` callback, and returns a safe default.

Both delegates **must not outlive their runtime/context** (and the same rule applies to Lua,
Ruby, and Python delegates). For QuickJS,
`GameSystem::stopScript` destroys `guiScene` *before* calling `jsCore->releaseNativeObjects()`
and tearing down `jsCore`, so every `NativeHolder` attached via `JS_SetOpaque` and every
model or composite child releases its `JS_DupValue` root while the context is still usable.
For Wasm, call `release()` (or `releaseDelegate()` on the model/composite adapters) before unloading
or destroying the `WASM::ModuleInstance`. For Lua, Ruby, and Python, call `release()` /
`releaseDelegate()` before closing the `lua_State*` or destroying the owning sandbox. A new
delegate must be owned by the scene (or by a wrapper object the scene keeps alive) to inherit
that rule.

The QuickJS loader gives every module the same `JSContext` (see [`../SCRIPTING.md`](../SCRIPTING.md) §1),
so a wrapper object created in one module is an ordinary object in another, with its
`JSClassID` and `JS_SetOpaque` `NativeHolder` intact.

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
partially visible last row keeps its clipped highlight, but its text is withheld because
`ListBox`/`GuiScene` have not yet wired `TextRenderer::pushClip()` for per-block text
clipping), `truncate` clips and draws only the rows that fit without moving,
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
  complete primitive set: C++ `Lotte::Gui::GuiRenderer` supports gradients (`GradientQuad`,
  `GradientTriangle`), lines (`ColouredLine`, `GradientLine`), clip stacks
  (`pushClip`/`popClip`) and `ColouredTexturedQuadCorners` (used for sprites such as the dial
  needle), but those primitives are not exposed in the script API. A composite that needs
  custom geometry still gets a small native primitive widget rather than a `render` hook. A
  live image is the same rule: `Gfx::RenderSurface` + `Gui::TextureView` present a produced
  texture as a native widget, not as a script paint callback; see
  [`RENDER_SURFACES.md`](RENDER_SURFACES.md).

## 5. Adding another delegated class

1. Derive from the Lotte interface in `Sandbox/JS/Wrappers/` (or as a header-only adapter
   under `Plugins/Scripting/Wasm/` when targeting WasmJIT — never in `Lotte` itself, and
   never link `Lotte` into `libMhScripting`). Hold a `JS::Delegate` or
   `Mh::Scripting::Wasm::Delegate` member.
2. Implement each virtual as a `Delegate::call` with natives converted both ways; catch
   `std::exception`, log, and return a safe default.
3. Register a `JSClassID`, `Mh::Scripting::Qjs::NativeHolder`, and `JS_SetOpaque` wrapper in
   the same translation unit (so `jsCore->releaseNativeObjects()` cleans it up before runtime
   teardown) and add its `Register…` function to `GameSystem::startScript()`'s `GUI` module
   registration.
4. Declare the constructor and its properties in `Sandbox/scripts/types/gui.d.ts`; that file
   is the handwritten contract the TypeScript sources compile against.
5. Add a line to this note's §1 table and a headless capture that exercises it.

`Lotte::Gui::SpinBoxValue` is the next natural candidate: five virtuals, all pure, and a
script can supply a rounding/formatting domain without a new widget class. `Widget` itself
is already covered by the composite shape; the remaining abstract controls (`Renderable`,
`AbstractItemModel`'s tree form) are now unblocked by the focus seam; a custom-paint
widget is the one case that should become a native primitive instead.

## 6. WebAssembly delegation (`WasmDelegate` and `WasmItemModel`)

The same delegation contract is implemented for **WasmJIT** under `Plugins/Scripting/Wasm/`:

- **`Mh::Scripting::Wasm::Delegate`** (`Plugins/Scripting/Wasm/WasmDelegate.hpp`) wraps a
  core `WASM::ModuleInstance` using `WASM::ModuleCallCache` (with optional export `prefix`,
  optional `selfHandle` `i32`/`i64` prepended as argument 0 so one module instance can host
  multiple models, optional `disposeMethod` invoked trap-safely on `release()`, and
  exported global `readGlobal`/`writeGlobal` accessors).
- **`Mh::Scripting::Wasm::ComponentDelegate`** wraps a Component Model
  `WASM::ComponentInstanceHandle` using `WASM::ComponentCallCache` with the same missing-export
  and `release()` semantics.
- **Linear-memory UTF-8 staging:** `DelegateSlice` packs `(ptr, len)` into one `i64`
  (`(len << 32) | ptr`) for string-returning exports, `readUtf8`/`readPackedUtf8`/`writeUtf8`
  perform overflow-free bounds checks against `WASM::wasm_memory_size()`, and
  `withGuestUtf8()` allocates temporary guest input buffers via optional `allocMethod` /
  `freeMethod` exports guarded by `Elv::Util::ScopeGuard`.
- **Header-only GUI item models** (`Plugins/Scripting/Wasm/WasmItemModel.hpp`):
  `WasmListModel`, `WasmTableModel`, and `WasmItemModel` derive from
  `Lotte::Gui::AbstractListModel`, `AbstractTableModel`, and `AbstractItemModel` without
  linking `Lotte` into `libMhScripting.so` or WasmJIT into `Lib/Lotte`. Every virtual
  catches `std::exception` (including `WASM::Trap`) and reports it through
  `WasmModelCallbacks::onError` before returning a safe default.
- **`Tools/ScriptingGen`** (`--emit wasm-host`) emits `DelegateEntry` tables and
  `make<Name>Delegate()` factory helpers referencing `<Scripting/Wasm/WasmDelegate.hpp>`.

The broader tooling, canonical-format and Qt form-editor ideas remain recorded in
[`../ASSET_PIPELINE.md`](../ASSET_PIPELINE.md); wiring a Wasm-hosted UI loop directly into
the Sandbox application stays optional game/application concern.

## 7. Lua, Ruby, and Python delegation

The optional Tier-1 scripting plugins (`MhScriptingLua`, `MhScriptingRuby`, and
`MhScriptingPython`) ship the exact same delegation and composition surface with zero `Lotte`
link dependency (all `Lotte::Gui` adapters are header-only, matching `WasmItemModel.hpp`):

| Runtime | Bridge | Header-only models | Header-only composite | Rooting and safety |
|---|---|---|---|---|
| **Lua / LuaJIT** | `Lua/LuaDelegate.{hpp,cpp}` | `Lua/LuaItemModel.hpp` | `Lua/LuaCompositeWidget.hpp` | `LUA_REGISTRYINDEX` via `luaL_ref`, colon `self` calls via `lua_pcall`, portable Lua 5.1/5.4 stack hygiene |
| **CRuby** | `Ruby/RubyDelegate.{hpp,cpp}` | `Ruby/RubyItemModel.hpp` | `Ruby/RubyCompositeWidget.hpp` | Heap-stable `VALUE*` registered with `rb_gc_register_address`, object or `Hash` receivers, `rb_protect` wrapper (`runProtected`) |
| **CPython** | `Python/PythonDelegate.{hpp,cpp}` | `Python/PythonItemModel.hpp` | `Python/PythonCompositeWidget.hpp` | Strong `Py_INCREF` reference, object or `dict` receivers, `PyObject_Vectorcall` inside the owning `Core`'s `AuditScope` |
| **WasmJIT** | `Wasm/WasmDelegate.{hpp,cpp}` | `Wasm/WasmItemModel.hpp` | `Wasm/WasmCompositeWidget.hpp` | `WASM::ModuleCallCache` / `ComponentCallCache`, optional `selfHandle` and prefix, trap containment |

`Tools/ScriptingGen` emits matching `<Name>LuaAdapter`, `<Name>RubyAdapter`, and
`<Name>PythonAdapter` classes for descriptor `delegates[]` alongside `<Name>QuickJsAdapter`
and WasmJIT `DelegateEntry` tables.

## 8. References

- [`../SCRIPTING.md`](../SCRIPTING.md) — the module layout and the TypeScript build.
- [`CONTROL_MODEL.md`](CONTROL_MODEL.md) — the widget tree, z-order, focus and pop-up rules.
- [`TUTORIAL.md`](TUTORIAL.md) — the first-screen walkthrough.
- [`../../Plugins/Scripting/QuickJS/JsDelegate.hpp`](../../Plugins/Scripting/QuickJS/JsDelegate.hpp) — the QuickJS rooted call.
- [`../../Plugins/Scripting/Wasm/WasmDelegate.hpp`](../../Plugins/Scripting/Wasm/WasmDelegate.hpp) — the WasmJIT core and component delegate bridges.
- [`../../Plugins/Scripting/Wasm/WasmItemModel.hpp`](../../Plugins/Scripting/Wasm/WasmItemModel.hpp) — header-only Wasm-backed `AbstractListModel` / `AbstractTableModel` / `AbstractItemModel` adapters.
- [`../../Plugins/Scripting/Lua/LuaDelegate.hpp`](../../Plugins/Scripting/Lua/LuaDelegate.hpp) — the Lua/LuaJIT registry-rooted delegate bridge.
- [`../../Plugins/Scripting/Ruby/RubyDelegate.hpp`](../../Plugins/Scripting/Ruby/RubyDelegate.hpp) — the CRuby GC-rooted delegate bridge.
- [`../../Plugins/Scripting/Python/PythonDelegate.hpp`](../../Plugins/Scripting/Python/PythonDelegate.hpp) — the CPython audit-scoped delegate bridge.
- [`../../Sandbox/JS/Wrappers/GUI/GuiHost.hpp`](../../Sandbox/JS/Wrappers/GUI/GuiHost.hpp) —
  the descriptor-driven JS models, list box, and composite widget.
- [`../DOCUMENTATION.md`](../DOCUMENTATION.md) — the note tree and the checks that keep this
  page listed.

