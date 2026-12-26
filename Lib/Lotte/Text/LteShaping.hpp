#ifndef LTESHAPING_HPP
#define LTESHAPING_HPP
/**
 * @file LteShaping.hpp
 * @brief HarfBuzz shaping over the OpenType tables stored in a `PreprocessedFontFace`.
 *
 * Version 4 and later `WODF` faces carry the raw `cmap`, metrics, `GSUB`/`GPOS`
 * and variation tables HarfBuzz needs, so text can be shaped and positioned from
 * the `.wodf` container alone. This module is the one place that turns a face
 * and a logical run into glyph indices and advances; `LteTextLayout.hpp` maps
 * the glyph indices back to SDF tiles through `PreprocessedFontFace::findGlyph`.
 *
 * Faces without stored tables (versions 1-3 and hand-built faces) return an
 * empty result and the layout falls back to its per-code-point path.
 *
 * @section lteshaping_variations Variable-font coordinates
 *
 * A version 5 `WODF` face stores its OpenType variation axes (`variationAxes`) and named
 * instances (`namedInstances`); @ref Lotte::Text::shapeText applies a requested set of coordinates with
 * `hb_font_set_variations()`, so a variable face can be shaped at a weight or width other than
 * its default. The request is a list of @ref Lotte::Text::VariationSetting values in the axis's user space:
 * `PreprocessedFontFace::clampedVariations()` clamps each value to the axis range and drops
 * tags the face does not declare, and `instanceVariations()`/`namedInstanceVariations()` turn
 * a named instance into the same list. A face without axes ignores the request, and an empty
 * request shapes the default instance - so a static face and every caller that passes nothing
 * keep the layout they had.
 *
 * This moves the *metrics and features* HarfBuzz derives from the axes (`hmtx`/`HVAR`
 * advances and `GSUB` substitutions); the SDF tiles a face stores are rasterised at the
 * instance FontPacker recorded, so a coordinate does not redraw the glyph bitmaps.
 * `harfBuzzVariations()` is the conversion step on its own - the clamped list as
 * `hb_variation_t` values - so a test can read the exact tags and numbers the shaper sets.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteFontFace.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <harfbuzz/hb.h>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Text {

/** @brief One shaped glyph: a face glyph index plus its positioning in face pixels. */
struct ShapedGlyph {
	/** @brief Glyph index returned by HarfBuzz, to resolve with `PreprocessedFontFace::findGlyph`. */
	std::uint32_t glyphIndex = 0;
	/** @brief UTF-32 cluster index of the source code point that produced this glyph. */
	std::uint32_t cluster = 0;
	/** @brief Source code point at @ref cluster (fallback tile lookup and layout state). */
	char32_t codePoint = 0;
	/** @brief Horizontal offset from the pen position, in pixels at the face reference size. */
	float xOffset = 0.0f;
	/** @brief Vertical offset from the baseline (positive = up), in face pixels. */
	float yOffset = 0.0f;
	/** @brief Horizontal advance, in pixels at the face reference size. */
	float xAdvance = 0.0f;
	/** @brief Vertical advance, in pixels at the face reference size (0 for horizontal text). */
	float yAdvance = 0.0f;
};

/** @brief True when @p face carries the OpenType tables HarfBuzz can shape from. */
inline bool canShapeText(const PreprocessedFontFace& face) noexcept
{
	return face.hasOpenTypeTables();
}

/**
 * @brief A variation request as the `hb_variation_t` values the shaper sets.
 * @param face Face whose axes clamp the request (`clampedVariations`).
 * @param variations Requested coordinates in user space.
 * @return One value per requested axis the face declares, clamped to the axis range and
 *         in request order; empty for a static face or an empty request.
 *
 * `shapeText()` passes the result to `hb_font_set_variations()`; the function is public so
 * the conversion - tag bytes into `HB_TAG`, clamping, unknown-axis filtering - is testable
 * without shaping a variable font.
 */
MH_LOTTE_API std::vector<hb_variation_t> harfBuzzVariations(const PreprocessedFontFace& face,
		std::span<const VariationSetting> variations);

/**
 * @brief Shapes and positions one logical text run with HarfBuzz.
 *
 * The font scale is `referencePixelSize * 64`, so the returned offsets and
 * advances are in the same pixel space as `StoredCharacter` metrics (and carry
 * 1/64-pixel precision). Positions come from the OpenType `GPOS`/legacy
 * `kern`/AAT model, including substitution features such as `liga`, `clig`
 * and `calt`.
 * @param face Face whose `openTypeTables` build the HarfBuzz face.
 * @param text Logical text of the run (not visually reordered; for an RTL run
 *        pass the logical code points and @ref TextDirection::RightToLeft).
 * @param referencePixelSize Em size in pixels the face metrics are expressed
 *        in (`getReferencePixelSize(face)`).
 * @param direction Shaping direction; `Auto` lets HarfBuzz guess it from the text.
 * @param language Optional BCP 47 language tag for language-specific features.
 * @param variations Variable-font coordinates in user space; clamped to the face's axis
 *        ranges and unknown tags dropped by `PreprocessedFontFace::clampedVariations()`.
 *        Empty shapes the face's default instance, which is also what a static face does.
 * @return One entry per shaped glyph, or an empty vector when the face has no
 *         stored tables, the text is empty, or HarfBuzz cannot shape the run.
 *
 * The coordinates reach HarfBuzz through `hb_font_set_variations()`, so the advances and
 * substitutions come from the axes' `hmtx`/`HVAR`/`fvar` data. See
 * @ref lteshaping_variations for what a coordinate does and does not change.
 */
MH_LOTTE_API std::vector<ShapedGlyph> shapeText(
	const PreprocessedFontFace& face, std::u32string_view text, float referencePixelSize,
	TextDirection direction = TextDirection::Auto, std::string_view language = {},
	std::span<const VariationSetting> variations = {});

/**
 * @brief Shapes a slice of a larger logical text run while keeping neighbouring context.
 *
 * Cross-run styling changes (for example colour, underline or italic changing in
 * the middle of a kerning pair, ligature or Arabic joining word) can hand the
 * full contiguous text line to HarfBuzz and request only the glyphs belonging to
 * `[itemOffset, itemOffset + itemLength)`. The returned @ref ShapedGlyph::cluster
 * values are shifted back to be relative to @p itemOffset so callers can index
 * their own run slice directly.
 * @param face Face whose `openTypeTables` build the HarfBuzz face.
 * @param fullText Full logical context containing the target slice.
 * @param itemOffset Start code-point index of the slice to shape inside @p fullText.
 * @param itemLength Number of code points in the slice to shape.
 * @param referencePixelSize Em size in pixels the face metrics are expressed in.
 * @param direction Shaping direction; `Auto` lets HarfBuzz guess it from the text.
 * @param language Optional BCP-47 language tag for language-specific features.
 * @param variations Variable-font coordinates in user space.
 * @return One entry per shaped glyph covering the slice, or an empty vector when
 *         the face has no stored tables, the slice is empty/out of range, or
 *         HarfBuzz cannot shape the run.
 */
MH_LOTTE_API std::vector<ShapedGlyph> shapeTextInContext(
	const PreprocessedFontFace& face, std::u32string_view fullText,
	std::size_t itemOffset, std::size_t itemLength, float referencePixelSize,
	TextDirection direction = TextDirection::Auto, std::string_view language = {},
	std::span<const VariationSetting> variations = {});

} // namespace Text
} // namespace Lotte

#endif // LTESHAPING_HPP
