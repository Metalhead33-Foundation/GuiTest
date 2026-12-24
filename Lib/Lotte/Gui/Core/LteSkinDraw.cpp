#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

/// @brief One quad of the nine: destination rectangle plus the UV rectangle it samples.
struct SliceQuad {
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	glm::fvec2 uv0;
	glm::fvec2 uv1;
};

} // namespace

glm::fvec4 clampedBorders(const ThemeSkin& skin, const glm::fvec2& destination) noexcept
{
	if (skin.sourceSize.x <= 0.0f || skin.sourceSize.y <= 0.0f ||
		destination.x <= 0.0f || destination.y <= 0.0f) {
		return glm::fvec4(0.0f);
	}
	glm::fvec4 border = skin.borderWidths(destination);
	const float horizontal = border.x + border.z;
	if (horizontal > destination.x) {
		// Scale both sides down instead of collapsing the frame: a frame that is too small for its
		// own border still has to look like a frame.
		const float shrink = destination.x / horizontal;
		border.x *= shrink;
		border.z *= shrink;
	}
	const float vertical = border.y + border.w;
	if (vertical > destination.y) {
		const float shrink = destination.y / vertical;
		border.y *= shrink;
		border.w *= shrink;
	}
	return border;
}

glm::fvec4 fittedBorders(const ThemeSkin& skin, const glm::fvec2& destination,
						 const glm::fvec2& centralMinimum) noexcept
{
	glm::fvec4 border = clampedBorders(skin, destination);
	// Per axis: what the bands may take once the content has been given its room. A band pair that
	// still does not fit shrinks proportionally, so a frame keeps its proportions as far as it can.
	const auto fitAxis = [](float& before, float& after, float extent, float central) {
		if (extent <= 0.0f) {
			before = 0.0f;
			after = 0.0f;
			return;
		}
		const float total = before + after;
		if (total <= 0.0f) {
			return;
		}
		const float available = std::max(extent - std::clamp(central, 0.0f, extent), 0.0f);
		if (total <= available) {
			return;
		}
		const float scale = available / total;
		before *= scale;
		after *= scale;
	};
	fitAxis(border.x, border.z, destination.x, centralMinimum.x);
	fitAxis(border.y, border.w, destination.y, centralMinimum.y);
	return border;
}

namespace {

/// @brief The nine quads, with the bands already decided by the caller.
void drawSliced(GuiRenderer& renderer, const ThemeSkin& skin, const glm::fvec2& minimum,
				const glm::fvec2& maximum, const glm::fvec4& border, const glm::fvec4& tint)
{
	const auto quad = [&renderer, &skin, &tint](const SliceQuad& slice, bool flipU, bool flipV) {
		if (slice.bottomRight.x <= slice.topLeft.x || slice.bottomRight.y <= slice.topLeft.y) return;
		ColouredTexturedQuad drawn;
		drawn.topLeft = slice.topLeft;
		drawn.bottomRight = slice.bottomRight;
		drawn.uv[0] = slice.uv0;
		drawn.uv[1] = slice.uv1;
		if (flipU) std::swap(drawn.uv[0].x, drawn.uv[1].x);
		if (flipV) std::swap(drawn.uv[0].y, drawn.uv[1].y);
		drawn.binding = skin.binding;
		drawn.colour = skin.tint * tint;
		renderer.render(drawn);
	};

	const glm::fvec2 source = glm::max(skin.sourceSize, glm::fvec2(1.0f));
	const glm::fvec2 uvMin(glm::min(skin.uv[0].x, skin.uv[1].x), glm::min(skin.uv[0].y, skin.uv[1].y));
	const glm::fvec2 uvMax(glm::max(skin.uv[0].x, skin.uv[1].x), glm::max(skin.uv[0].y, skin.uv[1].y));

	// Emits one destination region, stretched or tiled at the source tile's native pixel size.
	const auto region = [&quad, source](const glm::fvec2& destMin, const glm::fvec2& destMax,
							 const glm::fvec2& regionUvMin, const glm::fvec2& regionUvMax,
							 bool tileX, bool tileY, bool flipU, bool flipV) {
		const glm::fvec2 destSpan = destMax - destMin;
		if (destSpan.x <= 0.0f || destSpan.y <= 0.0f) return;
		const glm::fvec2 uvSpan = regionUvMax - regionUvMin;
		const float tileW = std::max(uvSpan.x * source.x, 1.0f);
		const float tileH = std::max(uvSpan.y * source.y, 1.0f);
		const int cols = tileX ? std::max(1, static_cast<int>(std::ceil(destSpan.x / tileW))) : 1;
		const int rows = tileY ? std::max(1, static_cast<int>(std::ceil(destSpan.y / tileH))) : 1;
		for (int row = 0; row < rows; ++row) {
			const float y0 = destMin.y + (row == 0 ? 0.0f : static_cast<float>(row) * tileH);
			const float y1 = std::min(destMax.y, row + 1 == rows ? destMax.y : y0 + tileH);
			if (y1 <= y0) continue;
			const float fracY1 = tileY ? std::min(1.0f, (y1 - y0) / tileH) : 1.0f;
			for (int col = 0; col < cols; ++col) {
				const float x0 = destMin.x + (col == 0 ? 0.0f : static_cast<float>(col) * tileW);
				const float x1 = std::min(destMax.x, col + 1 == cols ? destMax.x : x0 + tileW);
				if (x1 <= x0) continue;
				const float fracX1 = tileX ? std::min(1.0f, (x1 - x0) / tileW) : 1.0f;
				quad({ glm::fvec2(x0, y0), glm::fvec2(x1, y1),
					   glm::fvec2(regionUvMin.x, regionUvMin.y),
					   glm::fvec2(regionUvMin.x + uvSpan.x * fracX1, regionUvMin.y + uvSpan.y * fracY1) },
					 flipU, flipV);
			}
		}
	};

	const bool sliced = border.x + border.y + border.z + border.w > 0.0f;
	if (!sliced) {
		region(minimum, maximum, uvMin, uvMax, skin.tileHorizontal, skin.tileVertical,
			 skin.flipHorizontal, skin.flipVertical);
		return;
	}

	const float uLeft = std::min(skin.slice.left / source.x, 1.0f);
	const float vTop = std::min(skin.slice.top / source.y, 1.0f);
	glm::fvec2 uBands[3];
	glm::fvec2 vBands[3];
	if (skin.sliceMirrorHorizontal) {
		const float uMid = uvMin.x + (uvMax.x - uvMin.x) * uLeft;
		uBands[0] = glm::fvec2(uvMin.x, uMid);
		uBands[1] = glm::fvec2(uMid, uvMax.x);
		uBands[2] = uBands[0];
	} else {
		const float uRight = std::min(skin.slice.right / source.x, std::max(1.0f - uLeft, 0.0f));
		const float uMid0 = uvMin.x + (uvMax.x - uvMin.x) * uLeft;
		const float uMid1 = uvMax.x - (uvMax.x - uvMin.x) * uRight;
		uBands[0] = glm::fvec2(uvMin.x, uMid0);
		uBands[1] = glm::fvec2(uMid0, uMid1);
		uBands[2] = glm::fvec2(uMid1, uvMax.x);
	}
	if (skin.sliceMirrorVertical) {
		const float vMid = uvMin.y + (uvMax.y - uvMin.y) * vTop;
		vBands[0] = glm::fvec2(uvMin.y, vMid);
		vBands[1] = glm::fvec2(vMid, uvMax.y);
		vBands[2] = vBands[0];
	} else {
		const float vBottom = std::min(skin.slice.bottom / source.y, std::max(1.0f - vTop, 0.0f));
		const float vMid0 = uvMin.y + (uvMax.y - uvMin.y) * vTop;
		const float vMid1 = uvMax.y - (uvMax.y - uvMin.y) * vBottom;
		vBands[0] = glm::fvec2(uvMin.y, vMid0);
		vBands[1] = glm::fvec2(vMid0, vMid1);
		vBands[2] = glm::fvec2(vMid1, uvMax.y);
	}

	const float xLeft = minimum.x + border.x;
	const float xRight = maximum.x - border.z;
	const float yTop = minimum.y + border.y;
	const float yBottom = maximum.y - border.w;
	const auto cell = [&](int row, int column) {
		const float y0 = row == 0 ? minimum.y : (row == 1 ? yTop : yBottom);
		const float y1 = row == 0 ? yTop : (row == 1 ? yBottom : maximum.y);
		const int srcRow = skin.flipVertical ? 2 - row : row;
		const bool flipV = skin.flipVertical != (skin.sliceMirrorVertical && srcRow == 2);
		const float x0 = column == 0 ? minimum.x : (column == 1 ? xLeft : xRight);
		const float x1 = column == 0 ? xLeft : (column == 1 ? xRight : maximum.x);
		const int srcCol = skin.flipHorizontal ? 2 - column : column;
		const bool flipU = skin.flipHorizontal != (skin.sliceMirrorHorizontal && srcCol == 2);
		const bool tileX = skin.tileHorizontal && row == 1;
		const bool tileY = skin.tileVertical && column == 1;
		region(glm::fvec2(x0, y0), glm::fvec2(x1, y1),
			glm::fvec2(uBands[srcCol].x, vBands[srcRow].x),
			glm::fvec2(uBands[srcCol].y, vBands[srcRow].y),
			tileX, tileY, flipU, flipV);
	};
	// Preserve the historical draw order so overlapping/tinted draws stay byte-identical.
	cell(0, 0); cell(0, 2); cell(2, 0); cell(2, 2);
	cell(0, 1); cell(2, 1); cell(1, 0); cell(1, 2);
	cell(1, 1);
}

} // namespace

void drawSkin(GuiRenderer& renderer, const ThemeSkin& skin, const glm::fvec2& topLeft,
			  const glm::fvec2& bottomRight, const glm::fvec4& tint)
{
	if (skin.binding.texture == 0u) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft, bottomRight);
	const glm::fvec2 maximum = glm::max(topLeft, bottomRight);
	const glm::fvec2 destination = maximum - minimum;
	if (destination.x <= 0.0f || destination.y <= 0.0f) {
		return;
	}
	drawSliced(renderer, skin, minimum, maximum, clampedBorders(skin, destination), tint);
}

void drawSkin(GuiRenderer& renderer, const ThemeSkin& skin, const glm::fvec2& topLeft,
			  const glm::fvec2& bottomRight, const glm::fvec4& tint, const glm::fvec4& borders)
{
	if (skin.binding.texture == 0u) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft, bottomRight);
	const glm::fvec2 maximum = glm::max(topLeft, bottomRight);
	const glm::fvec2 destination = maximum - minimum;
	if (destination.x <= 0.0f || destination.y <= 0.0f) {
		return;
	}
	// The caller's bands are trusted, but never beyond the destination: a widget that hands in
	// nonsense still must not draw an inverted quad.
	const float halfX = destination.x * 0.5f;
	const float halfY = destination.y * 0.5f;
	const glm::fvec4 border(std::clamp(borders.x, 0.0f, halfX), std::clamp(borders.y, 0.0f, halfY),
							std::clamp(borders.z, 0.0f, halfX), std::clamp(borders.w, 0.0f, halfY));
	drawSliced(renderer, skin, minimum, maximum, border, tint);
}

} // namespace Gui
} // namespace Lotte
