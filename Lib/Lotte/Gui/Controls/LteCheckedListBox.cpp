#include "Lotte/Gui/Controls/LteCheckedListBox.hpp"
#include <algorithm>

namespace Lotte {
namespace Gui {

namespace {

void fill(GuiRenderer& renderer, const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
		  const glm::fvec4& colour)
{
	if (bottomRight.x <= topLeft.x || bottomRight.y <= topLeft.y) {
		return;
	}
	ColouredQuad quad;
	quad.topLeft = topLeft;
	quad.bottomRight = bottomRight;
	quad.colour = colour;
	renderer.render(quad);
}

void line(GuiRenderer& renderer, const glm::fvec2& from, const glm::fvec2& to,
		  const glm::fvec4& colour, float thickness = 2.0f)
{
	ColouredLine segment;
	segment.position[0] = from;
	segment.position[1] = to;
	segment.colour = colour;
	segment.thickness = thickness;
	renderer.render(segment);
}

} // namespace

CheckedListBox::CheckedListBox()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

void CheckedListBox::resizeChecks()
{
	checks.resize(std::size_t(std::max(rowCount(), 0)), CheckState::Unchecked);
}

CheckState CheckedListBox::checkState(int row) const noexcept
{
	return row >= 0 && row < int(checks.size()) ? checks[std::size_t(row)] : CheckState::Unchecked;
}

void CheckedListBox::setCheckState(int row, CheckState state)
{
	if (row < 0 || row >= rowCount()) {
		return;
	}
	resizeChecks();
	if (checks[std::size_t(row)] == state) {
		return;
	}
	checks[std::size_t(row)] = state;
	itemCheckStateChanged(this, row, state);
}

void CheckedListBox::toggleCheck(int row)
{
	if (row < 0 || row >= rowCount()) {
		return;
	}
	resizeChecks();
	const CheckState next = checks[std::size_t(row)] == CheckState::Checked
		? CheckState::Unchecked : CheckState::Checked;
	setCheckState(row, next);
}

std::vector<CheckState> CheckedListBox::checkStates() const
{
	std::vector<CheckState> states(std::size_t(std::max(rowCount(), 0)), CheckState::Unchecked);
	for (int row = 0; row < rowCount(); ++row) {
		states[std::size_t(row)] = checkState(row);
	}
	return states;
}

int CheckedListBox::checkedCount() const
{
	int count = 0;
	for (int row = 0; row < rowCount(); ++row) {
		if (checkState(row) == CheckState::Checked) {
			++count;
		}
	}
	return count;
}

Gfx::PixelRect CheckedListBox::checkRect(int row) const
{
	Gfx::PixelRect rect;
	if (row < 0 || row >= rowCount()) {
		return rect;
	}
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	rowRect(row, topLeft, bottomRight);
	const float size = std::max(checkStyle.checkSize, 1.0f);
	const float y = topLeft.y + std::max((bottomRight.y - topLeft.y - size) * 0.5f, 0.0f);
	rect.x = topLeft.x + listBoxStyle().textPadding;
	rect.y = y;
	rect.width = size;
	rect.height = size;
	return rect;
}

bool CheckedListBox::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
							 std::uint8_t clicks)
{
	if (state == 0 && suppressRelease) {
		suppressRelease = false;
		return true;
	}
	if (state != 0) {
		const int row = indexAt(offset);
		const glm::fvec2 point = topLeft() + offset;
		const Gfx::PixelRect box = checkRect(row);
		const bool inside = point.x >= box.x && point.x <= box.x + box.width
			&& point.y >= box.y && point.y <= box.y + box.height;
		if (row >= 0 && inside) {
			toggleCheck(row);
			suppressRelease = true;
			return true;
		}
	}
	return ListBox::onClick(offset, button, state, clicks);
}

void CheckedListBox::paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
									 const glm::fvec2& bottomRight, bool selected, bool hovered,
									 const Lotte::Text::TextAttributes& attributes)
{
	(void)selected;
	if (index < 0 || index >= rowCount()) {
		return;
	}
	const Gfx::PixelRect box = checkRect(index);
	const glm::fvec2 boxMin(box.x, box.y);
	const glm::fvec2 boxMax(box.x + box.width, box.y + box.height);
	fill(renderer, boxMin, boxMax, checkStyle.box);
	const float border = 1.0f;
	fill(renderer, boxMin, glm::fvec2(boxMax.x, boxMin.y + border), checkStyle.border);
	fill(renderer, glm::fvec2(boxMin.x, boxMax.y - border), boxMax, checkStyle.border);
	fill(renderer, boxMin, glm::fvec2(boxMin.x + border, boxMax.y), checkStyle.border);
	fill(renderer, glm::fvec2(boxMax.x - border, boxMin.y), boxMax, checkStyle.border);
	const CheckState state = checkState(index);
	if (state == CheckState::Checked) {
		line(renderer, glm::fvec2(boxMin.x + box.width * 0.20f, boxMin.y + box.height * 0.52f),
			 glm::fvec2(boxMin.x + box.width * 0.44f, boxMin.y + box.height * 0.76f),
			 checkStyle.mark);
		line(renderer, glm::fvec2(boxMin.x + box.width * 0.44f, boxMin.y + box.height * 0.76f),
			 glm::fvec2(boxMin.x + box.width * 0.82f, boxMin.y + box.height * 0.26f),
			 checkStyle.mark);
	} else if (state == CheckState::Indeterminate) {
		line(renderer, glm::fvec2(boxMin.x + box.width * 0.22f, boxMin.y + box.height * 0.50f),
			 glm::fvec2(boxMin.x + box.width * 0.78f, boxMin.y + box.height * 0.50f),
			 checkStyle.mark);
	}

	float textLeft = boxMax.x + std::max(checkStyle.checkGap, 0.0f);
	const ListRowIcon& icon = rowIcon(index);
	if (icon.visible()) {
		const float height = std::min(icon.size.y, std::max(bottomRight.y - topLeft.y, 1.0f));
		const float width = icon.size.x * (height / icon.size.y);
		const float iconTop = topLeft.y + (bottomRight.y - topLeft.y - height) * 0.5f;
		ColouredTexturedQuad quad;
		quad.topLeft = glm::fvec2(textLeft, iconTop);
		quad.bottomRight = glm::fvec2(textLeft + width, iconTop + height);
		quad.uv[0] = icon.coordinates.first;
		quad.uv[1] = icon.coordinates.second;
		quad.binding = icon.binding;
		quad.colour = glm::fvec4(1.0f);
		renderer.render(quad);
		textLeft += width + std::max(listBoxStyle().rowIconGap, 0.0f);
	}
	const TextPainter& painter = rowPainter();
	if (!painter || rowText(index).empty()) {
		return;
	}
	TextBlock block;
	block.text = rowText(index);
	block.attributes = attributes;
	if (hovered) {
		block.attributes.colour = listBoxStyle().itemTextHover;
		block.attributes.underline = true;
	}
	block.topLeft = glm::fvec2(textLeft, topLeft.y);
	block.bottomRight = glm::fvec2(bottomRight.x - listBoxStyle().textPadding, bottomRight.y);
	block.align = LabelAlign::Left;
	painter(block, renderer);
}

AccessibleStates CheckedListBox::accessibleItemStates(int index) const
{
	AccessibleStates states = ListBox::accessibleItemStates(index);
	states |= AccessibleStateFlag::Checkable;
	if (checkState(index) == CheckState::Checked)
		states |= AccessibleStateFlag::Checked;
	return states;
}

bool CheckedListBox::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)column;
	if (action == AccessibleAction::Toggle) {
		if (row < 0 || row >= rowCount())
			return false;
		toggleCheck(row);
		return true;
	}
	return ListBox::performAccessibleAction(action, row, column);
}

} // namespace Gui
} // namespace Lotte
