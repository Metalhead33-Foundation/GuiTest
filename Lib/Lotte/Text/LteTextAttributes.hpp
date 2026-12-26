#ifndef LTETEXTATTRIBUTES_HPP
#define LTETEXTATTRIBUTES_HPP
/**
 * @file LteTextAttributes.hpp
 * @brief Styling attributes and text runs shared by Lotte's rich-text pipeline.
 *
 * Two things changed, both forced by the font decision:
 *
 * - The blocks used to carry a `Font*` - an object that owned a FreeType face
 *   and a glyph texture atlas. Lotte deliberately has no such object; fonts are
 *   preprocessed `WODF` faces (`LteFontFace.hpp`) and no atlas exists yet. A run
 *   therefore names a font *family* and a *size*, and font resolution happens
 *   at layout time (@ref Lotte::Text::TextLayout in `LteTextLayout.hpp`).
 * - The two block types are merged into one run type over `std::u32string`.
 *   The UTF-8 variant only existed because `RichTextProcessor` buffered UTF-8
 *   in a `std::stringstream`; the conversion now happens at the input boundary
 *   (`LteUtf.hpp`), so everything downstream is UTF-32.
 *
 * `TextRenderState` from the same header is preserved as
 * @ref Lotte::Text::TextLayoutState in `LteTextLayout.hpp`, because it is the
 * cursor state that the rendering algorithm mutates.
 */

#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteFontWeight.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Text {

/** @brief RGBA colour with normalized `[0,1]` components. */
using Colour = glm::fvec4;

/**
 * @brief Paragraph base direction for bidi ordering.
 *
 * `Auto` chooses the first strong character (LTR when there is none); the explicit
 * directions override that choice, which is what an RTL document or an RTL text
 * field needs for neutral-only or mixed paragraphs.
 */
enum class TextDirection : std::uint8_t {
	Auto,
	LeftToRight,
	RightToLeft
};

/** @brief Attributes that can change between two runs of text. */
struct TextAttributes {
	/** @brief Text colour. */
	Colour colour = Colour(0.0f, 0.0f, 0.0f, 1.0f);
	/** @brief Lowercase font family name, as stored in a `WODF` face. */
	std::string familyName;
	/** @brief Requested pixel size of the face. */
	float size = 16.0f;
	/** @brief Bold weight request; retained as a compatibility alias for @ref weight. */
	bool bold = false;
	/**
	 * @brief Numeric font weight request.
	 *
	 * The default is CSS `normal` (400). `[b]`/`<strong>` and
	 * `font-weight: bold` resolve to 700 through @ref effectiveWeight(). A face's
	 * own weight comes from its version 5 `weightClass` (OS/2 `usWeightClass`)
	 * when present, or from its repository registration for older WODF files.
	 */
	FontWeight weight = DefaultFontWeight;
	/** @brief Italic (oblique shear) request. */
	bool italic = false;
	/** @brief Draw an underline below the run. */
	bool underline = false;
	/** @brief Strikethrough: draw a line through the run. */
	bool strikethrough = false;
	/** @brief Optional bottom fill colour for a vertical gradient; empty uses @ref colour. */
	std::optional<Colour> bottomColour;
	/** @brief Outline/stroke colour (straight alpha). */
	Colour outlineColour = Colour(0.0f, 0.0f, 0.0f, 0.0f);
	/** @brief Outline/stroke width in layout pixels; `0` disables the outline. */
	float outlineWidth = 0.0f;
	/** @brief Drop shadow colour (straight alpha). */
	Colour shadowColour = Colour(0.0f, 0.0f, 0.0f, 0.0f);
	/** @brief Drop shadow offset in layout pixels. */
	glm::fvec2 shadowOffset = glm::fvec2(0.0f);
	/** @brief Drop shadow edge softness in layout pixels. */
	float shadowSoftness = 0.0f;
	/** @brief Outer glow colour (straight alpha). */
	Colour glowColour = Colour(0.0f, 0.0f, 0.0f, 0.0f);
	/** @brief Outer glow radius in layout pixels; `0` disables the glow. */
	float glowRadius = 0.0f;
	/**
	 * @brief Optional BCP-47 language tag (for example `"en"`, `"tr"`, `"ja"`, `"ar"`).
	 *
	 * Passed to HarfBuzz during shaping so locale-sensitive OpenType `locl`
	 * substitutions and positioning apply. Empty inherits @ref TextLayoutOptions::language.
	 */
	std::string language;

	/**
	 * @brief Resolves @ref weight with the legacy @ref bold flag.
	 *
	 * A true `bold` raises a weight below 600 to @ref FontWeight::Bold, so callers
	 * that only set the old boolean keep the historical appearance. An explicit
	 * weight of 600 or more is left untouched.
	 */
	FontWeight effectiveWeight() const noexcept
	{
		return bold && !fontWeightIsBold(weight) ? FontWeight::Bold : weight;
	}

	/** @brief True when the effective weight is conventionally bold. */
	bool isBold() const noexcept { return fontWeightIsBold(effectiveWeight()); }

	/** @brief Compares every styling field. */
	bool operator==(const TextAttributes&) const = default;
};

/**
 * @brief A contiguous piece of text that shares one attribute set.
 *
 * Attributes only change at run boundaries, which is what makes the run list a
 * cheap alternative to per-glyph state during layout.
 */
struct TextRun {
	/** @brief Text content. */
	std::u32string text;
	/** @brief Styling applied to the whole run. */
	TextAttributes attributes;
};

/** @brief Ordered list of styled runs produced by the rich-text pipeline. */
using TextRunList = std::vector<TextRun>;

}
}

#endif // LTETEXTATTRIBUTES_HPP
