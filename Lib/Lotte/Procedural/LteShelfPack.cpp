#include "LteShelfPack.hpp"
#include <Lotte/Procedural/LteRectPacking.hpp>
#include <algorithm>

namespace Lotte {
namespace Procedural {

ShelfPack shelfPack(std::span<const glm::uvec2> sizes, std::uint32_t atlasWidth, std::uint32_t gap)
{
	ShelfPack pack;
	if (sizes.empty() || atlasWidth == 0)
		return pack;
	// A rectangle wider than the sheet still gets a shelf of its own, and the sheet grows to
	// it: silently clipping it would hide the mistake the caller made.
	std::uint32_t sheetWidth = atlasWidth;
	for (const glm::uvec2& size : sizes)
		sheetWidth = std::max(sheetWidth, size.x);
	// This rule is the next-fit shelf of the generic packer: the current shelf only, a miss
	// closing it, no rotation, no reordering.
	RectPackSettings settings;
	settings.family = RectPackFamily::Shelf;
	settings.heuristic = RectPackHeuristic::NextFit;
	settings.gap = gap;
	settings.binWidth = sheetWidth;
	settings.binHeight = 0;
	const RectPackResult packed = packRectangles(sizes, settings);
	if (packed.placements.size() != sizes.size())
		return pack;
	pack.width = sheetWidth;
	pack.height = packed.height;
	pack.placements.resize(sizes.size());
	for (const RectPackPlacement& placement : packed.placements) {
		ShelfPlacement& target = pack.placements[placement.index];
		target.x = placement.x;
		target.y = placement.y;
		target.width = placement.width;
		target.height = placement.height;
	}
	return pack;
}

} // namespace Procedural
} // namespace Lotte
