# Control model {#doc_gui_control_model}

*The tree, the pop-up surface, the list model and the input rules a widget is built under*

Status: design note - Covers `Lib/Lotte/Gui/` and the scene that hosts it.
Audience: anyone adding a control, or asking why a drop-down is not a child that draws in place.

The control library spans basic widgets (labels, buttons, sliders, dials, text fields, check
boxes), containers (scroll areas, splitters, tab strips, inner window frames, dialogs), and
model-backed views (`ListBox`, `ListView`, `TreeView`, `Grid`, `PropertyGrid`, `AssetPicker`),
plus menus, tooltips, validation, auto-complete, IME composition, drag-and-drop and
accessibility. All of them obey the same tree, two-pass render, pop-up and input rules below.

## 1. Two levels, and what each owns

| Level | Type | Owns | Never does |
|---|---|---|---|
| Structure | `Renderable`, `Widget`, `RootNode` | tree, geometry, state bits, z-index, parent/child links | draw anything it does not have to |
| Behaviour | `Slider`, `ListBox`, `ComboBox`, `ScrollArea`, … | style, gesture, theme queries | know who is polling the backend |

A widget is data plus a handful of virtuals: `render()`, `onClick()`, `onPointerMove()`,
`onWheel()`, `keyPress()`, `iterateOverChildren()`, `timedUpdate()`, `layout()`,
`focusTargetAt()` and `accessibleInfo()`. That contract keeps every control testable on a CPU
with a recording renderer.

## 2. Rendering is two passes, and clipping

The scene draws **geometry in one pass and text in another**: widgets submit quads and
`TextBlock`s, quads flush with the GUI frame, and `TextRenderer` draws the text blocks
afterwards. To keep pop-ups above page captions (`GuiScene::render`):

- the pop-up host is the **last** node in the render list with `zIndex 1000`, so its plate is
  the last quad drawn;
- its `TextBlock`s sit at the **tail** of the frame's block list, drawn after the page's;
- any page caption intersecting an open pop-up's rectangle is **dropped** for that frame.

Both renderers now expose scissor stacks: `GuiRenderer::pushClip()`/`popClip()` (implemented
by `KaldiGuiRenderer`, used by `ListBox`, `ScrollArea` and `WindowFrame` when supported) and
`TextRenderer::pushClip()`/`popClip()` (matching top-left pixel coordinates).

## 3. The pop-up surface

`PopupHost` is a single scene-owned widget holding a **stack of content levels** drawn above
the page. It lets drop-downs escape their owner's rectangle and lets menus stack submenus
without creating OS windows.

| Guarantee | How |
|---|---|
| Paints on top | root's last child at `zIndex 1000`; `rendersOwnChildren()` paints the stack bottom to top |
| Takes input first | `GuiScene::setMouseButton` offers every press to the host before any control |
| Topmost level owns a press | `widgetAt()` searches top down; clicking a parent menu while a submenu is open still reaches the parent |
| Outside press dismisses | `PopupHost::onClick` closes the stack, emits `dismissed`, and swallows the press so the control underneath does not activate |
| Release never dismisses | the press is the decision; opening a menu must survive the release of the same click |
| Escape closes one level | `PopupHost::keyPress` offers Escape to the top content first, then pops one level |
| Tab leaves everything | closes the whole stack and hands Tab back to the focus chain |
| Bar can switch menus | `dismissedAt` reports the outside-press point so a menu bar can open the title under it |
| Owner can reset | `levelClosed(Widget*)` notifies top first as levels close |
| Placement is possible | `setBounds()` provides the viewport so openers can flip or clamp |

The opener owns its content's rectangle. A combo box places its list below the header, flips
it above when only that side has room, and clamps it when neither does - growing only as tall
as it needs while staying inside the viewport bounds.

## 4. The list, view, tree and item-model stack

A list owns `currentIndex`, `topIndex` and `itemHeight`; `visibleCount()`, `contentHeight()`,
`maximumTopIndex()` and `ensureVisible()` derive everything else. **Rows need not live in the
list**: `ListBox::setModel()` binds an `AbstractItemModel`, and signals (`modelReset`,
`rowsInserted`, `rowsRemoved`, `dataChanged`) re-clamp the view (`refreshModel()` handles
silent mutations).

- **Multi-column flow:** `setMultiColumn(true)` keeps the same selection model while laying
  rows into columns of `ListBoxStyle::columnWidth`, paging horizontally with the wheel.
- **Variable row height and row icons:** `setRowHeightProvider()` replaces uniform pitch with
  prefix-summed offsets. `ListRowIcon` draws an atlas region at a row's left edge in
  single-column lists.
- **Selection policy:** selection is a bit set governed by `SelectionMode` (`NoSelection`,
  `One`, `MultiSimple`, `MultiExtended`), funneled through
  `selectRow(index, extend, toggle, scrollIntoView)`. The scene sets
  `Widget::pointerModifiers()` before delivering presses.
  Three signals distinguish cursor, set and commit: `currentChanged(int)`,
  `selectionChanged()`, `activated(int)`.
- **Theme reuse:** idle rows are transparent text over the `Panel` skin; hovered rows use the
  hovered `Button` skin and selected rows use the pressed `Button` skin.

### 4.1 `ListView`

`ListView` subclasses `ListBox` with four hooks (`contentTopInset()`, `paintRowBackground()`,
`paintRowContent()`, `paintAboveRows()`). `contentTopInset()` reserves space for column
headers (plus optional `ListViewColumnBlock` spanning header bands), `columnOrder` permutes
display columns without moving storage, and `ListViewGroup` inserts non-selectable group
headers. A column with `width == 0` takes the remaining width. Header presses emit
`columnClicked` and swallow release. Per-cell icons live in a `(row, column)` map via
`setCellIcon(row, column, ListRowIcon)`, drawn before each cell's caption.

### 4.2 Virtual rows

`setVirtualRows(count, provider)` switches `rowCount()`/`rowText()` to an on-demand callback
cached per painted row, so large tables pay only for visible rows. `setVirtualRows()`
re-clamps selection; `setRows()` returns to owned storage.

### 4.3 `TreeView`

`TreeView` subclasses `ListBox` over a flattened list of visible `TreeNode`s, preserving node
identity across rebuilds (folding an ancestor selects the ancestor while persistent selection
stays keyed by node). Expander triangles toggle without selecting; lazy nodes populate once on
first expansion via `TreeNode::childLoader`. `TreeView::setModel()` installs
`TreeModelAdapter` over a hierarchical model such as `StringTreeModel`, reusing `TreeNode`
objects by stable id across resets. Tri-state check gutters (`checkStateChanged`), prefix
`typeAhead()`, and `beginDrag()`/`updateDrag()`/`drop()`/`moveNode()` layer over the same
row engine.

### 4.4 Sibling controls over the same seams

- **`CheckedListBox`:** `ListBox` plus a tri-state check gutter.
- **`Tabber`:** page switching via `RadioGroup`, keyboard Left/Right/Home/End (and Ctrl+Tab),
  `TabAlignment`, `multiline` rows, and `tabCloseRequested`.
- **`Slider` and `Dial`:** both derive from `AbstractSlider` and share `RangeValue`
  (`Lib/Lotte/Gui/Core/LteRangeValue.hpp`) for continuous ranges (`min`/`max`/`step`) or
  equally spaced discrete `setStops({...})`. `Dial` draws SDF tick sprites and an angled
  textured quad needle (line fallbacks if unthemed). Fill indicators default to `none`;
  `fill: wedge` is the opt-in volume indicator used by the Settings volume rows.
- **`ProgressBar`:** determinate, marquee (`advance(dt)`), and indeterminate modes.

### 4.5 The item-model, selection and binding stack

Inspired by Qt's item-model shape with zero Qt dependency (`Lib/Lotte/Gui/Models/`):

- **`AbstractItemModel`:** `ItemIndex` (model, row, column, internal id), `parent()`,
  `sibling()`, `rowCount()`, `columnCount()`, `data(index, role)`, `setData()`, `flags()`,
  `headerData()`. `ItemRole` covers `Display`, `Decoration`, `Edit`, `ToolTip`, `CheckState`,
  `TextAlignment`, `Background`, `Foreground`, `SizeHint`, plus `User`. `ItemData` is a closed
  variant over text, integers, reals, booleans, check states, `ListRowIcon` and `glm::fvec4`.
- **Concrete & compatibility models:** `AbstractListModel`, `AbstractTableModel`,
  `StringItemModel`, `StringTableModel`, `StringTreeModel`. The legacy `ItemModel` derives
  from `AbstractItemModel` for compatibility.
- **Proxies:** `AbstractProxyModel` owns a source via `ScopedConnection` and delegates
  `mapToSource()`/`mapFromSource()`. `SortFilterProxyModel` filters by ASCII case-insensitive
  substring and sorts numerically or lexicographically, rebuilding on source mutations.
- **Shared selection:** `SelectionModel` shares row selection across list-shaped views with
  echo guarding. `SelectionScope` remembers source `ItemIndex`es across proxy resets;
  `ItemSelectionModel` and `HierarchicalSelectionScope` preserve full parent chains across
  tree resets.
- **Animation & bindings:** `Label::setAnimation()` plays atlas frame tables;
  `LabelAnimationGraph` adds predicate-driven branching states; `WidgetAnimationGraph`
  coordinates several labels and callbacks. `BindingValue<T>` and `TwoWayBinding<T>` provide
  re-entrancy-guarded two-way bindings (conveniences on `ListBox`, `ComboBox`, `TextInput`).

## 5. Input rules

| Input | Rule | Why |
|---|---|---|
| hover | walk every *visible* widget depth-first, hit or not | children must learn when the pointer leaves |
| press | pop-up host first when open, then root widgets | one owner per gesture; closing a drop-down must not fire what is underneath |
| wheel | deepest widget under the pointer claiming the notch | lists scroll; closed combos and empty pages do not |
| keys | open pop-up first, then the focus chain | drop-downs are modal for keys |
| focus | on press (via `focusTargetAt()`), before widget delivery | drags starting in a field belong to that field |

## 6. Theming, skinning and appearance

### 6.1 Skinning and border geometry

- **Lookup by `(element, state)`:** `skin(element, state)` returns art or nothing; nothing
  falls back to the control's `…Style` struct. Text resolves in order: element text block,
  theme `label` role, control fallback attributes.
- **Nine-slice drawing:** `drawSkin()` (`LteSkinDraw.hpp`) is the single path that splits a
  skin into 4 corners, 4 edges and 1 centre (or 1 quad when un-sliced).
- **Border geometry:** `ThemeSkin::borderWidths(destination)` returns authored border bands
  (scaled down proportionally only if too small to hold both). Content is inset by border bands
  **plus** explicit `contentPadding`/`textPadding`. `fittedBorders()` shrinks bands before
  padding so a short field never places glyphs across its own rim.
- **State reuse:** selected rows reuse pressed `Button`, hovered rows reuse hovered `Button`;
  no per-control state explosion is required.

### 6.2 Opener look (`ComboBox`)

A `ComboBox` renders as a **field** (`ComboBox` frame + full-bleed `ComboBoxArrow` marker
sized from `sourceSize` aspect ratio inside the strip between top and bottom bands). The
arrow flips via `WidgetStateFlag::Expanded`, derived from whether the pop-up host actually
shows the list so screen switches always reset it cleanly.

### 6.3 Appearance modes and contrast repair

`LteThemeColorScheme.hpp` defines `ThemeColorMode` (`Classic`, `System`, `Dark`),
`SystemThemePreference`, and `ThemeAppearance`; `resolveThemeAppearance()` maps `System` and
ORs high contrast from the host (no OS query is wired yet). `themeColourTokens()` and
`themeMetricTokens()`/`scaledMetricTokens()` supply built-in light, dark and black/white
high-contrast tokens.

`applyThemeAppearance()` and runtime `AppearanceTheme` measure every role and element
caption against its token surface (`surface` or `background`) and repair colours via
`LteThemeContrast.hpp` (`contrastRatio()`, `ensureContrast()`, keeping hue/alpha) only when
below `requiredTextContrast()`. `Classic` leaves authored themes untouched; high contrast
raises the floor to WCAG AAA (7:1 normal, 4.5:1 large). `disabledForeground()` blends 45%
toward the surface and enforces a 3:1 floor (`AbstractButton::captionColour()` uses it);
`disabledTint()` names the 0.55/0.75 skin dim.

## 7. Focus and gamepad navigation

`FocusRouter` (`LteFocusRouter.hpp`) owns the single focused widget and rebuilds the tab
chain on demand depth-first, sorted by `(tabIndex, yielded order)`, skipping invisible,
disabled, non-`selectable()` or non-`tabStop` nodes.

- **Key routing:** Tab is taken before the focused widget sees it; other keys go to the
  widget first and then `activate()`. Open pop-ups get keys first and return Tab.
- **Focus guard:** `setFocusGuard()` installs a veto called before moving focus;
  `FormValidator` uses it for `PreventFocusChange`. `clearFocus()` and `setRoots()` pruning
  are never guarded so removed widgets cannot trap focus.
- **Focus ring:** `drawFocusRing()` draws a 1 px dotted frame when both
  `setFocusRingEnabled(true)` and `widget->wantsFocusRing()` hold (off by default in normal
  runs; enabled in headless captures; careted fields opt out).
- **Spatial / gamepad navigation:** `FocusDirection` and `GamepadNavAction` drive
  `gamepadAction(action, wrap)` to move focus spatially to the nearest reachable widget in a
  direction, confirm, page, or emit `onCancel` when the focused widget declines Escape.

## 8. Menus, command routing and merging

`Menu` holds a vector of `MenuItem`s (commands, separators, disabled entries, submenus) with
`current`, `pressedRow` and an active submenu pushed onto `PopupHost`. Escape peels one level;
Left backs out of a child before switching titles; `dismissedAt` lets `MenuBar` switch titles
on an outside click; Alt+letter and F10 activate `&` mnemonics (`&&` is literal) globally
through the first bar. Overflowing bars reserve `MenuBarStyle::overflowWidth` for a chevron
opening `overflowMenu()`.

Rows support `makeCheck()`/`makeRadio()` and `ListRowIcon` icons (icon wins over glyph).
`Menu::merge(source)` applies `MenuMerge` (`Add`, `Replace`, `Remove`, `MergeItems`) keyed by
`mergeKey` (falling back to raw caption); `MenuMergeCoordinator` snapshots base rows and
replays sources in order on rebuild. `MenuCommandRouter` binds handlers by stable
`MenuItem::command` string so merges never break dispatch.

## 9. Splitters, tooltips and newer controls

- **`Splitter`:** owns a pixel split position (`minSize`, `minExtra`), divider band, pointer
  drag with preserved grab offset, Arrow/Home/End keys, and `setSplitRatio()` (clamping on
  resize rather than silently re-proportioning). Divider reuses the `Panel` skin.
- **`ToolTip`:** single scene-owned overlay at `zIndex 2000` with three states
  (`initialDelay`, `autoPopDelay`, `reshowDelay`), suppression after auto-pop until exit,
  `setToolTipDelays()` overrides, `setShowToolTipAlways()`, wrapped body
  (`ToolTipStyle::maximumWidth`), bold title, info/warning/error icon, and textured balloon
  tail rasterised as 1 px rows sampled from the body skin. `onClick()` hides and returns
  `false` so clicks pass through; every press, key and wheel hides it.
- **Newer controls under `Lib/Lotte/Gui/Controls/`:**
  - `SpinBox` (`LteSpinBox.hpp`): type-erased value, editable `TextInput`, step buttons;
    `focusTargetAt()` recurses into its sub-controls.
  - `TextArea` (`LteTextArea.hpp`): multi-line editable text with word wrap, scrollbars,
    selection and undo/redo.
  - `WindowFrame` (`LteWindowFrame.hpp`): movable, resizable inner window frame with title
    bar, close button and clipped client area.
  - `PropertyGrid` (`LtePropertyGrid.hpp`): inspector over `PropertyModel` with category rows,
    caption/value paint and inline editing.
  - `AssetPicker` (`LteAssetPicker.hpp`): filterable asset list built on `ListBox`.
  - `LoadingScreen` (`LteLoadingScreen.hpp`): full-window loading cover (card, title, status,
    progress bar, percentage).
  - `ScrollBar` (`LteScrollBar.hpp`): slider with scroll bar gestures (drag thumb, page
    groove).
- **Declarative layouts (`.lgui`):** `LteGuiLayoutFormat.hpp` defines the `.lgui` control
  layout data model, binary/text codecs and widget instantiation.

## 10. Layout, sizing, measuring and DPI scale

- **Measuring (`LteTextMeasureCache.hpp`):** hosts supply
  `TextMeasurer = std::function<glm::fvec2(const std::string&, const Text::TextAttributes&)>`.
  Without one, views do not guess or truncate and `AutoSize` is a no-op. List views ellipsize
  via binary search over `decodeUtf8` code points. `TextMeasureCache` caches by text, family,
  size, effective weight and italic (ignoring colour/decorations) with bounded FIFO eviction.
- **AutoSize & preferred size:** `Label` and `AbstractButton` resize to measured text plus
  insets on `setAutoSize(true)` and on text changes. Base `Widget::preferredSize()` unions
  children's preferred sizes; `BoundsSpecified` narrows geometry updates to X/Y/Width/Height.
- **Containers and universal pass:** `DockPanel` (`Top`/`Bottom`/`Left`/`Right`/`Fill`/
  `NoDock`), `AnchorPanel` (margin-preserving edge masks), and `LayoutPanel` (reads child
  `Widget::dock()`, `dockSize()`, `anchors()`, dock winning over anchor). `FlowLayout` wraps
  left-to-right rows at preferred size aligned by `FlowAlignment`. `TableLayout` arranges
  spanned cells across `Auto`, `Absolute`, `Percent` and `grow` tracks.
  `layoutTree(root)` invokes every widget's `layout()` (including `RootNode`, which owns
  explicit sibling z-order via `bringToFront()`, `sendToBack()`, `raiseChild()`,
  `lowerChild()`, `moveChild()`).
- **Batching:** `Widget::suspendLayout()`/`resumeLayout()` is ref-counted.
  `LayoutTransaction` suppresses `layoutTree()` over a whole subtree and runs one pass when
  the outermost transaction exits.
- **DPI scale (`LteDpiScale.hpp`, `GuiViewport`):** `DpiScale` pairs `device` (pixels per
  96-dpi logical pixel) and `text` (accessibility multiplier, 100%-225%), mirroring Sepha's
  `Sph::WindowScale` across the module boundary. `dpiLogicalToPixels()` rounds halves up and
  clamps positive lengths to at least 1 px; `dpiPixelsToLogical()` keeps fractions.
  `dpiScaledTextSize()`/`dpiScaledAttributes()` scale fonts only; the Sandbox re-applies on
  `WindowEventKind::ScaleChanged`.

## 11. Text selection, editing and IME composition

`TextInput` models selection as an **anchor and caret** (half-open UTF-8 byte range in
`TextBlock`), mapped by the host's `TextMeasurer`. All edits flow through one range-replace
path; plain arrows collapse before moving; `selectionChanged` fires only when selected bytes
change. Clipboard is a host callback (`Ctrl+A/C/X/V` use `KeyEvent::character`); undo/redo
stores 100 full buffer+selection snapshots (`setText` resets baseline).

- **Word boundaries (`LteWordBreak.hpp`):** backed by SheenBidi's general-category/script
  tables (`isWordCodePoint()`, `isIdeographic()`) and `libunibreak` (UAX#29 word boundaries
  and UAX#14 line-break opportunities). Scripts needing dictionaries (Thai, Lao, Khmer,
  Japanese) use the optional `WordSegmenter`/`DictionarySegmenter` host callback; no
  dictionaries ship in the library.
- **Cursor, context menu & scroll:** `pointerCursor()` hints `Text` for `TextInput` and
  resize shapes for `Splitter`. Right-click opens Cut/Copy/Paste on `PopupHost`. Horizontal
  scroll shifts painted coordinates while keeping `paintedBlock()` logical and calling
  `ensureCaretVisible()` before paint.
- **IME composition:** `setCompositionText()` anchors at the selection/caret without mutating
  the buffer or firing `textChanged`; `commitComposition()` applies one undo step through the
  filter/`maxLength`/history path; `cancelComposition()` and empty commits leave text
  untouched. `TextBlock` carries `composition`, `compositionOffset`, `compositionCursor`
  and hides selection/caret while composing. Sepha mirrors this with `TextEditingEvent`,
  `Window::setTextInputCursor` and `WindowEventKind::InputLanguageChanged`.

## 12. Render surfaces

`Gfx::RenderSurface` produces a sampleable image and `Gui::TextureView` presents it as a flat
GUI leaf without paint callbacks; `Sandbox::RenderSurfaceView` bridges the two. Root surfaces
render before `GuiScene`, nested surfaces render in a prepass at a GUI z-index, and 2D z-order
never mixes with 3D depth. See [`RENDER_SURFACES.md`](RENDER_SURFACES.md).

## 13. Grid

`Grid` (`LteGrid.hpp`) is a model-only rectangular editor over `AbstractItemModel` (use
`StringTableModel` for owned data):

- **Addressing & geometry:** `GridCell`, `GridRange`, `cellRect`, `headerRect`, `cellAt`,
  header band, uniform `rowHeight`, per-column widths, `autoSizeColumn()`, frozen
  rows/columns, and `topRow`/`leftColumn` scrolling clamped to widget bounds.
- **Selection & input:** `NoSelection`, `One` and `MultiExtended` rectangular ranges
  (`MultiSimple` acts as `One`), source-index preservation across proxy resets, arrows,
  Home/End, PageUp/PageDown, Shift-extend, wheel (3 unfrozen rows).
- **Editing, clipboard & sorting:** owned `TextInput` overlay gated by `ItemFlag::Editable`
  with validator + `setData(..., Edit)` (`editRejected`, `lastEditError()`); Ctrl+C/V TSV
  clipboard (un-escaped tabs/newlines); `sortByColumn()` drives an attached
  `SortFilterProxyModel`.

## 14. Accessibility

`Gui/Access/LteAccessible.hpp` defines the value-tree contract (`AccessibleInfo`,
`AccessibleNode`, `AccessibleNodeRef`, `AccessibilitySession`) with named roles (including
`MenuBar`, `Menu`, `MenuItem`, `Tab`, `TabPanel`, `TabList`, `Splitter`, `ScrollBar`,
`ListItem`, `TreeItem`, `GridCell`), states and actions.

- `buildAccessibleTree(root)` skips hidden subtrees; `ListBox`/`TreeView`/`Grid` emit item
  nodes without creating per-item widgets (`Grid` emits only visible cells).
- `AccessibilitySession` subscribes to `FocusRouter::focusChanged`, routes `SetFocus` back,
  and emits live-region notifications on its `event` signal.
- `Dialog::setFocusRouter()` saves/restores focus and reports `Modal` while open.
- **Linux AT-SPI D-Bus implemented:** `Lib/Sepha/Access/SphAtSpi.hpp` defines `AtSpiServer`,
  `AtSpiTransport` and `RecordingAtSpiTransport`; `SphAtSpiDbus.hpp` implements
  `DbusAtSpiTransport` (compiling as unavailable when `libdbus` is absent).

## 15. Validation and error reporting

`Gui/Core/LteValidation.hpp` supplies pure rules (`requiredTextRule`, `lengthRangeRule`,
`numericRangeRule`, `allOfRules`) and `ValidationMode` (`Disabled`, `AllowFocusChange`,
`PreventFocusChange`, `Inherit`). `FormValidator` (`LteFormValidator.hpp`) hooks
`FocusRouter::setFocusGuard()`, supports nested parent validators, `validateAll()`,
`firstInvalid()`, and clears errors live on edit.

Errors live on `Widget::setErrorText()`/`hasError()`, shared by accessibility
(`AccessibleStateFlag::Invalid`), `Grid`, and `ToolTip`. `ErrorProvider`
(`LteErrorProvider.hpp`) emits `errorChanged` and paints a badge plus underline in a
host-invoked pass using `ThemeColourTokens::error`.

## 16. Auto-complete

`AutoComplete` (`LteAutoComplete.hpp`) attaches to a `TextInput` via `setKeyHook()` and
supports `AutoCompleteMode` (`none`, `suggest`, `append`, `suggest-append`) over
`custom-source` (string list, model column, `CompletionProvider`) or `list-items`. Matches
are ASCII case-insensitive prefixes in source order with duplicates dropped.

- **Suggest:** opens a `ListBox` on `PopupHost` (Up/Down navigate, Enter/Tab/click accept,
  Escape closes).
- **Append:** inserts and selects the first longer candidate's suffix; typing replaces it,
  Right/End accept, Left collapses, Escape/Backspace/Delete remove without immediately
  re-appending, and Ctrl+Z/Y undo it.
- **`ComboBox`:** supports type-ahead prefix selection in non-editable mode **and** editable
  free-text mode (`setEditable(true)` / `isEditable()` in `LteComboBox.hpp`). OS candidate
  sources (file system, history) stay host-supplied via `CompletionProvider`.

## 17. Data objects and drag-and-drop

`DataObject` (`LteDataObject.hpp`) stores ordered `(format, bytes)` entries
(`DataFormats::Text`, `Mml`, `ImagePng`, `FileList`); `bestFormat(accepted)` negotiates the
first preferred match. `TextInput`'s clipboard uses `Clipboard { read, write }` over
`DataObject` (wrapping legacy text-only callbacks).

`DragDropManager` (`LteDragDrop.hpp`) drives `dragEnter`/`dragOver`/`dragLeave`/`drop`,
picking hover effects via `chooseDropEffect(allowed, targetAllowed, proposed)` (Copy > Move >
Link tie-break), leaving the old widget once on target change, and cancelling on a zero drop
result. Sepha's `DragEvent` carries position and effect masks; hosts convert platform data
to `DataObject`.

## 18. Modality, dispatcher and message filters

- **`UiDispatcher` (`LteUiDispatcher.hpp`):** thread-safe `post()`, UI-thread `drain()`
  (handles re-entrant posts and routes exceptions to an error handler), and `invoke()`
  (inline on owner thread, wait from others). Unset owner treats any caller as UI thread.
- **`MessageFilterChain` (`LteMessageFilter.hpp`):** snapshot-iterated filters over
  `HostMessage`; first returning `true` consumes the message.
- **`FormHost` (`LteFormHost.hpp`):** maintains the modal stack. `modalOwns()` checks
  parent links and composite children; `routeKey()` runs filters then restricts keys to the
  top modal. `runModal(dialog, pump)` loops the host pump and `UiDispatcher::drain()`,
  supporting nested modals and returning `Dialog::lastResult()`. Sepha records
  `Window::setOwner` and `setModal`.

## 19. Open gaps

- **`ScrollBar` accessible role** wiring and **UIA / NSAccessibility** OS adapters (Linux
  AT-SPI D-Bus is implemented).
- **Text clipping in `ListBox`/`GuiScene`:** `TextRenderer::pushClip()` exists, but partially
  scrolled list rows still withhold text instead of clipping per block.
- **Procedural atlas re-paletting** for `Dark` / high-contrast appearance modes (caption and
  border colours already adapt).
- **Grid 1.0 exclusions:** variable row heights, column reordering, non-text cell editors,
  Ctrl-toggle disjoint selection, row/column selection modes, styled sort arrows, themed
  skins (`ThemeElement::TableView`/`TableHeader` exist).
- **Model convenience sources:** file-system, database-page, or script-array adapters over
  `AbstractListModel`/`AbstractTableModel`.

## References

- `Lib/Lotte/Gui/Core/` — `LteWidget.hpp`, `LteGuiRenderable.hpp`, `LteGuiRenderer.hpp`,
  `LteKaldiGuiRenderer.hpp`, `LteSkinDraw.hpp`, `LteTheme.hpp`, `LteThemeColorScheme.hpp`,
  `LteThemeContrast.hpp`, `LteThemeCss.hpp`, `LteFocusRouter.hpp`, `LteFormHost.hpp`,
  `LteRangeValue.hpp`, `LteLayout*.hpp`, `LteDockPanel.hpp`, `LteAnchorPanel.hpp`,
  `LteFlowLayout.hpp`, `LteTableLayout.hpp`, `LteTextMeasureCache.hpp`, `LteDpiScale.hpp`,
  `LteGuiViewport.hpp`, `LteValidation.hpp`, `LteDataObject.hpp`, `LteDragDrop.hpp`,
  `LteUiDispatcher.hpp`, `LteMessageFilter.hpp`, `LteGuiLayoutFormat.hpp`.
- `Lib/Lotte/Gui/Controls/` — `LtePopupHost.hpp`, `LteMenu.hpp`, `LteMenuMergeCoordinator.hpp`,
  `LteMenuCommandRouter.hpp`, `LteListBox.hpp`, `LteListView.hpp`, `LteTreeView.hpp`,
  `LteTreeModelAdapter.hpp`, `LteCheckedListBox.hpp`, `LteComboBox.hpp`, `LteGrid.hpp`,
  `LteSplitter.hpp`, `LteToolTip.hpp`, `LteTabber.hpp`, `LteAbstractSlider.hpp`,
  `LteSlider.hpp`, `LteDial.hpp`, `LteScrollBar.hpp`, `LteSpinBox.hpp`, `LteProgressBar.hpp`,
  `LteTextInput.hpp`, `LteTextArea.hpp`, `LteWindowFrame.hpp`, `LtePropertyGrid.hpp`,
  `LteAssetPicker.hpp`, `LteLoadingScreen.hpp`, `LteFormValidator.hpp`, `LteErrorProvider.hpp`,
  `LteAutoComplete.hpp`, `LteTextureView.hpp`, `LteLabelAnimation.hpp`, `LteWidgetAnimation.hpp`.
- `Lib/Lotte/Gui/Models/` — `LteItemModel.hpp`, `LteProxyModel.hpp`, `LteSelectionModel.hpp`,
  `LteSelectionScope.hpp`, `LteHierarchicalSelection.hpp`, `LteBinding.hpp`.
- `Lib/Lotte/Gui/Access/` and `Lib/Sepha/Access/` — `LteAccessible.hpp`, `SphAtSpi.hpp`,
  `SphAtSpiDbus.hpp`.
- `Lib/Lotte/Text/` — `LteTextRenderer.hpp`, `LteWordBreak.hpp`.
- [`RENDER_SURFACES.md`](RENDER_SURFACES.md) — producer/presenter seam and prepass rule.
- [`GUI_ROADMAP.md`](GUI_ROADMAP.md) — audited defects, in-game UI gap analysis and tiered roadmap.
- [`DELEGATION.md`](DELEGATION.md) — QuickJS and WasmJIT model/composite delegation.
- [`../PROCEDURAL.md`](../PROCEDURAL.md) — procedural atlas and theme rules.
- [`../REUSE.md`](../REUSE.md) — module layering and reuse policy.
