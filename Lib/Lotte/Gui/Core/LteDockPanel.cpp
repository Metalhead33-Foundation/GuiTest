#include "Lotte/Gui/Core/LteDockPanel.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace Lotte {
namespace Gui {

DockPanel::DockPanel()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

int DockPanel::addChild(std::shared_ptr<Widget> widget, DockStyle dock, float size)
{
	if (widget) {
		widget->setParent(this);
	}
	childList.push_back(Child { std::move(widget), dock, size });
	layout();
	return int(childList.size()) - 1;
}

bool DockPanel::removeChild(const Widget* widget)
{
	const auto found = std::find_if(childList.begin(), childList.end(),
		[widget](const Child& child) { return child.widget.get() == widget; });
	if (found == childList.end()) {
		return false;
	}
	if (found->widget && found->widget->parent() == this) {
		found->widget->setParent(nullptr);
	}
	if (pressedChild == widget) {
		pressedChild = nullptr;
	}
	childList.erase(found);
	layout();
	return true;
}

void DockPanel::clear()
{
	for (Child& child : childList) {
		if (child.widget && child.widget->parent() == this) {
			child.widget->setParent(nullptr);
		}
	}
	childList.clear();
	pressedChild = nullptr;
}

void DockPanel::setChildDock(int index, DockStyle dock)
{
	if (index < 0 || index >= int(childList.size())) {
		return;
	}
	childList[std::size_t(index)].dock = dock;
	layout();
}

void DockPanel::setChildSize(int index, float size)
{
	if (index < 0 || index >= int(childList.size())) {
		return;
	}
	childList[std::size_t(index)].size = std::max(size, 0.0f);
	layout();
}

void DockPanel::setPadding(glm::fvec2 padding)
{
	style.padding = glm::max(padding, glm::fvec2(0.0f));
	layout();
}

void DockPanel::setDockPanelStyle(const DockPanelStyle& value)
{
	style = value;
	style.padding = glm::max(style.padding, glm::fvec2(0.0f));
	layout();
}

void DockPanel::place(const std::shared_ptr<Widget>& widget, const glm::fvec2& near,
					  const glm::fvec2& far)
{
	if (!widget) {
		return;
	}
	// `setPosition` emits unconditionally; a dock panel lays out on every render, so an unchanged
	// child must not broadcast a fake geometry change every frame.
	if (widget->topLeft() != near || widget->bottomRight() != far) {
		widget->setPosition(near, far);
	}
}

void DockPanel::layout()
{
	if (layoutSuspended()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec2 padding = glm::max(style.padding, glm::fvec2(0.0f));
	float left = minimum.x + padding.x;
	float top = minimum.y + padding.y;
	float right = std::max(maximum.x - padding.x, left);
	float bottom = std::max(maximum.y - padding.y, top);

	// Edges first, in insertion order; Fill is the page and goes last whatever its insertion order.
	for (const Child& child : childList) {
		if (!child.widget || child.widget->hidden()) {
			continue;
		}
		const glm::fvec2 extent = glm::abs(child.widget->size());
		switch (child.dock) {
		case DockStyle::Top: {
			const float thickness = std::min(child.size > 0.0f ? child.size : extent.y,
											 std::max(bottom - top, 0.0f));
			place(child.widget, glm::fvec2(left, top), glm::fvec2(right, top + thickness));
			top += thickness;
			break;
		}
		case DockStyle::Bottom: {
			const float thickness = std::min(child.size > 0.0f ? child.size : extent.y,
											 std::max(bottom - top, 0.0f));
			place(child.widget, glm::fvec2(left, bottom - thickness), glm::fvec2(right, bottom));
			bottom -= thickness;
			break;
		}
		case DockStyle::Left: {
			const float thickness = std::min(child.size > 0.0f ? child.size : extent.x,
											 std::max(right - left, 0.0f));
			place(child.widget, glm::fvec2(left, top), glm::fvec2(left + thickness, bottom));
			left += thickness;
			break;
		}
		case DockStyle::Right: {
			const float thickness = std::min(child.size > 0.0f ? child.size : extent.x,
											 std::max(right - left, 0.0f));
			place(child.widget, glm::fvec2(right - thickness, top), glm::fvec2(right, bottom));
			right -= thickness;
			break;
		}
		case DockStyle::Fill:
		case DockStyle::NoDock:
			break;
		}
	}
	for (const Child& child : childList) {
		if (!child.widget || child.widget->hidden() || child.dock != DockStyle::Fill) {
			continue;
		}
		place(child.widget, glm::fvec2(left, top), glm::fvec2(right, bottom));
	}
}

WidgetState DockPanel::backgroundState() const noexcept
{
	return state();
}

Widget* DockPanel::childAt(const glm::fvec2& point) const
{
	// The render list paints insertion order, so the last child is on top; the press follows.
	for (auto child = childList.rbegin(); child != childList.rend(); ++child) {
		if (child->widget && !child->widget->hidden() && child->widget->contains(point)) {
			return child->widget.get();
		}
	}
	return nullptr;
}

bool DockPanel::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						std::uint8_t clicks)
{
	layout();
	const glm::fvec2 point = topLeft() + offset;
	if (state == 0) {
		Widget* target = pressedChild;
		pressedChild = nullptr;
		if (target != nullptr) {
			setFlag<WidgetStateFlag::Clicked>(false);
			return target->onClick(point - target->topLeft(), button, 0, clicks);
		}
		return false;
	}
	pressedChild = childAt(point);
	if (pressedChild != nullptr) {
		const bool used = pressedChild->onClick(point - pressedChild->topLeft(), button, state,
											   clicks);
		if (used) {
			// Remember the gesture so the scene delivers a release that lands outside the panel.
			setFlag<WidgetStateFlag::Clicked>(true);
		}
		return used;
	}
	return false;
}

void DockPanel::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	layout();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}
	bool skinDrawn = false;
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin =
				themedTheme->skin(ThemeElement::Panel, backgroundState())) {
			if (skin->binding.texture != 0u) {
				drawSkin(renderer, *skin, minimum, maximum, glm::fvec4(1.0f),
						 clampedBorders(*skin, size()));
				skinDrawn = true;
			}
		}
	}
	if (!skinDrawn && style.drawBackground) {
		ColouredQuad quad;
		quad.topLeft = minimum;
		quad.bottomRight = maximum;
		quad.colour = style.background;
		renderer.render(quad);
	}
}

void DockPanel::iterateOverChildren(const ChildIterator& iterator)
{
	for (const Child& child : childList) {
		if (child.widget) {
			iterator(*child.widget);
		}
	}
}

void DockPanel::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const Child& child : childList) {
		if (child.widget) {
			iterator(*child.widget);
		}
	}
}

} // namespace Gui
} // namespace Lotte

