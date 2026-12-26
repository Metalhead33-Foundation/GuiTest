# Text shaping, bidi and breaking {#doc_text_font_shaping}

*How Lotte turns a version 5 WODF face and a logical string into positioned glyphs*

Status: design note - It records the dependencies and the
division of labour behind `Lotte::Text::shapeText()`, the HarfBuzz/bidi/breaking path in
`Lib/Lotte/Text/LteTextLayout.cpp`. The byte format that feeds it is owned by FontPacker's
`FontPacker/BINARY_FORMAT.md`; the API contract lives in the headers under `Lib/Lotte/Text/`.

## 1. What the container now carries

A `WODF` version 4+ face stores the raw OpenType tables HarfBuzz needs (`cmap`, `hmtx`,
`GSUB`, `GPOS`, `GDEF`, variations and naming) and intentionally omits outlines and
bitmap/colour glyph tables, because the SDF tiles replace the imagery. Version 5 adds the
face/typographic metadata, the glyph-index mappings (`codePointToGlyphIndex`,
`glyphToCodePoints`, `glyphCharacters`) and the per-glyph glyph index, linear advances,
ink bounds and glyph name.

That means a shipped `.wodf` is self-sufficient for shaping: no original font file has to
be distributed beside it.

## 2. Dependencies

| Dependency | Provenance | What Lotte uses it for |
|---|---|---|
| HarfBuzz | host package `media-libs/harfbuzz`, found through pkg-config | `hb_face_builder_create()` + `hb_face_builder_add_table()` rebuild a face from `openTypeTables`; `hb_shape()` produces glyph indices, clusters, offsets and advances (`LteShaping.hpp`, `PreprocessedFontFace::createHarfBuzzFace()`) |
| SheenBidi | vendored submodule `extern/SheenBidi`, compiled into `libLotte` by `extern/sheenbidi.pri` (`SB_CONFIG_UNITY`) | the Unicode Bidirectional Algorithm (UAX#9): paragraph levels, explicit embeddings/isolates and the L1-L2 visual reordering (`LteBidi.hpp`), plus the general-category and script tables used by `isWordCodePoint()`/`isIdeographic()` |
| libunibreak | host package `dev-libs/libunibreak`, found through pkg-config | UAX#29 word boundaries (`wordBreakBoundaries`) and UAX#14 line-break opportunities (`isLineBreakAllowed`, `lineBreakOpportunities`), used by the text editor and `maxWidth` wrapping (`LteWordBreak.hpp`, `LteTextLayout.hpp`) |

SheenBidi is vendored rather than taken from the host because it is small, C, has no
dependencies and the bidi data version has to match the reader's expected results.
HarfBuzz and libunibreak are consumed as ordinary system pkg-config dependencies, like
the tree's other non-Qt dependencies.

## 3. Division of labour

1. **Bidi** (`LteBidi`): `resolveBidiRuns()` returns visual runs in left-to-right order,
   each with a logical range and an embedding level. `resolveBidiLevels()`,
   `visualBidiOrder()`, `visualBidiText()` and `containsRightToLeft()` are thin wrappers
   over the same SheenBidi algorithm.
2. **Shaping** (`LteShaping`): `shapeText()` builds an `hb_face_t` from the stored tables,
   sets the font scale so 1/64-pixel precision survives (`referenceEm * 64`), adds the
   UTF-32 run, sets the resolved direction and shapes. A variable face (version 5
   `variationAxes`/`namedInstances`) is shaped at the requested coordinates: the caller
   passes `std::span<const VariationSetting>`, `harfBuzzVariations()` clamps it against the
   face's axes and turns it into `hb_variation_t` values, and `shapeText()` applies those
   with `hb_font_set_variations()`. The result is one `ShapedGlyph` per glyph with its face
   glyph index, cluster, source code point and offsets/advances in face pixels.
3. **Layout** (`LteTextLayout`): `layoutResolvedRuns()` turns the bidi visual runs into
   runs grouped by face/attributes. A right-to-left run is shaped from its **logical**
   code points with `HB_DIRECTION_RTL`, because HarfBuzz itself emits the visual glyph
   order; a legacy face without tables keeps the old reversed-code-point path.
   `layoutRun()` (and `layoutRunInContext()` / `shapeTextInContext()` for cross-run
   shaping context) passes the resolved BCP-47 language tag from `TextAttributes::language`
   or `TextLayoutOptions::language`, maps each shaped glyph index through
   `PreprocessedFontFace::findGlyph()` - which reaches `glyphCharacters` tiles that have no
   code point - and records `PlacedGlyph::glyphIndex` alongside the cluster's code point.
   Faces without stored tables keep the per-code-point path with its `kerning` table and
   runtime `LigatureRule` substitution.
4. **Atlas and renderer** (`LteFontAtlas`, `LteTextRenderer`): a placed glyph with a
   `glyphIndex` is ensured and mapped by glyph index (`ensureGlyphIndex()`,
   `mapGlyphIndex()`, `pageForGlyphIndex()`); the key space keeps code-point glyphs and
   glyph-index glyphs apart. A mapping that only implements the code-point interface
   still works through its default failing index methods and the fallback path.
5. **Breaking** (`LteWordBreak`): `TextInput` uses `isWordCodePoint()` and
   `isIdeographic()` for Ctrl+arrow and double click; `layoutRun()`/`wrapRuns()` uses
   libunibreak line-break opportunities instead of a fixed space/hyphen/CJK list. A host
   dictionary `WordSegmenter` remains the seam for Thai, Lao, Khmer and Japanese.

## 4. Limits

- Cross-run shaping context is available via `shapeTextInContext()` and
  `layoutRunInContext()`, though runs with different faces or attributes still emit separate
  layout runs.
- `TextAttributes::language` (falling back to `TextLayoutOptions::language`) is forwarded
  to HarfBuzz; callers still supply the BCP-47 tag rather than resolving it automatically
  from the OS locale.
- Shaping applies variation coordinates (`hb_font_set_variations()`), but the SDF tiles a
  `WODF` stores are rasterised at the instance FontPacker recorded, so a coordinate moves
  HarfBuzz's metrics and features (advances, `GSUB` substitutions) rather than the glyph
  bitmaps - a face needs an instance's tiles packed to *look* like that instance.
- `layoutRun()` shapes at the face's default instance: `TextAttributes` carries a discrete
  CSS weight (`weight`, `italic`), not continuous axis coordinates, so nothing in the layout
  pipeline requests a coordinate yet. A caller that wants one shapes the run itself with
  `shapeText(..., variations)`; `namedInstanceVariations()` turns a named instance into the
  same list.
- Glyph-index tiles require a version 5 face (`glyphCharacters` or
  `codePointToGlyphIndex`); a version 4 face falls back to the cluster's code point for
  the SDF tile while still using HarfBuzz advances and positioning.

## References

- FontPacker binary format: `FontPacker/BINARY_FORMAT.md` (`.wodf` sections "HarfBuzz
  tables (version 4)" and "Version 5 additions"). The producer tool is vendored under
  `extern/FontPacker` as tooling only; `Project.pro` neither builds nor links it.
- SheenBidi: <https://github.com/Tehreer/SheenBidi>.
- HarfBuzz: <https://harfbuzz.github.io/>.
- libunibreak: <https://github.com/adah1972/libunibreak>.
