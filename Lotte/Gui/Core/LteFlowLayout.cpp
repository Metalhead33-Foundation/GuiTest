#include <Lotte/Gui/Core/LteFlowLayout.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief The size a child wants, falling back to its current size per zero axis.
glm::fvec2 wantedSize(const Widget& widget)
{
	glm::fvec2 wanted = widget.preferredSize();
	const glm::fvec2 current = glm::abs(widget.size());
	if (wanted.x <= 0.0f) {
		wanted.x = current.x;
	}
	if (wanted.y <= 0.0f) {
		wanted.y = current.y;
	}
	return glm::max(wanted, glm::fvec2(0.0f));
}

/// @brief Places a widget only when its rectangle changed.
void place(Widget& widget, const glm::fvec2& near, const glm::fvec2& far)
{
	if (widget.topLeft() != near || widget.bottomRight() != far) {
		widget.setPosition(near, far);
	}
}

} // namespace

FlowLayout::FlowLayout()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

int FlowLayout::addChild(std::shared_ptr<Widget> widget)
{
	if (!widget) {
		return -1;
	}
	const auto found = std::find(childList.begin(), childList.end(), widget);
	if (found != childList.end()) {
		return int(found - childList.begin());
	}
	widget->setParent(this);
	childList.push_back(std::move(widget));
	layout();
	return int(childList.size()) - 1;
}

bool FlowLayout::removeChild(const Widget* widget)
{
	const auto found = std::find_if(childList.begin(), childList.end(),
		[widget](const std::shared_ptr<Widget>& child) { return child.get() == widget; });
	if (found == childList.end()) {
		return false;
	}
	if (pressedChild == widget) {
		pressedChild = nullptr;
	}
	if (*found && (*found)->parent() == this) {
		(*found)->setParent(nullptr);
	}
	childList.erase(found);
	layout();
	return true;
}

void FlowLayout::clear()
{
	for (const std::shared_ptr<Widget>& child : childList) {
		if (child && child->parent() == this) {
			child->setParent(nullptr);
		}
	}
	childList.clear();
	pressedChild = nullptr;
}

void FlowLayout::setGaps(float horizontal, float vertical) noexcept
{
	gap = glm::fvec2(std::max(horizontal, 0.0f), std::max(vertical, 0.0f));
}

void FlowLayout::setPadding(const glm::fvec2& value) noexcept
{
	inset = glm::fvec2(std::max(value.x, 0.0f), std::max(value.y, 0.0f));
}

void FlowLayout::layout()
{
	if (hidden() || layoutSuspended()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}
	const glm::fvec2 innerMin = minimum + inset;
	const glm::fvec2 innerMax = glm::max(maximum - inset, innerMin);
	const float innerWidth = innerMax.x - innerMin.x;

	// Measure every visible child once; a child never contributes twice in one pass.
	struct Entry {
		Widget* widget;
		glm::fvec2 size;
	};
	std::vector<Entry> entries;
	entries.reserve(childList.size());
	for (const std::shared_ptr<Widget>& child : childList) {
		if (!child || child->hidden()) {
			continue;
		}
		glm::fvec2 wanted = wantedSize(*child);
		// A child wider than the inner rectangle is clamped to it rather than overflowing.
		wanted.x = std::min(wanted.x, innerWidth);
		entries.push_back(Entry { child.get(), wanted });
	}

	std::size_t index = 0;
	float y = innerMin.y;
	while (index < entries.size()) {
		// Break the row: at least one child, then as many as fit.
		std::size_t rowEnd = index;
		float rowWidth = 0.0f;
		float rowHeight = 0.0f;
		while (rowEnd < entries.size()) {
			const Entry& entry = entries[rowEnd];
			const float nextWidth = rowWidth + (rowEnd > index ? gap.x : 0.0f) + entry.size.x;
			if (wrapChildren && rowEnd > index && nextWidth > innerWidth) {
				break;
			}
			rowWidth = nextWidth;
			rowHeight = std::max(rowHeight, entry.size.y);
			++rowEnd;
		}
		float x = innerMin.x;
		switch (rowAlign) {
			case FlowAlignment::Center:
				x += std::max(innerWidth - rowWidth, 0.0f) * 0.5f;
				break;
			case FlowAlignment::Trailing:
				x += std::max(innerWidth - rowWidth, 0.0f);
				break;
			case FlowAlignment::Leading:
			default:
				break;
		}
		for (std::size_t row = index; row < rowEnd; ++row) {
			const Entry& entry = entries[row];
			place(*entry.widget, glm::fvec2(x, y),
				glm::fvec2(x + entry.size.x, y + entry.size.y));
			x += entry.size.x + gap.x;
		}
		y += rowHeight + gap.y;
		index = rowEnd;
	}
}

glm::fvec2 FlowLayout::preferredSize() const
{
	float width = 0.0f;
	float height = 0.0f;
	std::size_t count = 0;
	for (const std::shared_ptr<Widget>& child : childList) {
		if (!child || child->hidden()) {
			continue;
		}
		const glm::fvec2 wanted = wantedSize(*child);
		if (count > 0) {
			width += gap.x;
		}
		width += wanted.x;
		height = std::max(height, wanted.y);
		++count;
	}
	return glm::fvec2(inset.x * 2.0f + width, inset.y * 2.0f + height);
}

bool FlowLayout::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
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
		const bool used =
			pressedChild->onClick(point - pressedChild->topLeft(), button, state, clicks);
		if (used) {
			setFlag<WidgetStateFlag::Clicked>(true);
		}
		return used;
	}
	return false;
}

void FlowLayout::render(GuiRenderer& renderer)
{
	(void)renderer;
}

void FlowLayout::iterateOverChildren(const ChildIterator& iterator)
{
	for (const std::shared_ptr<Widget>& child : childList) {
		if (child) {
			iterator(*child);
		}
	}
}

void FlowLayout::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const std::shared_ptr<Widget>& child : childList) {
		if (child) {
			iterator(*child);
		}
	}
}

Widget* FlowLayout::childAt(const glm::fvec2& point) const
{
	for (auto child = childList.rbegin(); child != childList.rend(); ++child) {
		if (*child && !(*child)->hidden() && (*child)->contains(point)) {
			return child->get();
		}
	}
	return nullptr;
}

} // namespace Gui
} // namespace Lotte


