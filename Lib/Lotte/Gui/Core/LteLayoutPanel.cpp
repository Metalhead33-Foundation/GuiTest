#include "Lotte/Gui/Core/LteLayoutPanel.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <algorithm>
#include <optional>
#include <utility>

namespace Lotte {
namespace Gui {

LayoutPanel::LayoutPanel()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

int LayoutPanel::addChild(std::shared_ptr<Widget> widget)
{
	Child child;
	child.widget = std::move(widget);
	if (child.widget) {
		child.widget->setParent(this);
		child.capturedAnchors = child.widget->anchors();
	}
	captureMargins(child);
	childList.push_back(std::move(child));
	layout();
	return int(childList.size()) - 1;
}

bool LayoutPanel::removeChild(const Widget* widget)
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

void LayoutPanel::clear()
{
	for (Child& child : childList) {
		if (child.widget && child.widget->parent() == this) {
			child.widget->setParent(nullptr);
		}
	}
	childList.clear();
	pressedChild = nullptr;
}

void LayoutPanel::captureMargins(Child& child) const
{
	if (!child.widget) {
		child.left = child.top = child.right = child.bottom = 0.0f;
		return;
	}
	const glm::fvec2 panelMin = glm::min(topLeft(), bottomRight());
	const glm::fvec2 panelMax = glm::max(topLeft(), bottomRight());
	const glm::fvec2 childMin = glm::min(child.widget->topLeft(), child.widget->bottomRight());
	const glm::fvec2 childMax = glm::max(child.widget->topLeft(), child.widget->bottomRight());
	child.left = childMin.x - panelMin.x;
	child.top = childMin.y - panelMin.y;
	child.right = panelMax.x - childMax.x;
	child.bottom = panelMax.y - childMax.y;
}

void LayoutPanel::recaptureMargins(int index)
{
	if (index < 0 || index >= int(childList.size())) {
		return;
	}
	Child& child = childList[std::size_t(index)];
	child.capturedAnchors = child.widget ? child.widget->anchors() : 0;
	captureMargins(child);
	layout();
}

void LayoutPanel::place(const std::shared_ptr<Widget>& widget, const glm::fvec2& near,
						const glm::fvec2& far)
{
	if (!widget) {
		return;
	}
	if (widget->topLeft() != near || widget->bottomRight() != far) {
		widget->setPosition(near, far);
	}
}

void LayoutPanel::layout()
{
	if (layoutSuspended()) {
		return;
	}
	const glm::fvec2 panelMin = glm::min(topLeft(), bottomRight());
	const glm::fvec2 panelMax = glm::max(topLeft(), bottomRight());
	float left = panelMin.x;
	float top = panelMin.y;
	float right = panelMax.x;
	float bottom = panelMax.y;

	// 1. Edges consume the remaining rectangle in insertion order.
	for (const Child& child : childList) {
		Widget* widget = child.widget.get();
		if (widget == nullptr || widget->hidden()) {
			continue;
		}
		const DockStyle dock = widget->dock();
		if (dock == DockStyle::NoDock || dock == DockStyle::Fill) {
			continue;
		}
		const glm::fvec2 extent = glm::abs(widget->size());
		switch (dock) {
		case DockStyle::Top: {
			const float thickness = std::min(
				widget->dockSize() > 0.0f ? widget->dockSize() : extent.y,
				std::max(bottom - top, 0.0f));
			place(child.widget, glm::fvec2(left, top), glm::fvec2(right, top + thickness));
			top += thickness;
			break;
		}
		case DockStyle::Bottom: {
			const float thickness = std::min(
				widget->dockSize() > 0.0f ? widget->dockSize() : extent.y,
				std::max(bottom - top, 0.0f));
			place(child.widget, glm::fvec2(left, bottom - thickness),
				  glm::fvec2(right, bottom));
			bottom -= thickness;
			break;
		}
		case DockStyle::Left: {
			const float thickness = std::min(
				widget->dockSize() > 0.0f ? widget->dockSize() : extent.x,
				std::max(right - left, 0.0f));
			place(child.widget, glm::fvec2(left, top), glm::fvec2(left + thickness, bottom));
			left += thickness;
			break;
		}
		case DockStyle::Right: {
			const float thickness = std::min(
				widget->dockSize() > 0.0f ? widget->dockSize() : extent.x,
				std::max(right - left, 0.0f));
			place(child.widget, glm::fvec2(right - thickness, top),
				  glm::fvec2(right, bottom));
			right -= thickness;
			break;
		}
		case DockStyle::Fill:
		case DockStyle::NoDock:
			break;
		}
	}

	// 2. Fill children are the page and take what is left, whatever their insertion order.
	for (const Child& child : childList) {
		Widget* widget = child.widget.get();
		if (widget == nullptr || widget->hidden() || widget->dock() != DockStyle::Fill) {
			continue;
		}
		place(child.widget, glm::fvec2(left, top), glm::fvec2(right, bottom));
	}

	// 3. Anchors and manual children use the full panel rectangle, not the docked leftover.
	for (Child& child : childList) {
		Widget* widget = child.widget.get();
		if (widget == nullptr || widget->hidden() || widget->dock() != DockStyle::NoDock) {
			continue;
		}
		const AnchorStyles anchors = widget->anchors();
		if (anchors == 0) {
			continue;
		}
		if (anchors != child.capturedAnchors) {
			child.capturedAnchors = anchors;
			captureMargins(child);
		}
		const glm::fvec2 childMin = glm::min(widget->topLeft(), widget->bottomRight());
		const glm::fvec2 childMax = glm::max(widget->topLeft(), widget->bottomRight());
		const glm::fvec2 extent = childMax - childMin;
		const bool leftAnchor = hasAnchor(anchors, Anchor::Left);
		const bool rightAnchor = hasAnchor(anchors, Anchor::Right);
		const bool topAnchor = hasAnchor(anchors, Anchor::Top);
		const bool bottomAnchor = hasAnchor(anchors, Anchor::Bottom);
		glm::fvec2 near = childMin;
		glm::fvec2 far = childMax;
		if (leftAnchor && rightAnchor) {
			near.x = panelMin.x + child.left;
			far.x = panelMax.x - child.right;
		} else if (leftAnchor) {
			near.x = panelMin.x + child.left;
			far.x = near.x + extent.x;
		} else if (rightAnchor) {
			far.x = panelMax.x - child.right;
			near.x = far.x - extent.x;
		}
		if (topAnchor && bottomAnchor) {
			near.y = panelMin.y + child.top;
			far.y = panelMax.y - child.bottom;
		} else if (topAnchor) {
			near.y = panelMin.y + child.top;
			far.y = near.y + extent.y;
		} else if (bottomAnchor) {
			far.y = panelMax.y - child.bottom;
			near.y = far.y - extent.y;
		}
		far = glm::max(far, near);
		place(child.widget, near, far);
	}
}

Widget* LayoutPanel::childAt(const glm::fvec2& point) const
{
	for (auto child = childList.rbegin(); child != childList.rend(); ++child) {
		if (child->widget && !child->widget->hidden() && child->widget->contains(point)) {
			return child->widget.get();
		}
	}
	return nullptr;
}

glm::fvec2 LayoutPanel::preferredSize() const
{
	float width = 0.0f;
	float height = 0.0f;
	for (const Child& child : childList) {
		const Widget* widget = child.widget.get();
		if (widget == nullptr || widget->hidden()) {
			continue;
		}
		const DockStyle dock = widget->dock();
		const glm::fvec2 wanted = widget->preferredSize();
		const glm::fvec2 extent = glm::abs(widget->size());
		switch (dock) {
		case DockStyle::Top:
		case DockStyle::Bottom:
			height += widget->dockSize() > 0.0f ? widget->dockSize() : wanted.y;
			width = std::max(width, wanted.x);
			break;
		case DockStyle::Left:
		case DockStyle::Right:
			width += widget->dockSize() > 0.0f ? widget->dockSize() : wanted.x;
			height = std::max(height, wanted.y);
			break;
		case DockStyle::Fill:
		case DockStyle::NoDock:
			width = std::max(width, widget->dockSize() > 0.0f
				? widget->dockSize() : std::max(wanted.x, extent.x));
			height = std::max(height, wanted.y);
			break;
		}
	}
	return glm::max(glm::fvec2(width, height), glm::fvec2(0.0f));
}


bool LayoutPanel::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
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
			setFlag<WidgetStateFlag::Clicked>(true);
		}
		return used;
	}
	return false;
}

void LayoutPanel::render(GuiRenderer& renderer)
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
		if (const std::optional<ThemeSkin> skin = themedTheme->skin(ThemeElement::Panel, state())) {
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

void LayoutPanel::iterateOverChildren(const ChildIterator& iterator)
{
	for (const Child& child : childList) {
		if (child.widget) {
			iterator(*child.widget);
		}
	}
}

void LayoutPanel::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const Child& child : childList) {
		if (child.widget) {
			iterator(*child.widget);
		}
	}
}

} // namespace Gui
} // namespace Lotte


