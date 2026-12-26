#include "Lotte/Gui/Core/LteWidget.hpp"
#include <algorithm>
#include <vector>

namespace Lotte {
namespace Gui {

Widget::Widget() = default;

AccessibleInfo Widget::accessibleInfo() const
{
	AccessibleInfo info;
	info.role = accessibleRole();
	info.description = toolTip();
	if (hidden()) {
		info.states |= AccessibleStateFlag::Hidden;
	}
	if (!selectable() || getFlag(WidgetStateFlag::Enabled)) {
		// A display-only widget has no disabled state: its Enabled bit tracks nothing the user
		// could try to interact with, so reporting it as disabled would be noise.
		info.states |= AccessibleStateFlag::Enabled;
	}
	if (selectable()) {
		info.states |= AccessibleStateFlag::Focusable;
	}
	if (hasFocus()) {
		info.states |= AccessibleStateFlag::Focused;
	}
	if (hasError()) {
		// An invalid field says so in the state mask and carries the message a screen reader
		// announces; the help text stays the tooltip, the two are not the same sentence.
		info.states |= AccessibleStateFlag::Invalid;
		info.errorText = errorText();
	}
	return info;
}

bool Widget::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)row;
	(void)column;
	if (action == AccessibleAction::Activate) {
		return activate();
	}
	return false;
}

void Widget::setParent(Widget* newParent) noexcept
{
	parent_ = newParent;
	if (parent_ != nullptr) {
		captureAnchorMargins();
	}
}

void Widget::setAnchors(AnchorStyles value) noexcept
{
	anchorStyles = value;
	if (parent_ != nullptr) {
		captureAnchorMargins();
	} else {
		capturedAnchors = anchorStyles;
	}
}

void Widget::captureAnchorMargins()
{
	if (parent_ == nullptr) {
		anchorLeft = anchorTop = anchorRight = anchorBottom = 0.0f;
		capturedAnchors = anchorStyles;
		return;
	}
	const glm::fvec2 parentMin = glm::min(parent_->topLeft(), parent_->bottomRight());
	const glm::fvec2 parentMax = glm::max(parent_->topLeft(), parent_->bottomRight());
	const glm::fvec2 childMin = glm::min(topLeft(), bottomRight());
	const glm::fvec2 childMax = glm::max(topLeft(), bottomRight());
	anchorLeft = childMin.x - parentMin.x;
	anchorTop = childMin.y - parentMin.y;
	anchorRight = parentMax.x - childMax.x;
	anchorBottom = parentMax.y - childMax.y;
	capturedAnchors = anchorStyles;
}

bool Widget::getFlag(WidgetStateFlag flag) const noexcept
{
	return (state_ & static_cast<WidgetState>(flag)) != 0u;
}

void Widget::setFlag(bool enabled, WidgetStateFlag flag)
{
	const WidgetState bit = static_cast<WidgetState>(flag);
	changeState(enabled ? (state_ | bit) : (state_ & ~bit));
}

void Widget::setTopLeft(const glm::fvec2& newTopLeft)
{
	topLeft_ = newTopLeft;
	positionChanged(this, topLeft_, bottomRight_);
}

void Widget::setBottomRight(const glm::fvec2& newBottomRight)
{
	bottomRight_ = newBottomRight;
	positionChanged(this, topLeft_, bottomRight_);
}

void Widget::setPosition(const glm::fvec2& newTopLeft, const glm::fvec2& newBottomRight)
{
	topLeft_ = newTopLeft;
	bottomRight_ = newBottomRight;
	positionChanged(this, topLeft_, bottomRight_);
}

void Widget::setBounds(const glm::fvec2& position, const glm::fvec2& extent,
					   BoundsSpecified specified)
{
	glm::fvec2 minimum = topLeft_;
	glm::fvec2 maximum = bottomRight_;
	if (hasBoundsFlag(specified, BoundsSpecified::X)) {
		minimum.x = position.x;
	}
	if (hasBoundsFlag(specified, BoundsSpecified::Y)) {
		minimum.y = position.y;
	}
	if (hasBoundsFlag(specified, BoundsSpecified::Width)) {
		maximum.x = minimum.x + extent.x;
	}
	if (hasBoundsFlag(specified, BoundsSpecified::Height)) {
		maximum.y = minimum.y + extent.y;
	}
	setPosition(minimum, maximum);
}

glm::fvec2 Widget::preferredSize() const
{
	const glm::fvec2 origin = topLeft();
	glm::fvec2 extent = size();
	iterateOverChildren([&origin, &extent](const Renderable& child) {
		if (const auto* widget = dynamic_cast<const Widget*>(&child)) {
			// Ask the child what *it* wants, not only where it currently ends: a composite holding a
			// caption with a measurer should grow when the text grows, even if the child has not been
			// adjusted yet. A child with no content answer returns its current size, so a plain
			// absolute-positioned composite keeps the union behaviour it had.
			const glm::fvec2 wanted = widget->preferredSize();
			const glm::fvec2 far = (widget->topLeft() - origin) + wanted;
			extent = glm::max(extent, far);
		}
	});
	return glm::max(extent, glm::fvec2(0.0f));
}

void Widget::setAutoSize(bool value)
{
	autoSizeEnabled = value;
	if (autoSizeEnabled) {
		adjustSize();
	}
}

void Widget::adjustSize()
{
	setPosition(topLeft(), topLeft() + preferredSize());
}

void Widget::layout()
{
	if (hidden() || layoutSuspended()) {
		return;
	}
	std::vector<Widget*> children;
	iterateOverChildren([&children](Renderable& child) {
		if (auto* widget = dynamic_cast<Widget*>(&child)) {
			children.push_back(widget);
		}
	});
	if (children.empty()) {
		return;
	}

	const glm::fvec2 panelMin = glm::min(topLeft(), bottomRight());
	const glm::fvec2 panelMax = glm::max(topLeft(), bottomRight());
	float left = panelMin.x;
	float top = panelMin.y;
	float right = panelMax.x;
	float bottom = panelMax.y;
	const auto place = [](Widget* widget, const glm::fvec2& near, const glm::fvec2& far) {
		if (widget->topLeft() != near || widget->bottomRight() != far) {
			widget->setPosition(near, far);
		}
	};

	// 1. Edges consume the remaining rectangle in child order.
	for (Widget* child : children) {
		if (child == nullptr || child->hidden()) {
			continue;
		}
		const DockStyle dock = child->dock();
		if (dock == DockStyle::NoDock || dock == DockStyle::Fill) {
			continue;
		}
		const glm::fvec2 extent = glm::abs(child->size());
		switch (dock) {
		case DockStyle::Top: {
			const float thickness = std::min(
				child->dockSize() > 0.0f ? child->dockSize() : extent.y,
				std::max(bottom - top, 0.0f));
			place(child, glm::fvec2(left, top), glm::fvec2(right, top + thickness));
			top += thickness;
			break;
		}
		case DockStyle::Bottom: {
			const float thickness = std::min(
				child->dockSize() > 0.0f ? child->dockSize() : extent.y,
				std::max(bottom - top, 0.0f));
			place(child, glm::fvec2(left, bottom - thickness), glm::fvec2(right, bottom));
			bottom -= thickness;
			break;
		}
		case DockStyle::Left: {
			const float thickness = std::min(
				child->dockSize() > 0.0f ? child->dockSize() : extent.x,
				std::max(right - left, 0.0f));
			place(child, glm::fvec2(left, top), glm::fvec2(left + thickness, bottom));
			left += thickness;
			break;
		}
		case DockStyle::Right: {
			const float thickness = std::min(
				child->dockSize() > 0.0f ? child->dockSize() : extent.x,
				std::max(right - left, 0.0f));
			place(child, glm::fvec2(right - thickness, top), glm::fvec2(right, bottom));
			right -= thickness;
			break;
		}
		case DockStyle::Fill:
		case DockStyle::NoDock:
			break;
		}
	}

	// 2. Fill is the page and takes what is left.
	for (Widget* child : children) {
		if (child != nullptr && !child->hidden() && child->dock() == DockStyle::Fill) {
			place(child, glm::fvec2(left, top), glm::fvec2(right, bottom));
		}
	}

	// 3. Anchors use the full parent rectangle; manual children are left alone.
	for (Widget* child : children) {
		if (child == nullptr || child->hidden() || child->dock() != DockStyle::NoDock) {
			continue;
		}
		const AnchorStyles anchors = child->anchors();
		if (anchors == 0) {
			continue;
		}
		if (child->capturedAnchors != anchors) {
			child->captureAnchorMargins();
		}
		const glm::fvec2 childMin = glm::min(child->topLeft(), child->bottomRight());
		const glm::fvec2 childMax = glm::max(child->topLeft(), child->bottomRight());
		const glm::fvec2 extent = childMax - childMin;
		const bool leftAnchor = hasAnchor(anchors, Anchor::Left);
		const bool rightAnchor = hasAnchor(anchors, Anchor::Right);
		const bool topAnchor = hasAnchor(anchors, Anchor::Top);
		const bool bottomAnchor = hasAnchor(anchors, Anchor::Bottom);
		glm::fvec2 near = childMin;
		glm::fvec2 far = childMax;
		if (leftAnchor && rightAnchor) {
			near.x = panelMin.x + child->anchorLeft;
			far.x = panelMax.x - child->anchorRight;
		} else if (leftAnchor) {
			near.x = panelMin.x + child->anchorLeft;
			far.x = near.x + extent.x;
		} else if (rightAnchor) {
			far.x = panelMax.x - child->anchorRight;
			near.x = far.x - extent.x;
		}
		if (topAnchor && bottomAnchor) {
			near.y = panelMin.y + child->anchorTop;
			far.y = panelMax.y - child->anchorBottom;
		} else if (topAnchor) {
			near.y = panelMin.y + child->anchorTop;
			far.y = near.y + extent.y;
		} else if (bottomAnchor) {
			far.y = panelMax.y - child->anchorBottom;
			near.y = far.y - extent.y;
		}
		place(child, near, glm::max(far, near));
	}
}

void Widget::setOpacity(float value) noexcept
{
	opacity_ = std::clamp(value, 0.0f, 1.0f);
}

float Widget::effectiveOpacity() const noexcept
{
	float result = opacity_;
	for (const Widget* node = parent_; node != nullptr; node = node->parent_) {
		result *= node->opacity_;
	}
	return result;
}

glm::fvec4 Widget::effectiveTint() const noexcept
{
	glm::fvec4 result = tint_;
	result.a *= opacity_;
	for (const Widget* node = parent_; node != nullptr; node = node->parent_) {
		result *= node->tint_;
		result.a *= node->opacity_;
	}
	return result;
}

bool Widget::hasTransform() const noexcept
{
	for (const Widget* node = this; node != nullptr; node = node->parent_) {
		if (!node->transform_.isIdentity()) {
			return true;
		}
	}
	return false;
}

glm::fmat3 Widget::localMatrix() const noexcept
{
	if (transform_.isIdentity()) {
		return glm::fmat3(1.0f);
	}
	const glm::fvec2 minimum = glm::min(topLeft_, bottomRight_);
	const glm::fvec2 maximum = glm::max(topLeft_, bottomRight_);
	const glm::fvec2 pivotPoint = minimum + (maximum - minimum) * transform_.pivot;
	return transform_.matrix(pivotPoint);
}

glm::fmat3 Widget::worldMatrix() const noexcept
{
	if (parent_ == nullptr) {
		return localMatrix();
	}
	return parent_->worldMatrix() * localMatrix();
}

bool Widget::contains(const glm::fvec2& point) const noexcept
{
	glm::fvec2 testPoint = point;
	if (hasTransform()) {
		glm::fmat3 inv(1.0f);
		if (!GuiTransform2D::tryInvert(worldMatrix(), inv)) {
			return false;
		}
		testPoint = GuiTransform2D::transformPoint(inv, point);
	}
	const glm::fvec2 minimum = glm::min(topLeft_, bottomRight_);
	const glm::fvec2 maximum = glm::max(topLeft_, bottomRight_);
	if (testPoint.x < minimum.x || testPoint.x > maximum.x
		|| testPoint.y < minimum.y || testPoint.y > maximum.y) {
		return false;
	}
	if (hitTestMask_.kind != HitTestShapeKind::Rectangle) {
		return hitTestMask_.hitTest(testPoint - minimum, maximum - minimum);
	}
	return true;
}

void Widget::onPointerMove(const glm::fvec2& offset)
{
	(void)offset;
}

void Widget::changeState(WidgetState newState)
{
	if (state_ == newState) return;
	const WidgetState oldState = state_;
	state_ = newState;
	stateChanged(this, oldState, newState);
}

void Widget::setFocused(bool value)
{
	if (hasFocus() == value) {
		return;
	}
	onFocusChanged(value);
}

void Widget::onFocusChanged(bool focused)
{
	setFlag(focused, WidgetStateFlag::Focused);
}

} // namespace Gui
} // namespace Lotte
