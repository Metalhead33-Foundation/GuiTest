#include <Lotte/Gui/Controls/LteScrollArea.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

namespace {

/// @brief The rectangle a bar travels in, in top-left pixels.
Gfx::PixelRect placeBar(const glm::fvec2& origin, const glm::fvec2& size) noexcept
{
	return Gfx::PixelRect { origin.x, origin.y, std::max(size.x, 0.0f), std::max(size.y, 0.0f) };
}

} // namespace

ScrollArea::ScrollArea()
	: verticalBar_(SliderOrientation::Vertical), horizontalBar_(SliderOrientation::Horizontal)
{
	setFlag(true, WidgetStateFlag::Enabled);
	verticalBar_.setHidden(true);
	horizontalBar_.setHidden(true);
	// The bars drive the offset; `updatingBars` stops the layout that follows from writing the
	// value straight back and rounding it twice.
	verticalBar_.valueChanged.connect([this](float value) {
		if (updatingBars) {
			return;
		}
		offset.y = value;
		applyScroll();
	});
	horizontalBar_.valueChanged.connect([this](float value) {
		if (updatingBars) {
			return;
		}
		offset.x = value;
		applyScroll();
	});
}

void ScrollArea::setContentSize(glm::fvec2 size)
{
	content = glm::max(size, glm::fvec2(0.0f));
	applyScroll();
}

void ScrollArea::setScrollOffset(glm::fvec2 newOffset)
{
	offset = newOffset;
	applyScroll();
}

void ScrollArea::scrollBy(glm::fvec2 delta)
{
	setScrollOffset(offset + delta);
}

glm::fvec2 ScrollArea::maximumScrollOffset() const noexcept
{
	return maxOffset;
}

void ScrollArea::addChild(std::shared_ptr<Widget> widget, glm::fvec2 origin, glm::fvec2 size)
{
	if (!widget) {
		return;
	}
	const auto found = std::find_if(placements.begin(), placements.end(),
									[&widget](const ChildPlacement& child) {
										return child.widget == widget;
									});
	if (found != placements.end()) {
		found->origin = origin;
		found->size = size;
	} else {
		placements.push_back(ChildPlacement { std::move(widget), origin, size });
	}
	layout();
}

bool ScrollArea::removeChild(const Widget* widget)
{
	const auto found = std::find_if(placements.begin(), placements.end(),
									[widget](const ChildPlacement& child) {
										return child.widget.get() == widget;
									});
	if (found == placements.end()) {
		return false;
	}
	placements.erase(found);
	layout();
	return true;
}
bool ScrollArea::setChildSize(const Widget* widget, const glm::fvec2& size)
{
	const auto found = std::find_if(placements.begin(), placements.end(),
									[widget](const ChildPlacement& child) {
										return child.widget.get() == widget;
									});
	if (found == placements.end()) {
		return false;
	}
	found->size = glm::max(size, glm::fvec2(0.0f));
	layout();
	return true;
}



void ScrollArea::clearChildren()
{
	placements.clear();
}

void ScrollArea::setBarThickness(float thickness)
{
	style.barThickness = std::max(thickness, 1.0f);
	layout();
}

void ScrollArea::setScrollAreaStyle(const ScrollAreaStyle& value)
{
	style = value;
	style.barThickness = std::max(style.barThickness, 1.0f);
	layout();
}

void ScrollArea::setTheme(const Theme* theme) noexcept
{
	verticalBar_.setTheme(theme);
	horizontalBar_.setTheme(theme);
}

void ScrollArea::layout()
{
	if (layoutSuspended()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec2 viewport = glm::max(maximum - minimum, glm::fvec2(0.0f));

	// A bar is shown only when the content is longer than the viewport on that axis; a bar that
	// is not needed is hidden rather than disabled, because a disabled bar still looks scrollable.
	const glm::fvec2 paddedContent = glm::max(content, viewport);
	showVertical = paddedContent.y > viewport.y + 0.5f;
	showHorizontal = paddedContent.x > viewport.x + 0.5f;

	const float thickness = std::max(style.barThickness, 1.0f);
	const glm::fvec2 clipSize = glm::max(viewport
			- glm::fvec2(showVertical ? thickness + style.barGap : 0.0f,
						 showHorizontal ? thickness + style.barGap : 0.0f),
		glm::fvec2(0.0f));
	clip = placeBar(minimum, clipSize);
	maxOffset = glm::max(paddedContent - clipSize, glm::fvec2(0.0f));
	offset = glm::clamp(offset, glm::fvec2(0.0f), maxOffset);

	// The placements live in content space; the viewport shows the slice starting at the offset.
	for (const ChildPlacement& child : placements) {
		if (!child.widget) {
			continue;
		}
		child.widget->setPosition(minimum + child.origin - offset,
								  minimum + child.origin + child.size - offset);
	}

	verticalBar_.setHidden(!showVertical);
	horizontalBar_.setHidden(!showHorizontal);
	updatingBars = true;
	if (showVertical) {
		verticalBar_.setPosition(
			glm::fvec2(maximum.x - thickness, minimum.y),
			glm::fvec2(maximum.x, maximum.y - (showHorizontal ? thickness : 0.0f)));
		verticalBar_.setRange(0.0f, std::max(maxOffset.y, 1.0f));
		verticalBar_.setPageFraction(clipSize.y / std::max(paddedContent.y, 1.0f));
		verticalBar_.setValue(offset.y);
	}
	if (showHorizontal) {
		horizontalBar_.setPosition(
			glm::fvec2(minimum.x, maximum.y - thickness),
			glm::fvec2(maximum.x - (showVertical ? thickness : 0.0f), maximum.y));
		horizontalBar_.setRange(0.0f, std::max(maxOffset.x, 1.0f));
		horizontalBar_.setPageFraction(clipSize.x / std::max(paddedContent.x, 1.0f));
		horizontalBar_.setValue(offset.x);
	}
	updatingBars = false;
}

void ScrollArea::applyScroll()
{
	layout();
}

bool ScrollArea::forwardClick(const glm::fvec2& point, std::uint8_t button, std::uint8_t state,
							  std::uint8_t clicks)
{
	for (auto child = placements.rbegin(); child != placements.rend(); ++child) {
		if (!child->widget || child->widget->hidden()) {
			continue;
		}
		if (!child->widget->contains(point)) {
			continue;
		}
		return child->widget->onClick(point - child->widget->topLeft(), button, state, clicks);
	}
	return false;
}

bool ScrollArea::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						 std::uint8_t clicks)
{
	if (hidden()) {
		return false;
	}
	layout();
	const glm::fvec2 point = topLeft() + offset;
	// The bars are painted last, so they are hit first; then the topmost child.
	if (showVertical && verticalBar_.contains(point)) {
		return verticalBar_.onClick(point - verticalBar_.topLeft(), button, state, clicks);
	}
	if (showHorizontal && horizontalBar_.contains(point)) {
		return horizontalBar_.onClick(point - horizontalBar_.topLeft(), button, state, clicks);
	}
	return forwardClick(point, button, state, clicks);
}

bool ScrollArea::onWheel(float notches, const glm::fvec2& offset)
{
	if (hidden() || notches == 0.0f) {
		return false;
	}
	const glm::fvec2 point = topLeft() + offset;
	if (!contains(point)) {
		return false;
	}
	// A notch is a tenth of the viewport: the same rule a text editor uses, and it needs no
	// per-widget configuration. A positive wheel is away from the user (up), so it decreases
	// the vertical offset; horizontal positive is right and increases the horizontal offset.
	const glm::fvec2 step(std::max(maxOffset.x, 0.0f) > 0.0f ? size().x * 0.1f : 0.0f,
						  std::max(maxOffset.y, 0.0f) > 0.0f ? size().y * 0.1f : 0.0f);
	if (step.x > 0.0f || step.y > 0.0f) {
		scrollBy(glm::fvec2(notches * step.x, -notches * step.y));
	}
	return true;
}

void ScrollArea::onPointerMove(const glm::fvec2& offset)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 point = topLeft() + offset;
	if (showVertical) {
		verticalBar_.onPointerMove(point - verticalBar_.topLeft());
	}
	if (showHorizontal) {
		horizontalBar_.onPointerMove(point - horizontalBar_.topLeft());
	}
	// Every child is told, not only the one under the pointer: each clears its own hover when the
	// local offset falls outside it, which is how a hover survives a scroll without a mouse move.
	for (const ChildPlacement& child : placements) {
		if (child.widget && !child.widget->hidden()) {
			child.widget->onPointerMove(point - child.widget->topLeft());
		}
	}
}

void ScrollArea::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	layout();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());

	if (style.drawBackground) {
		ColouredQuad background;
		background.topLeft = minimum;
		background.bottomRight = maximum;
		background.colour = style.background;
		renderer.render(background);
	}

	// The clip is the whole point: a child that hangs past the viewport is cut off, not spilled
	// over its neighbours. A renderer without clipping still draws them, unclipped (asked first).
	const bool clipSupported = renderer.supportsClipping();
	if (clipSupported) {
		renderer.pushClip(clip);
	}
	for (const ChildPlacement& child : placements) {
		if (child.widget && !child.widget->hidden()) {
			child.widget->render(renderer);
		}
	}
	if (clipSupported) {
		renderer.popClip();
	}

	// The bars sit on top of the content and outside its clip.
	if (showVertical) {
		verticalBar_.render(renderer);
	}
	if (showHorizontal) {
		horizontalBar_.render(renderer);
	}
}

void ScrollArea::iterateOverChildren(const ChildIterator& iterator)
{
	for (const ChildPlacement& child : placements) {
		if (child.widget) {
			iterator(*child.widget);
		}
	}
	iterator(verticalBar_);
	iterator(horizontalBar_);
}

void ScrollArea::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const ChildPlacement& child : placements) {
		if (child.widget) {
			iterator(*child.widget);
		}
	}
	iterator(verticalBar_);
	iterator(horizontalBar_);
}

void ScrollArea::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
	// TODO(smooth scrolling): an eased offset and a fading bar are quality tiers over this.
}

} // namespace Gui
} // namespace Lotte
