# Control model {#doc_gui_control_model}

*The tree, the pop-up surface, the list model and the input rules a widget is built under*

Status: design note (revision 4 — 2026-12-13). Covers `Lib/Lotte/Gui/` and the scene that hosts it.
Audience: anyone adding a control, or asking why a drop-down is not a child that draws in place.

The control family grew one widget at a time: a label, a button, a slider, a field, a check box,
and then the containers - a scroll area, a tab strip, a dialog. That order hid a problem: every
control so far *fits inside its own rectangle*, and the first control that does not is the one every
form needs. This note is the model that came out of fixing that, and the shape the next controls
(a list view, a menu, a tooltip, a tree) will be built on.

## 1. Two levels, and what each owns

| Level | Type | Owns | Never does |
|---|---|---|---|
| Structure | `Renderable`, `Widget`, `RootNode` | the tree, the geometry, the state bits, the z-index, the child iterators | draw anything it does not have to |
| Behaviour | `Slider`, `ListBox`, `ComboBox`, `ScrollArea`, … | its own style, its own gesture, its own theme queries | know who is polling the backend |

A widget is *data plus a handful of virtuals*: `render()`, `onClick()`, `onPointerMove()`,
`onWheel()`, `keyPress()`, `iterateOverChildren()`, `timedUpdate()`. Everything the scene needs is
one of those; anything that needs more (a drag, a hover, a focus) is a state bit plus an override.
That is the whole contract, and it is why a control can be tested on a CPU with a recording
renderer.

## 2. Rendering is two passes, and the pop-up is what makes that visible

The scene draws **geometry in one pass and text in another**: a widget submits quads and
`TextBlock`s, the quads are flushed with the GUI frame, and the blocks become labels that the text
renderer draws afterwards. That split is why a caption is never clipped by the shape it belongs to,
and it is also why the first pop-up looked broken: the page's *text* was drawn over the popping
list's *plate*.

The rule that fixes it is small and lives in one place (`GuiScene::render`):

- the pop-up host is the **last** node in the render list and has a large z-index, so its plate is
  the last quad drawn;
- the blocks it paints are the **tail** of the frame's block list, and the scene remembers where
  that tail starts, so the pop-up's captions are built after the page's;
- a page caption that intersects the open pop-up's rectangle is **dropped** for that frame.

The result is a drop-down that covers both the shapes and the words it is over, without teaching the
text renderer anything about z-order.

## 3. The pop-up surface

`PopupHost` is one widget with a **stack of content levels**, owned by the scene and drawn above
everything. It exists because a drop-down breaks three assumptions at once: it is taller than its
owner, it must paint over its siblings, and it must swallow the input that lands on it. A menu adds
a fourth - a submenu opens *from* a pop-up - and the stack answers it without a second surface.

| Guarantee | How |
|---|---|
| Paints on top | the host is the root's last child with `zIndex 1000`; `rendersOwnChildren()` makes it paint the whole stack, bottom to top |
| Takes input first | `GuiScene::setMouseButton` offers every press to the host before any control |
| The topmost level owns a press | `widgetAt()` searches the stack from the top; a press on a parent level while its child is open still reaches the parent |
| A press outside dismisses | `PopupHost::onClick` closes the whole stack and emits `dismissed`; the press stops there, so the control underneath is not also activated |
| A release never dismisses | the press is the decision, and a menu opened by that press must survive the release that ends the same click |
| Escape closes one level | `PopupHost::keyPress` gives the (top) content the first refusal and then peels the top level; the parent stays |
| Tab leaves everything | the whole stack closes and the key is handed back to the focus chain |
| A bar can switch menus | the outside press that dismissed the stack reports its point through `dismissedAt`, so the bar can open the title it landed on |
| An owner can reset | `levelClosed(Widget*)` names every level that leaves, top first |
| Placement is possible | `setBounds()` is the window; the opener asks it whether the content fits below its origin |

The opener owns the content's rectangle. A combo box places its list below the header, flips it
above when only that side has room, and clamps it when neither does - the "as long as it needs, but

## 4. The list model, and why it is not a column of buttons

A list owns exactly three numbers: `currentIndex`, `topIndex` and `itemHeight`. Everything else is
derived - `visibleCount()`, `contentHeight()`, `maximumTopIndex()` - and `ensureVisible()` is the
single place that reconciles the selection with the viewport. A list shorter than its box, an empty
list and a list whose items shrank all fall out of the arithmetic instead of needing a special case.

**The rows need not live in the list.** A model answers row/column counts and role data, and
`ListBox::setModel()` installs one shared `AbstractItemModel`; `StringItemModel` is the
vector-backed compatibility source that still speaks the old `count()`/`text()`/`cells()` dialect.
The list asks lazily, so a database page or a script object can be the source; a model's
`modelReset`/`rowsInserted`/`rowsRemoved`/`dataChanged` signals re-clamp the view, and
`refreshModel()` remains the host's explicit escape hatch after a silent mutation. `ListView` reads
its cells from the same indexes, which is why one model can feed a plain list and a detail view.

**MultiColumn is a flow, not a second list.** `setMultiColumn(true)` keeps the same current row and
selection, but `rowRect()` and `indexAt()` map that row to `(column, row-in-column)` using
`ListBoxStyle::columnWidth` and the rows that fit vertically. `firstColumn()`/`setFirstColumn()` page
sideways and the wheel becomes horizontal; the vertical scroll indicator is suppressed because there
is nothing vertical to indicate.

**A list view layers presentation on the same rows.** `ListViewGroup` inserts a group header into
the row mapping, so a group is a display row that is not an item: `rowText()`/`cellText()` map it,
selection never lands on it, and group headers paint with their own colour. `columnOrder` is a
permutation from display position to logical column: `columnRect()`, `columnAt()` and the painters all
walk it, so reordering never rewrites cell storage. `ListViewColumnBlock` is the second header band:
a spanning caption above a run of columns, with its own height added to `contentTopInset()`.

**`ItemModel` is now the compatibility face of the model stack.** It derives from
`AbstractItemModel` and maps its old `count`/`text`/`icon`/`height`/`cells` methods onto indexes and
roles, so an existing source keeps compiling while new code derives from `AbstractListModel` or
`AbstractTableModel` directly. The stack is described in §4.6; the old seam is not a second model
hierarchy.

The selection itself is a **set**, with one bit per row, and `SelectionMode` is the policy over it:
`NoSelection` (the current row is only the keyboard position), `One` (a drop-down), `MultiSimple` (a
press toggles) and `MultiExtended` (Shift ranges from an anchor, Control toggles, a plain press picks
one). Everything that can change the selection - a press, a drag, an arrow - funnels into one
`selectRow(index, extend, toggle, scrollIntoView)`, so the modes cannot disagree about what a press
means, and the anchor is a *row*, not an offset, which is what lets a range shrink when the pointer
drags back over it.

The mode is a mode and not a subclass: a list view, a file picker and a drop-down are the same row
engine with a different answer to "what does this press mean", and the day the list view arrives it
inherits the answer rather than re-implementing it.

A press needs the modifiers, and `onClick()` has no room for them, so the scene sets
`Widget::pointerModifiers()` before it delivers - the reference reads its own modifier state the same
way. One flag on the base widget beats a fifth argument on fifteen signatures.

Three signals, not one, because they answer different questions:

| Signal | Meaning | Who listens |
|---|---|---|
| `currentChanged(int)` | the current row moved, for any reason | the combo's header, a details pane |
| `selectionChanged()` | the *set* changed, including when the current row did not | a details pane, a "N selected" label |
| `activated(int)` | the user committed a row (Enter, or a release on the selected row) | the combo closes, a dialog opens |

The same rows are drawn three ways: the body is one `Panel` skin, an idle row is *transparent* text
on it, a hovered row is drawn like a hovered `Button`, and the selected row like a pressed one. No
new theme element was needed for that - the vocabulary already had the states, and a theme that
styles its buttons gets a styled list.

A row is not necessarily one pitch high, nor only text. `setRowHeightProvider()` replaces the fixed
`itemHeight` with a function of the row index; the row index remains the identity, while
`visibleCount()` becomes a fit calculation, `contentHeight()` a sum, and `rowRect()`, `indexAt()` and
`ensureVisible()` use prefix offsets. `maximumTopIndex()` lets the last row become the top one, which
is what a provider with no uniform pitch implies. `ListRowIcon` adds an atlas region to a row: the
single-column content draws it at the row's left and starts the caption after it, and the icon vector
is kept aligned with the item list. A list view's cells are still its own business, so per-cell
images remain a later list-view feature.

### 4.1 A list view is the same list

A view differs in exactly two places - a header strip above the rows, and one text block per cell
instead of one per row - so it is a `ListBox` with three overrides rather than a second row engine:

| Hook | Default | A list view does |
|---|---|---|
| `contentTopInset()` | zero | the header's height, so `visibleCount()`, `rowRect()`, `indexAt()` and the scroll indicator all start below it |
| `paintRowBackground()` | the highlight bar | inherited unchanged |
| `paintRowContent()` | the row's text | one block per column, right-aligned if the column says so |
| `paintAboveRows()` | nothing | the header's fill, captions and separators |

The strip is *content*, so it starts where the rows' inner rectangle starts - after the frame's band
and the padding - and a header drawn over the art would be the same bug as a row drawn over it. The
one number that makes this work is `contentTopInset()`: because the list already computes every row
from that rectangle, a subclass that reports a strip gets the arithmetic for free and cannot
re-derive it wrongly.

Columns are a width plus whatever is left: a column with `width == 0` takes the remainder, which is
how "the last column fills the window" is said without a layout pass. A press in the header belongs
to the columns (`columnClicked`), not to the rows, and the release is swallowed with it - a view that
let the base class see half a press would select the row under the header.

A row's text for the base class is its **first cell**, so `itemText()`, the selection signals and
everything inherited keep meaning something: the view is still a list that happens to draw columns.
A cell may also carry an atlas region (`setCellIcon(row, column, ListRowIcon)`): the icon is drawn at
the start of that cell and the caption starts after it. The icons live in a `(row, column)` map rather
than in a second row vector, which is what lets a virtual view provide images for the rows it is
about to paint without holding them; a new `setRows()` or virtual count clears the map.

### 4.2 Virtual rows

A view can hold no rows at all: `setVirtualRows(count, provider)` makes `rowCount()` the source's
number and replaces the storage with a callback, and the list asks for a row only when it is about to
draw it. That is the whole of virtual mode - a hundred thousand rows cost a screenful of calls, not a
hundred thousand strings - and it needed one seam in the *list*, not a second widget: `rowCount()` and
`rowText()` are the only places the base class ever talks about rows, so a subclass that answers them
is a list as far as everything else is concerned (the selection set, the keyboard, the scroll bar).

The answers are cached for the row being painted, so a row with eight cells costs one call and not
eight, and `setVirtualRows()` re-clamps: a source that shrank cannot leave a selected row that is not
there. Writing a cell is the source's business while the mode is on - a silent write into a scratch
buffer would be a change that survives until the next paint - and `setRows()` leaves the mode again.

### 4.3 Measuring text

A cell that runs past its column starts the next column's glyphs in the wrong place, which is the one
thing a viewer reads as *broken* rather than tight. Shortening it needs a width, and a width needs a
font the widget does not own - so the host measures, exactly as it paints:

```cpp
using TextMeasurer = std::function<glm::fvec2(const std::string&, const Text::TextAttributes&)>;
```

The view ellipsizes with it (as many whole code points as fit, plus one `…`), measuring the same
attributes it will draw with. Three rules keep it honest:

- **no measurer, no shortening** - guessing a width is worse than overflowing, and a caller that never
  installed one gets the text it handed over;
- **code points, not bytes** - half a character is not a shorter string, it is a different one, so the
  cut is a binary search over `decodeUtf8`'s elements and the answer is re-encoded;
- **the cut is visible** - an ellipsis, not a clip, because a word that silently loses its end reads
  as a different word.

The same callback is what `AutoSize` needs, which is why it lives next to
@ref Lotte::Gui::TextMeasurer in `LteTextMeasureCache.hpp` (with the cache that wraps it) rather
than inside the view.

### 4.4 AutoSize

`Label` and `AbstractButton` can wear their content instead of being handed a rectangle:
`setAutoSize(true)` asks the measurer for the text's size, adds the insets the control already uses,
and resizes keeping the top-left corner. A later text change re-sizes, because a control that is only
*sometimes* auto-sized is worse than one that never is.

Without a measurer `preferredSize()` returns the current size and `setAutoSize(true)` changes
nothing: a size that cannot be computed is not a size to guess. That asymmetry is deliberate - the
control is useful either way, and the failure mode of guessing is a caption hanging out of its box.

**An arbitrary composite inherits the same rule.** The base `Widget::preferredSize()` asks each child
for its own preferred size at that child's position, rather than reading only its old bottom-right
corner. A custom composite holding a measured caption therefore grows even when the caption has not
been adjusted first; a child that cannot answer returns its current size, so absolute-positioned
containers keep the old union behaviour. `LayoutPanel` still overrides this with its dock arithmetic,
and a custom composite with a layout contract can override it in the same way.

A check box is the case that makes the design visible: its glyph is part of the *caption's inset*
rather than a special case of the caption rectangle, so the same rule that shifts the text past the
glyph also grows a self-sizing box by it. One number, asked twice.

### 4.5 A tree is the list's visible subset

`TreeView` is not a second row engine: it is a `ListBox` that answers `rowCount()` and `rowText()`
from a flattening of the nodes whose ancestors are expanded. Scrolling, hit testing, the body skin,
the highlight bar, selection modes and the vertical keys therefore keep working with no tree-specific
copy; the tree adds the expander gutter and the two horizontal keys. The stable identity is the
`TreeNode`, not the row index, so a rebuild after an expansion points the current row back at the
same node, and folding an ancestor of the current node selects the node that was folded. A press on
the triangle toggles without selecting and consumes its release, so the toggle is not also an
activation; a double click toggles the row. The expander is a flat triangle in `TreeViewStyle`, the
icon is the same `ListRowIcon` a list row uses, and the caption starts after the reserved gutter
(so a leaf lines up with its expandable siblings).

A **lazy node** says it may have children through `TreeNode::childLoader` before any child exists.
`hasChildren()` therefore answers "children or a pending loader", and the first expansion runs the
loader once and replaces the child vector; a loader that returns none leaves a leaf and the expansion
is refused. Collapsing and reopening never calls it again, and selection identity is still the node.

**A hierarchical model is a lazy source, not a second tree engine.** `StringTreeModel` stores
`StringTreeNode` values and turns them into `ItemIndex`es; a node that survives a root replacement
keeps its id, so an index stays meaningful. `TreeModelAdapter` makes one `TreeNode` per model row
with a `childLoader` that asks the model for that row's children on first expansion. Nodes are keyed
by that id: a reset for retained nodes reuses the same `TreeNode`, keeps its expansion state and
reconciles the already-loaded children; a genuinely new node gets a fresh pointer. The tree's own
flattening, selection, expander and drag code remain the `TreeNode` code above.
`TreeView::setModel()` installs the adapter; `setRoots()`, `addRoot()` and `clear()` detach it again.

**Checks, type-ahead and dragging are tree policies over the same rows.** A check box is a reserved
gutter before the expander; toggling one runs a tri-state propagation through descendants and up the
parents, with `checkStateChanged`. `typeAhead()` matches visible captions by prefix and restarts from
the last character when a longer prefix dies. `beginDrag()`/`updateDrag()`/`drop()` expose the gesture
without a windowing dependency; `moveNode()` detaches and re-inserts the shared node and refuses a
drop into its own descendant. The persistent selection set is keyed by node, so folding an ancestor
does not lose the selection: reopening restores it while the folded parent only holds the cursor.

The tab strip is the other half of "pages": `Tabber` already owns its pages and switches their
visibility through the `RadioGroup` that owns the exclusive headers. The missing half was the
keyboard, and the strip now answers Left/Right/Home/End (plus Ctrl+Tab when the focus policy lets the
chord through). Alignment, multiline wrapping and a close glyph are layout/style, not a second strip:
`TabAlignment` chooses the edge, `multiline` shares the width across rows, and a close press emits
`tabCloseRequested` so the host owns removal.

**The smaller controls follow the same pattern.** `CheckedListBox` is a list plus a check gutter and
tri-state marks; `ComboBoxMode::Simple` draws the same `ListBox` inline below the header instead of
opening it on the pop-up host; `Slider` draws tick lines or detent lines from its range; `ProgressBar`
has a marquee band moved by `advance(dt)`. None of them introduces a second row or range engine.

**Sliders and dials are one mechanism with two gestures.** Both inherit `AbstractSlider`, which owns the `RangeValue`
(`LteRangeValue.hpp`), so `setRange`, `setValue`, `valueAtFraction` and `fraction` behave identically.
A continuous range is `min`/`max` with an optional numeric `step`; an explicit `setStops({1, 5, 15,
100})` turns either control into the small-enum/gear form, with the thumb or needle allowed only on a
stop. Stops are equally spaced in fraction even when their numeric values are not; `RangeValue` owns
that mapping so the slider's teeth, the dial's ticks and the pointer all agree. `setRange()` clears the
stops again. The fallback `Slider` painter draws a detent line per stop, and a themed slider can replace
that art without changing the model; the `Dial` painter draws one SDF tick sprite per stop and its needle as an angled textured quad, with line fallbacks only when a theme supplies no sprite. Fill/level indicators are off by default (`fill: none`); `fill: wedge` is the opt-in volume indicator used by the Settings volume rows. Integer ranges larger
than the small-enum case remain the documented floating-point recipe: use the continuous slider (or
dial), multiply `fraction`/the normalized value by the intended range, and cast on the consumer side;
the same recommendation applies to fixed-point values. Painting and theme lookup stay outside
`RangeValue`: the control owns geometry and gesture, the style/theme owns the look.

**Sizing is a widget contract now.** `preferredSize()` defaults to the union of a composite's
children, Label/Button measure their content and `LayoutPanel` sums docked edges; `setAutoSize(true)`
calls `adjustSize()`. `BoundsSpecified` narrows a geometry assignment to X/Y/Width/Height, which is
what a resize gesture or a hosted layout transaction needs instead of replacing all four edges.

### 4.6 The item-model stack

The model layer is now the one a view asks for roles and indexes; it is **inspired by** the Qt
item-model shape, not a wrapper around it. It has no `QObject`, no `QVariant`, no metatype system
and no Qt dependency.

- `AbstractItemModel` owns the vocabulary: a stable `ItemIndex` (model + row + column + internal
  id), `parent()`, `sibling()`, `rowCount()`, `columnCount()`, `data(index, role)`, `setData()`,
  `flags()` and `headerData()`.
- `ItemRole` is a closed integer enum (`Display`, `Decoration`, `Edit`, `ToolTip`, `CheckState`,
  `TextAlignment`, `Background`, `Foreground`, `SizeHint`, then `User` for a host's own roles).
  `ItemData` is a small variant over text, integers, real numbers, booleans, check states, the
  existing `ListRowIcon`, and `glm::fvec4`; it is deliberately not a general property bag.
- `AbstractListModel` and `AbstractTableModel` supply the flat index arithmetic and the column
  count. `StringItemModel` and `StringTableModel` are the small vector-backed defaults.
- `AbstractProxyModel` owns a source, connects to its signals with `Elv::Util::ScopedConnection`,
  and leaves `mapToSource()`/`mapFromSource()` to the subclass. The flat default maps rows and
  columns by identity; a hierarchical proxy overrides `index()`, `parent()`, `rowCount()` and the
  mapping together.
- `SortFilterProxyModel` filters by a role in one column (case-insensitive byte substring) and
  sorts by a role in another (numeric roles numerically, everything else by text), both directions.
  A source reset/insert/remove/data change rebuilds the mapping and emits `modelReset`; that is
  deliberately conservative because a filter can move an unrelated row.

Changes are signals: `modelReset`, `rowsInserted`, `rowsRemoved`, `rowsMoved`, `dataChanged` and
`layoutChanged`. They are emitted after the backing store changed; a view re-clamps and repaints
instead of defending against a half-mutated model. `ListBox::setModel()` subscribes once and
`ListBox::refreshModel()` stays available for a source that mutates silently.

**The old `ItemModel` is a subclass.** It keeps `count()`/`text()`/`icon()`/`height()`/`cells()` and
maps them onto `rowCount()` and roles, so a host written against the row-source seam does not need
to change. New code should derive from `AbstractListModel` or `AbstractTableModel`.

**Views use it.** `ListView` reads `data(index(row, column), Display)` for its cells and can build
default columns from `columnCount()`/`headerData()` when the caller did not supply columns.
`ComboBox::setModel(model, column)` uses the same `ListBox`, with the model column deciding both the
drop-down text and the committed caption; `setItems()` remains the string path. `ListBox` itself
uses the model's display column, decoration, size hint and refresh signals. `TreeView::setModel()`
uses `TreeModelAdapter` over a hierarchical model (`StringTreeModel` is the small concrete one) and
keeps `TreeNode` as the view identity.

**Selection is a shareable set.** `SelectionModel` owns only selected row numbers and one `changed`
signal; `ListBox::setSelectionModel()` installs it on any number of list-shaped views while each view
keeps its own current row and viewport. A list publishes its local selection into the model, and a
remote change is copied back with a guard that prevents the two directions from echoing.
`SelectionScope` adds the source identity: it remembers selected source `ItemIndex`es and, after a
proxy reset, maps them back through `mapFromSource()`. A sorted view therefore keeps the same item
selected when its row moves; a filtered row that no longer maps is simply not restored.

**Animated textures are a label frame table.** `Label::setAnimation()` installs atlas regions and a
per-frame duration; `playAnimation()`/`timedUpdate()` (or `advance()`) move the clock, `frameChanged`
reports the sampled frame and `animationFinished` fires once for a non-looping table. The label still
draws the same one textured quad, so no sprite node or second renderer is needed for a simple image
sequence. `LabelAnimationGraph` adds branching: named states with their own frame tables, ordered
transitions with host predicates, and an `onFinish` transition that runs when a non-looping state
ends. `Label::setAnimationGraph()` relays the graph's state, frame and finish signals.

**Two-way binding is explicit.** `BindingValue<T>` is an observable scalar; `TwoWayBinding<T>`
connects it to a widget getter/setter with a re-entrancy guard. `ListBox::bindCurrentIndex()`,
`ComboBox::bindCurrentIndex()` and `TextInput::bindText()` are the convenience bindings; the
generic class accepts an exact `Signal<T>` through `attach()`, and a widget whose signal carries
extra arguments (TextInput's pointer) calls `push()` from its own lambda. `BindingList` and
`CurrencyManager` remain the one-way change stack; they are not replaced by this.


## 5. Input rules

| Input | Rule | Why |
|---|---|---|
| hover | the scene walks every *visible* widget depth-first and tells it where the pointer is, hit or not | a container's child has to learn that the pointer left, or it stays highlighted forever |
| press | root widgets, then the pop-up first when one is open | one owner per gesture, and the control that closed a drop-down must not also fire |
| wheel | the deepest widget under the pointer that claims the notch | a list scrolls, a closed combo does not, the page under neither does |
| keys | the open pop-up, then the focus chain | keys are a focus question, and a drop-down is modal for them |
| focus | on the press, before the widget sees it | a drag that starts in a field belongs to the field |

Focus itself is section 9: the chain lives in one object, not in a flag each widget has to remember
to keep honest.

## 6. Theming contract

- **A theme answers by element and state.** `skin(element, state)` returns art or nothing; nothing
  means "fall back to the control's own `…Style` struct", so an unthemed GUI is readable.
- **Text comes from the theme too**, in this order: the element's own text block, the theme's
  `label` role, the control's fallback attributes. Skipping the role is what once painted a text
  field's buffer in the attribute default - black on a dark field.
- **A frame is painted inside the rectangle**, so a caption needs an explicit inset
  (`contentPadding`, `textPadding`). Insetting by *querying the skin* from the caption's layout
  dropped every skin in the application to its flat fallback once; the inset is data now.
- **A border is geometry, not decoration.** `ThemeSkin::borderWidths(destination)` answers the
  four bands a skin actually occupies at the size it is drawn, and `contentRect()` turns that
  into "the area content may use". A widget that places a row, a caption or an icon without
  subtracting them puts its content on top of the art - which is exactly what a drop-down list
  did: four rows in a rectangle sized for the rows alone, the last one on the gold border, and a
  highlight bar wider than the inner area. Rows, highlight bars and the scroll indicator are all
  laid out inside the border now.
- **A nine-slice is nine quads, and there is exactly one place that draws them.** `drawSkin()` in
  `LteSkinDraw` splits a skin into the four corners (authored size, authored UVs), the four edges
  (stretched along one axis) and the middle (stretched along both); a skin with no `slice` - a gem,
  an icon - still draws as one quad, so a caller never has to ask which kind it holds. Drawing the
  same part as a single stretched quad is what made a 10 px rim a quarter of a tall list and let the
  page's text through the holes of a grid-shaped plate.
- **The bands are authored pixels and do not follow the destination.** `borderWidths()` answers the
  slice itself, clamped only when the destination could not hold both bands; those bands are then
  scaled down proportionally rather than inverted. That is what lets a widget say "the first row
  starts 10 px below the top" and be right at every size - and it is why `frameBorders()` and the
  nine quads cannot disagree: they call the same function.
- **Content is inset by two numbers, not one.** The frame's band is art, so content starts after the
  band *and* after the list's `contentPadding`: rows, the highlight bar and the scroll indicator all
  live in that inner rect. Without the padding the first row and its highlight sit on the rim, which
  reads as "the highlight crosses the border" even though it is technically inside the rectangle -
  the art is the border, not the rectangle's edge.
- **A frame may only be drawn where its middle can hold what goes in it.** `fittedBorders()` is the
  second half of the contract: a widget that knows it must show a line of text fits the bands to
  that line first, then draws the frame and places the text with those same numbers. Without it a
  35-pixel field wearing a 14-pixel-band frame has a 7-pixel middle, the painter centres a 22-pixel
  line in it, and the glyphs hang over both bands - "the text is on the border" is exactly what a
  nine-slice looks like when the middle is smaller than its content. The padding yields before the
  line does, and when even the line does not fit the bands collapse: the content wins, because
  clipping text is worse than a frame without a rim.
- **States are the vocabulary.** A selected row is a pressed button, a hovered row a focused one; a
  list, a tab strip and a combo therefore cost a theme nothing new.

## 7. The opener owns its look

A combo box is a list box that shows one of its rows, plus the "no more than N rows" rule a
desktop drop-down follows, computed in `ComboBox::popupRect()`. The opener also owns the *look*:
a drop-down is a **field**, not a button. The header draws a frame (`ComboBox`) and a marker
(`ComboBoxArrow`) and insets the caption inside both; hover and press only light the frame.

The marker is the one place a widget and a theme have to agree on a number, so the rule is written
down: it fills the strip *inside* the frame (between the top and bottom bands, exactly the area the
caption sits in) and takes its width from the tile's aspect ratio - `sourceSize`, not a constant.
That is why the atlas draws the marker **full-bleed**, with no transparent margin: a tile that is
mostly margin is drawn at the size the widget asked for and *shows* a third of it, which reads as
"the arrow is too small" no matter what the widget does.

Which way it points is a *state*, not a widget flag: `WidgetStateFlag::Expanded`, set while the list
is on screen and cleared the moment it is not - so the theme picks `tri_down` or `tri_up` through the
same `(element, state)` lookup as every other skin, and a theme can flip the marker without the
widget knowing it exists. The bit is derived from the pop-up host rather than from the control's own
opinion: a scene that closes the host itself (a screen switch) leaves the header pointing down,
which is the truth.

Its list gives the row under the pointer a different colour and an underline, because the
pointer's row is the target of the next click and has to look like one.

## 8. Anchoring

An element is placed by the **distance it keeps from the edge it belongs to**, never by an offset
from the opposite edge or from its neighbour. The marker is `bands.z + air` from the field's right
edge and the caption is `bands.x + air` from the left one, both from the same `air`
(`ComboBoxStyle::captionPadding`), which is why one can be moved without the other following it.

That is the useful half of `AnchorStyles` and `DefaultLayout` in the reference toolkit: a control
anchored to an edge keeps *that* edge's distance when its container changes size, so the number
belongs to the edge rather than to the container. The marker is a `Right`-anchored child under
that model and the caption a `Left` one; both are centred across the strip they share.

What the reference model has that this does not is a place to put it: `Anchor` is a property of a
child control, and a widget here is one `render()` with no child list. The marker is therefore
placed by the rule rather than by a layout pass - a real engine, whose children ask to be
anchored, is worth writing when a widget has more than one child to place, which is what the list
view brings.

## 9. Focus

Focus is a property of the *form*, not of a control: two controls must never both believe they are
focused, and the order they are visited in belongs to the whole tree. So it is one object,
`FocusRouter`, with one job - hold the current widget, walk the chain, answer the keys that move or
use it. A widget only answers two questions about itself (`selectable()` for the class, the `tabStop`
flag for the instance) and one about the keys (`activate()`).

The chain is **rebuilt from the roots on demand**, depth-first, children after their parent and in
(tab index, yielded order) within one container:

- a widget is in the chain when its class is `selectable()`, it is enabled and visible - as is every
  container above it - and its `tabStop` flag is still set;
- the tie-break on the index is what makes "just add it" the common case: an explicit index wins and
  everything else keeps the order the scene added it in;
- nothing is registered or removed, so a page that is rebuilt cannot leave the router holding a
  dangling widget; `setRoots()` drops the current focus when its widget is no longer in the chain.

Tab is a **dialog key** and the router takes it before the focused widget sees anything, because a
widget that swallowed Tab would trap the keyboard. Everything else is offered to the widget first
and only then to `activate()` - which is why a text field can type a space while a button activates
on one. A pop-up takes its keys first, and gives Tab back: it closes itself and lets the chain move,
so a drop-down cannot become a keyboard trap either.

A focus change can also be **refused**. `setFocusGuard()` installs one veto, called with the
widget losing focus and the one about to gain it, and `setFocus()` returns false without moving
when it answers false. `FormValidator` owns that guard: with `PreventFocusChange` an invalid field
holds the keyboard, and `focusNext()` treats the refusal as a consumed Tab instead of stepping
past the field. `clearFocus()` and the prune in `setRoots()` are never guarded - a widget leaving
the tree must never be able to trap the focus.

The visual is the router's, not the widget's: `drawFocusRing()` draws a one-pixel dotted rectangle
inside the focused widget's box, because the ring has to survive a widget whose art it knows nothing
about. A widget opts out with `wantsFocusRing()` - a field with a caret does, since two markers for
one focus is one too many - and a theme can style the `Focused` state bit as it likes.

The ring is **off by default** and switched on per run (`setFocusRingEnabled`), because it is a
debugging aid rather than an art direction: it is drawn over whatever a widget painted, in a colour
the theme knows nothing about, and a skinned UI wrapped in dotted frames reads as an inspector, not as
a game. A headless capture turns it on, because a screenshot of the focus chain is exactly what it is
for; a normal run leaves it off. Two gates, not one - the run-wide switch and the widget's own
`wantsFocusRing()` - so neither a build nor a control has to argue with the other.

The dotted ring is not decoration. A solid one reads as part of the frame and disappears into a
skinned border; the dots say "the keyboard is here" against any background, which is why every
toolkit since Windows 3 has drawn it this way.


## 10. A menu is a stack of panels

A menu is not a list with a differently coloured highlight. A list owns a selection *set* and a
policy over it; a menu owns rows that may be separators, disabled entries or submenus, it commits a
row and disappears, and the row it is on is a keyboard cursor rather than a selection. Reusing the
list's engine would mean teaching it two more policies and then hiding them; a `Menu` with one
vector of `MenuItem`s is smaller than that, and its only state is `current`, `pressedRow` and the
submenu it opened.

The stack is what makes submenus possible. The bar opens its menu as the **base level**; a row with
a submenu pushes the child on top. Both are painted, both receive motion, and a press finds the
topmost level under the pointer - so a press on the parent while the child is open reaches the
parent, Escape closes the child first, and Left backs out of a child before it leaves the base.
The host reports the *point* of the press that dismissed a menu (`dismissedAt`), and that one
number is why a bar can switch menus: the press on "View" that closed "Game" was consumed by the
pop-up surface before the bar saw it, so the bar reopens the title the point names. Hovering along
the bar switches too; clicking the title that is already open closes it.

A release never dismisses - only a press does. Without that rule the click that opened a menu by
pressing its title would dismiss it again on the release, because the release lands outside the
just-opened rectangle. The host also remembers the level the press reached, so a drag that leaves a
list still ends with the list's release.

Rows keep the theme vocabulary: `MenuItem` is asked for `InMouseFocus` on the current row and
`Clicked` on the row whose submenu is open, exactly like a list row and a button; the body is the
`Menu` element, the strip the `MenuBar` one. No new state bit was needed, and an unthemed menu falls
back to `MenuStyle`/`MenuBarStyle`.

A caption is also a **mnemonic**: `&File` paints as "File" with an underline under the `F`, and
`&&` is a literal `&`. The parser lives next to the row renderer, so a menu item and a bar title use
one rule. `Menu::activateMnemonic()` and `MenuBar::activateMnemonic()` are the programmatic route;
`MenuBar::keyPress` consumes Alt+letter and F10, and an open menu gets the first refusal for its own
rows before a sibling title is considered. The scene offers Alt/F10 to the first bar it finds, so a
mnemonic works while a text field has focus. With a menu down, a Left/Right that the menu itself
declined moves to the neighbouring title; an open submenu keeps the key first.

A bar whose titles do not fit does not spill them past its rectangle. It reserves
`MenuBarStyle::overflowWidth` at the right for a chevron and builds a normal `Menu` of the hidden
titles (`overflowMenu()`); choosing a row opens that title's menu. The chevron is hit-tested with the
same press path as a title, and widening the bar makes the hidden titles visible again without a
mode change.

A menu row can also carry a **leading mark**: `MenuItem::makeCheck()`/`makeRadio()` set a checkable
row, `setItemChecked()` flips it, and `MenuItem::icon` (a `ListRowIcon`, the same type the tree and
the list use) draws an image in that column. The column exists only when some row needs it, so an
ordinary command menu keeps its insets; a visible icon wins over a check/radio glyph. The mark is
painted through the same `TextPainter` as the caption (`MenuStyle::checkMark`/`radioMark`), which
keeps the row's disabled and hover colours consistent.

**Merging** is a row operation, not a second bar. `Menu::merge(source)` walks the source rows and
applies each one's `MenuMerge`: `Add` appends, `Replace` overwrites the row with the same
`mergeKey` (or appends when there is no match), `Remove` deletes the match, and `MergeItems` recurses
into two matching submenus. An empty key means the raw caption, and the current row is re-clamped
because a merge can remove the row it was on. Which bars or context menus merge into which is
application policy; the menu provides the operation and leaves ownership to the caller.

A **merge coordinator** closes the policy gap without owning menus: it snapshots the base rows,
registers source menus in merge order, and restores the snapshot before every rebuild. That is what
stops an `Add` source from stacking on the previous result. `captureBase()` adopts a deliberate base
edit; the coordinator never deletes a source, because a merged submenu may still be drawn elsewhere.

**Command routing is by stable string, not row index.** `MenuItem::command` is the identity a merge
preserves; `MenuCommandRouter::bind()` installs the handler, `attach()` subscribes to a menu's
`triggered` signal and `dispatch()` looks the row's command up. That is why an `Add` source keeps
working after its row index changes, and why the router owns no menus: it only holds lifetime-safe
connections.

## 11. A splitter divides; a tooltip is a clock

A **splitter** is the first container whose children are placed by it rather than by the caller.
It owns one pixel position with two constraints (`minSize`, `minExtra`), gives the divider a band of
its own, and positions two arbitrary widgets on either side. A press on the divider starts a drag
with the grab offset preserved; a press anywhere else is forwarded to the pane under it. The arrows
move the divider when the splitter has focus, Home/End go to the limits, and `setSplitRatio()` is the
proportional request while the stored value stays in pixels - a resize clamps a pane the user chose
rather than silently re-proportioning it. The divider is a `Panel` in the existing theme vocabulary
(hover `InMouseFocus`, drag `Clicked`, keyboard `Focused`), so no splitter-specific element exists.

**Docking** is the same trade for N children: `DockPanel` owns an ordered list and gives each child
an edge (`DockStyle::Top/Bottom/Left/Right/Fill/NoDock`) and a thickness. Edges consume the remaining
rectangle in insertion order; `Fill` is the page and is laid out after every strip, whatever its
insertion order; `NoDock` is left alone. A zero thickness uses the child's current axis size, hidden
children are skipped, padding insets the whole rectangle, and a strip larger than the panel clamps
instead of inverting. The panel forwards a press to the topmost child under it and the release to
the same child even outside, which is the splitter's press path with a different layout. `Widget` now carries
`parent()`, `dock()`, `dockSize()` and `anchors()`; `LayoutPanel` reads those properties instead of a
per-child table, so a widget can state how it wants to be placed. The universal `layoutTree()` pass
now asks every `Widget` for its own layout, so a custom container participates without a per-type
table in the scene.

**Anchoring** is the same container trade for free rectangles: `AnchorPanel` has an ordered child
list too, but each child names edges instead of consuming them. It captures the child's four margins
when the child is added, then preserves them on every resize: one `Left` keeps the left margin and
the width, `Left | Right` keeps both margins and stretches, and no anchor leaves the axis alone.
`setChildAnchors()` recaptures from where the child actually is, so "move it, then anchor it" is the
authoring order. A per-widget `Anchor` property is still the parent-pointer engine; the container is
the behaviour without the tree rewrite.

**`LayoutPanel` is that general form.** It owns the ordered list, but the rule comes from the child:
`Widget::dock()` / `dockSize()` first, then `Widget::anchors()`, then manual. Edge children consume
the remaining rectangle, `Fill` goes last, and anchor/manual children use the full panel rectangle;
a dock wins over an anchor because one widget cannot both consume an edge and keep a margin from it.
Anchor margins are captured when the child is added and recaptured only when its mask changes, so a
resize preserves them. The panel also sets `Widget::parent()` on add and clears it on remove - the
parent/ordered-child piece the deferred layout work was waiting for.

**`layoutTree(root)` is the universal pass.** It asks each `Widget` to lay out its own children and
then recurses, so a scene never enumerates container types. `Widget::layout()` is the generic
implementation over the per-widget properties, which is what lets a custom container participate
without deriving from `LayoutPanel`; `DockPanel`, `AnchorPanel`, `LayoutPanel`, `Splitter`,
`ScrollArea` and `Tabber` override the hook. Placement is guarded, so running the pass every frame is
a rectangle comparison rather than a stream of change signals.

**The root is a widget too.** `RootNode` derives from `Widget`: it has the window rectangle the scene
sets, so `layoutTree(root)` applies a root child's dock/anchor properties exactly as a panel does.
`addChild()` sets `parent()` and `parentNode()`; removal clears both. Equal-z siblings paint in
`children()` order, so `bringToFront()`, `sendToBack()`, `raiseChild()`, `lowerChild()` and
`moveChild()` are the explicit z-order; no sibling z-index has to be rewritten for a reorder. The root
draws nothing and consumes no input.

**Batching is a count, not a flag.** `suspendLayout()` increments and `resumeLayout()` decrements; only
the last resume re-runs the container's hook, so a composite that suspends per child does not re-flow
between children. The flag is on `Widget`, so every override inherits the same rule.

A **tooltip** is the opposite kind of widget: it has no content and takes no input. The hint text
lives on the widget (`Widget::toolTip()`); the scene owns one `ToolTip` at z-index 2000, above the
pop-up host, and feeds it the hovered widget and the frame delta. The clock has three states -
waiting `initialDelay`, shown for `autoPopDelay`, idle - plus two policies that keep hints from
being noise: after an auto-pop the same widget stays suppressed until the pointer leaves it, and a
quick return to the last *shown* widget waits only `reshowDelay`. Placement is above the widget,
flipped below at the top edge and clamped to the window. Click-through is the contract that keeps it
out of the input model: `onClick()` hides and returns **false**, and the scene hides it on every
press, key and wheel, so the press still reaches the control underneath. The body is capped by
`ToolTipStyle::maximumWidth`: the caption wraps at spaces, and a word wider than the body is broken
on code points, so a hint cannot spill out of its frame. A title line (`Widget::toolTipTitle()`) is
drawn bold above the caption, and a title-only hint is valid. `Widget::setToolTipIcon()` adds an
info/warning/error square, and `ToolTipStyle::balloon` adds a triangular tail that points at the
target and flips with the body. A themed body also themes the tail: it is rasterised as one-pixel
textured rows sampled from the body skin, because the renderer has no textured-triangle primitive and
a flat triangle beside a nine-sliced body never matches.
`Widget::setShowToolTipAlways(true)` maps the reference's `ShowAlways`
to the policy this scene can express: the shown hint ignores `autoPopDelay` until the pointer leaves,
because a single active scene has no inactive-window state to bypass. A widget can override the three
delays with `setToolTipDelays()`; negative values fall back to the shared style, and the shown hint
copies its resolved auto-pop delay so a later change cannot move the deadline under it.

## 12. Text selection is a range, not two carets

The field's selection is **an anchor and a caret**, not a second independent pair of numbers.
A plain move carries the anchor with the caret; a Shift+move or a drag leaves it behind, and
`selectionStart()`/`selectionLength()` are derived from the pair. That one decision is why a
range can *shrink* when the caret moves back over it, why a caret is the degenerate case rather
than a special case, and why no mode has to remember to clear a length when it moves.

The painter half is the seam that made it possible without giving the widget a font. A
`TextBlock` now carries a `TextRange` (half-open UTF-8 byte offsets) and the colour of the plate,
exactly as it already carried a caret offset and its blink phase. The host draws the plate because
it is the only side that knows where a byte lands in pixels; a label leaves the range empty and
needs no special case. The same `TextMeasurer` that lets a view ellipsize a cell maps a pointer
press to the nearest code-point boundary, so "click here, put the caret there" and "fit this text
into that column" are one host service rather than two guesses.

Three rules keep the gestures from disagreeing:

| Rule | What it prevents |
|---|---|
| Every edit goes through one *replace the range* path | a selection that survives the keystroke that should have consumed it |
| A plain arrow collapses before it moves (Left to the start, Right to the end) | two ways to be "inside" a selection at once |
| `selectionChanged` reports selected bytes, not caret positions | a host rebuilding its Cut menu on every keystroke that moves an empty caret |

The clipboard is a host callback like the painter and the measurer: the field never opens a
platform clipboard, so a test (and the sandbox) supplies one string. Ctrl+A/C/X/V are the only
keys whose identity cannot come from the text event, which is why `KeyEvent` gained a printable
`character` for chords - a letter typed without a modifier still travels as text.

**Undo is a snapshot, not an inverse operation.** Each edit pushes the buffer and *both* ends of the
selection before it changes; `undo` restores the snapshot and `redo` swaps the current state back.
That is why an undone replacement restores the range as well as the bytes, and why every edit path -
typing, Backspace/Delete, a word delete, Cut and Paste - is undoable without a second bookkeeping
rule per path. The history is one step per edit (100 deep), a programmatic `setText` starts a new
baseline, and the redo branch is dropped by the next edit.

**Word editing** is the same anchor/caret model with a different step size: Ctrl+Left/Right use a
word boundary, Ctrl+Shift extends by words, Ctrl+Home/End are the buffer edges, Ctrl+Backspace and
Ctrl+Delete remove a word, and a double click selects the run under the pointer. The boundary comes
from the generated Unicode letter/number/connector/mark table in `LteWordBreak.hpp`: apostrophes stay
inside a run, Han ideographs step one code point at a time, and a kana/Hangul run stays together.
Scripts that need dictionary segmentation (Thai, Lao, Khmer, Japanese) still fall back to a run.

**Dictionary segmentation is a host seam, not shipped data.** `TextInput::setWordSegmenter()` installs
a `Lotte::Text::WordSegmenter` callback that answers "where does the run containing this byte start
or end". Ctrl+arrow and double click use it when present and the range table otherwise; the field
never owns a dictionary, for the same reason it never owns a font or a clipboard. `DictionarySegmenter`
is the concrete longest-match implementation over a host word list: forward/backward matching takes
the longest word, falls back to one code point when nothing matches, and exposes `callback()`. The
library ships no language dictionaries, and emoji clusters are explicitly out of scope.

**The pointer shape is a widget hint, not a windowing dependency.** `Widget::pointerCursor()` defaults
to `Arrow`; `TextInput` reports `Text` and a `Splitter` reports the resize direction that matches its
divider. The scene keeps the deepest hovered shape and the sandbox host draws the I-beam itself, so a
textured cursor and a text field do not have to share one asset.

**The right-click menu is the field's own `Menu` on the scene's pop-up host.** `TextInput` exposes
`setPopupHost()`; a secondary press (button 1 after the scene normalizes the backend's number) focuses
the field without moving the caret and opens Cut/Copy/Paste. The items enable from the selection,
read-only and clipboard state, and the menu commits through the same clipboard methods the chords use.
Without a host the request is refused; the field keeps no window of its own.

**Horizontal scrolling is a view offset, not a second buffer.** The field keeps one number in pixels,
shifts the block it hands the painter, and clips to the content rectangle; `ensureCaretVisible()` runs
before every paint so typing and caret movement can never leave the caret outside the view. The
logical block and `paintedBlock()` stay unshifted, which is why `indexAtPoint()` can add the same
offset back and a click lands on the character under the pointer rather than the one at the old
origin. `setHorizontalScroll()` is the host's hook for a scrollbar.

## 13. Render surfaces are content, not paint callbacks

The GUI can present a produced image without learning how it was produced. `Gfx::RenderSurface`
owner records a scene or pass into its own target; `Gui::TextureView` is an ordinary leaf that
samples the resulting image with a source window, fit mode, V flip and tint. `RenderSurfaceView`
is the Sandbox bridge that sizes the target to its widget rectangle and refreshes the binding.

The placement decides the composition model. A full-screen 3D world is a **root surface**: it
renders and presents before `GuiScene` paints, and it has no widget z-index. A character preview or
mini-map is a **nested surface**: it is a normal GUI leaf, so the outer z-order decides what covers
it. The world is not "the most-behind widget"; the root is a frame-composition stage.

The 2D z-index and the surface's 3D depth are independent. A `TextureView` is one flat image at one
z; two surfaces that need shared depth must render into one target. A surface is also prepassed
before the GUI batch: it must not call its render pass from `render()`, because a pass in the middle
of a GUI batch changes framebuffer/depth state and breaks the batch order. See
[`RENDER_SURFACES.md`](RENDER_SURFACES.md).

## 14. What is next, in order

1. **Model convenience sources**: a file-system, database-page or script-array source can adopt the
   existing `AbstractListModel`/`AbstractTableModel` instead of adding another row type.

Done since this note was first written: the focus chain (§9), the list view (§4.1), virtual rows
(§4.2), column measurement (§4.3), `AutoSize` for label/button/composites (§4.4), menus, mnemonics,
overflow, row glyphs, merges, the merge coordinator and command routing (§10), the splitter, docking,
anchoring, `LayoutPanel`, the parent pointer, `layoutTree`, suspension, root parentage/z-order/root
layout and the tooltip (title, icon, textured balloon, per-widget delays and `ShowAlways`) (§11), text
selection, undo, word editing (with the Unicode range table and `WordSegmenter`/`DictionarySegmenter`),
horizontal scrolling, the right-click menu and the pointer cursor (§12), variable list row heights, row
icons, `ItemModel`/`StringItemModel`, `MultiColumn`, lazy tree children, list-view groups/column
reorder/column blocks, tree checks/type-ahead/drag/persistent selection, `CheckedListBox`, simple
`ComboBox`, tab alignment/multiline/close, slider ticks, progress marquee and `BoundsSpecified` (§4),
per-cell list-view images and tooltip wrapping (§4.1/§11), the tree and the tab strip's keyboard
(§4.5), the item-model/index/role stack, model-backed `ListBox`/`ListView`/`ComboBox`, the
sort/filter proxy and two-way bindings (§4.6), the hierarchical `StringTreeModel`/`TreeModelAdapter`
with identity preserved across a reset, the shared `SelectionModel`/`SelectionScope`, animated label
frame tables and branching `LabelAnimationGraph` states, indeterminate progress bars, and the shared
nine-slicer used by every framed control (`Dial`, `RadioButton`, progress fill and slider thumb
included), the `ItemSelectionModel`/`HierarchicalSelectionScope` pair that remembers full parent
chains across a tree reset, and the scene-level `WidgetAnimationGraph` that drives several labels
and callbacks from one predicate-driven state machine.

Deliberately not modelled: web views, date pickers and calendars, and the accessibility interop
layer. They are large, they are platform-shaped, and none of them is on the critical path to a
usable in-game GUI.

Done after the note first landed: the focus guard, the validation/error/completion slice
(§20, §21), the composition/data-object/drag-and-drop contracts (§22) and the modal/dispatch/
filter host (§23).

## 15. Scale is a mapping, not a pixel count

A layout is authored in canvas units and the viewport maps them to window pixels, so a
display-scale change does not move anything: the mapping is homogeneous in the resolution, and
doubling the framebuffer and the device factor together doubles `scale()` while leaving
`visibleSize()`, `canvasOrigin()` and `logicalScale()` alone. What the scale does govern is the
places where a pixel size is still named, and the user's accessibility text setting:

- `Lotte::Gui::DpiScale` (`Gui/Core/LteDpiScale.hpp`) is the pair: `device` - physical pixels per
  logical pixel, `1.0` at 96 dpi - and `text`, the accessibility multiplier (100%-225%). Its
  arithmetic matches Sepha's `Sph::WindowScale`; each header says why the two vocabularies exist
  instead of one type, which is the layering rule of [`../REUSE.md`](../REUSE.md) §3: neither
  module may include the other.
- Rounding is defined once: `dpiLogicalToPixels()` rounds halves up and never turns a positive
  length into zero pixels, so a one-unit border survives a 125% or 150% display;
  `dpiPixelsToLogical()` keeps the fraction, so the two directions round-trip.
- `GuiViewport::setDisplayScale()` stores the pair; `logicalResolution()` reports the window in
  96-dpi logical pixels and `logicalScale()` reports logical pixels per canvas unit.
- Text scale is applied where text sizes resolve, through `dpiScaledTextSize()` and
  `dpiScaledAttributes()`, and multiplies font sizes only - the layout around a label keeps its
  size. The Sandbox's label pass multiplies the viewport scale by `displayScale().text` for that
  reason and re-applies it on a `WindowEventKind::ScaleChanged` event.

A host maps one type to the other by copying two floats
(`DpiScale{ window->scale().device, window->scale().text }`), which is the only decision the split
asks of it.

## 16. Appearance is a surface assumption, not a repaint

A theme document is an explicit look, and a production application also has to honour a colour
mode (`Classic`, the system's preference, or `Dark`) and a high-contrast request. The rule this
tree follows is that appearance selects *the surface the theme is assumed to sit on* and repairs
only what fails on it:

- `LteThemeColorScheme.hpp` owns `ThemeColorMode`, `SystemThemePreference` and `ThemeAppearance`;
  `resolveThemeAppearance()` turns `System` into `Dark` or `Classic` and ORs the high-contrast
  flag with the system's. The host supplies the system preference - an OS query is not wired up.
- `themeColourTokens()` returns the built-in token set for the resolved appearance (light, dark,
  or black/white high contrast); every set passes its own contrast floor. `themeMetricTokens()`
  are logical-pixel tokens (border width, focus ring geometry, minimum control size) and
  `scaledMetricTokens()` runs them through the DPI rounding rule of §15.
- `applyThemeAppearance()` (data form) and `AppearanceTheme` (runtime wrapper around a finished
  theme, so CSS-resolved styles are what gets repaired) measure every role and element caption
  style against the token surface it sits on (`surface` for labels, placeholders, tooltips and
  captions; `background` for body, headings and window titles) and replace a colour only when it
  fails `requiredTextContrast()`. `Classic` asserts no surface and leaves the theme as authored; a
  light-authored theme gets its dark text lifted under `Dark`, while a theme authored for dark
  stone is untouched. High contrast raises the floor to WCAG AAA (7:1 normal, 4.5:1 large) and
  raises each element's border to the high-contrast token. The procedural atlas pixels are **not**
  re-paletted yet - recorded as a TODO.
- `LteThemeContrast.hpp` is the measurement and the solver: `contrastRatio()` on display-encoded
  sRGB, `ensureContrast()` moving a failing foreground the shorter way (hue and alpha kept, pure
  white/black when the background leaves no room), `disabledForeground()` (blend 45% toward the
  surface, then repair to a 3:1 project floor - WCAG exempts disabled text, this GUI does not)
  and `disabledTint()` (the 0.55/0.75 skin dim as a named rule).

A disabled caption is a state no theme can style: a disabled button's `WidgetState` is exactly
zero, which is also what "give me the base style" means. So the policy belongs in the widget -
`AbstractButton::captionColour()` starts from the theme's caption colour and runs
`disabledForeground()` against its disabled face, instead of falling back to a fixed grey.

## 17. Layout containers: flow, table, transactions and the measure cache

Dock/anchor (`LayoutPanel`) answers "what takes an edge"; a toolbar and a settings matrix need two
more containers, and a form that changes many properties at once needs a way to hold the layout
pass while it does.

- **`LteFlowLayout`** (`FlowLayout`) packs visible children left to right at their preferred size
  (a zero axis falls back to the current size), wraps when the next child would pass the inner
  right edge, sizes each row by its tallest child and offsets the row by `FlowAlignment` without
  stretching children. `preferredSize()` is the single-row strip.
- **`LteTableLayout`** (`TableLayout`) places cells at explicit `(column, row)` coordinates with
  column and row spans. A `TableTrack` is `Auto` (largest preferred size of its cells),
  `Absolute`, `Percent` of the inner extent, or `grow` (shares positive leftover by `weight`). A
  spanning cell whose preference exceeds the tracks it covers distributes the shortfall over the
  `Auto` tracks in its span, settling by increasing span. A cell places its child at the preferred
  size clamped to the cell unless it is marked `fill`.
- **`LteLayoutTransaction`** suspends every widget in a subtree through `Widget::suspendLayout()`,
  makes `layoutTree()` a no-op for that root and its descendants while alive, and on the outermost
  exit resumes with `layoutNow = false` and runs one `layoutTree()`. Nested transactions join the
  outer one; the ancestry test walks both `Widget::parent()` and `Renderable::parentNode()`.
- **`LteTextMeasureCache`** owns the `TextMeasurer` alias (moved out of `LteLabel.hpp` and next to
  the cache) and remembers measurements keyed by text, family, size, effective weight and italic
  - colour and decorations do not invalidate a measurement. Eviction is FIFO and bounded; capacity
  zero disables it. The Sandbox scene wraps its host measurer in it.

## 18. The grid is a rectangle of cells, not a list of rows

`ListView` is a `ListBox` whose rows happen to have columns: its selection is a row, its editing
does not exist and its rows are its own. A grid differs in exactly the places that matter to a
form or an editor - the selection is addressed by `(row, column)`, a cell can be edited, and rows
or columns can be pinned while the rest scrolls - so `Grid` (`LteGrid.hpp`) is its own control on
the same `AbstractItemModel` stack rather than a fourth row engine.

The 1.0 subset is deliberately bounded (the study's §6.1(4) scope decision):

- **Virtual by construction.** One model; `rowCount`/`columnCount`/`index`/`data`/`flags`/
  `headerData` are asked only for the cells and captions in view. There is no vector-backed row
  setter; `StringTableModel` is that model.
- **Cell addressing.** `GridCell {row, column}`, `GridRange` (normalised inclusive rectangle),
  `cellRect`, `headerRect`, `cellAt`, `cellIndex`, `cellText`. These are the hooks the
  accessibility model maps: `Grid::appendAccessibleChildren()` turns the visible cells into
  `GridCell` nodes (see §19).
- **Selection.** `SelectionMode` from `ListBox`: `NoSelection`, `One` (the current cell) and
  `MultiExtended` (a rectangle from the anchor to the current cell; Shift+click, Shift+arrows,
  drag). `MultiSimple` behaves as `One` in 1.0. With a proxy model the current and anchor cells
  remember their source indexes, so a sort or filter reset keeps them on the same item while it
  is visible.
- **Keyboard and pointer.** Arrows, Home/End (Control goes to the grid corner), PageUp/PageDown
  by the visible rows, Shift extends, Enter edits/commits, Escape cancels, Control+C/V use the
  host clipboard; a press selects, a double click edits, the wheel scrolls three non-frozen rows.
- **Editing and validation.** An owned `TextInput` overlays the cell; `beginEdit()` requires
  `ItemFlag::Editable`, starts from `ItemRole::Edit` and selects the whole value. `commitEdit()`
  runs the optional validator, then `setData(..., Edit)`; either refusal keeps editing, stores
  `lastEditError()` and emits `editRejected`. A model reset cancels an edit. `insertText()` is
  the host's text route; a scene that only knows `TextInput` forwards typed text to it.
- **Clipboard.** `copySelection(includeHeaders)` builds TSV (optional header line) and calls the
  host writer; `pasteText`/`pasteFromClipboard` write from the selection's top-left corner and
  skip non-editable or out-of-range cells. Tabs/newlines inside a cell are not escaped in 1.0.
- **Sorting.** `sortByColumn()` toggles and configures an installed `SortFilterProxyModel`; a
  header press calls it. Without a proxy the state is recorded and announced, not applied.
- **Geometry.** Header band, uniform `rowHeight`, per-column widths, `autoSizeColumn()` over the
  header and visible rows through the host `TextMeasurer`, frozen rows/columns with separators,
  and `topRow`/`leftColumn` scrolling only the unfrozen bands. Cells are clamped to the widget so
  a partially visible edge cell cannot paint outside it.

Deferred and recorded: variable row heights, column reordering, cell types beyond text,
Ctrl-toggle disjoint selection, row/column selection modes, styled header sort arrows, themed
skins (`ThemeElement::TableView`/`TableHeader` already exist), and the OS accessibility adapter
(the in-process cell nodes exist, see §19).

## 19. Accessibility is a value tree over the widget tree

An assistive technology needs the same facts a sighted user reads off the screen: role, name,
value, states, the actions a control accepts, its rectangle and how nodes nest.
`Gui/Access/LteAccessible.hpp` is that model as values - `AccessibleInfo` (what a widget says
about itself), `AccessibleNode` (one snapshot node), `AccessibleNodeRef` (owner widget plus
row/column for an item) - and `AccessibilitySession` is the live boundary an OS adapter
(AT-SPI, UIA, NSAccessibility) talks to.

- **Roles, states, actions.** `AccessibleRole` (`button`, `check-box`, `list-item`, `grid-cell`,
  `tree-item`, ...), the `AccessibleStateFlag` mask (`enabled`, `focused`, `checked`, `selected`,
  `expanded`, `editable`, `modal`, ...) and `AccessibleAction` (`activate`, `set-focus`,
  `toggle`, `expand`, `collapse`, `increment`, `decrement`, `select`) each own a name table and
  a parser, like every other enum in this stack.
- **The recording tree.** `buildAccessibleTree(root)` walks the renderable tree into
  `AccessibleNode` values: a widget contributes `accessibleInfo()` and its bounds, then item
  nodes from `appendAccessibleChildren()`, then its widget children. Hidden subtrees are left
  out. `findAccessibleNode()` and `flattenAccessibleTree()` are the query helpers the tests use.
- **Item nodes without widgets.** A list row, tree row or grid cell is a model entry, not a
  widget, so it is addressed by `AccessibleNodeRef {owner, row, column}`. `ListBox` emits one
  node per row (`ListItem`, `TreeItem` in `TreeView`, with `Expanded`/`Collapsed` for branches),
  and `Grid` one `GridCell` per *visible* cell - `cellRect()` answers only for cells in view, so
  a virtual table stays bounded.
- **Focus is not copied.** `AccessibilitySession` subscribes to `FocusRouter::focusChanged`,
  and the snapshot's `Focused` bit comes from `Widget::hasFocus()` at build time. `SetFocus`
  requests go back through the router. `notifySelectionChanged()`, `notifyValueChanged()`,
  `notifyNameChanged()`, `notifyStateChanged()` and `announce()` are the outbound live-region
  notifications, all on the session's one `event` signal.
- **Dialog focus scope.** `Dialog::setFocusRouter()` makes `open()` remember
  `router->focused()` and move focus to the first button; `close()` restores that widget,
  whether the dialog was closed directly or by a button click. The snapshot carries `Modal`
  while the dialog is open.
- **Per-control models.** `AbstractButton` (Toggle when checkable, else Activate; Checkable /
  Checked), `RadioButton`, `Label`, `TextInput` (value, Editable/ReadOnly), `ComboBox` (value,
  Expanded/Collapsed, Expand/Collapse), `ListBox`/`ListView`/`TreeView`, `Grid`,
  `AbstractSlider` (Increment/Decrement by `step()`), `ProgressBar`, `ToolTip`, `GroupBox` and
  `Dialog`.
- **Deferred.** The OS adapters (AT-SPI on Linux first, then UIA/NSAccessibility) consume
  `snapshot()`/`event` and call `performAction()`/`setFocus()`; this slice fixes and tests the
  contract in-process. Menu, tabber, splitter and scrollbar roles are follow-ups. The
  `[gui][access]` tests pin the recording tree, keyboard traversal, notifications, item nodes
  and the dialog scope.

## 20. Validation is a form policy; the error is widget state

`Gui/Core/LteValidation.hpp` holds the two pure values: a `ValidationResult` (valid, or invalid
with a message) and a `ValidationRule` (text in, result out; `requiredTextRule`,
`lengthRangeRule` in UTF-8 bytes, `numericRangeRule` and `allOfRules`), plus the four-state
`ValidationMode` with its name table. Nothing there knows a widget.

`Gui/Controls/LteFormValidator` adds the policy. It registers a rule per field (a `TextInput`'s
text, a `ComboBox`'s current item, or any widget through `FieldRule`), keeps the fields in
registration order, and - when handed a `FocusRouter` - owns its focus guard: on focus leaving a
registered field, `Disabled` does nothing, `AllowFocusChange` validates and lets the move happen,
`PreventFocusChange` validates and refuses the move, and `Inherit` asks the enclosing validator
(through `setParent`) with `AllowFocusChange` at the root. `validateAll()` walks own fields then
nested validators and `firstInvalid()` reports the first that failed. A field that holds an error
re-validates when its value changes, so a fix clears the message without another focus change.

The message itself lives on the widget: `Widget::setErrorText()` / `hasError()` is the one copy
that the decoration, the tooltip and the accessibility tree all read. `Widget::accessibleInfo()`
reports `AccessibleStateFlag::Invalid` with the message in `errorText`; `Grid` reports its
refused commit the same way; `ToolTip` shows the error message in preference to the widget's help
hint while the widget is invalid.

`Gui/Controls/LteErrorProvider` is the bookkeeper and the painter. `setError`/`clearError` write
the widget state and emit `errorChanged`; `render(GuiRenderer&)` is a host-invoked pass like the
focus ring - a badge (left or right, size and padding in `ErrorProviderStyle`, with an exclamation
mark drawn from quads) plus a bottom underline for every visible invalid widget.
`applyColourTokens()` takes `ThemeColourTokens::error`, which the appearance layer carries for
light, dark and high contrast at the same 4.5:1 floor as the other text tokens.

## 21. Completion is a source plus a mode

`Gui/Controls/LteAutoComplete.hpp` keeps completion out of `TextInput`: an `AutoComplete` object
attaches to one field, installs itself as the field's key hook (`TextInput::setKeyHook`), and
watches `textChanged`. `AutoCompleteMode` is `none`, `suggest`, `append` or `suggest-append`;
`AutoCompleteSource` is `none`, `custom-source` (a string list, a model column, or a
`CompletionProvider` callback, in that priority) or `list-items` (the combo box's own items). A
candidate matches when it starts with the typed prefix, ASCII case-insensitively by default,
source order preserved and duplicates dropped; an empty prefix offers nothing.

**Suggest** puts a `ListBox` on `PopupHost` under the field (above when it does not fit, clamped
otherwise, the same rule a combo uses) with the matches of the text before the caret. Up/Down
move the list selection without touching the buffer, Enter/Tab/click accept the selection and
Escape closes the list; a selection disables inline append while suggestions still follow the
prefix.

**Append** inserts the first longer candidate's remainder as real buffer text and selects it from
the end of the typed prefix to the caret - the field's own selection rules then make typing
replace it while Right/End keep it and Left collapses at its start. Escape removes it, Backspace
and Delete consume it without the completion putting it straight back, and Ctrl+Z/Y let the undo
history take the suffix back. `prefix()` is the typed part and `appendedSuffixLength()` the
selected suffix. `TextInput::text()` includes the suffix while it is showing, exactly as a desktop
field's does.

**ComboBox** has no editable text, so its completion is type-ahead: `setAutoCompleteMode()` with
any non-`None` mode makes printable ASCII keys accumulate a prefix that selects the first item
starting with it; a repeated single character cycles through those items, a non-matching second
character restarts from the single character, and focus loss or `clearTypeAhead()` resets the
prefix. OS candidate sources (file system, history, recently used) and an editable combo are
deferred; a host adapter supplies them through the provider callback.

## 22. A composition is an overlay; a transfer is a data object

**Composition.** An IME pre-edit is not buffer text until it commits. `TextInput::setCompositionText()`
records the anchor once (the selection's range, or the caret when nothing is selected) and then only
replaces the pre-edit string and its byte cursor; the buffer, selection and caret do not move, and
`textChanged` does not fire. `commitComposition(text)` clears the pre-edit and replaces that anchored
range through the same filter, `maxLength` and history path as typing - one undo step, caret after
the insertion, selection collapsed; an empty commit or `cancelComposition()` leaves the field
untouched. `insertText`, `setText` and `clear` cancel a pre-edit first. The painted `TextBlock`
carries `composition`, `compositionOffset` and `compositionCursor` (and hides the selection plate
and block caret while composing), so a host painter draws the underline and its own cursor - the
field never draws a glyph itself. Sepha's `TextEditingEvent` stream is the same lifecycle: non-empty
pre-edit updates, an empty pre-edit ends without a commit, a following `TextEvent` commits. The
candidate-window anchor (`Window::setTextInputCursor`) and the keyboard language event
(`WindowEventKind::InputLanguageChanged`) are the rest of the window-layer contract.

**Data object.** A transfer carries a `DataObject`: an ordered list of `(format, bytes)` entries with
MIME-style format names (`DataFormats::Text`, `Mml`, `ImagePng`, `FileList`). `bestFormat(accepted)`
is the negotiation - the receiver lists what it reads, best first, and gets the first offered
match (an empty list takes the first offered format; no overlap is `std::nullopt`). `TextInput`'s
clipboard is a `Clipboard { read, write }` pair of data-object callbacks; Copy writes one `Text`
entry, Paste asks for `DataFormats::Text` and ignores the other formats. The old text-only callback
pair is still accepted and simply wraps the text in a `Text` object.

**Drag and drop.** `DragDropManager` holds the session. The host resolves the pointer to a widget
and calls `dragMove(widget, localPoint)` / `drop(widget, localPoint)`; the manager calls the
widget's `dragEnter`/`dragOver`/`dragLeave`/`drop` hooks. The hover effect is always
`chooseDropEffect(allowed, targetAllowed, proposed)`: the intersection of what the source allows
and the target accepts, then the proposed (modifier) effect if it survives, otherwise Copy > Move >
Link. A target change leaves the old widget exactly once; a drop clamps what the target reports it
performed to that hover effect, and a zero result is a cancellation (`dragLeave` plus `cancelled`).
Sepha's `DragEvent` carries only the position and the allowed/proposed effect masks; the host
adapter turns the platform's drag data into a `DataObject`.

## 23. Modality is a stack, and work reaches the UI thread through a queue

**The dispatcher.** A widget tree belongs to one thread. `UiDispatcher` is the queue that lets work
started elsewhere reach it: `post()` is safe from any thread, `drain()` runs everything queued on
the UI thread (including tasks posted while draining) and reports a throwing task to the error
handler without stopping, and `invoke()` runs inline on the owner thread or posts and waits from
another, rethrowing what the task threw. With no owner thread set, every calling thread counts as
the UI thread - the honest default for a single-threaded host and for tests.

**Filters.** `MessageFilterChain` holds `MessageFilter` callbacks that see a `HostMessage` (a kind
plus the key/text/pointer/wheel/drag payload as a value) before the form does. Filters run in
registration order over a snapshot; the first one returning true consumes the message. `add()`
returns an id so a filter can be removed when its owner goes away.

**The modal stack.** `FormHost` remembers the modals shown over the current page. `modalOwns()`
answers whether a widget is the top modal or inside it - through `Widget::parent()` or through the
composite's yielded subtree (a dialog's buttons are owned by value, not parented). `routeKey()`
offers the key to the filter chain first and, with a modal open, routes it only when the focused
widget is owned by the top modal; otherwise the key goes nowhere. The dialog's own focus scope
(§19) still moves focus into it on `open()` and restores it on `close()`.

**The nested loop.** `runModal(dialog, pump)` pushes the dialog, opens it and loops while it is
open: each iteration calls the host's pump (which drains the window and forwards input; returning
false aborts) and drains the dispatcher, so a task posted from another thread can close the
dialog. Nested `runModal` calls - an inner dialog opened from the outer pump - stack and unwind one
level at a time. The loop always restores the modal stack on exit and returns `Dialog::lastResult()`.
Sepha carries the window-side flags the platform adapters will consume: `Window::setOwner`/`owner`
and `setModal`/`isModal` (best-effort; the null window records them).

## References

- `Lib/Lotte/Gui/Core`: `LteGuiRenderable.hpp`, `LteWidget.hpp`, `LteSkinDraw.hpp`,
  `LteFocusRouter.hpp`, `LteControlPaint.hpp`, `LteKeyEvent.hpp`, `LteDockPanel.hpp`,
  `LteAnchorPanel.hpp`, `LteLayoutPanel.hpp`, `LteLayout.hpp`, `LteLayoutPass.hpp`,
  `LteFlowLayout.hpp`, `LteTableLayout.hpp`, `LteLayoutTransaction.hpp`, `LteTextMeasureCache.hpp`,
  `LteDpiScale.hpp`, `LteGuiViewport.hpp`, `LteThemeContrast.hpp`, `LteThemeColorScheme.hpp`,
  `Lib/Lotte/Gui/Access/LteAccessible.hpp`, `Lib/Lotte/Gui/Core/LteValidation.hpp`,
  `Lib/Lotte/Gui/Controls/LteFormValidator.hpp`, `Lib/Lotte/Gui/Controls/LteErrorProvider.hpp`,
  `Lib/Lotte/Gui/Controls/LteAutoComplete.hpp`, `Lib/Lotte/Gui/Core/LteDataObject.hpp`,
  `Lib/Lotte/Gui/Core/LteDragDrop.hpp`, `Lib/Lotte/Gui/Core/LteUiDispatcher.hpp`,
  `Lib/Lotte/Gui/Core/LteMessageFilter.hpp`, `Lib/Lotte/Gui/Core/LteFormHost.hpp`,
  `Lib/Lotte/Gui/Controls/LteGrid.hpp` - the declarations this note describes.
- `Lib/Lotte/Gui/Controls`: `LtePopupHost.hpp`, `LteMenu.hpp`, `LteListBox.hpp`, `LteComboBox.hpp`,
  `LteSplitter.hpp`, `LteToolTip.hpp`, `LteTreeView.hpp`, `LteTreeModelAdapter.hpp`,
  `LteListView.hpp`, `LteCheckedListBox.hpp`, `LteCheckState.hpp`, `LteRangeValue.hpp`, `LteAbstractSlider.hpp`, `LteSlider.hpp`,
  `LteDial.hpp`, `LteProgressBar.hpp`, `LteTabber.hpp`, `LteMenuMergeCoordinator.hpp`, `LteMenuCommandRouter.hpp`,
  `LteLabelAnimation.hpp`, `LteWidgetAnimation.hpp`.
- `Lib/Lotte/Gui/Models`: `LteItemModel.hpp`, `LteProxyModel.hpp`, `LteSelectionModel.hpp`,
  `LteSelectionScope.hpp`, `LteHierarchicalSelection.hpp`, `LteBinding.hpp`.
- `Lib/Lotte/Gui/Core/LteTheme.hpp` - the element/state vocabulary and the text roles.
- `Lib/Lotte/GFX/LteRenderSurface.hpp` and `Lib/Lotte/Gui/Controls/LteTextureView.hpp` - the producer/presenter seam.
- [`../PROCEDURAL.md`](../PROCEDURAL.md) - the atlas the skins come from.
- [`RENDER_SURFACES.md`](RENDER_SURFACES.md) - root vs nested composition, the prepass rule and the cache boundary.
- [`../REUSE.md`](../REUSE.md) - the rule that produced `ListBox` instead of a fifth copy of a row
  list, and `PopupHost` instead of a second window concept.
- [`../graphics/RENDERING_ROADMAP.md`](../graphics/RENDERING_ROADMAP.md) - where the renderer this
  GUI sits on is going.
