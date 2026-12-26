#include <Lotte/Gui/Controls/LteNodeGraphCanvas.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Lotte {
namespace Gui {

const GraphNode* NodeGraphCanvas::findNode(std::string_view id) const noexcept
{
	for (const GraphNode& node : nodes_) {
		if (node.id == id) {
			return &node;
		}
	}
	return nullptr;
}

bool NodeGraphCanvas::areConnected(std::string_view a, std::string_view b) const noexcept
{
	for (const GraphEdge& edge : edges_) {
		if ((edge.fromId == a && edge.toId == b) || (edge.fromId == b && edge.toId == a)) {
			return true;
		}
	}
	return false;
}

void NodeGraphCanvas::setCameraCenter(glm::fvec2 center)
{
	if (cameraCenter_ == center) {
		return;
	}
	cameraCenter_ = center;
	viewChanged.emit(cameraCenter_, zoom_);
}

void NodeGraphCanvas::setZoom(float zoom)
{
	const float clamped = std::clamp(zoom, minZoom_, maxZoom_);
	if (std::abs(clamped - zoom_) <= 1e-6f) {
		return;
	}
	zoom_ = clamped;
	viewChanged.emit(cameraCenter_, zoom_);
}

void NodeGraphCanvas::setZoomRange(float minZoom, float maxZoom) noexcept
{
	minZoom_ = std::max(0.05f, minZoom);
	maxZoom_ = std::max(minZoom_, maxZoom);
	zoom_ = std::clamp(zoom_, minZoom_, maxZoom_);
}

glm::fvec2 NodeGraphCanvas::worldToScreen(glm::fvec2 worldPos) const noexcept
{
	const glm::fvec2 center = (glm::min(topLeft(), bottomRight())
				   + glm::max(topLeft(), bottomRight())) * 0.5f;
	return center + (worldPos - cameraCenter_) * zoom_;
}

glm::fvec2 NodeGraphCanvas::screenToWorld(glm::fvec2 screenPos) const noexcept
{
	const glm::fvec2 center = (glm::min(topLeft(), bottomRight())
				   + glm::max(topLeft(), bottomRight())) * 0.5f;
	return cameraCenter_ + (screenPos - center) / std::max(zoom_, 1e-6f);
}

void NodeGraphCanvas::selectNode(std::string_view id)
{
	if (selectedNodeId_ == id) {
		return;
	}
	selectedNodeId_ = std::string(id);
	nodeSelected.emit(selectedNodeId_);
}

std::optional<std::string> NodeGraphCanvas::hitTestNode(glm::fvec2 screenPoint) const
{
	for (auto it = nodes_.rbegin(); it != nodes_.rend(); ++it) {
		const glm::fvec2 sp = worldToScreen(it->position);
		const float r = std::max(6.0f, it->radius * zoom_);
		const glm::fvec2 d = screenPoint - sp;
		if (glm::dot(d, d) <= r * r) {
			return it->id;
		}
	}
	return std::nullopt;
}

bool NodeGraphCanvas::navigateDirection(FocusDirection direction)
{
	if (nodes_.empty()) {
		return false;
	}
	const GraphNode* current = findNode(selectedNodeId_);
	if (current == nullptr) {
		selectNode(nodes_.front().id);
		return true;
	}
	const bool horizontal = (direction == FocusDirection::Left || direction == FocusDirection::Right);
	const GraphNode* best = nullptr;
	float bestScore = std::numeric_limits<float>::max();

	for (const GraphNode& cand : nodes_) {
		if (cand.id == current->id) {
			continue;
		}
		const glm::fvec2 d = cand.position - current->position;
		float primary = 0.0f;
		switch (direction) {
		case FocusDirection::Right: primary = d.x; break;
		case FocusDirection::Left:  primary = -d.x; break;
		case FocusDirection::Down:  primary = d.y; break;
		case FocusDirection::Up:    primary = -d.y; break;
		}
		if (primary <= 1e-3f) {
			continue;
		}
		const float perp = horizontal ? std::abs(d.y) : std::abs(d.x);
		const float connectedBonus = areConnected(current->id, cand.id) ? 0.65f : 1.0f;
		const float score = (primary + perp * 1.6f) * connectedBonus;
		if (score < bestScore) {
			bestScore = score;
			best = &cand;
		}
	}
	if (best == nullptr) {
		return false;
	}
	selectNode(best->id);
	return true;
}

bool NodeGraphCanvas::onClick(const glm::fvec2& offset, std::uint8_t button,
			      std::uint8_t state, std::uint8_t clicks)
{
	if (!getFlag(WidgetStateFlag::Enabled) || button != 1) {
		return false;
	}
	if (state != 0) {
		pressing_ = true;
		dragging_ = false;
		pressPos_ = offset;
		lastPos_ = offset;
		return true;
	}
	const bool wasPressing = pressing_;
	const bool wasDragging = dragging_;
	pressing_ = false;
	dragging_ = false;
	if (wasPressing && !wasDragging && contains(offset)) {
		if (const std::optional<std::string> hit = hitTestNode(offset)) {
			if (*hit == selectedNodeId_ || clicks >= 2) {
				selectNode(*hit);
				nodeActivated.emit(*hit);
			} else {
				selectNode(*hit);
			}
			return true;
		}
	}
	return wasPressing;
}

void NodeGraphCanvas::onPointerMove(const glm::fvec2& offset)
{
	if (!pressing_) {
		return;
	}
	const glm::fvec2 total = offset - pressPos_;
	const float thresh = std::max(0.0f, style_.dragPanThreshold);
	if (!dragging_ && glm::dot(total, total) >= thresh * thresh) {
		dragging_ = true;
	}
	if (dragging_ && zoom_ > 1e-6f) {
		cameraCenter_ -= (offset - lastPos_) / zoom_;
		viewChanged.emit(cameraCenter_, zoom_);
	}
	lastPos_ = offset;
}

bool NodeGraphCanvas::onWheel(float notches, const glm::fvec2& offset)
{
	if (!getFlag(WidgetStateFlag::Enabled) || std::abs(notches) <= 1e-6f) {
		return false;
	}
	const glm::fvec2 worldBefore = screenToWorld(offset);
	const float nextZoom = std::clamp(zoom_ * std::pow(1.15f, notches), minZoom_, maxZoom_);
	if (std::abs(nextZoom - zoom_) <= 1e-6f) {
		return false;
	}
	zoom_ = nextZoom;
	const glm::fvec2 center = (glm::min(topLeft(), bottomRight())
				   + glm::max(topLeft(), bottomRight())) * 0.5f;
	cameraCenter_ = worldBefore - (offset - center) / zoom_;
	viewChanged.emit(cameraCenter_, zoom_);
	return true;
}

bool NodeGraphCanvas::keyPress(const KeyEvent& event)
{
	if (!getFlag(WidgetStateFlag::Enabled) || !event.pressed) {
		return false;
	}
	switch (event.code) {
	case KeyCode::Left:  return navigateDirection(FocusDirection::Left);
	case KeyCode::Right: return navigateDirection(FocusDirection::Right);
	case KeyCode::Up:    return navigateDirection(FocusDirection::Up);
	case KeyCode::Down:  return navigateDirection(FocusDirection::Down);
	case KeyCode::Enter:
	case KeyCode::Space:
		if (!selectedNodeId_.empty()) {
			nodeActivated.emit(selectedNodeId_);
			return true;
		}
		return false;
	default:
		break;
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

void NodeGraphCanvas::render(GuiRenderer& renderer)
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

	for (const GraphEdge& edge : edges_) {
		const GraphNode* a = findNode(edge.fromId);
		const GraphNode* b = findNode(edge.toId);
		if (a == nullptr || b == nullptr) {
			continue;
		}
		ColouredLine line;
		line.position[0] = worldToScreen(a->position);
		line.position[1] = worldToScreen(b->position);
		line.thickness = std::max(1.0f, edge.thickness);
		line.colour = edge.active ? edge.activeColour : edge.colour;
		renderer.render(line);
	}

	if (style_.additiveGlow) {
		renderer.pushBlendMode(GuiBlendMode::Additive);
		for (const GraphEdge& edge : edges_) {
			if (!edge.active) {
				continue;
			}
			const GraphNode* a = findNode(edge.fromId);
			const GraphNode* b = findNode(edge.toId);
			if (a == nullptr || b == nullptr) {
				continue;
			}
			ColouredLine glow;
			glow.position[0] = worldToScreen(a->position);
			glow.position[1] = worldToScreen(b->position);
			glow.thickness = std::max(2.0f, edge.thickness * 2.5f);
			glow.colour = glm::fvec4(edge.activeColour.x, edge.activeColour.y,
						 edge.activeColour.z, edge.activeColour.w * 0.35f);
			renderer.render(glow);
		}
		for (const GraphNode& node : nodes_) {
			if (!node.unlocked && node.id != selectedNodeId_) {
				continue;
			}
			SdfArc halo;
			halo.centre = worldToScreen(node.position);
			halo.innerRadius = 0.0f;
			halo.outerRadius = std::max(2.0f, node.radius * zoom_ * style_.glowScale);
			halo.sweepAngleRadians = 6.283185307179586f;
			halo.fillColour = node.glowColour;
			renderer.render(halo);
		}
		renderer.popBlendMode();
	}

	for (const GraphNode& node : nodes_) {
		const glm::fvec2 sp = worldToScreen(node.position);
		const float r = std::max(4.0f, node.radius * zoom_);
		const bool selected = (node.id == selectedNodeId_);

		SdfArc disc;
		disc.centre = sp;
		disc.innerRadius = 0.0f;
		disc.outerRadius = r;
		disc.sweepAngleRadians = 6.283185307179586f;
		disc.fillColour = node.unlocked ? node.unlockedColour
			: (node.available ? node.colour : glm::fvec4(0.22f, 0.24f, 0.28f, 0.8f));
		disc.borderWidth = selected ? 3.0f : 1.5f;
		disc.borderColour = selected ? style_.selectedRingColour : style_.borderColour;
		renderer.render(disc);

		if (node.icon.texture != 0) {
			const float half = r * 0.6f;
			ColouredTexturedQuad iconQuad;
			iconQuad.topLeft = sp - glm::fvec2(half);
			iconQuad.bottomRight = sp + glm::fvec2(half);
			iconQuad.uv[0] = node.iconUv.first;
			iconQuad.uv[1] = node.iconUv.second;
			iconQuad.binding = node.icon;
			renderer.render(iconQuad);
		}

		if (textPainter_ && !node.label.empty()) {
			TextBlock lbl;
			lbl.text = node.label;
			lbl.attributes.colour = style_.labelColour;
			lbl.attributes.size = 12.5f;
			lbl.topLeft = glm::fvec2(sp.x - 64.0f, sp.y + r + 4.0f);
			lbl.bottomRight = glm::fvec2(sp.x + 64.0f, sp.y + r + 20.0f);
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
