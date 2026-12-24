#include "Lotte/Gui/Core/LteAnchorPanel.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <algorithm>
#include <optional>
#include <utility>

namespace Lotte {
namespace Gui {

AnchorPanel::AnchorPanel()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

int AnchorPanel::addChild(std::shared_ptr<Widget> widget, AnchorStyles anchors)
{
	Child child;
	child.widget = std::move(widget);
	child.anchors = anchors;
	if (child.widget) {
		child.widget->setParent(this);
	}
	captureMargins(child);
	childList.push_back(std::move(child));
	layout();
	return int(childList.size()) - 1;
}

bool AnchorPanel::removeChild(const Widget* widget)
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

void AnchorPanel::clear()
{
	for (Child& child : childList) {
		if (child.widget && child.widget->parent() == this) {
			child.widget->setParent(nullptr);
		}
	}
	childList.clear();
	pressedChild = nullptr;
}

void AnchorPanel::captureMargins(Child& child) const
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

void AnchorPanel::setChildAnchors(int index, AnchorStyles anchors)
{
	if (index < 0 || index >= int(childList.size())) {
		return;
	}
	Child& child = childList[std::size_t(index)];
	child.anchors = anchors;
	captureMargins(child);
	layout();
}

void AnchorPanel::recaptureMargins(int index)
{
	if (index < 0 || index >= int(childList.size())) {
		return;
	}
	captureMargins(childList[std::size_t(index)]);
	layout();
}

void AnchorPanel::place(const std::shared_ptr<Widget>& widget, const glm::fvec2& near,
						const glm::fvec2& far)
{
	if (!widget) {
		return;
	}
	if (widget->topLeft() != near || widget->bottomRight() != far) {
		widget->setPosition(near, far);
	}
}

void AnchorPanel::layout()
{
	if (layoutSuspended()) {
		return;
	}
	const glm::fvec2 panelMin = glm::min(topLeft(), bottomRight());
	const glm::fvec2 panelMax = glm::max(topLeft(), bottomRight());
	for (Child& child : childList) {
		if (!child.widget || child.widget->hidden()) {
			continue;
		}
		const glm::fvec2 childMin = glm::min(child.widget->topLeft(),
											 child.widget->bottomRight());
		const glm::fvec2 childMax = glm::max(child.widget->topLeft(),
											 child.widget->bottomRight());
		const glm::fvec2 extent = childMax - childMin;
		const bool left = hasAnchor(child.anchors, Anchor::Left);
		const bool right = hasAnchor(child.anchors, Anchor::Right);
		const bool top = hasAnchor(child.anchors, Anchor::Top);
		const bool bottom = hasAnchor(child.anchors, Anchor::Bottom);

		glm::fvec2 near = childMin;
		glm::fvec2 far = childMax;
		if (left && right) {
			near.x = panelMin.x + child.left;
			far.x = panelMax.x - child.right;
		} else if (left) {
			near.x = panelMin.x + child.left;
			far.x = near.x + extent.x;
		} else if (right) {
			far.x = panelMax.x - child.right;
			near.x = far.x - extent.x;
		}

		if (top && bottom) {
			near.y = panelMin.y + child.top;
			far.y = panelMax.y - child.bottom;
		} else if (top) {
			near.y = panelMin.y + child.top;
			far.y = near.y + extent.y;
		} else if (bottom) {
			far.y = panelMax.y - child.bottom;
			near.y = far.y - extent.y;
		}

		// A panel narrower than the two margins would invert the rectangle; clamping keeps the
		// child a widget instead of a negative-size nothing.
		far = glm::max(far, near);
		place(child.widget, near, far);
	}
}

Widget* AnchorPanel::childAt(const glm::fvec2& point) const
{
	for (auto child = childList.rbegin(); child != childList.rend(); ++child) {
		if (child->widget && !child->widget->hidden() && child->widget->contains(point)) {
			return child->widget.get();
		}
	}
	return nullptr;
}

bool AnchorPanel::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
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

void AnchorPanel::render(GuiRenderer& renderer)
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

void AnchorPanel::iterateOverChildren(const ChildIterator& iterator)
{
	for (const Child& child : childList) {
		if (child.widget) {
			iterator(*child.widget);
		}
	}
}

void AnchorPanel::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const Child& child : childList) {
		if (child.widget) {
			iterator(*child.widget);
		}
	}
}

} // namespace Gui
} // namespace Lotte

