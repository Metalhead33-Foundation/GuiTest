#ifndef LTESHELFPACK_HPP
#define LTESHELFPACK_HPP
/**
 * @file LteShelfPack.hpp
 * @brief The one shelf packer the procedural atlas builders place rectangles with.
 *
 * Both atlases this module generates - the widget atlas (`buildGuiAtlas`) and the icon
 * atlas (`buildIconAtlas`) - answer the same question: "given these rectangle sizes and a
 * sheet width, where does each of them go, and how tall is the sheet?". That loop used to
 * live inside `LteGuiAtlas.cpp`; the icon atlas would have been its second copy, so it was
 * lifted here instead (`docs/REUSE.md` §1: extend the owner, do not fork the caller).
 *
 * The rule is the classic shelf pack: rectangles are placed left to right in the order
 * given, a row is as tall as its tallest member, and the sheet grows downwards instead of
 * requiring a hand-tuned height. The caller sorts by descending height; the packer never
 * reorders, so a manifest keeps the caller's order.
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief Where one packed rectangle landed on the sheet, in pixels. */
struct ShelfPlacement {
	/** @brief Left edge. */
	std::uint32_t x = 0;
	/** @brief Top edge. */
	std::uint32_t y = 0;
	/** @brief Width, copied from the request. */
	std::uint32_t width = 0;
	/** @brief Height, copied from the request. */
	std::uint32_t height = 0;
};

/** @brief The packed sheet size plus one placement per requested size. */
struct ShelfPack {
	/** @brief Sheet width; equal to the requested width unless no rectangle fit in it. */
	std::uint32_t width = 0;
	/** @brief Sheet height, grown to hold every shelf. */
	std::uint32_t height = 0;
	/** @brief One placement per requested size, in the requested order. */
	std::vector<ShelfPlacement> placements;

	/** @brief True when the pack produced a non-empty sheet. */
	bool isValid() const noexcept { return width != 0 && height != 0; }
};

/**
 * @brief Packs rectangle sizes into a shelf layout.
 * @param sizes Rectangle sizes in pixels, in the order the caller wants them back.
 * @param atlasWidth Sheet width; a rectangle wider than this is placed on its own shelf and
 *        the sheet reports that width, so a too-wide element is visible instead of clipped.
 * @param gap Empty pixels between neighbouring rectangles and between shelves.
 * @return The sheet size and the placements; an empty pack when @p sizes is empty or
 *         @p atlasWidth is zero.
 */
MH_LOTTE_API ShelfPack shelfPack(std::span<const glm::uvec2> sizes, std::uint32_t atlasWidth,
								 std::uint32_t gap);

} // namespace Procedural
} // namespace Lotte

#endif // LTESHELFPACK_HPP
