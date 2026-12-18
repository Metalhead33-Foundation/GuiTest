#include "Lotte/Gui/Controls/LteListView.hpp"
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <cmath>

namespace {

bool startsWithIgnoreCase(const std::string& text, const std::string& prefix) noexcept
{
	if (text.size() < prefix.size())
		return false;
	for (std::size_t index = 0; index < prefix.size(); ++index) {
		const unsigned char left = static_cast<unsigned char>(text[index]);
		const unsigned char right = static_cast<unsigned char>(prefix[index]);
		const auto lower = [](unsigned char value) {
			return value >= 'A' && value <= 'Z' ? static_cast<unsigned char>(value - 'A' + 'a') : value;
		};
		if (lower(left) != lower(right))
			return false;
	}
	return true;
}

} // namespace

namespace Lotte {
namespace Gui {

namespace {

/// @brief Emits one filled quad.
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

} // namespace

ListView::ListView()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

float ListView::contentTopInset() const noexcept
{
	// No columns means no header: a view that has not been given one should lay its rows out like
	// the list it is, not reserve a strip for a caption nobody asked for.
	if (columnList.empty() || viewStyle.headerHeight <= 0.0f) {
		return 0.0f;
	}
	const float blocks = columnBlockList.empty() ? 0.0f : std::max(viewStyle.blockHeaderHeight, 0.0f);
	return blocks + viewStyle.headerHeight;
}

void ListView::setColumns(std::vector<ListViewColumn> columns)
{
	columnList = std::move(columns);
	columnOrderIndex.clear();
	rebuildColumnOrder();
	columnBlockList.clear();
}

void ListView::rebuildColumnOrder()
{
	const int count = columnCount();
	if (int(columnOrderIndex.size()) == count) {
		std::vector<bool> seen(std::size_t(std::max(count, 0)), false);
		bool valid = true;
		for (int value : columnOrderIndex) {
			if (value < 0 || value >= count || seen[std::size_t(value)]) {
				valid = false;
				break;
			}
			seen[std::size_t(value)] = true;
		}
		if (valid) {
			return;
		}
	}
	columnOrderIndex.resize(std::size_t(std::max(count, 0)));
	for (int index = 0; index < count; ++index) {
		columnOrderIndex[std::size_t(index)] = index;
	}
}

void ListView::setColumnOrder(std::vector<int> order)
{
	columnOrderIndex = std::move(order);
	rebuildColumnOrder();
}

void ListView::setColumnBlocks(std::vector<ListViewColumnBlock> blocks)
{
	columnBlockList = std::move(blocks);
}

bool ListView::moveColumn(int from, int to)
{
	if (from < 0 || from >= columnCount() || to < 0 || to >= columnCount() || from == to) {
		return false;
	}
	const auto found = std::find(columnOrderIndex.begin(), columnOrderIndex.end(), from);
	if (found == columnOrderIndex.end()) {
		return false;
	}
	columnOrderIndex.erase(found);
	columnOrderIndex.insert(columnOrderIndex.begin() + to, from);
	return true;
}

void ListView::columnBlockRect(int index, float& left, float& right) const
{
	if (index < 0 || index >= int(columnBlockList.size())) {
		left = right = 0.0f;
		return;
	}
	const ListViewColumnBlock& block = columnBlockList[std::size_t(index)];
	const int first = std::max(block.firstColumn, 0);
	const int count = block.columnCount > 0 ? block.columnCount : columnCount() - first;
	float spanLeft = 0.0f;
	float spanRight = 0.0f;
	bool any = false;
	for (int column = first; column < first + std::max(count, 0); ++column) {
		float columnLeft = 0.0f;
		float columnRight = 0.0f;
		columnRect(column, columnLeft, columnRight);
		if (!any) {
			spanLeft = columnLeft;
			spanRight = columnRight;
			any = true;
		} else {
			spanLeft = std::min(spanLeft, columnLeft);
			spanRight = std::max(spanRight, columnRight);
		}
	}
	left = spanLeft;
	right = spanRight;
}

void ListView::setColumnWidth(int index, float width)
{
	if (index < 0 || index >= columnCount()) {
		return;
	}
	columnList[std::size_t(index)].width = std::max(width, 0.0f);
}

void ListView::columnRect(int index, float& left, float& right) const
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec4 edges = frameBorders();
	const glm::fvec2 padding = glm::max(listBoxStyle().contentPadding, glm::fvec2(0.0f));
	const float start = minimum.x + edges.x + padding.x;
	const float end = maximum.x - edges.z - padding.x;
	if (index < 0 || index >= columnCount()) {
		left = end;
		right = end;
		return;
	}
	int position = -1;
	for (int display = 0; display < columnCount(); ++display) {
		if (columnOrderIndex[std::size_t(display)] == index) {
			position = display;
			break;
		}
	}
	if (position < 0) {
		left = right = end;
		return;
	}
	float x = start;
	float fixed = 0.0f;
	for (int column = 0; column < columnCount(); ++column) {
		if (columnList[std::size_t(column)].width > 0.0f) {
			fixed += columnList[std::size_t(column)].width;
		}
	}
	const float remaining = std::max(end - start - fixed, 0.0f);
	const auto widthOf = [&](int column) {
		return columnList[std::size_t(column)].width > 0.0f
			? columnList[std::size_t(column)].width : remaining;
	};
	for (int display = 0; display < position; ++display) {
		x += widthOf(columnOrderIndex[std::size_t(display)]);
	}
	left = x;
	right = std::min(x + widthOf(index), end);
}

int ListView::columnAt(float x) const
{
	for (int display = 0; display < columnCount(); ++display) {
		const int column = columnOrderIndex[std::size_t(display)];
		float left = 0.0f;
		float right = 0.0f;
		columnRect(column, left, right);
		if (x >= left && x < right) {
			return column;
		}
	}
	return -1;
}

int ListView::rowCount() const
{
	if (!groupList.empty()) {
		return int(displayRows.size());
	}
	if (model()) {
		return ListBox::rowCount();
	}
	return virtualMode ? virtualRowCount : int(cellRows.size());
}

void ListView::setGroups(std::vector<ListViewGroup> groups)
{
	groupList = std::move(groups);
	rebuildDisplayRows();
	clampView();
}

void ListView::rebuildDisplayRows()
{
	displayRows.clear();
	displayGroups.clear();
	if (groupList.empty()) {
		return;
	}
	const int items = model() ? ListBox::rowCount()
		: (virtualMode ? virtualRowCount : int(cellRows.size()));
	std::vector<bool> assigned(std::size_t(std::max(items, 0)), false);
	for (int groupIndex = 0; groupIndex < int(groupList.size()); ++groupIndex) {
		const ListViewGroup& group = groupList[std::size_t(groupIndex)];
		if (!group.header.empty()) {
			displayRows.push_back(-1);
			displayGroups.push_back(groupIndex);
		}
		for (int row : group.rows) {
			if (row >= 0 && row < items && !assigned[std::size_t(row)]) {
				assigned[std::size_t(row)] = true;
				displayRows.push_back(row);
				displayGroups.push_back(groupIndex);
			}
		}
	}
	// A row the caller did not group is still shown, after the groups, rather than silently lost.
	for (int row = 0; row < items; ++row) {
		if (!assigned[std::size_t(row)]) {
			displayRows.push_back(row);
			displayGroups.push_back(-1);
		}
	}
}

int ListView::itemRow(int displayRow) const noexcept
{
	if (displayRow < 0 || displayRow >= int(displayRows.size())) {
		return -1;
	}
	return displayRows[std::size_t(displayRow)];
}

int ListView::displayRowOfItem(int itemRowIndex) const noexcept
{
	for (std::size_t index = 0; index < displayRows.size(); ++index) {
		if (displayRows[index] == itemRowIndex) {
			return int(index);
		}
	}
	return -1;
}

bool ListView::isGroupRow(int displayRow) const noexcept
{
	return displayRow >= 0 && displayRow < int(displayRows.size())
		&& displayRows[std::size_t(displayRow)] < 0;
}

void ListView::setVirtualRows(int count, RowProvider provider)
{
	ListBox::setModel(nullptr);
	virtualRowCount = std::max(count, 0);
	rowProvider = std::move(provider);
	virtualMode = rowProvider != nullptr;
	drawnCellsRow = -1;
	drawnCells.clear();
	cellIcons.clear();
	rebuildDisplayRows();
	// The selection is a set sized to the rows, so a new count has to re-clamp it: a source that
	// shrank cannot leave a selected row that no longer exists.
	clampView();
}

void ListView::setModel(std::shared_ptr<AbstractItemModel> value)
{
	virtualMode = false;
	rowProvider = nullptr;
	virtualRowCount = 0;
	cellRows.clear();
	drawnCellsRow = -1;
	drawnCells.clear();
	ListBox::setModel(std::move(value));
	if (model() && columnList.empty()) {
		const int columns = std::max(model()->columnCount(), 0);
		for (int column = 0; column < columns; ++column) {
			ListViewColumn description;
			description.caption = model()->headerData(column, ItemOrientation::Horizontal);
			description.width = 120.0f;
			columnList.push_back(std::move(description));
		}
		columnOrderIndex.clear();
		rebuildColumnOrder();
	}
	rebuildDisplayRows();
	refreshModel();
}

void ListView::refreshModel()
{
	drawnCellsRow = -1;
	drawnCells.clear();
	rebuildDisplayRows();
	ListBox::refreshModel();
}

const std::vector<std::string>& ListView::cellsOf(int index) const
{
	static const std::vector<std::string> none;
	if (model()) {
		if (drawnCellsRow != index) {
			const int columns = std::max(columnCount(), model()->columnCount());
			drawnCells.assign(std::size_t(std::max(columns, 0)), std::string());
			for (int column = 0; column < columns; ++column) {
				drawnCells[std::size_t(column)] =
					model()->data(model()->index(index, column), ItemRole::Display).text();
			}
			drawnCellsRow = index;
		}
		return drawnCells;
	}
	if (!virtualMode) {
		return index >= 0 && index < int(cellRows.size()) ? cellRows[std::size_t(index)] : none;
	}
	// One provider call per row per paint: the view asks for a row, then draws its cells.
	if (drawnCellsRow != index) {
		drawnCells = rowProvider ? rowProvider(index) : std::vector<std::string>();
		drawnCellsRow = index;
	}
	return drawnCells;
}

const std::string& ListView::rowText(int index) const
{
	static const std::string empty;
	if (!groupList.empty()) {
		if (index < 0 || index >= int(displayRows.size())) {
			return empty;
		}
		const int group = displayGroups[std::size_t(index)];
		if (displayRows[std::size_t(index)] < 0) {
			return group >= 0 && group < int(groupList.size())
				? groupList[std::size_t(group)].header : empty;
		}
		index = displayRows[std::size_t(index)];
	}
	const std::vector<std::string>& cells = cellsOf(index);
	return cells.empty() ? empty : cells.front();
}

void ListView::setRows(std::vector<std::vector<std::string>> rows)
{
	virtualMode = false;
	rowProvider = nullptr;
	virtualRowCount = 0;
	cellRows = std::move(rows);
	cellIcons.clear();
	syncRowTexts();
	rebuildDisplayRows();
	clampView();
}

void ListView::syncRowTexts()
{
	// The base class keeps one string per row; the view's is its first cell. Keeping them in step is
	// what lets everything inherited - the selection signal, `itemText()`, a future export - work on
	// a view without a second notion of "the row's text".
	std::vector<std::string> texts;
	texts.reserve(cellRows.size());
	for (const std::vector<std::string>& cells : cellRows) {
		texts.push_back(cells.empty() ? std::string() : cells.front());
	}
	setItems(std::move(texts));
}

void ListView::setCellText(int row, int column, std::string text)
{
	// A virtual row is not the view's to write: the provider owns it, and a silent write into a
	// scratch buffer would be a change that survives until the next paint.
	if (virtualMode || row < 0 || row >= rowCount() || column < 0) {
		return;
	}
	if (!groupList.empty()) {
		if (isGroupRow(row)) {
			return;
		}
		row = itemRow(row);
	}
	if (model()) {
		model()->setData(model()->index(row, column), ItemData(std::move(text)), ItemRole::Edit);
		drawnCellsRow = -1;
		return;
	}
	if (virtualMode) {
		return;
	}
	std::vector<std::string>& cells = cellRows[std::size_t(row)];
	if (column >= int(cells.size())) {
		cells.resize(std::size_t(column) + 1u);
	}
	cells[std::size_t(column)] = std::move(text);
	if (column == 0) {
		syncRowTexts();
	}
}

const std::string& ListView::cellText(int row, int column) const
{
	static const std::string empty;
	if (row < 0 || row >= rowCount() || column < 0) {
		return empty;
	}
	if (!groupList.empty()) {
		if (isGroupRow(row)) {
			return column == 0 ? rowText(row) : empty;
		}
		row = itemRow(row);
	}
	const std::vector<std::string>& cells = cellsOf(row);
	return column < int(cells.size()) ? cells[std::size_t(column)] : empty;
}

std::uint64_t ListView::cellKey(int row, int column) noexcept
{
	return (std::uint64_t(std::uint32_t(row)) << 32u) | std::uint64_t(std::uint32_t(column));
}

void ListView::setCellIcon(int row, int column, const ListRowIcon& icon)
{
	if (row < 0 || row >= rowCount() || column < 0 || column >= columnCount()) {
		return;
	}
	if (!groupList.empty()) {
		if (isGroupRow(row)) {
			return;
		}
		row = itemRow(row);
	}
	if (!icon.visible()) {
		cellIcons.erase(cellKey(row, column));
		return;
	}
	cellIcons[cellKey(row, column)] = icon;
}

void ListView::clearCellIcons()
{
	cellIcons.clear();
}

const ListRowIcon& ListView::cellIcon(int row, int column) const noexcept
{
	static const ListRowIcon empty;
	if (!groupList.empty()) {
		if (isGroupRow(row)) {
			return empty;
		}
		row = itemRow(row);
	}
	const auto found = cellIcons.find(cellKey(row, column));
	return found == cellIcons.end() ? empty : found->second;
}

void ListView::setListViewStyle(const ListViewStyle& value)
{
	viewStyle = value;
}

bool ListView::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	// The header belongs to the columns, not to the rows: a press there sorts or drags a column in a
	// fuller implementation, and here it announces itself and selects nothing. The release is
	// swallowed too, or the base class would try to complete a press it never saw.
	if (button == 0 && clicks >= 2 && labelEditable && !virtualMode) {
		const int row = indexAt(offset);
		if (row >= 0 && row == currentIndex() && !isGroupRow(row)) {
			beginLabelEdit();
			return true;
		}
	}
	const float inset = contentTopInset();
	if (inset > 0.0f && offset.y < inset) {
		if (state != 0) {
			const int column = columnAt(offset.x);
			if (column >= 0) {
				columnClicked(column);
			}
		}
		return true;
	}
	const int displayRow = indexAt(offset);
	if (isGroupRow(displayRow)) {
		// A group caption is not an item; a press on it must not move the selection to a row that
		// is not in the source.
		return true;
	}
	return ListBox::onClick(offset, button, state, clicks);
}

std::string ListView::fitText(const std::string& text, const Lotte::Text::TextAttributes& attributes,
							 float width) const
{
	if (!measurer || !viewStyle.ellipsize || text.empty() || width <= 0.0f) {
		return text;
	}
	if (measurer(text, attributes).x <= width) {
		return text;
	}
	// Binary search over *code points*, not bytes: half a character is not a shorter string, it is a
	// different one. The marker is a single ellipsis, so the prefix plus one glyph is what has to fit.
	static const std::string ellipsis = "\xE2\x80\xA6";   // U+2026
	const std::u32string codePoints = Lotte::Text::decodeUtf8(text);
	std::size_t low = 0;
	std::size_t high = codePoints.size();
	while (low < high) {
		const std::size_t middle = (low + high + 1) / 2;
		const std::string candidate =
			Lotte::Text::encodeUtf8(std::u32string_view(codePoints).substr(0, middle)) + ellipsis;
		if (measurer(candidate, attributes).x <= width) {
			low = middle;
		} else {
			high = middle - 1;
		}
	}
	return Lotte::Text::encodeUtf8(std::u32string_view(codePoints).substr(0, low)) + ellipsis;
}

void ListView::paintAboveRows(GuiRenderer& renderer, const glm::fvec2& topLeft,
							  const glm::fvec2& bottomRight,
							  const Lotte::Text::TextAttributes& attributes)
{
	const float inset = contentTopInset();
	if (inset <= 0.0f) {
		return;
	}
	const glm::fvec2 headerMin = topLeft;
	const glm::fvec2 headerMax(topLeft.x + (bottomRight.x - topLeft.x), topLeft.y + inset);
	fill(renderer, headerMin, headerMax, viewStyle.headerBackground);
	float headerTop = headerMin.y;
	if (!columnBlockList.empty() && viewStyle.blockHeaderHeight > 0.0f) {
		const float blockHeight = std::max(viewStyle.blockHeaderHeight, 0.0f);
		const glm::fvec2 blockMax(headerMax.x, headerMin.y + blockHeight);
		fill(renderer, headerMin, blockMax, viewStyle.blockBackground);
		for (int block = 0; block < int(columnBlockList.size()); ++block) {
			float left = 0.0f;
			float right = 0.0f;
			columnBlockRect(block, left, right);
			const std::string& caption = columnBlockList[std::size_t(block)].caption;
			if (rowPainter() && !caption.empty()) {
				TextBlock text;
				text.text = fitText(caption, attributes, right - left - 2.0f * viewStyle.columnPadding);
				text.attributes = attributes;
				text.attributes.colour = viewStyle.blockText;
				text.topLeft = glm::fvec2(left + viewStyle.columnPadding, headerMin.y);
				text.bottomRight = glm::fvec2(right - viewStyle.columnPadding, blockMax.y);
				text.align = LabelAlign::Centre;
				rowPainter()(text, renderer);
			}
			if (viewStyle.separators && block > 0) {
				fill(renderer, glm::fvec2(left, headerMin.y), glm::fvec2(left + 1.0f, blockMax.y),
					 viewStyle.separator);
			}
		}
		headerTop = blockMax.y;
	}

	for (int display = 0; display < columnCount(); ++display) {
		const int column = columnOrderIndex[std::size_t(display)];
		float left = 0.0f;
		float right = 0.0f;
		columnRect(column, left, right);
		const std::string& caption = columnList[std::size_t(column)].caption;
		if (rowPainter() && !caption.empty()) {
			TextBlock block;
			block.text = fitText(caption, attributes, right - left - 2.0f * viewStyle.columnPadding);
			block.attributes = attributes;
			block.attributes.colour = viewStyle.headerText;
			block.topLeft = glm::fvec2(left + viewStyle.columnPadding, headerTop);
			block.bottomRight = glm::fvec2(right - viewStyle.columnPadding, headerMax.y);
			block.align = columnList[std::size_t(column)].align;
			rowPainter()(block, renderer);
		}
		if (viewStyle.separators && display > 0) {
			fill(renderer, glm::fvec2(left, headerTop), glm::fvec2(left + 1.0f, headerMax.y),
				 viewStyle.separator);
		}
	}
	if (viewStyle.separators) {
		fill(renderer, glm::fvec2(headerMin.x, headerMax.y - 1.0f),
			 glm::fvec2(headerMax.x, headerMax.y), viewStyle.separator);
	}
}

bool ListView::beginLabelEdit()
{
	if (!labelEditable || virtualMode)
		return false;
	const int row = currentIndex();
	if (row < 0 || row >= rowCount() || isGroupRow(row))
		return false;
	return labelEdit.begin(row, rowText(row));
}

bool ListView::commitLabelEdit()
{
	if (!labelEdit.editing)
		return false;
	const int row = labelEdit.row;
	const std::string text = labelEdit.buffer;
	labelEdit.cancel();
	setCellText(row, 0, text);
	labelEdited(row);
	return true;
}

void ListView::cancelLabelEdit()
{
	labelEdit.cancel();
}

bool ListView::typeAhead(std::string_view text)
{
	if (text.empty())
		return false;
	typeBuffer.append(text);
	const auto matches = [this](const std::string& prefix) -> int {
		for (int index = 0; index < rowCount(); ++index) {
			if (isGroupRow(index))
				continue;
			const std::string& textOfRow = rowText(index);
			if (startsWithIgnoreCase(textOfRow, prefix))
				return index;
		}
		return -1;
	};
	if (const int found = matches(typeBuffer); found >= 0) {
		setCurrentIndex(found);
		return true;
	}
	if (typeBuffer.size() > 1) {
		typeBuffer = typeBuffer.substr(typeBuffer.size() - 1);
		if (const int found = matches(typeBuffer); found >= 0) {
			setCurrentIndex(found);
			return true;
		}
	}
	return false;
}

bool ListView::keyPress(const KeyEvent& event)
{
	if (!event.pressed || !getFlag(WidgetStateFlag::Enabled))
		return ListBox::keyPress(event);
	if (labelEdit.editing) {
		switch (labelEdit.key(event)) {
		case LabelEditState::Result::Commit:
			commitLabelEdit();
			return true;
		case LabelEditState::Result::Cancel:
			cancelLabelEdit();
			return true;
		default:
			return true;
		}
	}
	if (event.code == KeyCode::Escape) {
		clearTypeAhead();
		return ListBox::keyPress(event);
	}
	if (event.code == KeyCode::Enter) {
		if (beginLabelEdit())
			return true;
		return ListBox::keyPress(event);
	}
	if (event.character >= 32 && !hasModifier(event.modifiers, KeyModifier::Control)
		&& !hasModifier(event.modifiers, KeyModifier::Alt)) {
		const std::string utf8 = event.character < 0x80
			? std::string(1, static_cast<char>(event.character))
			: Lotte::Text::encodeUtf8(std::u32string(1, event.character));
		if (typeAhead(utf8))
			return true;
	}
	return ListBox::keyPress(event);
}

void ListView::paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
							   const glm::fvec2& bottomRight, bool selected, bool hovered,
							   const Lotte::Text::TextAttributes& attributes)
{
	(void)selected;
	const TextPainter& painter = rowPainter();
	if (!painter || index < 0 || index >= rowCount()) {
		return;
	}
	if (isGroupRow(index)) {
		fill(renderer, topLeft, bottomRight, viewStyle.groupBackground);
		const std::string& header = rowText(index);
		if (!header.empty()) {
			TextBlock block;
			block.text = header;
			block.attributes = attributes;
			block.attributes.colour = viewStyle.groupText;
			block.topLeft = glm::fvec2(topLeft.x + viewStyle.columnPadding, topLeft.y);
			block.bottomRight = glm::fvec2(bottomRight.x - viewStyle.columnPadding,
				bottomRight.y);
			painter(block, renderer);
		}
		return;
	}
	if (columnList.empty()) {
		return;
	}
	if (viewStyle.separators) {
		for (int display = 1; display < columnCount(); ++display) {
			float left = 0.0f;
			float right = 0.0f;
			columnRect(columnOrderIndex[std::size_t(display)], left, right);
			fill(renderer, glm::fvec2(left, topLeft.y), glm::fvec2(left + 1.0f, bottomRight.y),
				 viewStyle.separator);
		}
	}
	for (int display = 0; display < columnCount(); ++display) {
		const int column = columnOrderIndex[std::size_t(display)];
		const std::string& cell = labelEdit.activeFor(index) && column == columnOrderIndex[0]
			? labelEdit.buffer : cellText(index, column);
		float left = 0.0f;
		float right = 0.0f;
		columnRect(column, left, right);
		const float cellLeft = left + viewStyle.columnPadding;
		float textLeft = cellLeft;
		const ListRowIcon& icon = cellIcon(index, column);
		if (icon.visible()) {
			const float height = std::min(icon.size.y,
				std::max(bottomRight.y - topLeft.y, 1.0f));
			const float width = icon.size.x * (height / icon.size.y);
			const float iconTop = topLeft.y + (bottomRight.y - topLeft.y - height) * 0.5f;
			ColouredTexturedQuad quad;
			quad.topLeft = glm::fvec2(cellLeft, iconTop);
			quad.bottomRight = glm::fvec2(cellLeft + width, iconTop + height);
			quad.uv[0] = icon.coordinates.first;
			quad.uv[1] = icon.coordinates.second;
			quad.binding = icon.binding;
			quad.colour = glm::fvec4(1.0f);
			renderer.render(quad);
			textLeft += width + std::max(listBoxStyle().rowIconGap, 0.0f);
		}
		if (cell.empty()) {
			continue;
		}
		const float textWidth = std::max(right - textLeft - viewStyle.columnPadding, 0.0f);
		TextBlock block;
		block.text = fitText(cell, attributes, textWidth);
		block.attributes = attributes;
		if (labelEdit.activeFor(index) && column == columnOrderIndex[0])
			block.attributes.underline = true;
		if (hovered) {
			// The row under the pointer says so, exactly as in a plain list: the whole row is the target
			// of the next click, not one column of it.
			block.attributes.colour = listBoxStyle().itemTextHover;
			block.attributes.underline = true;
		}
		block.topLeft = glm::fvec2(textLeft, topLeft.y);
		block.bottomRight = glm::fvec2(right - viewStyle.columnPadding, bottomRight.y);
		block.align = columnList[std::size_t(column)].align;
		painter(block, renderer);
	}
}

} // namespace Gui
} // namespace Lotte
