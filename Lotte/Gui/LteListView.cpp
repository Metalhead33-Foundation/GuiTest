#include "LteListView.hpp"
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <cmath>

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
	return viewStyle.headerHeight;
}

void ListView::setColumns(std::vector<ListViewColumn> columns)
{
	columnList = std::move(columns);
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
	// Widths are measured from the rows' own left edge, and the first column that asked for nothing
	// takes the rest: that is the whole layout algorithm, and it needs no measuring pass because a
	// column is a fixed width by definition.
	float x = start;
	float fixed = 0.0f;
	for (int column = 0; column < columnCount(); ++column) {
		if (columnList[std::size_t(column)].width > 0.0f) {
			fixed += columnList[std::size_t(column)].width;
		}
	}
	const float remaining = std::max(end - start - fixed, 0.0f);
	for (int column = 0; column < index; ++column) {
		const float width = columnList[std::size_t(column)].width > 0.0f
			? columnList[std::size_t(column)].width : remaining;
		x += width;
	}
	const float own = columnList[std::size_t(index)].width > 0.0f
		? columnList[std::size_t(index)].width : remaining;
	left = x;
	right = std::min(x + own, end);
}

int ListView::columnAt(float x) const
{
	for (int column = 0; column < columnCount(); ++column) {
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
	if (model()) {
		return ListBox::rowCount();
	}
	return virtualMode ? virtualRowCount : int(cellRows.size());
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
	// The selection is a set sized to the rows, so a new count has to re-clamp it: a source that
	// shrank cannot leave a selected row that no longer exists.
	clampView();
}

void ListView::setModel(std::shared_ptr<const ItemModel> value)
{
	virtualMode = false;
	rowProvider = nullptr;
	virtualRowCount = 0;
	cellRows.clear();
	drawnCellsRow = -1;
	drawnCells.clear();
	ListBox::setModel(std::move(value));
}

const std::vector<std::string>& ListView::cellsOf(int index) const
{
	static const std::vector<std::string> none;
	if (model()) {
		if (drawnCellsRow != index) {
			drawnCells = model()->cells(index);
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
	if (virtualMode || model() || row < 0 || row >= rowCount() || column < 0) {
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

	for (int column = 0; column < columnCount(); ++column) {
		float left = 0.0f;
		float right = 0.0f;
		columnRect(column, left, right);
		const std::string& caption = columnList[std::size_t(column)].caption;
		if (rowPainter() && !caption.empty()) {
			TextBlock block;
			block.text = fitText(caption, attributes, right - left - 2.0f * viewStyle.columnPadding);
			block.attributes = attributes;
			block.attributes.colour = viewStyle.headerText;
			block.topLeft = glm::fvec2(left + viewStyle.columnPadding, headerMin.y);
			block.bottomRight = glm::fvec2(right - viewStyle.columnPadding, headerMax.y);
			block.align = columnList[std::size_t(column)].align;
			rowPainter()(block, renderer);
		}
		if (viewStyle.separators && column > 0) {
			fill(renderer, glm::fvec2(left, headerMin.y), glm::fvec2(left + 1.0f, headerMax.y),
				 viewStyle.separator);
		}
	}
	if (viewStyle.separators) {
		fill(renderer, glm::fvec2(headerMin.x, headerMax.y - 1.0f),
			 glm::fvec2(headerMax.x, headerMax.y), viewStyle.separator);
	}
}

void ListView::paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
							   const glm::fvec2& bottomRight, bool selected, bool hovered,
							   const Lotte::Text::TextAttributes& attributes)
{
	(void)selected;
	const TextPainter& painter = rowPainter();
	if (!painter || index < 0 || index >= rowCount() || columnList.empty()) {
		return;
	}
	if (viewStyle.separators) {
		for (int column = 1; column < columnCount(); ++column) {
			float left = 0.0f;
			float right = 0.0f;
			columnRect(column, left, right);
			fill(renderer, glm::fvec2(left, topLeft.y), glm::fvec2(left + 1.0f, bottomRight.y),
				 viewStyle.separator);
		}
	}
	for (int column = 0; column < columnCount(); ++column) {
		const std::string& cell = cellText(index, column);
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
