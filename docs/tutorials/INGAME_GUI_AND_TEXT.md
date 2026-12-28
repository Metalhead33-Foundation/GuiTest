# In-game GUI, themes and text {#doc_tutorial_ingame_gui}

*Rich text with MML, procedural themes, HUD anchoring, screen stacks, custom UI shaders, and in-game controls*

Status: guide - Audience: developers building complete in-game interfaces (RPG inventories,
HUDs, radial wheels, dialogue boxes, floating windows, world markers, and stylized labels) on
top of \ref mod_lotte. For writing your first TypeScript screen in `Sandbox`, start with
\ref doc_gui_tutorial first.

## 1. Document map

| Section | What you build |
|---|---|
| §2 | Rich text with `FontRepository`, MML markup, HarfBuzz/bidi, and `TextRenderer` |
| §3 | Procedural themes, style classes, multi-layer skins, UI sounds, and hot-reload |
| §4 | Custom UI shaders (`CustomShaderEffect`) and animated SDF/MSDF/MSDFA labels |
| §5 | `ScreenStack`, `HudLayout`, `WindowDesktop`, `WorldHud`, and `InputPrompts` |
| §6 | In-game control families, tweening/springs, `.lgui` layouts, and accessibility |
| §7 | References |

## 2. Rich text, MML and atlas preparation

`Lotte::Text` separates **loading/shaping** from **GPU rendering**:

1. Load `.wodf` faces (`WODF` v4/v5) into `Lotte::Text::FontRepository`.
2. Parse markup (`<b>`, `<i>`, `<color>`, inline weights, `[action:...]` glyph tokens) with
   `Lotte::Text::MmlParser` (\ref doc_mml).
3. Shape, run SheenBidi bidi reordering, and wrap lines with `libunibreak` into a
   `Lotte::Text::TextLayout` (\ref doc_text_font_shaping).
4. Call `textRenderer->prepareText(layout)` **before** opening the GUI render pass so lazy
   glyph-atlas uploads never happen mid-pass.

`Lotte::Gui::TextPainter` follows the same two-phase contract: widgets record text blocks
during painting, and the host flushes their transient labels before drawing.

## 3. Procedural themes, style classes and live reload

Themes decouple look from layout so one screen works across wildly different game aesthetics:

- **Presets:** `CrpgStone` (classic cRPG bevelled stone), `Parchment` (aged journal/paper),
  `TacticalMilitary` (matte olive/amber HUD), and `SciFiHolo` (translucent cyan/grid chrome)
  all generate procedurally through `DefinitionTheme` (\ref doc_procedural).
- **Style classes:** Assign `widget->setStyleClass("danger")` (or author it in `.lgui`) and
  target it in theme JSON/CSS (`ThemeCss`) to override colours, fonts, or multi-layer skins
  without cloning widgets.
- **Composable skins:** `ThemeSkinLayer` stacks fills, tiled textures, corner ornaments, and
  blended tints inside one `drawSkin()` call.
- **UI audio:** Map interaction states to `ThemeSoundRole` entries routed through
  `UiSoundRouter` into Haruka's `SoundPlayer`.
- **Live iteration:** Attach `Sandbox/ThemeHotReloader` (built on `Euph::Platform::FileWatcher`)
  during development to reload edited theme JSON and layout files without restarting the game.

## 4. Custom UI shaders and SDF/MSDF/MSDFA labels

Both `KaldiGuiRenderer` and `TextRenderer` accept precompiled SPIR-V shaders from
`Lotte::Gfx::ShaderLibrary`, `Elv::Io::System` (`PhysFS::System` / `.epak`), or in-memory
`ShaderBinary` objects — no runtime compiler is ever needed (\ref doc_shaders, \ref mod_shadergen).

```cpp
#include <Lotte/Gui/Core/LteKaldiGuiRenderer.hpp>
#include <Lotte/Text/LteTextRenderer.hpp>

Lotte::Gui::KaldiGuiRendererSettings guiSettings { width, height };
guiSettings.shaderLibrary = &shaderLib;
// Optional overrides for the built-in 2D pipelines (e.g. guiSettings.texturedFragment = "ui_tex.frag").
Lotte::Gui::KaldiGuiRenderer gui(factory, guiSettings);

// Register named custom effects from ShaderLibrary or directly from Elv::Io::System.
const std::uint32_t flameId =
    gui.registerNamedCustomEffect("flame_label", shaderLib, "flame.frag");
// Or load loose/archived SPIR-V directly:
// const std::uint32_t fxId = gui.registerNamedCustomEffect("portal_ui", physfs, "shaders/portal_ui.frag.spv");
const std::uint32_t resolved = gui.findCustomEffect("flame_label"); // returns flameId (0 if unknown)

// TextRenderer supports custom shaders over TextGuiVertex with scoped run splitting.
Lotte::Text::TextRendererSettings textSettings { width, height };
textSettings.shaderLibrary = &shaderLib;
Lotte::Text::TextRenderer text(factory, fontRepo, textSettings);

const std::uint32_t glowTextId =
    text.registerCustomShader(shaderLib, "glow_text.frag");
// Or from PhysFS:
// const std::uint32_t glowTextId = text.registerCustomShader(physfs, "shaders/glow_text.frag.spv");

text.pushCustomShader(glowTextId);
text.render(bossBannerLayout);
text.popCustomShader();
```

`CustomShaderEffect` lets any widget bind an offline-compiled SPIR-V fragment shader and
per-widget parameter block directly inside the GUI pass.

Its signature use case is an **SDF/MSDF/MSDFA label**: instead of displaying static flat text or
a bitmap, a label supplies a signed-distance-field texture to a custom shader that animates
outlines, inner glows, metallic bevels, dissolve edges, or pulsing flame effects in real time
at any resolution — zero CPU re-rasterization required. Pair it with a shared elapsed-time
uniform to drive title logos, rarity headers, and boss banners cleanly.

## 5. Screen stacks, HUD anchoring, floating panels and world markers

Combine two layout models and one stack inside a single frame:

```cpp
#include <Lotte/Gui/Core/LteHudLayout.hpp>
#include <Lotte/Gui/Core/LteScreenStack.hpp>

Lotte::Gui::ScreenStack screens;
screens.push({
    .id = "hud",
    .root = hudRoot,
    .inputMode = Lotte::Gui::InputCaptureMode::GameOnly,
    .modal = false,
    .transparentBackdrop = true,
    .pauseGame = false
});
screens.push({
    .id = "inventory",
    .root = inventoryRoot,
    .inputMode = Lotte::Gui::InputCaptureMode::UiOverGame, // hits UI; misses pass to game
    .modal = false,
    .transparentBackdrop = true,
    .scrimColour = glm::fvec4(0.0f, 0.0f, 0.0f, 0.35f),
    .blurBackdrop = true,
    .blurRadius = 6.0f
});
```

- **`ScreenStack`:** Drives `onEnter`/`onExit`/`onPause`/`onResume`, `shouldPauseGame()`,
  scrims/backdrop blur, and `FocusRouter::setScopeRoot()` automatically. Use `UiOnly` for
  blocking pause/settings menus and `UiOverGame` for Morrowind-style cursor-toggle overlays.
- **`HudLayout`:** Pin live HUD widgets to viewport edges with `ViewportAnchor` (`TopLeft`,
  `BottomStretch`, `CenterRight`, etc.) inside `SafeAreaInsets` for TV/handheld overscan.
- **`WindowDesktop`:** Hosts draggable, resizable, z-ordered RPG panels (`WindowFrame`).
- **`WorldHud`:** Projects 3D world anchors into viewport coordinates with depth/distance fade
  for health bars, floating damage numbers, and quest markers.
- **`InputPrompts`:** Resolves `[action:use]` tokens in MML via `LteMml::setActionResolver()`
  so tutorials automatically show the player's current keyboard or gamepad glyph.

## 6. In-game controls, motion, `.lgui` and accessibility

The `Lib/Lotte/Gui/Controls/` suite covers classic RPG, strategy, and shooter UIs out of the
box, with spring/tween motion and `TrailingDeltaValue` damage ghosts:

| Control | Typical game use |
|---|---|
| `ResourceBar` | Health, mana, stamina with trailing damage/heal delta bars |
| `ItemSlot` | Inventory grids, equipment dolls, hotbars with drag-and-drop |
| `RadialMenu` | Controller weapon/spell wheels with directional sector selection |
| `CompassStrip` | Horizontal bearing strip with distance-scaled POI pins |
| `TacticalMap` | Pan/zoom minimap and mission briefing map with waypoints |
| `ModelPreview` | Live 3D character/item preview framed via `RenderSurface` |
| `DialogueView` | Portrait, speaker header, MML body, and selectable reply list |
| `GameOptions` | Keybind, audio, video, and accessibility settings rows |
| `NodeGraphCanvas` | Skill trees, crafting webs, and dialogue/shader node editors |
| `ToolTipCard` | Rich MML tooltips with item stat comparison columns |

Author static screens declaratively in `.lgui` (`LteGuiLayoutFormat.hpp`) so layout edits stay
in data rather than C++ rebuilds. For screen-reader accessibility, bridge Lotte's accessible
tree to `Sph::AtSpiServer` through the host adapter (modeled on `Sandbox/AtSpiBridge.hpp`).

## 7. References

- \ref doc_gui_tutorial — first TypeScript screen walkthrough and headless capture workflow.
- \ref doc_gui_control_model — tree ordering, pop-ups, list models, and focus/input rules.
- \ref doc_gui_delegation — backing widgets and item models with QuickJS or WasmJIT.
- \ref doc_gui_render_surfaces — embedding `ModelPreview` and live 3D viewports.
- \ref doc_gui_roadmap — reference-game analysis and completed Tiers 0–5 summary.
- \ref doc_text_font_shaping, \ref doc_mml — shaping, bidi, breaking, and MML specification.
- \ref doc_procedural — procedural themes, noise, and GUI forge design.
- \ref doc_shaders, \ref mod_shadergen — offline SPIR-V compilation and custom shader tables.
- \ref mod_lotte — complete header index and deferred items.
