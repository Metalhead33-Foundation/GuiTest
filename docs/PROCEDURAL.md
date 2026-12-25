# Procedural content {#doc_procedural}

*Textures, noise, the GUI forge and the theme schema: why they are shaped the way they are*

Status: policy note (revision 4 - 2026-12-13). It owns the JSON rule, the "enums over
strings" rule, the output pipeline and its non-goals, the
structured-pattern primitives, the natural-material library that composes them, and the
procedural icon pipeline. The API reference lives in the headers
([`EuphNoise.hpp`](../Lib/Euphemy/Util/EuphNoise.hpp), `Lib/Lotte/Procedural/*`,
[`LteThemeDefinition.hpp`](../Lib/Lotte/Gui/Core/LteThemeDefinition.hpp)); the module pages list
what exists and what is still a TODO.

## 1. The two hard rules

**JSON is an application concern.** The libraries describe data as C++ structs and
enums. Only the Sandbox and the UnitTests link `nlohmann_json`, and only their loaders
(`Sandbox/ThemeJson.cpp`) see a parsed document. Consequences:

- no library of ours gains a parser dependency, so a future swap of `nlohmann_json` for
  something else (or for a binary format) touches two files, not twenty;
- a theme can be produced by a generator, a test, an editor or a hand-written file with
  no JSON in the picture at all;
- the same rule keeps the algorithm layer pure: `buildGuiAtlas()` takes settings, not a
  document.

**The same holds for YAML, and no user-visible string lives in C++.** `libyaml` is a
dependency of `Sandbox` (and of the tests that compile its loader) only:
`Sandbox/LocalizationYaml.cpp` fills a plain `Euph::Loc::Localization`, which is what a
library is allowed to expose. Captions, labels and menu entries are keys looked up at
runtime; a missing key renders as the key itself, never as an empty widget, and a new
caption is a new line under `Sandbox/localization/<language>/` - not a string literal next
to the code that shows it. The loader's own quirks (the reference dialect it rewrites into
strict YAML) are in `Sandbox/README.md`.

**Enums where the set of values is fixed.** An element is a `ThemeElement`, a text role
a `ThemeTextRole`, an atlas source a `ThemeAtlasSource`, a colour mode a `ThemeColorMode`, an
atlas rectangle a `GuiAtlasPart`, a focus-leave policy a `ValidationMode`, a completion mode an
`AutoCompleteMode`, a transfer effect a `DropEffect`, a filter message kind a `MessageKind`.
A string exists only at the file boundary, and each enum owns one name
table (`themeElementName`/`parseThemeElement`, `guiAtlasPartName`/`parseGuiAtlasPart`,
...). A loader calls the table; it never contains a `std::map<std::string, ...>` of its
own vocabulary. The loader accepts the colour strings MML already accepts
(`Lotte::Text::parseMarkupColour`), so a theme and a text block speak the same colour
language.

## 2. Output and non-goals

Nothing here writes a file. A generated atlas is a `Lotte::Gfx::Rgba8Image`;
`Lotte::Procedural::toDecodeTarget()` hands it to any Euphemy encoder (PNG, TGA, DDS),
and `WriteableTexture2D::fromRgba8()` uploads the same bytes without a round-trip. An
icon *distance payload* is the one generated asset that is worth keeping, and it is stored
as a FontPacker `WODI` file through `toStoredVectorImage()` rather than in a private
container.

## 3. The pipeline

```text
GuiAtlasSettings (seed, sizes)
  -> element recipes        paint(shape, material) per layer       (SurfaceCanvas)
  -> shade()                height -> normal -> diffuse/AO/spec/shadow
  -> rectangle packing      image + enum-keyed rect+slice manifest (GuiAtlas)
  -> ThemeDefinition        atlas alias + pixel rect per element/state
  -> DefinitionTheme        skin lookup by element + state mask      (Theme)
  -> GuiScene + ScriptButton  theme skin -> textured quad every frame
```

Each arrow is a separate type, which is what lets the pieces be tested without a GPU:
the UnitTests build an atlas, check the manifest, and resolve skins through a resolver
that returns a stand-in handle.

### The element inventory

The four reference documents were cross-checked against the builder, and the union of
their types is what `GuiAtlasPart` now names. The panel/button/slot/slider/checkbox/
parchment core came from `ui_forge.cpp` first; these were the gaps and are now generated
too:

| Type | Parts | Where the reference draws it |
|---|---|---|
| Radio glyph and its selected state | `radio_empty`, `radio_checked` | `ui_forge.cpp` (`radio_small_on`, `radio_tiny_on`) |
| Scroll/spin arrows + dropdown marker | `arrow_up`, `arrow_down`, `tri_down`, `tri_up` | `ui_forge.cpp`; all three notes ("arrows from polygon paths") |
| Vertical scroll bar | `scroll_track`, `scroll_thumb` | `ui_forge.cpp` (`scroll_panel`, `pill_*`); `grok.md` scrollbars |
| Tabs | `tab_active`, `tab_inactive` | `ui_forge.cpp` (`arrow_tab`) |
| Wide text/portrait frame | `frame_text` | `ui_forge.cpp` (`frame_text`); `gemini.md` inset frame |
| Inventory grid | `slot_group` | `ui_forge.cpp` (`panel_*slot*`, `grid_8x2`); `gemini.md` `drawSlotGroup`; `grok.md` |
| Window edge | `border_strip` | `ui_forge.cpp` (`border_strip`) |
| Gem icon tile | `gem_tile` | `ui_forge.cpp` (`tile_star`, `tile_gem`) |
| Slider, plain groove | `slider_track_plain` | `ui_forge.cpp` (`elSlider(..., gold=false)`) - the gold recipe minus one call |
| Slider, vertical groove | `slider_track_vertical`, `slider_track_vertical_plain` | generated with the long axis swapped; the horizontal slab is not rotated, because its nine-slice bands and groove are authored for a horizontal row |
| Slider teeth | `slider_detent_horizontal`, `slider_detent_vertical` | the track's stone recipe in miniature; one orientation per long axis, so a tooth is a textured stone stop, not a line overlay |
| Rotary dial face | `dial_face` | stone disc with an embossed outer ring, recessed centre and gold rim; no gem |
| Dial ticks | `dial_tick` | a small stone tick with a gold edge, generated as a sprite and drawn through an angled textured quad |
| Dial needle | `dial_needle` | a tapered gold blade generated as a sprite; the widget rotates the quad, not the line |
| Volume fader body | `slider_wedge_track` | `ui_forge.cpp` (`elWedge`) - body and groove only |
| Volume fader level | `slider_wedge_fill` | `ui_forge.cpp` (`elWedge`) - the gold wedge alone, on transparency |

The three horizontal slider recipes are one recipe with one difference each, and the *animation*
is what separates them from the reference sheet: `elSlider` and `elWedge` bake the thumb (and, for
the wedge, the level) into a still image, while the atlas ships the layers - body, fill, gem - because
a control has to move them. The gem is shared: `slider_thumb` is the thumb of all horizontal and
vertical slider looks.

Deliberate non-additions: the reference sheets draw ten grey button faces and five pill
shades, which are *instances* of one recipe - the atlas ships the four button states and
one thumb, and a theme tints them. The vertical track is a separate part rather than a rotated
horizontal one because its long axis, groove and nine-slice bands differ; the nine-slice margins a
theme already stores are what stretch a tab or a border.

### Generation recipes, export parity and deduplication

`theme_000.json` is a generation recipe, not an atlas placement map. Each element names
a recipe family, a material and optional state variants (`recipe`, `material`, `variant`,
`slice`, `tint`, `states`); it never names `part`, `rect` or an atlas pixel. The C++
default (`defaultGuiThemeRecipe()`) covers every non-excluded `ThemeElement` and can be
overridden element-by-element by the document. The five menu/progress elements
(`menu_bar`, `menu`, `menu_item`, `progress_track`, `progress_fill`) are intentionally
excluded until a future pass textures them; the other 39 elements (including
`window_corner_*` and `tab_widget`) are present in the recipe. Export-only assets such as
`slot`, `parchment`, `button_disabled` and `arrow_down` are declared in the asset table.

The recipe is materialised into the existing runtime `ThemeDefinition` (part, slice,
tint, metrics and text) so `DefinitionTheme` and every widget keep their current drawing
path. For the current document that materialisation reproduces the old per-element parts,
state masks, slices and tints; the previous generated atlas pixels and rectangles for the
existing 37 parts are unchanged.

Every `GuiAtlasRect` carries a `GuiAtlasSlice` hint plus optional `exportOnly`, `flip`,
`tile` and `sliceMirror` metadata. The exporter emits those fields in the JSON manifest;
the parser validates them. The manifest records the complete sheet honestly: used parts,
export-only assets, mirror/tile transforms and the source symmetry of a nine-slice.

Deduplication has two levels. Whole parts that are byte-exact horizontal/vertical mirrors
are packed once; the duplicate manifest entry shares the canonical rectangle and carries
the flip, and `drawSkin` mirrors the sampled UVs. Within a nine-slice, an exact symmetric
source can store only left+middle and top+middle bands (`sliceMirror`), with the renderer
mirroring the right/bottom bands; tiled edges/middle are supported by the tile flag.
All of this is opt-in: the default still stretches, and deduplication happens only when the
pixel comparison is exact. The current seeded stone art is not exactly symmetric, so it is
exported in full rather than silently changing the menu.

## 4. The two Voronoi outputs

A tile Voronoi has two useful answers per pixel, and the API returns both from one
traversal (`VoronoiSample`):

- **`firstDistance`/`secondDistance`** - the classic Worley field. `F1` is the familiar
  cellular ramp; `F2 - F1` is what draws cracks and cell borders (the stone material
  uses it through `GuiField`).
- **`cell`** - the index of the nearest point. That is the answer a *tile map* needs:
  index a palette, an atlas or a per-cell random value with it and the cells become
  discrete tiles instead of a height field.

Both honour the border wrap, so a field tiles seamlessly. Tie-breaking follows the
search order; a caller that needs a canonical winner must break ties itself (the tests
document this by accepting any nearest cell).

## 5. Noise: one provider, gradient first

Every generator a recipe needs lives in `EuphNoise.hpp`; the procedural stack composes
them and never rolls its own. That rule is not tidiness - it was a bug report. Concretely:
no local hash, no hand-rolled grating, no private smoothstep or remap - a helper that a
second recipe would want belongs in `EuphNoise.hpp` next to the ones it would duplicate.

**The parchment hatched.** A diagonal grating appeared across the sheet. There were two
independent causes, and both are worth remembering:

1. **The SDF, not the noise.** `roundedBox` clamped the sideways offset before the
   interior term, so every point inside the box reported exactly `-radius` instead of its
   real (negative) distance. `outline(box, 7)` therefore evaluated negative over the whole
   canvas, and `SurfaceCanvas::paint` blended the frame's rope material - a
   `sin((x + y) * 0.82)` weave - over the face at full coverage. The fix keeps the offset
   unclamped; the interior now reports a real distance, which also restores the bevel ramp
   the `paint` depth term was silently flattening. The tests pin both halves: the exact
   interior distance, and that `outline()` covers a frame, not 100% of the canvas.
2. **Gratings, not texture.** The fibre layer summed a horizontal and a vertical
   anisotropic `fbm` at ~2 px period. Two axis-aligned gratings near the sampling limit
   interfere, and the beat reads as a 45 degree comb. An anisotropic *fbm* is worse than
   one grating because each octave lands at its own angle. The recipe now uses one
   single-octave stretched lattice for the fibre, plus an isotropic tooth.

**Gradient noise is the default.** `latticeNoise2D` blends corner *values*, so its
iso-contours run along the cell diagonals, each cell has a flat plateau, and a coarse
lattice reads as diamonds - fine for a cheap field, wrong for a surface. `latticeGradient2D`
blends corner *gradients*: no plateau, no preferred direction. Its fbm
(`latticeGradientFbm2D`) **rotates every octave**, because translate-only octaves keep all
lattices parallel and their ridges line up into hatching. `latticeFbm2D` keeps its
historical translate-only walk at `rotation = 0` and offers the same escape hatch.

Practical rules that follow from the above:

- pick the generator by what the field *is*: gradient noise for a face, value noise when
  the diamonds are the effect, Voronoi when cells are the effect;
- keep the finest octave at or above ~2 px per cycle; anything faster is aliasing, not
  detail;
- sample a stretched field in a rotated frame, and only ever with **one** octave.

### 5.1 The structured patterns

Noise is a field. A brick wall, a checker calibration grid, a water ripple and a galaxy's star
field are not fields; they are *structures*, and thresholding an fbm into one is how a brick
wall ends up looking like mud. `EuphNoise.hpp` therefore has a small pattern section next to the
noise:

| Primitive | Answers | Used by |
|---|---|---|
| `cellRandom2D(x, y, seed)` | one random value per integer cell | brick hues, speckles, pores, stars |
| `cellRandom3D(x, y, z, seed)` | one random value per integer 3D cell | object-space hashed-alpha stipples, volumetric speckle |
| `checker2D(x, y, cellSize)` | 0/1 parity per cell, plus a fill overload | calibration, UV tests, tile masks |
| `gridMask2D(x, y, cellSize, thickness)` | a soft line on the cell boundaries | mortar, seams, plating |
| `waveform(kind, phase, duty)` and `sineWave`/`triangleWave`/`sawtoothWave`/`squareWave` | periodic shaping in **turns** | rings, veins, ripples, bands |
| `wavePattern1D(span, kind, cycles, duty)` | a filled stripe/ramp image | ramps, gradients, calibration strips |

Three rules are baked into that table:

- **Phase is in turns, not radians.** A recipe says "eight rings across this plank" and writes
  `phase = distance * 8`; requiring `2π` at every call site invites a factor-of-tau bug in every
  recipe.
- **Degenerate parameters return instead of dividing.** `cellSize <= 0` has no cells,
  `thickness <= 0` has no line, and a zero duty cycle is an always-low square wave. A caller
  that passes zero by accident gets a defined picture, not a NaN.
- **The checker is unfiltered on purpose.** It is a calibration pattern; anti-aliasing it hides
  the aliasing a caller is trying to see. The grid mask, which is a texture component, is soft
  at its edge instead.

Gradients and ramps need no primitive of their own: they are `Elv::Util::lerp` between two tones
with a `smoothStep`-shaped or linear factor, both of which already exist and are shared.

### 5.2 The material library

`Lib/Lotte/Procedural/LteGuiMaterials.hpp` paints the furniture of a fantasy interface (slate,
gold, gems, parchment). `Plugins/Procedural/LteMaterialLibrary.hpp` (the procedural-material
plugin, [`PLUGINS.md`](PLUGINS.md)) paints the world around it,
and both use the same contract - a material is `(position, signedDistance) -> MaterialSample`,
a pure per-pixel function of position.

| Family | Recipes | Structure |
|---|---|---|
| Wood | oak, walnut, cherry, ebony, pine | a warped sine across the grain for rings, one stretched octave for fibre, cell hashes for pores |
| Stone | marble (white/green/black/rose), granite (grey/red/dark/beige) | a warped sine ridge for veins, or a mottled field plus two cell-hash speckle channels |
| Metal | brushed steel, with optional edge corrosion | stretched one-octave detail along the brush, cell hashes across it for scratches, the layer's signed distance for where rust can appear |
| Masonry | running-bond brick | a cell grid with a half-brick row offset, a `smoothStep` joint, one cell hash per brick for its tone |
| Ground | sand, snow, dirt | triangle-wave ripples or fbm drifts, cell-hash sparkle/pebbles, an fbm ridge for cracks |
| Terrain | a band blend over a caller-supplied height field | the two layers the pixel sits between, cross-faded over a blend width; the elevation itself is the caller's noise |
| Atmosphere | water, clouds | two crossing warped waves plus a foam mask, or a broad and a fine fbm for coverage |
| Space | galaxy | a warped sine band, a two-colour fbm nebula, cell-hash stars above a high threshold |

Every recipe is the same three steps, which is what makes them reviewable side by side:

1. a **structure** (ring, vein, joint, band, cell) from a waveform, a grid or a cell hash;
2. a **warp** of that structure's coordinate by low-frequency fbm, so it is not a mathematical
   pattern;
3. a **surface** (albedo tint, grain height, metalness/gloss) from the structure plus one-octave
   detail.

What the library deliberately does not do:

- **No GPU path.** Each recipe is a per-pixel function, so it *can* be a compute shader, and
  §8 keeps that as the plan; the CPU version is the reference image and the editor-time path.
- **No world generation.** `terrainMaterial` blends the ground bands a height field puts a pixel between; producing that field (and deciding what a mountain is) is the caller's job, because it is a gameplay and art decision, not a texturing one.
- **No volumetric or animated materials.** These are flat 2D textures; a 3D world projects them
  onto surfaces. Animation is a time parameter the caller would add, and none of the recipes
  promises it yet.
- **No lighting.** Water cannot refract and metal cannot reflect, because a material answers
  albedo and micro-height, and `SurfaceCanvas::shade` (or a future shader) answers light.


## 6. What the theme schema owns

`ThemeDefinition` is the data form of `LteTheme.hpp`'s interface: atlases (file or
procedural), per-element skins as `(stateMask, skin)` variants, metrics, and one text
style per role. A skin stores a **pixel rectangle** because that is what an artist
edits; `DefinitionTheme` converts it to normalized UVs using the atlas size the
resolver reports. State variants are resolved by "most specific mask fully contained in
the requested state", so a theme that ignores hover costs one entry, not eight.

The recipe loader resolves each element/state recipe through the C++ catalogue to a
`GuiAtlasPart`; the atlas manifest still answers "where did this part land?" through
`ThemeAtlasBinding::partRect` (plus the optional mirror/tile transform), which the scene
builds from the manifest it kept when it uploaded the atlas. `theme_000.json` carries the
recipe's per-element slice margins, not atlas coordinates; a hand-authored manifest can
ship the same layout fields for an artist sheet. The old `skins` JSON form remains accepted
by the loader for older files, but the shipped theme and exporter use recipes.

The scene is what makes this live: `GuiScene::addAtlas()` uploads a generated image
and remembers its manifest, `GuiScene::resolveAtlas()` is the resolver the theme is
constructed with, and `ScriptButton` queries `Theme::skin()` for its *current* state
every frame. A theme installed after the script created its widgets still dresses
them, and clearing it puts them back on their own colours.

### Atlas manifests, caching and artist sheets

A GUI atlas leaves the generator as a PNG plus a versioned JSON manifest
(`Sandbox/GuiAtlasJson.*`):

```json
{
  "format": "lotte.gui-atlas",
  "version": 1,
  "alias": "PROC",
  "width": 1024,
  "height": 592,
  "recipe": "crpg_stone",
  "seed": 4242,
  "scale": 100,
  "css": "border-width: 5px; background-color: #dfe4ff",
  "parts": [
    { "part": "panel", "rect": [0, 274, 272, 144], "slice": [22, 22, 22, 22] },
    { "part": "slot", "rect": [646, 0, 80, 80], "exportOnly": true }
  ]
}
```

`Sandbox --theme [themePath] [outputDir]` exports every procedural atlas as
`<alias>.png` + `<alias>.json`; the manifest carries size, generator metadata, the
enum-keyed rectangles and their slice hints. Loading it back takes either of two forms:

- **Procedural cache:** add `"cache": "theme_out/PROC"` to a procedural atlas entry. The
  loader tries `<cache>.png` + `<cache>.json` first and only builds the atlas on a cache
  miss; the cache is read-only at runtime, so the exporter is the single writer.
- **Artist-authored sheet:** give a file atlas `"filename": "gfx/art/PROC.png"` and either
  `"manifest": "gfx/art/PROC.json"` or the implicit `.json` sidecar. `GuiScene` stores the
  parsed parts, so part-based skins resolve for hand-painted sheets just like generated ones;
  explicit `rect` skins still work without a manifest, and the theme's `slice` values stay
  authoritative.

`validateGuiAtlas()` rejects empty/out-of-bounds/duplicate parts and nine-slice hints larger
than their rectangle on export; the manifest parser applies the same bounds check to artist
sheets and reads `exportOnly`, `flip`, `tile` and `sliceMirror`. Unknown part names are
tolerated (with a warning) so a newer artist sheet or a future `GuiAtlasPart` does not make
an older runtime reject the whole document.

### CSS is the theme's second language

A theme document is JSON, but JSON has no vocabulary for typography: a font stack, a
size in `pt` or `em`, a colour, a padding and a border width are exactly what CSS already
names, resolves and cascade-resolves. So the theme borrows them (`Lib/Lotte/Gui/Core/LteThemeCss`):

| CSS | Becomes |
|---|---|
| `font-family`, `font-size`, `font-weight`, `font-style` | `ThemeTextStyleDefinition` |
| `color`, `text-decoration` | text colour, underline, strikethrough |
| `padding` | `ThemeMetrics::padding` (the horizontal/vertical averages) |
| `border-width` | `ThemeMetrics::borderWidth` **and** the atlas bevel |
| `background-color` | the procedural atlas face tint |

The last two rows are the point: the same block that styles a widget's text also styles
the *generated skin* the widget wears, because `GuiAtlasSettings` takes a `bevelWidth` and
a `faceTint` that `GuiAtlas` applies while painting. Change the CSS, and the atlas is
carved differently on the next build.

Two rules make that safe to use:

- **The document's explicit values are a CSS rule of their own.** The block is prefixed
  with a `* { ... }` rule generated from the JSON fields, so a block that mentions only
  `color` cannot reset the 32 px / 700 weight the document asked for (libcss's initial
  values would otherwise win, which is exactly the bug this design avoids).
- **Resolve once, never per frame.** `DefinitionTheme` resolves every block in its
  constructor and stores the computed style; a widget asking for its text style gets a
  plain struct, and a broken block is reported by `validate()` instead of throwing at
  draw time. Without `LTE_WITH_LIBCSS` the block is reported and ignored, so a theme
  document stays usable in a build that dropped the dependency.
- **libcss resolves it, no second parser.** A loader never hand-parses `font-size`, `color`,
  `padding` or any other declaration: it stores the text of the block, and
  `Lotte::Gui::resolveThemeCss` wraps it in a universal rule and reads the computed values
  back. Two parsers would disagree about `em`, `pt` and shorthand sooner or later, and the
  CSS one is already tested by its own suite.

## 7. The icon pipeline

The five `forceicons2` references are the same generator written five times: take a square
signed-distance texture, stack a few of them as layers, paint each layer with a small material
model, and composite. They disagree on everything else - what the payload is, whether the
lighting is forward per layer or deferred, whether the badge is drawn or ray-cast - so the
port keeps the union and puts each decision where the tree already had an owner.

**The payload is not a new format.** It is an `IconSdfImage`: a typed
`Image2D<PixelGreyscale_U8>` or `Image2D<PixelRGBA_U8>` (MSDF in RGB, smooth SDF in alpha)
plus `IconSdfMetrics`, which is the FontPacker padding block - `L` the generation square, `S`
the stored square, `P` the padding inside it, and the encoded radius in level-0 texels. The
consequences are the ones `LteFontFace.hpp` already documents for glyphs:

| Question | Answer |
|---|---|
| Where does the content sit? | In `[P/L, (L-P)/L]` on both axes; the rest is the runway the glow and the bevel need |
| How much does the quad grow? | `quadExpansion()` = `L / (L - 2P)` per axis; a consumer never adds padding of its own |
| How big is a texel? | `distanceRange` texels span the `0..1` range, so `0.5` is the contour and the interior saturates at the payload's radius |
| What if the shape is deeper than that? | `deepDistance()` reconstructs the interior with an exact Euclidean transform, which is what contour ornaments, gem cores and the cube's socket need |

Two rasterisers produce that payload from geometry, because the references generated their
own input and a caller should not need a vector tool to get one: `rasteriseIconShape()` takes
polygons (exact Euclidean distance, or the corner-aware multi-channel MSDF that splits a
contour into three colour segments at its sharp corners), and `rasteriseIconSdf()` takes any
analytic `SdfFunction` - which is what makes the whole `LteSdf` vocabulary available as a
payload source. `iconGlyphShape()` is the stock symbol library, and `shapeSdf()` turns the
same contours back into an analytic field, so a glyph has one representation and two forms.

**The sign convention is the seam where a bug hides.** An `SdfFunction` is negative inside; an
encoded payload is positive inside, `0.5` being the contour. The bust icon was the proof: the
analytic rasteriser passed the field through unflipped, so every analytic shape came out as its
own *outline* - a head and a pair of shoulders drawn as two rings, and the two analytic plates
drawing as frames - while the polygon rasteriser, which computes a positive-inside distance
directly, was correct. The fix is one negation in `rasteriseIconSdf`, and
`[procedural][icon]` now pins the polarity by rasterising the same square both ways and
comparing the fields instead of trusting either.

**The payload can also arrive as an asset.** `toStoredVectorImage()` writes a payload into a
FontPacker `WODI` container, and `iconSdfFromStoredVectorImage()` /
`iconSdfFromStoredCharacter()` read one back - through `Gfx::decodeImagePayload()`, the single
decoder the font atlas uses as well - into an `IconSdfImage` with its padding block intact. A
vector asset built by FontPacker (or by any pipeline that writes `WODI`), a glyph of an icon
font and a payload this generator produced earlier are therefore all icon layers, *next to* the
stock glyph library and the procedural `SdfFunction`s rather than instead of them.
`iconSdfFunction()` closes the loop the other way: it places any payload as an ordinary
`SdfFunction`, which is what lets a `GuiAtlasEmblem` chase a stored asset into a generated
button with the same `SurfaceCanvas` materials the element recipes use.

**The painter is forward, not deferred.** `SurfaceCanvas` is a deferred canvas: layers write
albedo and height and one `shade()` pass lights the sheet. An icon cannot use that contract,
because a layer carries its own outline, glow, drop shadow, extrusion and blend mode, and a
`Cut` layer removes geometry instead of adding height. So `IconCanvas`'s successor here is
`IconComposite`, a premultiplied float surface with `over`, `add` and `screen`, un-premultiplied
once at the end through the pixel type - and the rest of the pipeline is claude's structure
with gemini's material model:

```text
IconSpec (layers + palette) + IconRenderSettings (style, sizes, light, camera)
  -> rasterise every layer into its role field        (IconSdfView -> pixel distances)
  -> Cut subtracts from Accent/Glyph/Overlay          (max(a, -b), the raster form of LteSdf::subtract)
  -> whole-stack shadow, plate (+ornament), contact shadow
  -> accent, glyph, overlay, detail                   (per-layer material, bevel, rim, gloss)
  -> atmosphere glow                                  (one blurred silhouette)
  -> resolve()                                        (un-premultiply, soft-knee tonemap, fromKernel)
```

**The five styles are one pipeline with five presets.** `Flat` is the badge with a patterned
plate (claude's `ui_forge` look), `Mini` is the same recipe at 24-48 px with thicker outlines
and no shadow, `Compact` is gemini's status icon (vertical gradient, strong dark keyline,
narrow inner rim), `Glyph` is chatgpt's transparent glyph whose fill is its own light source,
and `Cube` is the ray-cast stone box claude, gemini and deepseek all built. A role's recipe is
`iconLayerStyle(role, palette, settings)`, so a caller that wants a different look changes
parameters instead of writing a second painter.

**The cube casts a ray, it does not march.** gemini raymarched a chamfered box; the box here
is rotated and tested against its axis-aligned slabs, which is exact, cheaper, and lets the
front face be the *flat pipeline's own output* pasted into a stone material. The faces are
`Euph::Util::Noise` (gradient fBm for the grain, one fine lattice for the tooth), the dish is
the plate layer's own field, and the emblem is composited additively into the albedo plus an
emissive bleed - the three-part inlay claude described.

**Icons wear the theme, when asked to.** The two demos stay apart on purpose - the reference
sheets are the artefact the port is checked against, so `--icons` without a theme is unchanged -
but `--icons <dir> <theme>` renders the same catalogue a second time out of the *interface's own
pixels*: `iconPaletteFromGuiAtlas()` samples the generated widget atlas (the panel's lit band
for the stone and the badge, its idle button for the metal lip and the ornament, the checked
box's tick for the gold, the slider thumb's most saturated pixel for the ruby, the parchment for
the detail), and the document's CSS `border-width` becomes the icons' chamfer. One theme, one
atlas, one palette: nothing to keep in step by hand, and the sky-blue CRPG interface of the
Sandbox can carry icons that belong to it.

**A themed icon can also be cut from the interface's *materials*.** A palette makes an icon
*look* like the theme's colours; it does not make it look like the theme's *surface*, and a
flat badge next to a grained stone panel reads as a different program. So a layer's fill can be
`IconFillMode::Material`, and `iconSurfaceMaterial()` builds one of five surfaces -
`IconMaterial::Stone`, `Steel`, `Gold`, `Gem`, `Parchment` - out of the recipes the interface
already paints with: `stoneMaterial` with its Voronoi-fed fissures, `goldMaterial`'s tarnish,
`gemMaterial`'s facet ramp, `parchmentMaterial`'s soak. `iconTexturedLayerStyle(role, palette,
settings, material)` dresses a role with one, keeping the role's own outline, rim, glow, shadow
and extrusion and handing the gloss, metalness and shine to the material. The micro-height the
recipes answer is not decoration: `paintField` collects the samples in a first pass over the
layer's bounds and derives a normal from the *slope* of that micro-height in the second, so the
grain tilts the key light per pixel, which is what embossing is and what a colour pattern
cannot fake.

Three details are worth knowing, because each of them was a visible bug first:

- **The sign of the distance.** A material reads the sign - it is how `gemMaterial` knows which
  end is the centre and how `stoneMaterial` fades its edge wear - and the two pipelines
  disagreed: an icon field grows inwards, a `SurfaceCanvas` field grows outwards. Passing the
  icon field straight through frosted the *whole* plate, because every interior pixel looked
  like the very edge. The renderer negates, so a material always sees the convention it was
  written against. This is the same seam the analytic rasteriser had, met from the other side.
- **Which tone is the face.** The recipes centre their tone on the `stoneStyle` mid tone, and the
  palette's own stone scale is what an interface panel is sampled into: `dish` (the wells)
  → `stoneDark` → `stoneLight` (the panel's lit face) → `frost`. Mapping the scale onto
  dark/mid/light lands a plate's face on the panel's own colour, recesses on the well's and the
  frosted edge wear on the highlight, so the badge and the frame are the same rock.
- **How big a feature is.** The recipes are authored against a panel of about 128 px, so an
  icon samples them over that same span instead of over its own smaller size. A 32 px badge then
  shows the features a 128 px panel would, rather than a quarter of them shrunk into speckle.

The palette reaches a material the way it reaches a gradient - as colour - through
`IconLayerStyle::materialTint` on top of a recipe built *in* that palette, so "themed palette,
flat surface", "themed palette, textured surface", "no theme, textured in the icon's own
colours" and the reference sheets are one code path with two independent switches, and a
secondary palette needs no separate mechanism. `Sandbox --icons <dir> <theme>` writes both
themed sets, `themed/` and `textured/`, side by side.

**The sheets the references shipped are reproducible.** `Sandbox --icons` rebuilds claude's
cube, flat, mini and combined atlas sheets and grok's seven looks with this pipeline and writes
them as PNG next to the working directory, and `Sandbox/IconDemo` is compiled into the test
suite as well (`[procedural][icon][catalogue]`), which renders every entry of both catalogues.
The comparison against `forceicons2` is therefore a matter of looking at two images, while the
catalogue itself - glyph, style, palette, sheet layout - is checked by the gate.

What the port deliberately does not do:

- **No file writers.** No PNG in claude's demo, no PPM in gemini's, no TGA in grok's; the
  result is a `Gfx::Rgba8Image` and the payload is a `WODI` written by Euphemy's encoder.
- **No private noise, colour, image or interpolation.** The cube's grain is `EuphNoise`, the
  colour is `glm::fvec3`, the pixels are Euphemy's typed images, the filtering is
  `Elv::Util::blerp` and the ramps are `smoothStep`/`lerp`/`clamp01`.
- **No second packer.** The widget atlas and the icon atlas share `shelfPack()`, which is the
  next-fit shelf configuration of `packRectangles()` (`LteRectPacking.hpp`), and both stamp
  elements with `Gfx::blitOver()`.
- **No JSON in the library.** `IconAtlas`'s manifest is keyed by the caller's own names
  because an application's icon set is its vocabulary; a loader that reads a document belongs
  in the Sandbox, exactly like the theme loader.

## 8. The GPU plan

Every algorithmic piece is written as "per-pixel pure function of position": SDFs,
materials, the lighting pass. Those are exactly what a compute shader evaluates, so the
CPU implementations are the reference images the shaders are checked against, and the
tests are the fixture. What does *not* move to the GPU is the packing and the theme
resolution: those are layout decisions that run once per theme.

**Landed for the natural-material library.** `Plugins/Procedural/LteProceduralMaterialEval.hpp`
packs each recipe into the 144-byte `ProceduralMaterialParams` block (the block and the passes
that upload it are `Lib/Lotte/Procedural/LteMaterialGpu.hpp`) and
`Lib/Lotte/Shaders/procedural_material.comp.hlsl` evaluates the same eleven recipes per pixel,
writing two `float4`s per sample (`albedo.rgb + micro`, `metal + shine + gloss + pad`). The
HLSL file shares `Lib/Lotte/Shaders/procedural_noise.hlsl` through the compiler's `#include`
(`ShaderGen` passes `-I Lib/Lotte/Shaders`), so the noise arithmetic has one shader transcription
rather than one copy per shader. `evaluateProceduralMaterial` reconstructs the CPU recipe from
the same packed block, so every packed path is checked against the existing `SurfaceMaterial`
reference by `[procedural][materials][gpu]`. `ProceduralMaterialPass` records the bounded
compute dispatch into a storage buffer.

The 2D-to-3D bridge is `Plugins/Procedural/LteProceduralMaterial.hpp`: `glossToRoughness`,
`applyProceduralSample` and `materialDescriptionFromProcedural` map a procedural sample onto
`Lotte::Material::MaterialDescription` (albedo -> base colour, metal -> metalness, gloss ->
perceptual roughness), so generated world textures and glTF materials share the 3D pipeline.
The GUI/theme side keeps using `SurfaceMaterial` through `SurfaceCanvas`/`GuiAtlas`; it is the
same contract, not a second material model (`docs/graphics/MATERIALS.md` §9).

**Texture upload, terrain and icon compute.** `Plugins/Procedural/LteProceduralMaterialTextures.hpp`
reads the compute sample buffer with `procedural_material_pack.comp.hlsl` and writes five
`RGBA16F` storage images (sRGB base colour, glTF metallic-roughness, micro-height normal, white
occlusion, black emissive); `handles()` feeds `ForwardPass::record`, and
`ProceduralMaterialCache` reuses identical texture sets by packed parameter key. `terrain_material.comp.hlsl`
composes up to eight packed procedural layers against a caller-owned elevation buffer
(`TerrainMaterialPass` / `evaluateTerrainPixel`). The full icon compositor is now compute:
`IconGpuRenderer` (`LteIconGpuRenderer.hpp/.cpp`) runs the SDF/MSDFA rasteriser, per-role field
union/Cut subtraction, deep-distance EDT, blurred normals, bounds/context reduction, built-in
`LteGuiMaterials` material fills, the full per-layer painter (shadow, glow, extrusion, patterns,
material, lighting and blends), whole-stack shadows/glow, resolve, and the stone-cube face/dish/
emblem/ray-cast/halo stages. Sandbox exposes `[Graphics] bProceduralMaterial`, `sProceduralRecipe`
(including `terrain`), `uProceduralSize`, `bIconCompute`, `sIconStyle`, `uIconSize`, `bWboit`
and `bDof`, with captures under `Sandbox/headless/`.

**Still open:** a custom `SurfaceMaterial` callback has no GPU recipe and must be pre-baked or
rendered through the CPU path (built-in `IconMaterial` recipes are GPU-evaluated); motion blur
captures still need a Sandbox velocity-texture producer.

## 9. Packing an atlas: the offline packer and the run-time allocator

Two questions live under `Procedural/` and are answered by two types, not one.

**Offline: which sheet does this set of rectangles produce?** `LteRectPacking.hpp` owns the
rectangle-bin-packing vocabulary as enums plus one `packRectangles()` entry point: the family
(`Shelf`, `Guillotine`, `MaxRects`, `Skyline`), the selection heuristic (the fit rules, the
worst-fit twins, `BottomLeft`, `MinWaste`, `ContactPoint`, `FloorCeiling`), the guillotine split
rule (`sas`, `las`, `slas`, `llas`, `maxas`, `minas`), the bin rule (`bnf`/`bff`/`bbf`), thirteen
input orders, and the three improvements (`-WM` waste map, `-RM` rectangle merge, `-GLOBAL`
globally best choice). Every enum has a stable name and a parser, so a theme can name a packer
without a second string table. `bestOnlineRectPack()`, `bestOfflineRectPack()` and
`fastestRectPack()` return the survey's three ranked presets.

`GuiAtlasSettings` carries the choice (`packFamily`, `packHeuristic`, `packSplit`,
`packImprovements`, `packRotate`); the builder still sorts tallest-first and the packer keeps
that order, so the default next-fit shelf reproduces the historical sheet byte for byte.
`shelfPack()` is kept as the builders' stable entry point and is now this packer in its
next-fit shelf configuration - there is one packer, not two.

**Run-time: how does a cache keep one atlas while items come and go?**
`LteAtlasAllocator.hpp` owns `AtlasAllocator` with the five policies a texture cache evaluated:
`Guillotine` (free list, quadratic merge), `GuillotineTree` (the split history as a tree, so a
free merges two sibling free leaves in constant time), `Slab` (power-of-two plus 8x16/16x32 slabs
inside square regions), `BucketedShelf` (bump-allocated buckets freed as a whole) and
`SimpleShelf` (eager per-item free, empty shelves merged anywhere - the default, and the middle
point of quality, fragmentation and speed). The same header carries the consumer-side rules the
hardware vendor's white paper states: `atlasUvRect`/`atlasRemapUv` (with the half-texel inset
that samples texel centres), `atlasMipLevels`, `atlasPowerOfTwoAlignment` and
`atlasCrossesPowerOfTwoLines`.

Two contracts are worth remembering:

- `RectPackSettings::gap` is padding *after* each rectangle: the packer inflates every request
  by it and reports the request size, so the sheet grows by at most one gap at its right and
  bottom. A zero `binHeight` means strip packing; a non-zero one turns on the multi-bin rules.
- Alignment rounds the *reserved size*, not the origin. The slab policy, whose slabs are powers
  of two, is the one that satisfies the power-of-two line rule outright; `powerOfTwoGrid` is a
  size rounding, and `atlasCrossesPowerOfTwoLines` is the test for a layout a caller built
  himself.

**Deliberate choices.** The survey's `-GLOBAL` choice runs for every family although the paper
defines it for guillotine, maximal rectangles and skyline only; the `-WM` waste map runs the
best-short-side-fit guillotine internally, because the paper only tried its top few guillotine
variants in that role. Packing is editor-time or cache-time layout, so there is no GPU packer:
it is not per-pixel work.

## 10. References

- [`Lib/Euphemy/Util/EuphNoise.hpp`](../Lib/Euphemy/Util/EuphNoise.hpp) - the noise API and the
  degenerate-input rules.
- [`Lib/Lotte/Procedural/LteSurfaceCanvas.hpp`](../Lib/Lotte/Procedural/LteSurfaceCanvas.hpp) -
  the painter and the lighting pass.
- [`Plugins/Procedural/LteMaterialLibrary.hpp`](../Plugins/Procedural/LteMaterialLibrary.hpp) -
  the natural-material recipes (wood, stone, metal, masonry, ground, atmosphere, space).
- [`Lib/Lotte/Procedural/LteMaterialGpu.hpp`](../Lib/Lotte/Procedural/LteMaterialGpu.hpp) - the packed
  compute params, CPU reconstruction and `ProceduralMaterialPass`; `Shaders/procedural_noise.hlsl`
  is the shared HLSL transcription included by `procedural_material.comp.hlsl`.
- [`Plugins/Procedural/LteProceduralMaterial.hpp`](../Plugins/Procedural/LteProceduralMaterial.hpp) - the
  sample-to-`MaterialDescription` bridge between the 2D and 3D material vocabularies.
- [`Lib/Lotte/Procedural/LteIconSdf.hpp`](../Lib/Lotte/Procedural/LteIconSdf.hpp) - the icon
  payload, its padding block, the two rasterisers and the `WODI` export.
- [`Lib/Lotte/Procedural/LteIconRenderer.hpp`](../Lib/Lotte/Procedural/LteIconRenderer.hpp) - the
  layer model, the palettes, the five styles, the cube and the icon atlas.
- [`Lib/Lotte/Procedural/LteIconGlyphs.hpp`](../Lib/Lotte/Procedural/LteIconGlyphs.hpp) - the stock
  glyph library and its name table.
- [`Lib/Lotte/Procedural/LteRectPacking.hpp`](../Lib/Lotte/Procedural/LteRectPacking.hpp) - the
  rectangle-bin-packing families, heuristics, split/bin/sort rules and improvements, and the
  `packRectangles()` entry point.
- [`Lib/Lotte/Procedural/LteAtlasAllocator.hpp`](../Lib/Lotte/Procedural/LteAtlasAllocator.hpp) -
  the run-time atlas policies, plus the uv, mip and power-of-two-line rules.
- [`Lib/Lotte/Procedural/LteShelfPack.hpp`](../Lib/Lotte/Procedural/LteShelfPack.hpp) - the
  next-fit shelf configuration the two atlas builders call.
- [`Lib/Lotte/Gui/Core/LteThemeDefinition.hpp`](../Lib/Lotte/Gui/Core/LteThemeDefinition.hpp) - the theme
  data form and `DefinitionTheme`.
- [`DOCUMENTATION.md`](DOCUMENTATION.md) - the comment and note-tree policy this note
  follows.
