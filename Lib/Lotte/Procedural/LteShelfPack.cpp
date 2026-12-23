#include "LteShelfPack.hpp"
#include <algorithm>

namespace Lotte {
namespace Procedural {

ShelfPack shelfPack(std::span<const glm::uvec2> sizes, std::uint32_t atlasWidth, std::uint32_t gap)
{
	ShelfPack pack;
	if (sizes.empty() || atlasWidth == 0) return pack;
	pack.width = atlasWidth;
	pack.placements.resize(sizes.size());

	std::uint32_t cursorX = 0;
	std::uint32_t cursorY = 0;
	std::uint32_t rowHeight = 0;
	for (std::size_t index = 0; index < sizes.size(); ++index) {
		const glm::uvec2 size = sizes[index];
		// A rectangle wider than the sheet still gets a shelf of its own, and the sheet
		// grows to it: silently clipping it would hide the mistake the caller made.
		if (cursorX != 0 && cursorX + size.x > atlasWidth) {
			cursorX = 0;
			cursorY += rowHeight + gap;
			rowHeight = 0;
		}
		ShelfPlacement& placement = pack.placements[index];
		placement.x = cursorX;
		placement.y = cursorY;
		placement.width = size.x;
		placement.height = size.y;
		cursorX += size.x + gap;
		rowHeight = std::max(rowHeight, size.y);
		pack.width = std::max(pack.width, size.x);
	}
	pack.height = cursorY + rowHeight;
	return pack;
}

} // namespace Procedural
} // namespace Lotte
