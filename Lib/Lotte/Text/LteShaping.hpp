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
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteFontFace.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <cstdint>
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
 * @return One entry per shaped glyph, or an empty vector when the face has no
 *         stored tables, the text is empty, or HarfBuzz cannot shape the run.
 */
MH_LOTTE_API std::vector<ShapedGlyph> shapeText(
	const PreprocessedFontFace& face, std::u32string_view text, float referencePixelSize,
	TextDirection direction = TextDirection::Auto, std::string_view language = {});

} // namespace Text
} // namespace Lotte

#endif // LTESHAPING_HPP
