#ifndef LTEBIDI_HPP
#define LTEBIDI_HPP
/**
 * @file LteBidi.hpp
 * @brief Unicode bidirectional analysis (UAX#9) for text layout.
 *
 * The implementation is backed by the vendored SheenBidi library
 * (`extern/SheenBidi`, <https://github.com/Tehreer/SheenBidi>): the full
 * Unicode Bidi_Class table, paragraph levels (P2-P3), explicit embeddings and
 * isolates (X1-I2) and the L1-L2 reordering pass come from that library. This
 * header keeps Lotte's own small vocabulary - one class enumeration, level and
 * run queries, and the visual-order permutation - so layout code does not
 * depend on SheenBidi's types.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace Lotte {
namespace Text {

/** @brief Simplified bidi character classes used by the resolver. */
enum class BidiClass : std::uint8_t {
	L,   /**< Strong left-to-right. */
	R,   /**< Strong right-to-left. */
	AL,  /**< Arabic letter (treated as R for ordering). */
	EN,  /**< European number. */
	AN,  /**< Arabic number. */
	WS,  /**< Whitespace. */
	ON,  /**< Other neutral. */
	CS,  /**< Common separator. */
	ES,  /**< European separator. */
	ET,  /**< European terminator. */
	NSM, /**< Non-spacing mark. */
	B,   /**< Paragraph separator. */
	BN,  /**< Boundary neutral / explicit formatting control. */
	S    /**< Segment separator. */
};

/** @brief Returns the bidi class of one Unicode code point. */
[[nodiscard]] MH_LOTTE_API BidiClass bidiClassOf(char32_t codePoint) noexcept;

/**
 * @brief Resolves one visual run produced by bidi reordering.
 *
 * Indices refer to the original logical code-point string; runs are returned
 * in visual left-to-right order.
 */
struct BidiVisualRun {
	/** @brief First logical index. */
	std::size_t begin = 0;
	/** @brief One past the last logical index. */
	std::size_t end = 0;
	/** @brief Resolved embedding level. */
	std::uint8_t level = 0;
	/** @brief True when the run is at an odd (RTL) level. */
	[[nodiscard]] bool rightToLeft() const noexcept { return (level & 1u) != 0u; }
};

/**
 * @brief Resolves bidi levels for the code points of @p text.
 * @param text Logical text, including paragraph separators.
 * @param base Paragraph base direction.
 * @return One level per code point in logical order.
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::uint8_t> resolveBidiLevels(
		std::u32string_view text, TextDirection base = TextDirection::Auto);

/**
 * @brief Returns code-point indices in visual left-to-right order.
 * @param text Logical text.
 * @param base Paragraph base direction.
 * @return Permutation of `[0, text.size())` in visual order.
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::size_t> visualBidiOrder(
		std::u32string_view text, TextDirection base = TextDirection::Auto);

/**
 * @brief Reorders a paragraph into visual order and returns visual runs.
 * @param text Logical text.
 * @param base Paragraph base direction.
 * @return Visual runs referencing the original indices.
 */
[[nodiscard]] MH_LOTTE_API std::vector<BidiVisualRun> resolveBidiRuns(
		std::u32string_view text, TextDirection base = TextDirection::Auto);

/** @brief Applies @ref visualBidiOrder to a copy of @p text. */
[[nodiscard]] MH_LOTTE_API std::u32string visualBidiText(
		std::u32string_view text, TextDirection base = TextDirection::Auto);

/** @brief True when @p text contains a right-to-left strong character. */
[[nodiscard]] MH_LOTTE_API bool containsRightToLeft(std::u32string_view text) noexcept;

} // namespace Text
} // namespace Lotte

#endif // LTEBIDI_HPP
