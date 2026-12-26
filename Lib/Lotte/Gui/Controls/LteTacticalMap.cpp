#include <Lotte/Gui/Controls/LteTacticalMap.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

void TacticalMapCanvas::setCenterWorld(glm::fvec2 worldPos)
{
	if (centerWorld_ == worldPos) {
		return;
	}
	centerWorld_ = worldPos;
	viewChanged.emit(centerWorld_, zoom_);
}

void TacticalMapCanvas::setZoom(float pixelsPerWorldUnit)
{
	const float next = std::clamp(pixelsPerWorldUnit, minZoom_, maxZoom_);
	if (std::abs(next - zoom_) <= 1e-6f) {
		return;
	}
	zoom_ = next;
	viewChanged.emit(centerWorld_, zoom_);
}

void TacticalMapCanvas::setZoomRange(float minZoom, float maxZoom) noexcept
{
	minZoom_ = std::max(0.01f, minZoom);
	maxZoom_ = std::max(minZoom_, maxZoom);
	zoom_ = std::clamp(zoom_, minZoom_, maxZoom_);
}

void TacticalMapCanvas::panByScreenDelta(glm::fvec2 screenDelta)
{
	if (zoom_ <= 1e-6f) {
		return;
	}
	centerWorld_ -= screenDelta / zoom_;
	viewChanged.emit(centerWorld_, zoom_);
}

void TacticalMapCanvas::zoomAtScreenPoint(float factor, glm::fvec2 screenPoint)
{
	if (factor <= 0.0f) {
		return;
	}
	const glm::fvec2 worldBefore = screenToWorld(screenPoint);
	const float nextZoom = std::clamp(zoom_ * factor, minZoom_, maxZoom_);
	if (std::abs(nextZoom - zoom_) <= 1e-6f) {
		return;
	}
	zoom_ = nextZoom;
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const glm::fvec2 screenCenter = (tl + br) * 0.5f;
	centerWorld_ = worldBefore - (screenPoint - screenCenter) / zoom_;
	viewChanged.emit(centerWorld_, zoom_);
}

glm::fvec2 TacticalMapCanvas::worldToScreen(glm::fvec2 worldPos) const noexcept
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const glm::fvec2 screenCenter = (tl + br) * 0.5f;
	return screenCenter + (worldPos - centerWorld_) * zoom_;
}

glm::fvec2 TacticalMapCanvas::screenToWorld(glm::fvec2 screenPos) const noexcept
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const glm::fvec2 screenCenter = (tl + br) * 0.5f;
	return centerWorld_ + (screenPos - screenCenter) / std::max(zoom_, 1e-6f);
}

void TacticalMapCanvas::setMapTexture(GuiTextureBinding binding, glm::fvec2 worldMin,
				      glm::fvec2 worldMax) noexcept
{
	mapTexture_ = binding;
	mapWorldMin_ = glm::min(worldMin, worldMax);
	mapWorldMax_ = glm::max(worldMin, worldMax);
}

void TacticalMapCanvas::setLayerVisible(int layer, bool visible)
{
	layerVisibility_[layer] = visible;
}

bool TacticalMapCanvas::isLayerVisible(int layer) const noexcept
{
	const auto found = layerVisibility_.find(layer);
	return found == layerVisibility_.end() ? true : found->second;
}

bool TacticalMapCanvas::onClick(const glm::fvec2& offset, std::uint8_t button,
				std::uint8_t state, std::uint8_t clicks)
{
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled) || button != 1) {
		return false;
	}
	if (state != 0) {
		pressing_ = true;
		dragging_ = false;
		pressPos_ = offset;
		lastPos_ = offset;
		setFlag(true, WidgetStateFlag::Clicked);
		return true;
	}
	const bool wasPressing = pressing_;
	const bool wasDragging = dragging_;
	pressing_ = false;
	dragging_ = false;
	setFlag(false, WidgetStateFlag::Clicked);
	if (wasPressing && !wasDragging && contains(offset)) {
		const TacticalMapMarker* hit = nullptr;
		int bestLayer = -2147483648;
		for (const TacticalMapMarker& marker : markers_) {
			if (!isLayerVisible(marker.layer)) {
				continue;
			}
			const glm::fvec2 pos = worldToScreen(marker.worldPosition);
			const glm::fvec2 d = offset - pos;
			const float r = std::max(6.0f, marker.radius + 3.0f);
			if (glm::dot(d, d) <= r * r && marker.layer >= bestLayer) {
				bestLayer = marker.layer;
				hit = &marker;
			}
		}
		if (hit != nullptr) {
			const TacticalMapMarker copy = *hit;
			markerClicked.emit(copy);
		} else {
			waypointClicked.emit(screenToWorld(offset));
		}
	}
	return wasPressing;
}

void TacticalMapCanvas::onPointerMove(const glm::fvec2& offset)
{
	if (!pressing_) {
		return;
	}
	const glm::fvec2 total = offset - pressPos_;
	const float thresh = std::max(0.0f, style_.dragPanThreshold);
	if (!dragging_ && glm::dot(total, total) >= thresh * thresh) {
		dragging_ = true;
	}
	if (dragging_) {
		panByScreenDelta(offset - lastPos_);
	}
	lastPos_ = offset;
}

bool TacticalMapCanvas::onWheel(float notches, const glm::fvec2& offset)
{
	if (!getFlag(WidgetStateFlag::Enabled) || std::abs(notches) <= 1e-6f) {
		return false;
	}
	const float factor = std::pow(1.15f, notches);
	zoomAtScreenPoint(factor, offset);
	return true;
}

bool TacticalMapCanvas::keyPress(const KeyEvent& event)
{
	if (!getFlag(WidgetStateFlag::Enabled) || !event.pressed) {
		return false;
	}
	constexpr float kPanStep = 24.0f;
	switch (event.code) {
	case KeyCode::Left:  panByScreenDelta(glm::fvec2(kPanStep, 0.0f)); return true;
	case KeyCode::Right: panByScreenDelta(glm::fvec2(-kPanStep, 0.0f)); return true;
	case KeyCode::Up:    panByScreenDelta(glm::fvec2(0.0f, kPanStep)); return true;
	case KeyCode::Down:  panByScreenDelta(glm::fvec2(0.0f, -kPanStep)); return true;
	default: break;
	}
	if (event.character == '+' || event.character == '=') {
		setZoom(zoom_ * 1.2f);
		return true;
	}
	if (event.character == '-') {
		setZoom(zoom_ / 1.2f);
		return true;
	}
	return false;
}

void TacticalMapCanvas::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}

	const bool clipped = renderer.supportsClipping();
	if (clipped) {
		renderer.pushClip(Gfx::PixelRect{ tl.x, tl.y, br.x - tl.x, br.y - tl.y });
	}

	SdfRect bg;
	bg.topLeft = tl;
	bg.bottomRight = br;
	bg.fillColour = style_.background;
	bg.borderWidth = 1.5f;
	bg.borderColour = style_.borderColour;
	renderer.render(bg);

	if (mapTexture_.texture != 0) {
		ColouredTexturedQuad mapQuad;
		mapQuad.topLeft = worldToScreen(mapWorldMin_);
		mapQuad.bottomRight = worldToScreen(mapWorldMax_);
		mapQuad.uv[0] = glm::fvec2(0.0f);
		mapQuad.uv[1] = glm::fvec2(1.0f);
		mapQuad.binding = mapTexture_;
		renderer.render(mapQuad);
	}

	if (style_.gridSpacingWorld > 0.0f && zoom_ > 0.0f) {
		const glm::fvec2 wMin = screenToWorld(tl);
		const glm::fvec2 wMax = screenToWorld(br);
		const float step = style_.gridSpacingWorld;
		const float startX = std::floor(wMin.x / step) * step;
		const float startY = std::floor(wMin.y / step) * step;
		for (float wx = startX; wx <= wMax.x; wx += step) {
			const float sx = worldToScreen(glm::fvec2(wx, 0.0f)).x;
			ColouredLine line;
			line.position[0] = glm::fvec2(sx, tl.y);
			line.position[1] = glm::fvec2(sx, br.y);
			line.thickness = 1.0f;
			line.colour = style_.gridColour;
			renderer.render(line);
		}
		for (float wy = startY; wy <= wMax.y; wy += step) {
			const float sy = worldToScreen(glm::fvec2(0.0f, wy)).y;
			ColouredLine line;
			line.position[0] = glm::fvec2(tl.x, sy);
			line.position[1] = glm::fvec2(br.x, sy);
			line.thickness = 1.0f;
			line.colour = style_.gridColour;
			renderer.render(line);
		}
	}

	std::vector<const TacticalMapMarker*> visible;
	visible.reserve(markers_.size());
	for (const TacticalMapMarker& m : markers_) {
		if (isLayerVisible(m.layer)) {
			visible.push_back(&m);
		}
	}
	std::stable_sort(visible.begin(), visible.end(),
		[](const TacticalMapMarker* a, const TacticalMapMarker* b) { return a->layer < b->layer; });

	for (const TacticalMapMarker* marker : visible) {
		const glm::fvec2 sp = worldToScreen(marker->worldPosition);
		if (marker->hasFovCone && marker->fovRangeWorld > 0.0f) {
			SdfArc cone;
			cone.centre = sp;
			cone.innerRadius = 0.0f;
			cone.outerRadius = marker->fovRangeWorld * zoom_;
			cone.startAngleRadians = marker->headingRadians - marker->fovRadians * 0.5f;
			cone.sweepAngleRadians = marker->fovRadians;
			cone.fillColour = marker->fovColour;
			renderer.render(cone);
		}
		const float r = std::max(2.0f, marker->radius);
		if (marker->icon.texture != 0) {
			ColouredTexturedQuad quad;
			quad.topLeft = sp - glm::fvec2(r);
			quad.bottomRight = sp + glm::fvec2(r);
			quad.uv[0] = marker->iconUv.first;
			quad.uv[1] = marker->iconUv.second;
			quad.binding = marker->icon;
			quad.colour = marker->colour;
			renderer.render(quad);
		} else {
			SdfArc dot;
			dot.centre = sp;
			dot.innerRadius = 0.0f;
			dot.outerRadius = r;
			dot.sweepAngleRadians = 6.283185307179586f;
			dot.fillColour = marker->colour;
			renderer.render(dot);
		}
		if (textPainter_ && !marker->label.empty()) {
			TextBlock lbl;
			lbl.text = marker->label;
			lbl.attributes.colour = style_.labelColour;
			lbl.attributes.size = 12.0f;
			lbl.topLeft = glm::fvec2(sp.x - 60.0f, sp.y - r - 18.0f);
			lbl.bottomRight = glm::fvec2(sp.x + 60.0f, sp.y - r - 2.0f);
			lbl.align = LabelAlign::Centre;
			textPainter_(lbl, renderer);
		}
	}

	if (clipped) {
		renderer.popClip();
	}
}

} // namespace Gui
} // namespace Lotte
