# In-game GUI roadmap {#doc_gui_roadmap}

*Turning a desktop-style widget kit into a general-purpose in-game UI system*

Status: roadmap — Gap analysis, verified screenshot defects, and dependency-ordered work from
the current desktop-control baseline to authentic in-game UIs.

## 1. Scope and design stance

Lotte already covers a large slice of a traditional desktop widget library: controls
(`Button`, `CheckBox`, `ComboBox`, `ListBox`, `ListView`, `TreeView`, `Grid`, `Splitter`,
`Tabber`, `MenuBar`, `WindowFrame`, `PropertyGrid`, `TextInput`, `TextArea`, `Dial`,
`Slider`, `ScrollBar`, `SpinBox`, `ToolTip`), model/view separation, validation,
accessibility, drag-and-drop, `.lgui` declarative layouts, and QuickJS/WasmJIT delegation.
See [`CONTROL_MODEL.md`](CONTROL_MODEL.md) and [`DELEGATION.md`](DELEGATION.md) for the
shipped contract.

This roadmap targets **shipped in-game UIs** — front-end menus, persistent HUDs, RPG
character and inventory sheets, tactical briefing/map overlays, and diegetic sci-fi
interfaces — not debug or editor overlays. Immediate-mode debug tooling is explicitly ignored
as a reference model; Dear ImGui is not the bar and Lotte will not imitate its API or look.

A natural question is whether Lotte's current "desktop widget over stone" appearance is
merely an **art/theming** problem that artists or richer procedural recipes can solve.
Inspection of both the code and four live `Sandbox` captures proves the answer is **no**:

- **Art and procedural recipes** explain flat stone buttons, sparse framing ornaments, and
  single-style chrome.
- **Concrete bugs and missing engine primitives** explain overflowing tooltips, corrupted
  dial needles, cramped unscaled row pitch, letterboxed HUD bars, illegible unshadowed text
  over noisy backgrounds, coarse overlay text suppression, and the absence of blend modes,
  transforms, masks, tweening, audio cues, and game-specific controls.

## 2. Diagnostic audit of live Sandbox captures

Four live `Sandbox` screenshots (Settings, Graphics, Main Menu with tooltip, and Models and
composites) were audited directly against the source tree. Every defect below has a verified
code-level cause; no code is changed by this document.

| Defect observed | Screen(s) | Verified root cause |
|---|---|---|
| **Tooltip text overflows right border** (`"Open the settings screen."` extends past its framed box) | Main Menu | Three compounding faults: (a) `Sandbox/GameSystem.cpp` (`installLabelLayout` -> `setTextMeasurer`) measures with `guiScene->viewport()->scale()` and omits `displayScale().text`, while `Sandbox/GuiScene.cpp` (`applyLabelRect`, `beginTextFrame`) paints with `scale() * displayScale().text`; (b) `GuiScene::applyViewport()` never calls `measureCache->clear()` when viewport size or DPI changes, leaving stale cached widths in `TextMeasureCache`; (c) `ToolTipStyle` (`Lib/Lotte/Gui/Controls/LteToolTip.hpp`) keeps `maximumWidth`, `padding`, `iconSize`, and `minimumWidth` as raw unscaled pixels mixed directly with measured text in `ToolTip::show()`, and `ToolTip::render()` pushes no text scissor clip. |
| **Underlying button caption disappears under tooltip** | Main Menu | `GuiScene::renderText()` runs a two-pass pipeline (all quads, then all text). Its `underOverlay` check drops any page label whose glyph bounds intersect the popup/tooltip box so underlying text does not draw through the overlay. |
| **Speckled, dotted `Dial` needles and ticks** | Models and composites | `Lib/Lotte/Gui/Controls/LteDial.cpp` (`drawSprite()`, lines 194–207) hardcodes `sprite.uv[0..3]` to `(0,0)..(1,1)` instead of `skin.uv[0]`/`skin.uv[1]`. Both `tickSkin` (line 224) and `needleSkin` (line 244) sample the entire packed procedural texture atlas across a narrow rotated quad. |
| **Text jammed against left border and vertically biased** | All four | `ComboBoxStyle` (`captionPadding = 3`, `textPadding = {18, 3}`, `itemHeight = 26`), `ListBoxStyle` (`itemHeight = 26`, `contentPadding = {3, 4}`), and `TextInputStyle` (`padding = {6, 3}`) are raw pixel constants instead of viewport-scaled or font-metric-derived. `GuiScene::relayoutLabels()` also centres vertically on tight ink bounds (`bounds.height()` / `bounds.min`) rather than typographic ascent/descent, shifting text per glyph shape. |
| **Crowded `ListBox` rows and thin selection highlight** | Models and composites | `ListBoxStyle::itemHeight = 26` does not scale with `GuiViewport::scale()`. At higher framebuffer scales, glyphs crowd the 26 px row pitch, first/last rows press against the frame, and the `Beta` selection plate is visibly shorter than the text. |
| **Floating letterboxed `MenuBar`** | All four | `MenuBar` is placed on the centered virtual canvas while the FPS readout sits in the framebuffer corner, leaving empty stone flanks on widescreen displays. |
| **Low figure-ground contrast and placeholder chrome** | All four | `Lib/Lotte/Shaders/text.frag.hlsl` supports single-pass SDF alpha only (no drop shadow, outline, glow, or gradient). Slate subtitles over noisy stone and cream text over pale stone buttons lose contrast; `Splitter` panes float bare labels with no panel chrome; the stepper composite borrows empty checkboxes as `-`/`+` buttons; vertical slider readouts (`0.25` and `15`) crowd each other. |

The tooltip overflow and `LteDial.cpp` atlas UV bug are immediate correctness fixes in
Tier 0. The remaining findings motivate Tiers 1–5.

## 3. Reference game UI matrix (1994–2011)

The target bar spans four distinct game-UI lineages spanning nearly two decades, from
bitmap-rich cRPGs to tactical shooters and holographic sci-fi menus. Each row maps concrete
requirements to what exists today, what needs engine work, and what belongs to art or
procedural recipes.

| Reference lineage | Key UI patterns | Already in Lotte | Engine / architecture gap | Art / theme / procedural |
|---|---|---|---|---|
| **Baldur's Gate 1–2** (Infinity Engine, 1998–2000) | Character creation wizard (portrait picker, class/kit/ability rolls, lore scroll); character record and paperdoll equipment slots; slot-grid inventory with drag ghosts, stack badges, right-click inspect; docked portrait sidebar and action bar; rich scrolling combat log and dialogue choices; modal confirmation/rest popups; stone/metal audio feedback. | `RootNode`, `WindowFrame`, `Dialog`, `FormHost`, `DragDropManager`, `DataObject`, `Tabber`, `MmlParser` (`Lib/Lotte/Text/MML.md`), procedural `CrpgStone` recipe. | `ItemSlot` / `SlotGrid` / `Paperdoll` controls; cursor-following drag ghost layer; rich MML comparison `ToolTip`; `DialogueView` and auto-scrolling `LogView`; alpha-mask clipping and irregular hit-test masks; stylized SDF text; `ThemeSoundRole` audio sink; multi-layer chrome and style classes. | Carved stone/parchment/brass 9-slice frames, corner medallions, portrait illustrations, weapon/spell icon sheets, serif/blackletter display fonts, stone-clunk and parchment SFX. |
| **TES I–II: Arena / Daggerfall** (1994–1996) | Full-bleed bitmap/ornamental framed screens; spellmaker and enchantment multi-pane forms; classic paperdoll with layered gear overlays; parchment dialogue and journal sheets. | `Panel`, `ScrollArea`, `ListBox`, `Tabber`, `TextArea`, `.lgui` layouts, `TextureView`. | Alpha/shape hit-test masks for irregular frames; layered paperdoll sprite composition; `OptionCycler` / `ResourceBar`; multi-layer skins and style classes; non-stone theme recipes. | Hand-painted/procedural parchment, gilded borders, layered paperdoll armour sprites, heraldic icons, gothic/serif typefaces. |
| **TES III: Morrowind** (2002) | Free-floating, resizable, draggable, **pinnable** multi-window HUD desktop (map, stats, inventory, magic live over 3D play); live 3D character preview; drag-and-drop across windows and onto the 3D world; rich multi-line stat tooltips; parchment scrollbars. | `WindowFrame`, `RootNode` z-order, `DragDropManager`, `RenderSurface` + `TextureView` (`RENDER_SURFACES.md`), `ScrollBar`. | **Z-interleaved quad+text rendering** (eliminating `underOverlay`); click-to-raise desktop focus, edge snapping, pinned-in-HUD toggle, persisted window rects; `UiOverGame` input-capture mode; `ModelPreview` turntable wrapper; rich MML `ToolTip`; `ItemSlot` / `Paperdoll`. | Parchment textures, gold trim, thin scrollbars, item/spell icon art, Morrowind-style UI sound cues. |
| **TES IV: Oblivion** (2006) | Tabbed parchment journal, inventory, and map with styled icons; 8-slot radial hotkey wheel; scrolling compass strip with distance-scaled POI icons; custom-geometry minigames (lockpicking, persuasion). | `Tabber`, `ListView`, `TextureView`, `ClipSpaceConventions`, SDF text pipeline. | `RadialMenu` (wedge layout, angle/stick selection); `CompassStrip` with world-to-screen / bearing projection; SDF shape/arc fills and textured polygon primitive; dynamic gamepad/keyboard focus; tweened open/close fades. | Illuminated parchment art, calligraphic fonts, compass rose/bezel sprites, alchemy/map iconography. |
| **TES V: Skyrim** (2011) | Minimalist high-contrast translucent HUD with fading resource bars; centered directional compass; gamepad-first horizontal/vertical tween menus; 3D zoom/rotatable item inspection; starfield/constellation node-graph menu; dynamic button prompt glyphs (`[E]`, `(A)`). | `RenderSurface` + `TextureView`, `FocusRouter`, `DpiScale`, `MmlParser`. | Continuous property **tweening/springs**; per-widget `opacity` and 2D transforms; backdrop blur / translucent dark panel shader; viewport edge-anchoring and safe zones; **2D directional gamepad focus**; inline **prompt-glyph resolver**; `ResourceBar` with fade/trailing delta; `ModelPreview` inspect mode; optional pan/zoom node-graph canvas. | Clean geometric sans/condensed fonts, minimalist vector icons, starfield/nebula backdrop, frost/smoke shaders, crisp metallic chimes. |
| **NovaLogic Delta Force 1–2** (1998–1999) | Tactical military briefing and armory/loadout screens; zoomable top-down tactical map / commander overlay with grid coordinates, clickable waypoints, unit/IFF icons, and FoV cones; crisp monochrome/amber/green CRT HUD (compass tape, radar pips, weapon/ammo/stance). | `Grid`, `ListView`, `ComboBox`, `ProgressBar`, `MenuBar`, `KaldiGuiRenderer` line/quad batches. | `TacticalMapCanvas` (zoom/pan, grid, FoV cones, clickable waypoints); `CompassStrip`; world-to-screen projection with off-screen clamping (IFF/waypoint markers); `ItemSlot` loadout cards; `OptionCycler` / `KeyBindButton`; full-viewport HUD edge anchoring; custom CRT/NVG UI shader hook; SDF text outline/shadow for bright-sky legibility. | Olive/gunmetal beveled panels, tactical stencil/monospace fonts, vector silhouettes, military map symbols, CRT scanline grain, radio click SFX. |
| **Star Wars: Jedi Outcast / Jedi Academy** (2002–2003) | Diegetic holographic sci-fi menus with cut-corner frames, glowing additive borders, subtle scanlines/flicker; animated rollovers and sci-fi UI sounds; angled/skewed HUD bars (health, shield, force, ammo) and directional damage indicators; interactive 3D character and lightsaber turntable; quick weapon/force selector. | `RenderSurface` + `TextureView`, `WidgetAnimationGraph`, `KaldiGuiRenderer` pipelines. | **Additive/multiply blend modes**; **2D affine transforms** (skew, rotation, scale) and chamfered/bevel SDF rect primitive; custom UI shader hook (scanline, flicker, sheen); continuous hover/transition tweening; `ResourceBar` (angled/arc + trailing delta); `RadialMenu`/quickbar; `ModelPreview` turntable; `ThemeSoundRole` SFX; stylized SDF text glow/outline. | Sci-fi angled frame geometry, glowing cyan/amber palettes, geometric display fonts, hologram textures, weapon/force icons, Star Wars-style beep/hum SFX. |

Notice the recurring pattern: **seven engine capabilities** unlock almost all four eras at
once — z-interleaved text+quads, stylized SDF text, opacity/transforms/blend modes,
continuous tweening + UI audio hooks, split viewport-edge HUD anchoring + gamepad/prompt
routing, composable multi-layer themes with style classes, and a compact set of game-oriented
controls built on top.

## 4. Roadmap by tier (dependency order)

Work is ordered so each tier unblocks the next without rewriting earlier layers.

### Tier 0 — Correctness, metric scaling, clipping and z-interleaving *(implemented)*

Fixes every verified defect from §2 and establishes the rendering order required by
multi-window and overlay UIs.

- **Fix `Dial` sprite UVs:** *(done)* in `Lib/Lotte/Gui/Controls/LteDial.cpp` (`drawSprite()`),
  `skin.uv[0]`/`skin.uv[1]` populate `sprite.uv[0..3]` instead of hardcoded `(0,0)..(1,1)`.
- **Unify text measurement and paint scale:** *(done)* `Sandbox/GameSystem.cpp`
  (`setTextMeasurer`) now measures at `scale() * displayScale().text` with typographic
  height, matching `Sandbox/GuiScene.cpp`, and `GuiScene::applyViewport()` clears
  `measureCache` and hides stale tooltips on resize or DPI change.
- **Scale style metrics consistently:** *(done)* `scaled()` helpers on `ComboBoxStyle`,
  `ListBoxStyle`, `TextInputStyle`, `ToolTipStyle`, and `DialStyle` are applied in
  `GuiScene::applyScaledStyles()`, respecting font line heights. `TextInput::render()` now
  adds horizontal inner padding *inside* the 9-slice border, and `ComboBoxStyle::captionPadding`
  defaults to `6.0f`.
- **Typographic vertical alignment:** *(done)* `TextLayout` now tracks `typographicTop`,
  `typographicBottom`, and `typographicHeight()` from face ascent/descent, and
  `GuiScene::relayoutLabels()` aligns vertically on those metrics instead of tight ink bounds.
- **Wire per-block text scissor clipping:** *(done)* `GuiRenderer::activeClip()` carries the
  active control scissor into `GuiScene`'s transient labels and `TextRenderer::pushClip()` /
  `popClip()`. `ToolTip::render()` clips to its inner content rect, and `ListBox` emits
  partially visible rows un-squished when clipping is supported.
- **Z-interleaved quad and text rendering:** *(done)* `GuiGeometryBatch` stages uploads in a
  `std::deque` so repeated flushes never invalidate earlier upload pointers, and
  `GuiScene::render(GuiRenderer&, TextRenderer*)` flushes quads and text per z-layer
  (bumping bands across distinct `WindowFrame`s). The `underOverlay` suppression hack is
  retired.

*Exit criteria:* the four `Sandbox` captures render with zero tooltip overflow, solid dial
needles/ticks, comfortable padded rows/fields, crisp clipped list scrolling, and overlapping
windows/tooltips that occlude underlying text cleanly.

### Tier 1 — Visual and shader primitives *(implemented)*

Capabilities that artists and procedural texture atlases cannot fake on their own.

- **Stylized SDF text:** *(done)* `TextAttributes`, `TextStyle`, `TextGuiVertex`, and
  `Lib/Lotte/Shaders/text.{vert,frag}.hlsl` support vertical top-to-bottom gradients, drop
  shadows (offset, softness, colour), outline/stroke, outer glow, and `TextRenderer`
  tint/opacity stacks.
- **Per-widget opacity and 2D affine transforms:** *(done)* `LteGuiTransform.hpp` and
  `Widget` provide inherited `opacity`, `tint`, and pivot-based 2D affine transforms
  (`translation`, `scale`, `rotationRadians`, `skewRadians`), wired through
  `GuiScene::render()` and `KaldiGuiRenderer`.
- **Blend modes and richer draw primitives:** *(done)*
  - Per-run blend states on `GuiRenderer` / `KaldiGuiRenderer`: `Alpha`, `Premultiplied`,
    `Additive`, `Multiply`.
  - `ColouredTexturedTriangle` and `ColouredTexturedPolygon` (used by `ToolTip`'s balloon
    tail when supported).
  - Offline shaders `gui.shape.{vert,frag}` (`SdfRect` rounded/chamfered, `SdfArc` radial
    sweep), `gui.masked.{vert,frag}` (`MaskedTexturedQuad` texture/circle/rounded-rect
    masks), and `gui.effect.{vert,frag}` (`GuiEffectQuad` + `registerCustomEffect()`).
- **Non-rectangular hit-testing:** *(done)* `HitTestMask` (`Rectangle`, `Circle`,
  `Ellipse`, `Polygon`, `AlphaMask`, `Custom`) integrated into `Widget::contains()` after
  inverse world-transform mapping.
- **Backdrop effects and custom UI shader hook:** *(done)* built-in `BackdropBlur`,
  `Scanlines`, `Hologram`, `NightVision`, and `Sheen` modes plus custom offline fragment
  shader registration via `KaldiGuiRenderer::registerCustomEffect()`
  (`docs/graphics/OFFLINE_SHADERS.md`). A poster-child use-case is a label displaying an
  SDF/MSDF/MSDFA texture driven by a custom offline fragment shader (`CustomEffectQuad`),
  turning a single crisp distance-field glyph, emblem, or icon into glowing runes, beveled
  metal, animated flames, or holographic crests without adding per-effect pipelines to
  `Lib/Lotte`.

*Exit criteria:* a single test screen renders shadowed/outlined/glowing SDF text, an
additive beveled frame, a skewed tinted bar, a circular masked portrait, a radial cooldown
sweep, and a translucent blurred panel across Vulkan and GL backends.

### Tier 2 — Motion, feedback and game feel *(implemented)*

Turns static widgets into responsive game interfaces.

- **Continuous property tweening and springs:** *(done)* `LteTween.{hpp,cpp}` provides
  `evaluateEasing()` (13 curves), substepped damped springs (`SpringParams`, `SpringState`),
  `TrailingDeltaValue` damage/heal lag bars, and `TweenManager` (retargeting per
  `(targetKey, property)`, delays, `Loop`/`PingPong`, safe completion callbacks, and
  `Widget` convenience helpers wired into `GuiScene::update()`). Reuses
  `Elv::Util::Interpolation::lerp`.
- **Theme audio hooks (`ThemeSoundRole`):** *(done)* `ThemeSoundRole` (12 semantic roles)
  is resolved via `Theme::soundCue()`, `ThemeDefinition::sounds` / JSON `"sounds"`, and
  forwarded through `AppearanceTheme`. `LteUiSound.{hpp,cpp}` (`UiSoundRouter`) attaches to
  widget signals with per-role debouncing and mute/detach support; `Sandbox/GameSystem.cpp`
  wires the sink to `Haruka` (`prepareSound` + `SoundPlayer`) while keeping `Lib/Lotte`
  audio-dependency-free.

*Exit criteria:* hover/press/open/close transitions animate smoothly with configurable
easing, and UI widgets emit semantic sound events verified with a recording test sink.

### Tier 3 — Viewport layout, screen routing, multi-window HUD and input *(implemented)*

Separates full-viewport live HUDs from fixed-composition menus and brings gamepad parity.

- **Split HUD vs menu layout model:** *(done)* `LteHudLayout.{hpp,cpp}` adds
  `ViewportAnchor` (9 point anchors + `TopStretch`, `BottomStretch`, `LeftStretch`,
  `RightStretch`, `Fill`), `SafeAreaInsets` (normalized fraction or pixels),
  `HudPlacement`, and `resolveHudRect()`. `Sandbox/GuiScene.{hpp,cpp}` wires
  `setHudSafeArea()` and `setHudPlacement()` alongside `setCanvasRect()` so full-width
  chrome (`MenuBar`) and edge HUD widgets anchor cleanly on widescreen displays.
- **Screen stack and input-capture modes:** *(done)* `LteScreenStack.{hpp,cpp}` provides
  `ScreenStack`, `ScreenEntry`, and `InputCaptureMode` (`GameOnly`, `UiOnly`,
  `UiOverGame`), supporting `push`/`pop`/`popTo`/`replace`/`clear`, lifecycle callbacks,
  optional `BackdropBlur` + dim scrim quads, `pauseGame`, automatic `FocusRouter` scoping,
  and input fall-through semantics.
- **Multi-window desktop and pinning:** *(done)* `LteWindowFrame.{hpp,cpp}` adds
  `isPinned()`/`setPinned()`, `pinnedChanged`, grid and workspace/sibling-edge snapping,
  `clampToWorkspace()`, and plain serializable `WindowFrameState` (`captureState()` /
  `applyState()`). `LteWindowDesktop.{hpp,cpp}` coordinates single-active-window
  click-to-raise over `RootNode`, sibling snapping, Morrowind-style `setHudOnlyMode()`,
  and layout snapshot save/restore.
- **2D directional gamepad focus and inline prompt glyphs:** *(done)* `FocusRouter`
  (`LteFocusRouter.{hpp,cpp}`) combines spatial D-pad/stick navigation with
  `setScopeRoot()` modal focus trapping and `focusFirst()`. `LteInputPrompts.{hpp,cpp}`
  (`InputPromptRegistry`, `InputDeviceKind`) resolves action bindings with vendor fallback
  and hot-swapping `deviceChanged` signal; `MmlParser::setActionResolver()`
  (`LteMml.{hpp,cpp}`) expands `[action:<name>]` directly into the text stream so bracketed
  glyphs like `[E]` are not re-parsed as MML tags.
- **World-space HUD projection helper:** *(done)* `LteWorldHud.{hpp,cpp}` provides
  backend-independent `projectWorldToHud()` (via `Camera::canonicalViewProjection()` with
  sign-flip-free behind-camera clamping and edge normals) plus
  `computeRelativeBearingRadians()` for compass ribbons.

*Exit criteria:* a single live scene hosts edge-anchored HUD bars, a centered pause/settings
canvas, a pinned draggable `WindowFrame`, D-pad focus navigation, and hot-swapping input
prompt glyphs without hardcoding framebuffer dimensions.

### Tier 4 — Missing in-game control families *(implemented)*

Reusable, game-agnostic widgets built directly on Tiers 0–3.

- **`ItemSlot`, `SlotGrid`, and `Paperdoll`:** *(done)* `LteItemSlot.{hpp,cpp}` provides
  icon slots with accepted-type filter tags, stack count badges, radial cooldown sweeps
  (`SdfArc`), durability bars, rarity border tints, drag-and-drop over `DragDropManager` /
  `DataObject` (plain UTF-8 payload format `ItemSlotDataFormat`), 2D `FocusRouter`
  navigation via `SlotGrid`, and normalized-coordinate equipment slots in `Paperdoll`.
- **Rich MML / comparison `ToolTip`:** *(done)* `LteToolTip.{hpp,cpp}` adds
  `ToolTipStatRow`, `ToolTipCard`, `showCard()`, `clearCard()`, and
  `setActionResolver()` rendering header icons, rarity-coloured titles, stat key-value
  rows, MML-formatted body text, and viewport-clamped side-by-side comparison cards while
  preserving plain `Widget::toolTip()` behavior.
- **`RadialMenu` (pie selector wheel):** *(done)* `LteRadialMenu.{hpp,cpp}` renders N
  analytical `SdfArc` wedges with hover expansion, icons, center caption preview,
  mouse-angle and gamepad-stick deadzone selection, and keyboard stepping/confirm/cancel.
- **`CompassStrip` and `TacticalMapCanvas`:** *(done)* `LteCompassStrip.{hpp,cpp}`
  provides a clipped scrolling bearing ribbon with cardinal ticks and world-projected POI
  markers reusing `computeRelativeBearingRadians()`. `LteTacticalMap.{hpp,cpp}` adds a
  zoomable/pannable 2D map canvas with coordinate grid, layer filtering, FoV cones
  (`SdfArc`), marker selection, and waypoint placement.
- **`ResourceBar` (game gauge):** *(done)* `LteResourceBar.{hpp,cpp}` supports
  `Horizontal`, `Vertical`, `Angled` (via `GuiRenderer::pushTransform()`), and
  `RadialArc` (`SdfArc`) shapes, segmented notches, overlay text formatting, and trailing
  damage/heal lag bars reusing `TrailingDeltaValue`.
- **`ModelPreview` (3D turntable / character viewer):** *(done)* `LteModelPreview.{hpp,cpp}`
  wraps `Gfx::RenderSurface` and `Gui::TextureView` following `RENDER_SURFACES.md`
  (prepass `prepareSurface()`, live/cached modes, auto-resize, transparent composition by
  default, orbit/pan/zoom gestures, auto-rotate, and lighting preset signals).
- **`DialogueView` and `LogView`:** *(done)* `LteDialogueView.{hpp,cpp}` adds MML-rich
  channel-filtered `LogView` with pinned-to-bottom auto-scroll plus RPG `DialogueView`
  with portrait header, UTF-8 typewriter reveal/skip, and clickable/numbered/`1`..`9`/arrow
  replies.
- **`OptionCycler` and `KeyBindButton`:** *(done)* `LteGameOptions.{hpp,cpp}` adds the
  gamepad-friendly `< Choice >` `OptionCycler` and press-any-key / gamepad-button
  `KeyBindButton` with `formatInputBinding()` and `ConflictResolver` rejection signal.
- **Node/constellation canvas (optional helper):** *(done)* `LteNodeGraphCanvas.{hpp,cpp}`
  provides a pan/zoom constellation graph with additive glow halos/edges, hit-testing, and
  connected-neighbor directional navigation (`FocusDirection`).

*Exit criteria:* every control above has a header under `Lib/Lotte/Gui/Controls/`, model or
callback seams that keep game rules outside `Lib/Lotte`, and keyboard + mouse + gamepad
interaction tests.

### Tier 5 — Composable theming, style classes and authoring ergonomics *(implemented)*

Proves Lotte's UI system is genuinely skinnable rather than hard-wired to one blue-stone
atlas.

- **Per-widget style classes / variants:** *(done)* `Widget::styleClass()` /
  `setStyleClass()` (`LteWidget.hpp`) is populated by `instantiateGuiLayout()` from
  `.lgui` `style` attributes (`LteGuiLayoutFormat.cpp`). `Theme`, `DefinitionTheme`,
  `AppearanceTheme`, and `resolveThemeCssInPlace()` support `(ThemeElement, styleClass)`
  lookup for skins, element text styles, and metrics with automatic fallback to the base
  element. `Button` and `WindowFrame` query their style class, and `Sandbox/ThemeJson.cpp`
  parses dot-qualified names such as `"button.primary"` and `"panel.holo"`.
- **Multi-layer composable skins:** *(done)* `ThemeSkinLayerKind` (`NineSlice`,
  `TiledFill`, `CornerOrnaments`, `TintFill`), `ThemeSkinLayer`, and
  `ThemeSkinLayerDefinition` (`LteTheme.hpp`, `LteThemeDefinition.hpp`) add ordered layer
  stacks with per-layer `GuiBlendMode`, insets, and corner-ornament mirroring rendered by
  `drawSkin()` (`LteSkinDraw.cpp`). `Sandbox/ThemeJson.cpp` parses `"blend"` and
  `"layers"` arrays, and `validate()` verifies layer atlas/rect invariants.
- **Live hot-reload and contrasting proof themes:** *(done)* `ThemeHotReloader`
  (`Sandbox/ThemeHotReloader.{hpp,cpp}`) wraps `Euph::Platform::FileWatcher` to watch
  theme JSON and `.lgui` layout files and is wired into `Sandbox/GameSystem.{hpp,cpp}`.
  `ThemeAtlasRecipe` and `GuiAtlasStylePreset` add three contrasting procedural presets
  alongside `CrpgStone` — `Parchment`, `TacticalMilitary`, and `SciFiHolo` — with
  `guiThemeRecipeFor()` and `makePresetThemeDefinition()` (`LteThemeRecipe.{hpp,cpp}`)
  supplying distinct palettes, text roles, style-class variants, multi-layer glow/ornament
  skins, and sound cues while leaving `CrpgStone` byte-identical.

*Exit criteria:* switching theme files transforms layout chrome, text styling, blend modes,
and sound roles at runtime with zero widget code changes.

## 5. Boundary: engine vs art vs game logic

Keeping these three layers distinct stops `Lib/Lotte` from bloating with genre logic or
artist workarounds.

| Concern | Owner | Notes |
|---|---|---|
| Rendering primitives, SDF text effects, transforms, blend modes, clipping, z-interleaving | **Lotte engine** | Shared across every theme and game; no art assumptions. |
| Tweening engine, `ThemeSoundRole` dispatch, viewport anchoring, screen stack, focus/gamepad routing, `.lgui` codecs | **Lotte engine** | Audio playback stays behind a host sink (`Haruka`). |
| Reusable game-UI controls (`ItemSlot`, `Paperdoll`, `RadialMenu`, `CompassStrip`, `TacticalMapCanvas`, `ResourceBar`, `ModelPreview`, `DialogueView`, `OptionCycler`, `KeyBindButton`) | **Lotte engine** | Driven by generic models/callbacks and theme style classes. |
| Textures, 9-slice frames, corner ornaments, fonts, colour palettes, icons, UI sound clips, theme JSON / procedural atlas recipes | **Art / procedural recipes** | Swappable at runtime without recompiling Lotte. |
| RPG stat sheets, item databases, encumbrance/equipment legality, quest flags, dialogue trees, faction state, loadout rules, save serialization | **Game code / scripts (TS, Wasm)** | Plugged into Lotte via item models and [`DELEGATION.md`](DELEGATION.md). |

## 6. Explicitly out of scope

- **Immediate-mode debug UI paradigm:** no Dear ImGui clone, per-frame ID stack, or widget
  builder that mixes layout, state, and draw submission inside game ticks.
- **Embedded web/browser UI engine:** no HTML DOM, full CSS box-model, or Flexbox layout
  engine (consistent with the CSS study in `Lib/Lotte/Text/MML.md`).
- **Genre-specific gameplay logic in `Lib/Lotte`:** no built-in RPG character sheets,
  inventory rule engines, quest graphs, or dialogue state machines.
- **Runtime shader compilation:** UI shaders (including Tier 1 stylized text and backdrop /
  hologram effects) stay offline-compiled SPIR-V per `docs/graphics/OFFLINE_SHADERS.md`.

## 7. Verification and visual proof

- **Unit tests (`UnitTests "[gui]"`):** cover unified text measurement vs paint scale,
  `TextMeasureCache` invalidation on DPI/resize, `Dial` UV coordinates, z-interleaved draw
  ordering, tween/easing determinism, blend-mode run splitting, non-rectangular hit-tests,
  2D directional focus navigation, radial wedge angle selection, world-to-screen clamping,
  and `ItemSlot` drag-and-drop contracts.
- **Deterministic headless visual gallery (`Sandbox --headless --steps <file>`):** capture
  and visually inspect one reference screen per aesthetic family:
  1. *cRPG sheet* (stone/parchment character record, paperdoll, slot grid, rich tooltip,
     dialogue/combat log — BG1–2 / TES II–IV lineage).
  2. *Tactical HUD* (edge-anchored compass, resource bars, top-down map with waypoints and
     FoV cone, loadout selector — Delta Force 1–2 lineage).
  3. *Sci-fi holographic screen* (additive cut-corner panels, scanlines, skewed bars,
     radial selector, 3D turntable preview — Jedi Outcast / Academy lineage).

## 8. References

- [`CONTROL_MODEL.md`](CONTROL_MODEL.md) — shipped widget tree, two-phase text render,
  pop-up host, layout/DPI, drag-and-drop, and accessibility contract.
- [`TUTORIAL.md`](TUTORIAL.md) — current virtual canvas, screen construction, and headless
  capture walkthrough.
- [`DELEGATION.md`](DELEGATION.md) — QuickJS and WasmJIT model and composite widget
  delegation.
- [`RENDER_SURFACES.md`](RENDER_SURFACES.md) — `Gfx::RenderSurface` and `Gui::TextureView`
  producer/presenter seam.
- [`../PROCEDURAL.md`](../PROCEDURAL.md) — procedural atlas recipes and theme JSON schema.
- [`../graphics/OFFLINE_SHADERS.md`](../graphics/OFFLINE_SHADERS.md) — offline shader
  compilation rules for UI shaders.
- [`../SDK_ROADMAP.md`](../SDK_ROADMAP.md) — broader engine-versus-game boundary.
- `Lib/Lotte/Text/MML.md` — MML rich-text markup specification and CSS boundary study.
- Audited source files: `Lib/Lotte/Gui/Controls/LteDial.cpp`,
  `Lib/Lotte/Gui/Controls/LteToolTip.hpp`, `Lib/Lotte/Gui/Controls/LteToolTip.cpp`,
  `Lib/Lotte/Gui/Controls/LteComboBox.hpp`, `Lib/Lotte/Gui/Controls/LteComboBox.cpp`,
  `Lib/Lotte/Gui/Controls/LteListBox.hpp`, `Lib/Lotte/Gui/Controls/LteListBox.cpp`,
  `Lib/Lotte/Gui/Controls/LteTextInput.hpp`, `Lib/Lotte/Gui/Controls/LteWidgetAnimation.hpp`,
  `Lib/Lotte/Gui/Controls/LteLabelAnimation.hpp`, `Lib/Lotte/Gui/Core/LteWidget.hpp`,
  `Lib/Lotte/Gui/Core/LteGuiRenderer.hpp`, `Lib/Lotte/Gui/Core/LteKaldiGuiRenderer.hpp`,
  `Lib/Lotte/Gui/Core/LteTheme.hpp`, `Lib/Lotte/Gui/Core/LteThemeDefinition.hpp`,
  `Lib/Lotte/Gui/Core/LteGuiLayoutFormat.hpp`, `Lib/Lotte/Text/LteTextAttributes.hpp`,
  `Lib/Lotte/Text/LteTextRenderer.hpp`, `Lib/Lotte/Shaders/text.frag.hlsl`,
  `Sandbox/GameSystem.cpp`, `Sandbox/GuiScene.cpp`.
