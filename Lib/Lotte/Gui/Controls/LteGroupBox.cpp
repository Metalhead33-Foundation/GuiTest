#include <Lotte/Gui/Controls/LteGroupBox.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

GroupBox::GroupBox(std::string title)
{
	if (!title.empty()) {
		setTitle(std::move(title));
	}
}

void GroupBox::setTitle(std::string value)
{
	titleLabel_.setText(std::move(value));
	titleLabel_.setAlign(LabelAlign::Left);
}

void GroupBox::setLayoutOptions(const GroupBoxLayoutOptions& value)
{
	layout = value;
	if (layout.mode == GroupBoxLayout::Form) {
		layout.columns = 2;
	}
	layout.columns = std::max(layout.columns, 1);
	layoutChildren();
}

void GroupBox::setGridLayout(int columns, float columnGap, float rowGap)
{
	GroupBoxLayoutOptions value = layout;
	value.mode = GroupBoxLayout::Grid;
	value.columns = std::max(columns, 1);
	value.columnGap = std::max(columnGap, 0.0f);
	value.rowGap = std::max(rowGap, 0.0f);
	setLayoutOptions(value);
}

void GroupBox::setFormLayout()
{
	GroupBoxLayoutOptions value = layout;
	value.mode = GroupBoxLayout::Form;
	value.columns = 2;
	setLayoutOptions(value);
}

void GroupBox::setAbsoluteLayout()
{
	layout.mode = GroupBoxLayout::Absolute;
}

void GroupBox::layoutChildren()
{
	if (layout.mode == GroupBoxLayout::Absolute || children_.empty()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}

	std::vector<Widget*> widgets;
	widgets.reserve(children_.size());
	for (const ChildPtr& child : children_) {
		if (auto* widget = dynamic_cast<Widget*>(child.get())) {
			widgets.push_back(widget);
		}
	}
	if (widgets.empty()) {
		return;
	}

	const int columns = layout.mode == GroupBoxLayout::Form ? 2 : std::max(layout.columns, 1);
	const glm::fvec2 origin = minimum + layout.padding +
							  glm::fvec2(0.0f, layout.titleHeight);
	const float availableWidth = std::max(maximum.x - minimum.x - 2.0f * layout.padding.x, 0.0f);
	const float cellWidth = std::max(
		(availableWidth - layout.columnGap * float(columns - 1)) / float(columns), 0.0f);
	const std::size_t rowCount = (widgets.size() + std::size_t(columns) - 1) /
								 std::size_t(columns);
	std::vector<glm::fvec2> cellSizes(widgets.size());
	for (std::size_t index = 0; index < widgets.size(); ++index) {
		glm::fvec2 preferred = widgets[index]->preferredSize();
		const glm::fvec2 current = widgets[index]->size();
		if (preferred.x <= 0.0f) preferred.x = std::abs(current.x);
		if (preferred.y <= 0.0f) preferred.y = std::abs(current.y);
		cellSizes[index] = preferred;
	}

	// Form mode gives the label column its measured width and right-aligns its text; grid mode
	// uses equal columns, which is what a field matrix wants and what keeps rows aligned.
	float firstColumnWidth = cellWidth;
	if (layout.mode == GroupBoxLayout::Form) {
		firstColumnWidth = 0.0f;
		for (std::size_t index = 0; index < widgets.size(); index += 2) {
			firstColumnWidth = std::max(firstColumnWidth, cellSizes[index].x);
		}
		firstColumnWidth = std::min(firstColumnWidth, availableWidth);
	}

	float y = origin.y;
	for (std::size_t row = 0; row < rowCount; ++row) {
		float rowHeight = 0.0f;
		for (int column = 0; column < columns; ++column) {
			const std::size_t index = row * std::size_t(columns) + std::size_t(column);
			if (index < widgets.size()) {
				rowHeight = std::max(rowHeight, cellSizes[index].y);
			}
		}
		for (int column = 0; column < columns; ++column) {
			const std::size_t index = row * std::size_t(columns) + std::size_t(column);
			if (index >= widgets.size()) {
				continue;
			}
			const glm::fvec2 preferred = cellSizes[index];
			glm::fvec2 cellOrigin = origin;
			cellOrigin.y = y;
			float width = std::min(preferred.x, cellWidth);
			if (layout.mode == GroupBoxLayout::Form) {
				cellOrigin.x = origin.x;
				if (column == 0) {
					width = std::min(preferred.x, firstColumnWidth);
					cellOrigin.x += firstColumnWidth - width;
				} else {
					cellOrigin.x += firstColumnWidth + layout.columnGap;
					width = std::min(preferred.x, std::max(
						availableWidth - firstColumnWidth - layout.columnGap, 0.0f));
				}
			} else {
				cellOrigin.x += float(column) * (cellWidth + layout.columnGap);
			}
			const float height = std::min(preferred.y, rowHeight);
			widgets[index]->setPosition(cellOrigin, cellOrigin + glm::fvec2(width, height));
		}
		y += rowHeight + layout.rowGap;
	}
}

void GroupBox::addChild(ChildPtr child)
{
	if (!child) {
		return;
	}
	const auto found = std::find(children_.begin(), children_.end(), child);
	if (found == children_.end()) {
		children_.push_back(std::move(child));
	}
}

bool GroupBox::removeChild(const Renderable* child)
{
	const auto found = std::find_if(children_.begin(), children_.end(),
									[child](const ChildPtr& entry) {
										return entry.get() == child;
									});
	if (found == children_.end()) {
		return false;
	}
	children_.erase(found);
	return true;
}

void GroupBox::clearChildren()
{
	children_.clear();
}

bool GroupBox::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)state;
	(void)clicks;
	// The frame is decoration; a click belongs to whichever child (or nothing) is under it.
	return false;
}

void GroupBox::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	layoutChildren();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}

	const auto flat = [&renderer](const glm::fvec2& quadTopLeft,
								  const glm::fvec2& quadBottomRight, const glm::fvec4& colour) {
		ColouredQuad quad;
		quad.topLeft = quadTopLeft;
		quad.bottomRight = quadBottomRight;
		quad.colour = colour;
		renderer.render(quad);
	};

	const auto skin = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::Panel, state())
		: std::nullopt;
	if (skin.has_value() && skin->binding.texture != 0u) {
		// Nine quads, so a frame's corners keep their authored size however wide the box is - which is
		// what a title plate drawn as one stretched quad never manages.
		drawSkin(renderer, *skin, minimum, maximum);
	} else {
		if (style.filled) {
			flat(minimum, maximum, style.background);
		}
		// A hairline frame: four quads, clamped to at least one pixel so it cannot vanish at a
		// fractional pixel size.
		const float line = std::max(style.lineWidth, 1.0f);
		flat(minimum, glm::fvec2(maximum.x, minimum.y + line), style.frame);
		flat(glm::fvec2(minimum.x, maximum.y - line), maximum, style.frame);
		flat(minimum, glm::fvec2(minimum.x + line, maximum.y), style.frame);
		flat(glm::fvec2(maximum.x - line, minimum.y), maximum, style.frame);
	}

	if (!titleLabel_.text().empty()) {
		const glm::fvec2 titleTopLeft = minimum + style.titleInset;
		titleLabel_.setPosition(titleTopLeft, glm::fvec2(maximum.x, titleTopLeft.y + 16.0f));
		titleLabel_.render(renderer);
	}
}

void GroupBox::iterateOverChildren(const ChildIterator& iterator)
{
	for (const ChildPtr& child : children_) {
		iterator(*child);
	}
}

void GroupBox::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const ChildPtr& child : children_) {
		iterator(*child);
	}
}

void GroupBox::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
}

AccessibleRole GroupBox::accessibleRole() const noexcept
{
	return AccessibleRole::GroupBox;
}

AccessibleInfo GroupBox::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	info.name = title();
	return info;
}

} // namespace Gui
} // namespace Lotte
