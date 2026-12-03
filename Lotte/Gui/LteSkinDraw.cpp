#include "LteSkinDraw.hpp"
#include <algorithm>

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

	const auto quad = [&renderer, &skin, &tint](const SliceQuad& slice) {
		if (slice.bottomRight.x <= slice.topLeft.x || slice.bottomRight.y <= slice.topLeft.y) {
			return;
		}
		ColouredTexturedQuad drawn;
		drawn.topLeft = slice.topLeft;
		drawn.bottomRight = slice.bottomRight;
		drawn.uv[0] = slice.uv0;
		drawn.uv[1] = slice.uv1;
		drawn.binding = skin.binding;
		drawn.colour = skin.tint * tint;
		renderer.render(drawn);
	};

	const glm::fvec4 border = clampedBorders(skin, destination);
	const bool sliced = border.x + border.y + border.z + border.w > 0.0f;
	if (!sliced) {
		quad({ minimum, maximum, skin.uv[0], skin.uv[1] });
		return;
	}

	// Source fractions of the bands. The slice is in source pixels, so it is the *source* size that
	// turns it into UV space - independent of how far the destination stretches the middle.
	const glm::fvec2 source = glm::max(skin.sourceSize, glm::fvec2(1.0f));
	const float uLeft = std::min(skin.slice.left / source.x, 1.0f);
	const float vTop = std::min(skin.slice.top / source.y, 1.0f);
	const float uRight = std::min(skin.slice.right / source.x, std::max(1.0f - uLeft, 0.0f));
	const float vBottom = std::min(skin.slice.bottom / source.y, std::max(1.0f - vTop, 0.0f));

	const glm::fvec2 u = skin.uv[0];
	const glm::fvec2 v = skin.uv[1];
	const float uMid0 = u.x + (v.x - u.x) * uLeft;
	const float uMid1 = v.x - (v.x - u.x) * uRight;
	const float vMid0 = u.y + (v.y - u.y) * vTop;
	const float vMid1 = v.y - (v.y - u.y) * vBottom;

	const float xLeft = minimum.x + border.x;
	const float xRight = maximum.x - border.z;
	const float yTop = minimum.y + border.y;
	const float yBottom = maximum.y - border.w;

	// Corners: fixed size, fixed UVs.
	quad({ minimum, glm::fvec2(xLeft, yTop), glm::fvec2(u.x, u.y), glm::fvec2(uMid0, vMid0) });
	quad({ glm::fvec2(xRight, minimum.y), glm::fvec2(maximum.x, yTop),
		   glm::fvec2(uMid1, u.y), glm::fvec2(v.x, vMid0) });
	quad({ glm::fvec2(minimum.x, yBottom), glm::fvec2(xLeft, maximum.y),
		   glm::fvec2(u.x, vMid1), glm::fvec2(uMid0, v.y) });
	quad({ glm::fvec2(xRight, yBottom), maximum, glm::fvec2(uMid1, vMid1), v });
	// Edges: stretched along one axis, never into the corners.
	quad({ glm::fvec2(xLeft, minimum.y), glm::fvec2(xRight, yTop),
		   glm::fvec2(uMid0, u.y), glm::fvec2(uMid1, vMid0) });
	quad({ glm::fvec2(xLeft, yBottom), glm::fvec2(xRight, maximum.y),
		   glm::fvec2(uMid0, vMid1), glm::fvec2(uMid1, v.y) });
	quad({ glm::fvec2(minimum.x, yTop), glm::fvec2(xLeft, yBottom), glm::fvec2(u.x, vMid0),
		   glm::fvec2(uMid0, vMid1) });
	quad({ glm::fvec2(xRight, yTop), glm::fvec2(maximum.x, yBottom), glm::fvec2(uMid1, vMid0),
		   glm::fvec2(v.x, vMid1) });
	// Middle: stretched both ways.
	quad({ glm::fvec2(xLeft, yTop), glm::fvec2(xRight, yBottom), glm::fvec2(uMid0, vMid0),
		   glm::fvec2(uMid1, vMid1) });
}

} // namespace Gui
} // namespace Lotte
