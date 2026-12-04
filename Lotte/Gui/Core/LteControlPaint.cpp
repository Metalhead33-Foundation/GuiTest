#include "Lotte/Gui/Core/LteControlPaint.hpp"
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Emits one dash as a quad, skipping an empty one.
void dash(GuiRenderer& renderer, const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
		  const glm::fvec4& colour)
{
	if (bottomRight.x - topLeft.x <= 0.0f || bottomRight.y - topLeft.y <= 0.0f) {
		return;
	}
	ColouredQuad quad;
	quad.topLeft = topLeft;
	quad.bottomRight = bottomRight;
	quad.colour = colour;
	renderer.render(quad);
}

/**
 * @brief Lays dashes along one horizontal edge.
 * @param y Edge's top, in pixels.
 * @param start Left end of the edge.
 * @param end Right end of the edge.
 * @param phase Offset of the first dash, so the two horizontal edges can disagree.
 */
void horizontalEdge(GuiRenderer& renderer, float y, float start, float end, float dashLength,
					const glm::fvec4& colour, bool phase)
{
	// A dash that would be cut by the corner is shifted by one dash, so the ring closes on both
	// ends with an equal mark: the reference pen does the same with its (x + y) parity.
	float x = start + (phase ? dashLength : 0.0f);
	if (phase) {
		dash(renderer, glm::fvec2(start, y), glm::fvec2(start + dashLength, y + 1.0f), colour);
	}
	for (; x < end; x += dashLength * 2.0f) {
		dash(renderer, glm::fvec2(x, y), glm::fvec2(std::min(x + dashLength, end), y + 1.0f),
			 colour);
	}
}

/**
 * @brief Lays dashes along one vertical edge.
 * @param x Edge's left, in pixels.
 * @param start Top end of the edge.
 * @param end Bottom end of the edge.
 * @param phase Offset of the first dash.
 */
void verticalEdge(GuiRenderer& renderer, float x, float start, float end, float dashLength,
				  const glm::fvec4& colour, bool phase)
{
	float y = start + (phase ? dashLength : 0.0f);
	if (phase) {
		dash(renderer, glm::fvec2(x, start), glm::fvec2(x + 1.0f, start + dashLength), colour);
	}
	for (; y < end; y += dashLength * 2.0f) {
		dash(renderer, glm::fvec2(x, y), glm::fvec2(x + 1.0f, std::min(y + dashLength, end)),
			 colour);
	}
}

} // namespace

void drawFocusRing(GuiRenderer& renderer, const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
				   const glm::fvec4& colour, float inset, float dashLength)
{
	const glm::fvec2 minimum = glm::min(topLeft, bottomRight) + glm::fvec2(std::max(inset, 0.5f));
	const glm::fvec2 maximum = glm::max(topLeft, bottomRight) - glm::fvec2(std::max(inset, 0.5f));
	const glm::fvec2 extent = maximum - minimum;
	if (extent.x < 2.0f || extent.y < 2.0f) {
		return;
	}
	const float step = std::max(dashLength, 1.0f);
	horizontalEdge(renderer, minimum.y, minimum.x, maximum.x, step, colour, false);
	horizontalEdge(renderer, maximum.y - 1.0f, minimum.x, maximum.x, step, colour, true);
	verticalEdge(renderer, minimum.x, minimum.y, maximum.y, step, colour, true);
	verticalEdge(renderer, maximum.x - 1.0f, minimum.y, maximum.y, step, colour, false);
}

} // namespace Gui
} // namespace Lotte
