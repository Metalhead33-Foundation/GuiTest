#include <Lotte/Gui/Controls/LteRadialMenu.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

constexpr float kTwoPi = 6.283185307179586f;

float normalizePositiveAngle(float angle) noexcept
{
	float a = std::fmod(angle, kTwoPi);
	if (a < 0.0f) {
		a += kTwoPi;
	}
	return a;
}

} // namespace

RadialMenu::RadialMenu()
{
	setFlag(true, WidgetStateFlag::Enabled);
	setHitTestMask(HitTestMask::circle());
	setHidden(true);
}

void RadialMenu::setItems(std::vector<RadialMenuItem> items)
{
	items_ = std::move(items);
	setHovered(-1);
}

void RadialMenu::setRadialMenuStyle(const RadialMenuStyle& value) noexcept
{
	style_ = value;
	style_.innerRadius = std::max(0.0f, style_.innerRadius);
	style_.outerRadius = std::max(style_.innerRadius + 1.0f, style_.outerRadius);
	style_.hoverExpand = std::max(0.0f, style_.hoverExpand);
	style_.deadzoneRatio = std::clamp(style_.deadzoneRatio, 0.0f, 0.95f);
	if (open_) {
		const float extent = style_.outerRadius + style_.hoverExpand;
		setPosition(center_ - glm::fvec2(extent), center_ + glm::fvec2(extent));
	}
}

void RadialMenu::openAt(glm::fvec2 center)
{
	center_ = center;
	const float extent = style_.outerRadius + style_.hoverExpand;
	setPosition(center_ - glm::fvec2(extent), center_ + glm::fvec2(extent));
	open_ = true;
	setHidden(false);
	setHovered(-1);
}

void RadialMenu::close()
{
	open_ = false;
	setHidden(true);
	setHovered(-1);
}

void RadialMenu::setHovered(int index)
{
	if (hoveredIndex_ == index) {
		return;
	}
	hoveredIndex_ = index;
	hoverChanged.emit(hoveredIndex_);
}

int RadialMenu::sliceAtAngle(float angleRadians) const noexcept
{
	if (items_.empty()) {
		return -1;
	}
	const float step = kTwoPi / float(items_.size());
	const float shifted = normalizePositiveAngle(angleRadians - (style_.startAngleRadians - step * 0.5f));
	const int index = std::clamp(static_cast<int>(shifted / step), 0, static_cast<int>(items_.size()) - 1);
	return index;
}

int RadialMenu::sliceAtPoint(const glm::fvec2& point) const noexcept
{
	if (items_.empty()) {
		return -1;
	}
	const glm::fvec2 d = point - center_;
	const float dist = std::sqrt(glm::dot(d, d));
	const float deadzone = style_.outerRadius * style_.deadzoneRatio;
	if (dist < deadzone) {
		return -1;
	}
	return sliceAtAngle(std::atan2(d.y, d.x));
}

int RadialMenu::setStickDirection(glm::fvec2 stick, float deadzone)
{
	const float dz = std::max(0.0f, deadzone);
	if (glm::dot(stick, stick) < dz * dz || items_.empty()) {
		setHovered(-1);
		return hoveredIndex_;
	}
	const int index = sliceAtAngle(std::atan2(stick.y, stick.x));
	setHovered(index);
	return hoveredIndex_;
}

bool RadialMenu::stepSelection(int delta)
{
	if (items_.empty() || delta == 0) {
		return false;
	}
	const int count = static_cast<int>(items_.size());
	int start = hoveredIndex_;
	if (start < 0 || start >= count) {
		start = delta > 0 ? -1 : 0;
	}
	for (int step = 1; step <= count; ++step) {
		const int idx = ((start + (delta > 0 ? step : -step)) % count + count) % count;
		if (items_[static_cast<std::size_t>(idx)].enabled) {
			setHovered(idx);
			return true;
		}
	}
	return false;
}

bool RadialMenu::confirmSelection()
{
	if (hoveredIndex_ < 0 || static_cast<std::size_t>(hoveredIndex_) >= items_.size()) {
		return false;
	}
	const std::size_t idx = static_cast<std::size_t>(hoveredIndex_);
	if (!items_[idx].enabled) {
		return false;
	}
	const RadialMenuItem copy = items_[idx];
	if (closeOnSelect_) {
		close();
	}
	itemSelected.emit(idx, copy);
	return true;
}

void RadialMenu::cancel()
{
	close();
	cancelled.emit();
}

bool RadialMenu::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
			 std::uint8_t clicks)
{
	(void)clicks;
	if (!isOpen() || state == 0) {
		return false;
	}
	if (button == 3) {
		cancel();
		return true;
	}
	if (button == 1) {
		const int idx = sliceAtPoint(offset);
		if (idx < 0) {
			cancel();
			return true;
		}
		setHovered(idx);
		return confirmSelection();
	}
	return false;
}

void RadialMenu::onPointerMove(const glm::fvec2& offset)
{
	if (!isOpen()) {
		return;
	}
	setHovered(sliceAtPoint(offset));
}

bool RadialMenu::keyPress(const KeyEvent& event)
{
	if (!isOpen() || !event.pressed) {
		return false;
	}
	switch (event.code) {
	case KeyCode::Left:
	case KeyCode::Up:
		return stepSelection(-1);
	case KeyCode::Right:
	case KeyCode::Down:
		return stepSelection(1);
	case KeyCode::Enter:
	case KeyCode::Space:
		return confirmSelection();
	case KeyCode::Escape:
		cancel();
		return true;
	default:
		return false;
	}
}

void RadialMenu::render(GuiRenderer& renderer)
{
	if (!isOpen() || items_.empty()) {
		return;
	}
	const float step = kTwoPi / float(items_.size());
	const float gap = std::min(std::max(0.0f, style_.gapRadians), step * 0.4f);

	for (std::size_t i = 0; i < items_.size(); ++i) {
		const RadialMenuItem& item = items_[i];
		const bool hovered = (static_cast<int>(i) == hoveredIndex_);
		const float sliceCenterAngle = style_.startAngleRadians + float(i) * step;
		const float sweep = step - gap;
		const float outerR = style_.outerRadius + (hovered && item.enabled ? style_.hoverExpand : 0.0f);

		SdfArc wedge;
		wedge.centre = center_;
		wedge.innerRadius = style_.innerRadius;
		wedge.outerRadius = outerR;
		wedge.startAngleRadians = sliceCenterAngle - sweep * 0.5f;
		wedge.sweepAngleRadians = sweep;
		wedge.borderWidth = 1.5f;
		if (!item.enabled) {
			wedge.fillColour = style_.sliceDisabledColour;
			wedge.borderColour = style_.borderColour;
		} else if (hovered) {
			wedge.fillColour = style_.sliceHoverColour;
			wedge.borderColour = item.accentColour;
		} else {
			wedge.fillColour = style_.sliceColour;
			wedge.borderColour = style_.borderColour;
		}
		renderer.render(wedge);

		if (item.icon.texture != 0) {
			const float midR = (style_.innerRadius + outerR) * 0.5f;
			const glm::fvec2 iconPos = center_
				+ glm::fvec2(std::cos(sliceCenterAngle), std::sin(sliceCenterAngle)) * midR;
			const float halfIcon = std::max(8.0f, (outerR - style_.innerRadius) * 0.25f);
			ColouredTexturedQuad iconQuad;
			iconQuad.topLeft = iconPos - glm::fvec2(halfIcon);
			iconQuad.bottomRight = iconPos + glm::fvec2(halfIcon);
			iconQuad.uv[0] = item.iconUv.first;
			iconQuad.uv[1] = item.iconUv.second;
			iconQuad.binding = item.icon;
			iconQuad.colour = item.enabled ? glm::fvec4(1.0f) : glm::fvec4(0.5f, 0.5f, 0.5f, 0.7f);
			renderer.render(iconQuad);
		}
	}

	SdfArc hub;
	hub.centre = center_;
	hub.innerRadius = 0.0f;
	hub.outerRadius = std::max(1.0f, style_.innerRadius - 3.0f);
	hub.sweepAngleRadians = kTwoPi;
	hub.fillColour = style_.centerColour;
	hub.borderWidth = 1.5f;
	hub.borderColour = (hoveredIndex_ >= 0 && static_cast<std::size_t>(hoveredIndex_) < items_.size())
		? items_[static_cast<std::size_t>(hoveredIndex_)].accentColour
		: style_.borderColour;
	renderer.render(hub);

	if (textPainter_ && hoveredIndex_ >= 0
		&& static_cast<std::size_t>(hoveredIndex_) < items_.size()) {
		TextBlock caption;
		caption.text = items_[static_cast<std::size_t>(hoveredIndex_)].label;
		caption.attributes.colour = style_.textColour;
		caption.attributes.size = 13.0f;
		caption.attributes.bold = true;
		caption.topLeft = center_ - glm::fvec2(style_.innerRadius - 6.0f, 12.0f);
		caption.bottomRight = center_ + glm::fvec2(style_.innerRadius - 6.0f, 12.0f);
		caption.align = LabelAlign::Centre;
		textPainter_(caption, renderer);
	}
}

} // namespace Gui
} // namespace Lotte
