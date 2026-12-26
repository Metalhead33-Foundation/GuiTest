#include <Lotte/Gui/Core/LteHudLayout.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

Gfx::PixelRect SafeAreaInsets::apply(const Gfx::PixelRect& viewport) const noexcept
{
	const float vw = std::max(0.0f, viewport.width);
	const float vh = std::max(0.0f, viewport.height);
	float l = 0.0f;
	float t = 0.0f;
	float r = 0.0f;
	float b = 0.0f;
	if (normalized) {
		l = std::clamp(left, 0.0f, 0.45f) * vw;
		t = std::clamp(top, 0.0f, 0.45f) * vh;
		r = std::clamp(right, 0.0f, 0.45f) * vw;
		b = std::clamp(bottom, 0.0f, 0.45f) * vh;
	} else {
		l = std::max(0.0f, left);
		t = std::max(0.0f, top);
		r = std::max(0.0f, right);
		b = std::max(0.0f, bottom);
	}
	const float maxX = viewport.x + vw;
	const float maxY = viewport.y + vh;
	const float x = std::min(viewport.x + l, maxX);
	const float y = std::min(viewport.y + t, maxY);
	const float rightEdge = std::max(x, maxX - r);
	const float bottomEdge = std::max(y, maxY - b);
	return Gfx::PixelRect{ x, y, rightEdge - x, bottomEdge - y };
}

Gfx::PixelRect resolveHudRect(const Gfx::PixelRect& viewportBounds,
			      float uiScale,
			      const HudPlacement& placement,
			      const SafeAreaInsets& safeArea) noexcept
{
	const Gfx::PixelRect area = placement.respectSafeArea
		? safeArea.apply(viewportBounds)
		: Gfx::PixelRect{
			viewportBounds.x,
			viewportBounds.y,
			std::max(0.0f, viewportBounds.width),
			std::max(0.0f, viewportBounds.height)
		};

	const float scale = placement.scaleWithViewport ? std::max(0.0f, uiScale) : 1.0f;
	const float w = std::max(0.0f, placement.size.x * scale);
	const float h = std::max(0.0f, placement.size.y * scale);
	const float ox = placement.offset.x * scale;
	const float oy = placement.offset.y * scale;
	const float ml = placement.margins.x * scale;
	const float mt = placement.margins.y * scale;
	const float mr = placement.margins.z * scale;
	const float mb = placement.margins.w * scale;

	const float left = area.x;
	const float top = area.y;
	const float right = area.right();
	const float bottom = area.bottom();

	switch (placement.anchor) {
	case ViewportAnchor::TopLeft:
		return Gfx::PixelRect{ left + ox, top + oy, w, h };
	case ViewportAnchor::TopCenter:
		return Gfx::PixelRect{ left + (area.width - w) * 0.5f + ox, top + oy, w, h };
	case ViewportAnchor::TopRight:
		return Gfx::PixelRect{ right - w - ox, top + oy, w, h };
	case ViewportAnchor::CenterLeft:
		return Gfx::PixelRect{ left + ox, top + (area.height - h) * 0.5f + oy, w, h };
	case ViewportAnchor::Center:
		return Gfx::PixelRect{ left + (area.width - w) * 0.5f + ox,
				       top + (area.height - h) * 0.5f + oy, w, h };
	case ViewportAnchor::CenterRight:
		return Gfx::PixelRect{ right - w - ox, top + (area.height - h) * 0.5f + oy, w, h };
	case ViewportAnchor::BottomLeft:
		return Gfx::PixelRect{ left + ox, bottom - h - oy, w, h };
	case ViewportAnchor::BottomCenter:
		return Gfx::PixelRect{ left + (area.width - w) * 0.5f + ox, bottom - h - oy, w, h };
	case ViewportAnchor::BottomRight:
		return Gfx::PixelRect{ right - w - ox, bottom - h - oy, w, h };
	case ViewportAnchor::TopStretch:
		return Gfx::PixelRect{ left + ml, top + oy,
				       std::max(0.0f, area.width - ml - mr), h };
	case ViewportAnchor::BottomStretch:
		return Gfx::PixelRect{ left + ml, bottom - h - oy,
				       std::max(0.0f, area.width - ml - mr), h };
	case ViewportAnchor::LeftStretch:
		return Gfx::PixelRect{ left + ox, top + mt,
				       w, std::max(0.0f, area.height - mt - mb) };
	case ViewportAnchor::RightStretch:
		return Gfx::PixelRect{ right - w - ox, top + mt,
				       w, std::max(0.0f, area.height - mt - mb) };
	case ViewportAnchor::Fill:
		return Gfx::PixelRect{ left + ml, top + mt,
				       std::max(0.0f, area.width - ml - mr),
				       std::max(0.0f, area.height - mt - mb) };
	}
	return Gfx::PixelRect{ left, top, w, h };
}

Gfx::PixelRect resolveHudRect(const GuiViewport& viewport,
			      const HudPlacement& placement,
			      const SafeAreaInsets& safeArea) noexcept
{
	const glm::fvec2 res = viewport.resolution();
	return resolveHudRect(Gfx::PixelRect{ 0.0f, 0.0f, res.x, res.y },
			      viewport.scale(), placement, safeArea);
}

} // namespace Gui
} // namespace Lotte
