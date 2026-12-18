#include "Lotte/Gui/Controls/LteSplitter.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <cstdio>

namespace Lotte {
namespace Gui {

namespace {

/** @brief The bit a state flag stands for, so a mask can be built without a new operator. */
constexpr WidgetState bit(WidgetStateFlag flag) noexcept
{
	return static_cast<WidgetState>(flag);
}

/** @brief A rectangle from four edges, normalised so it can be drawn as a quad. */
Gfx::PixelRect rectBetween(const glm::fvec2& topLeft, const glm::fvec2& bottomRight) noexcept
{
	const glm::fvec2 minimum = glm::min(topLeft, bottomRight);
	const glm::fvec2 maximum = glm::max(topLeft, bottomRight);
	return Gfx::PixelRect { minimum.x, minimum.y, maximum.x - minimum.x, maximum.y - minimum.y };
}

/** @brief True when @p point lies inside @p rect, edges included. */
bool rectContains(const Gfx::PixelRect& rect, const glm::fvec2& point) noexcept
{
	return point.x >= rect.x && point.x <= rect.x + rect.width && point.y >= rect.y
		&& point.y <= rect.y + rect.height;
}

} // namespace

Splitter::Splitter()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

void Splitter::setPanes(std::shared_ptr<Widget> first, std::shared_ptr<Widget> second)
{
	panes[0] = std::move(first);
	panes[1] = std::move(second);
	pressedPane = nullptr;
	layout();
}

void Splitter::setOrientation(SplitOrientation value)
{
	if (split == value) {
		return;
	}
	split = value;
	layout();
}

void Splitter::setSplitPosition(float value)
{
	applyPosition(value, true);
}

float Splitter::splitPosition() const
{
	return geometry().position;
}

void Splitter::setSplitRatio(float ratio)
{
	const Geometry g = geometry();
	const float span = std::max(g.total - g.thickness, 0.0f);
	applyPosition(span * std::clamp(ratio, 0.0f, 1.0f), true);
}

float Splitter::splitRatio() const
{
	const Geometry g = geometry();
	const float span = std::max(g.total - g.thickness, 0.0f);
	return span > 0.0f ? g.position / span : 0.0f;
}

void Splitter::setMinimumSize(float value)
{
	style.minSize = std::max(value, 0.0f);
	layout();
}

void Splitter::setMinimumExtra(float value)
{
	style.minExtra = std::max(value, 0.0f);
	layout();
}

void Splitter::setDividerThickness(float value)
{
	style.dividerThickness = std::max(value, 0.0f);
	layout();
}

void Splitter::setSplitterStyle(const SplitterStyle& value)
{
	style = value;
	style.dividerThickness = std::max(style.dividerThickness, 0.0f);
	style.minSize = std::max(style.minSize, 0.0f);
	style.minExtra = std::max(style.minExtra, 0.0f);
	style.keyboardStep = std::max(style.keyboardStep, 1.0f);
	layout();
}

Splitter::Geometry Splitter::geometry() const
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	Geometry result;
	result.total = split == SplitOrientation::Vertical ? std::max(maximum.x - minimum.x, 0.0f)
														: std::max(maximum.y - minimum.y, 0.0f);
	result.thickness = std::min(std::max(style.dividerThickness, 0.0f), result.total);
	const float maximumPosition =
		std::max(result.total - result.thickness - std::max(style.minExtra, 0.0f), 0.0f);
	const float minimumPosition = std::min(std::max(style.minSize, 0.0f), maximumPosition);
	const float requested = positionSet ? position : (result.total - result.thickness) * 0.5f;
	result.position = std::clamp(requested, minimumPosition, maximumPosition);
	return result;
}

void Splitter::layout()
{
	if (layoutSuspended()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	Geometry g = geometry();
	if (!positionSet) {
		// First *sized* layout: centre the divider. After that the pixel position is the user's, so
		// a resize clamps it instead of re-centring a pane they chose. A style or a panes call made
		// while the widget still has no extent must not count as that first layout.
		position = g.position;
		if (g.total > 0.0f) {
			positionSet = true;
		}
	} else {
		position = g.position;
	}
	g = geometry();
	const bool vertical = split == SplitOrientation::Vertical;
	const glm::fvec2 firstMinimum = minimum;
	const glm::fvec2 firstMaximum = vertical ? glm::fvec2(minimum.x + g.position, maximum.y)
											 : glm::fvec2(maximum.x, minimum.y + g.position);
	const glm::fvec2 secondMinimum =
		vertical ? glm::fvec2(minimum.x + g.position + g.thickness, minimum.y)
				 : glm::fvec2(minimum.x, minimum.y + g.position + g.thickness);
	const glm::fvec2 secondMaximum = maximum;
	const auto place = [](const std::shared_ptr<Widget>& pane, const glm::fvec2& near,
						  const glm::fvec2& far) {
		if (!pane) {
			return;
		}
		// `setPosition` emits unconditionally; a splitter lays out on every render, so a pane that
		// has not moved must not broadcast a fake geometry change every frame.
		if (pane->topLeft() != near || pane->bottomRight() != far) {
			pane->setPosition(near, far);
		}
	};
	place(panes[0], firstMinimum, firstMaximum);
	place(panes[1], secondMinimum, secondMaximum);
}

Gfx::PixelRect Splitter::paneRect(int index) const
{
	const Geometry g = geometry();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (index == 0) {
		const glm::fvec2 near = split == SplitOrientation::Vertical
			? glm::fvec2(minimum.x + g.position, maximum.y)
			: glm::fvec2(maximum.x, minimum.y + g.position);
		return rectBetween(minimum, near);
	}
	if (index == 1) {
		const glm::fvec2 far = split == SplitOrientation::Vertical
			? glm::fvec2(minimum.x + g.position + g.thickness, minimum.y)
			: glm::fvec2(minimum.x, minimum.y + g.position + g.thickness);
		return rectBetween(far, maximum);
	}
	return Gfx::PixelRect {};
}

Gfx::PixelRect Splitter::dividerRect() const
{
	const Geometry g = geometry();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (split == SplitOrientation::Vertical) {
		return Gfx::PixelRect { minimum.x + g.position, minimum.y, g.thickness,
			std::max(maximum.y - minimum.y, 0.0f) };
	}
	return Gfx::PixelRect { minimum.x, minimum.y + g.position,
		std::max(maximum.x - minimum.x, 0.0f), g.thickness };
}

float Splitter::axisOf(const glm::fvec2& point) const noexcept
{
	return split == SplitOrientation::Vertical ? point.x : point.y;
}

void Splitter::applyPosition(float value, bool notify)
{
	const float before = splitPosition();
	positionSet = true;
	position = value;
	layout();
	const float after = splitPosition();
	if (notify && after != before) {
		splitPositionChanged(this, after);
	}
}

Widget* Splitter::paneAt(const glm::fvec2& point) const
{
	// The second pane is painted after the first; if a caller overlaps them, the top one owns the
	// press, like every other container here.
	for (int index = 1; index >= 0; --index) {
		if (panes[index] && !panes[index]->hidden() && panes[index]->contains(point)) {
			return panes[index].get();
		}
	}
	return nullptr;
}

WidgetState Splitter::dividerState() const noexcept
{
	// `state()`'s InMouseFocus means "somewhere inside the splitter", which is true over a pane as
	// well; the divider's own hover is the narrower fact a skin should see.
	WidgetState bits = state() & ~(bit(WidgetStateFlag::InMouseFocus)
		| bit(WidgetStateFlag::Clicked));
	const bool hovered = dividerHover && getFlag(WidgetStateFlag::InMouseFocus);
	if (hovered || dragging) {
		bits |= bit(WidgetStateFlag::InMouseFocus);
	}
	if (dragging) {
		bits |= bit(WidgetStateFlag::Clicked);
	}
	return bits;
}

bool Splitter::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	if (hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	layout();
	const glm::fvec2 point = topLeft() + offset;
	if (state != 0) {
		pressedPane = nullptr;
		if (rectContains(dividerRect(), point)) {
			dragging = true;
			dividerHover = true;
			dragStartAxis = axisOf(point);
			dragStartPosition = splitPosition();
			setFlag<WidgetStateFlag::Clicked>(true);
			return true;
		}
		pressedPane = paneAt(point);
		if (pressedPane != nullptr) {
			// The pane gets the press in its own coordinates; the splitter does not paint over it.
			const bool used = pressedPane->onClick(point - pressedPane->topLeft(), button, state,
												  clicks);
			if (used) {
				// Mark the gesture as ours so the scene delivers a release that lands *outside* the
				// splitter as well; the pane behind a drag then still sees the end of it.
				setFlag<WidgetStateFlag::Clicked>(true);
			}
			return used;
		}
		return false;
	}
	if (dragging) {
		dragging = false;
		setFlag<WidgetStateFlag::Clicked>(false);
		return true;
	}
	Widget* target = pressedPane;
	pressedPane = nullptr;
	if (target != nullptr) {
		setFlag<WidgetStateFlag::Clicked>(false);
		return target->onClick(point - target->topLeft(), button, 0, clicks);
	}
	if (getFlag(WidgetStateFlag::Clicked)) {
		setFlag<WidgetStateFlag::Clicked>(false);
	}
	return false;
}

void Splitter::onPointerMove(const glm::fvec2& offset)
{
	if (hidden()) {
		return;
	}
	layout();
	const glm::fvec2 point = topLeft() + offset;
	if (dragging) {
		// The grab offset is preserved: the divider moves by the pointer's delta, not to the pointer.
		applyPosition(dragStartPosition + (axisOf(point) - dragStartAxis), true);
		dividerHover = true;
		return;
	}
	if (!contains(point)) {
		dividerHover = false;
		return;
	}
	dividerHover = rectContains(dividerRect(), point);
}

bool Splitter::keyPress(const KeyEvent& event)
{
	if (!event.pressed || hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	const float step = std::max(style.keyboardStep, 1.0f)
		* (hasModifier(event.modifiers, KeyModifier::Shift) ? 4.0f : 1.0f);
	const bool vertical = split == SplitOrientation::Vertical;
	switch (event.code) {
	case KeyCode::Left:
		if (!vertical) return false;
		applyPosition(splitPosition() - step, true);
		return true;
	case KeyCode::Right:
		if (!vertical) return false;
		applyPosition(splitPosition() + step, true);
		return true;
	case KeyCode::Up:
		if (vertical) return false;
		applyPosition(splitPosition() - step, true);
		return true;
	case KeyCode::Down:
		if (vertical) return false;
		applyPosition(splitPosition() + step, true);
		return true;
	case KeyCode::Home:
		applyPosition(0.0f, true);
		return true;
	case KeyCode::End:
		applyPosition(1.0e9f, true);
		return true;
	default:
		return false;
	}
}


void Splitter::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	layout();
	const Gfx::PixelRect rect = dividerRect();
	if (rect.width <= 0.0f || rect.height <= 0.0f) {
		return;
	}
	const glm::fvec2 topLeft(rect.x, rect.y);
	const glm::fvec2 bottomRight(rect.x + rect.width, rect.y + rect.height);
	const auto flat = [&renderer](const glm::fvec2& near, const glm::fvec2& far,
								  const glm::fvec4& colour) {
		ColouredQuad quad;
		quad.topLeft = near;
		quad.bottomRight = far;
		quad.colour = colour;
		renderer.render(quad);
	};
	bool skinDrawn = false;
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin =
				themedTheme->skin(ThemeElement::Panel, dividerState())) {
			if (skin->binding.texture != 0u) {
				drawSkin(renderer, *skin, topLeft, bottomRight, glm::fvec4(1.0f),
						 clampedBorders(*skin, size()));
				skinDrawn = true;
			}
		}
	}
	if (!skinDrawn) {
		const bool hovered = dividerHover && getFlag(WidgetStateFlag::InMouseFocus);
		flat(topLeft, bottomRight, dragging ? style.dividerActive
			: (hovered ? style.dividerHover : style.divider));
	}

	// Three dots along the divider's length, centred across its thickness. They are the only grip
	// the divider has; a theme may replace the band, but a grip that vanishes is a usability bug,
	// so the dots are drawn in the fallback colour in either case.
	const float along = std::max(style.gripSpread, 0.0f);
	const float dot = std::min(std::max(style.gripThickness, 1.0f),
		std::min(rect.width, rect.height));
	if (dot >= 1.0f) {
		const glm::fvec2 centre(rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f);
		for (int index = -1; index <= 1; ++index) {
			const float offset = along * 0.5f * float(index);
			const glm::fvec2 near = split == SplitOrientation::Vertical
				? glm::fvec2(centre.x, centre.y + offset)
				: glm::fvec2(centre.x + offset, centre.y);
			flat(glm::fvec2(near.x - dot * 0.5f, near.y - dot * 0.5f),
				 glm::fvec2(near.x + dot * 0.5f, near.y + dot * 0.5f), style.grip);
		}
	}
}

void Splitter::iterateOverChildren(const ChildIterator& iterator)
{
	for (const std::shared_ptr<Widget>& pane : panes) {
		if (pane) {
			iterator(*pane);
		}
	}
}

void Splitter::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const std::shared_ptr<Widget>& pane : panes) {
		if (pane) {
			iterator(*pane);
		}
	}
}

AccessibleRole Splitter::accessibleRole() const noexcept
{
	return AccessibleRole::Splitter;
}

AccessibleInfo Splitter::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	char text[32] {};
	std::snprintf(text, sizeof(text), "%.2f", splitRatio());
	info.value = text;
	info.actions.push_back(AccessibleAction::Increment);
	info.actions.push_back(AccessibleAction::Decrement);
	return info;
}

bool Splitter::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)row;
	(void)column;
	if (action == AccessibleAction::Increment || action == AccessibleAction::Decrement) {
		const float delta = style.keyboardStep > 0.0f ? style.keyboardStep : 8.0f;
		setSplitPosition(splitPosition() + (action == AccessibleAction::Increment ? delta : -delta));
		return true;
	}
	return Widget::performAccessibleAction(action, row, column);
}

} // namespace Gui
} // namespace Lotte
