#include <Lotte/Gui/Controls/LteGrid.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Models/LteProxyModel.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

Grid::Grid()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

Grid::~Grid()
{
	disconnectModel();
}

void Grid::disconnectModel()
{
	resetLink.disconnect();
	insertedLink.disconnect();
	removedLink.disconnect();
	movedLink.disconnect();
	layoutLink.disconnect();
}

void Grid::setModel(std::shared_ptr<AbstractItemModel> value)
{
	if (editing) {
		cancelEdit();
	}
	disconnectModel();
	itemModel = std::move(value);
	current = GridCell {};
	anchor = GridCell {};
	currentSource.reset();
	anchorSource.reset();
	top = 0;
	left = 0;
	if (itemModel) {
		resetLink = Elv::Util::ScopedConnection<>(itemModel->modelReset.connect([this] {
			refreshModel();
		}));
		insertedLink = Elv::Util::ScopedConnection<ItemIndex, int, int>(
			itemModel->rowsInserted.connect([this](ItemIndex, int, int) { refreshModel(); }));
		removedLink = Elv::Util::ScopedConnection<ItemIndex, int, int>(
			itemModel->rowsRemoved.connect([this](ItemIndex, int, int) { refreshModel(); }));
		movedLink = Elv::Util::ScopedConnection<ItemIndex, int, int, ItemIndex, int>(
			itemModel->rowsMoved.connect([this](ItemIndex, int, int, ItemIndex, int) {
				refreshModel();
			}));
		layoutLink = Elv::Util::ScopedConnection<>(itemModel->layoutChanged.connect([this] {
			refreshModel();
		}));
	}
	refreshModel();
}

void Grid::refreshModel()
{
	if (editing) {
		cancelEdit();
	}
	const GridCell previousCurrent = current;
	const GridRange previousRange = selectionRange();
	restoreSelectionFromSource();
	clampView();
	if (previousCurrent != current) {
		currentCellChanged(current.row, current.column);
	}
	if (!(previousRange == selectionRange())) {
		selectionChanged();
	}
}

void Grid::clampView()
{
	const int rows = rowCount();
	const int columns = columnCount();
	frozenRowCount = std::clamp(frozenRowCount, 0, rows);
	frozenColumnCount = std::clamp(frozenColumnCount, 0, columns);

	// Rows: `top` is a scrolling row, so it starts at the frozen count and cannot pass the last
	// page of scrolling rows.
	const int scrollRows = std::max(rows - frozenRowCount, 0);
	const int perPage = pageRows();
	top = std::clamp(top, frozenRowCount,
		frozenRowCount + std::max(scrollRows - perPage, 0));

	// Columns: `left` is a scrolling column and cannot pass the last one.
	const int maxLeft = std::max(frozenColumnCount, columns - 1);
	left = std::clamp(left, std::min(frozenColumnCount, maxLeft), maxLeft);

	if (rows == 0 || columns == 0) {
		current = GridCell {};
		anchor = GridCell {};
		return;
	}
	if (current.isValid()) {
		current.row = std::clamp(current.row, 0, rows - 1);
		current.column = std::clamp(current.column, 0, columns - 1);
	}
	if (anchor.isValid()) {
		anchor.row = std::clamp(anchor.row, 0, rows - 1);
		anchor.column = std::clamp(anchor.column, 0, columns - 1);
	}
}

void Grid::rememberSelectionSource()
{
	const auto* proxy = dynamic_cast<const AbstractProxyModel*>(itemModel.get());
	if (proxy == nullptr) {
		currentSource.reset();
		anchorSource.reset();
		return;
	}
	currentSource = current.isValid()
		? std::optional<ItemIndex>(proxy->mapToSource(cellIndex(current.row, current.column)))
		: std::nullopt;
	anchorSource = anchor.isValid()
		? std::optional<ItemIndex>(proxy->mapToSource(cellIndex(anchor.row, anchor.column)))
		: std::nullopt;
}

void Grid::restoreSelectionFromSource()
{
	const auto* proxy = dynamic_cast<const AbstractProxyModel*>(itemModel.get());
	if (proxy == nullptr) {
		return;
	}
	restoringSelection = true;
	if (currentSource.has_value()) {
		const ItemIndex mapped = proxy->mapFromSource(*currentSource);
		if (mapped.isValid()) {
			current = GridCell { mapped.row(), mapped.column() };
		} else {
			current = GridCell {};
			currentSource.reset();
		}
	}
	if (anchorSource.has_value()) {
		const ItemIndex mapped = proxy->mapFromSource(*anchorSource);
		if (mapped.isValid()) {
			anchor = GridCell { mapped.row(), mapped.column() };
		} else {
			anchor = current;
			anchorSource.reset();
		}
	} else if (!current.isValid()) {
		anchor = GridCell {};
	}
	restoringSelection = false;
}

namespace {

/// @brief Width and height of a widget's rectangle, ignoring corner order.
glm::fvec2 localExtent(const Widget& widget) noexcept
{
	return glm::abs(widget.bottomRight() - widget.topLeft());
}

} // namespace

int Grid::rowCount() const
{
	return itemModel ? std::max(itemModel->rowCount(), 0) : 0;
}

int Grid::columnCount() const
{
	return itemModel ? std::max(itemModel->columnCount(), 0) : 0;
}

std::string Grid::cellText(int row, int column) const
{
	if (itemModel == nullptr || row < 0 || row >= rowCount() || column < 0
		|| column >= columnCount()) {
		return {};
	}
	const ItemIndex index = itemModel->index(row, column);
	if (!index.isValid()) {
		return {};
	}
	return itemModel->data(index, ItemRole::Display).sortText();
}

ItemIndex Grid::cellIndex(int row, int column) const
{
	if (itemModel == nullptr || row < 0 || row >= rowCount() || column < 0
		|| column >= columnCount()) {
		return {};
	}
	return itemModel->index(row, column);
}

bool Grid::isCellEditable(int row, int column) const
{
	const ItemIndex index = cellIndex(row, column);
	return index.isValid() && itemModel != nullptr
		&& hasItemFlag(itemModel->flags(index), ItemFlag::Editable);
}

float Grid::frozenWidth() const
{
	float width = 0.0f;
	for (int column = 0; column < frozenColumnCount; ++column) {
		width += columnWidth(column);
	}
	return width;
}

float Grid::bodyHeight() const
{
	return std::max(localExtent(*this).y - style.headerHeight, 0.0f);
}

int Grid::pageRows() const
{
	if (style.rowHeight <= 0.0f) {
		return 0;
	}
	const float scrolling = std::max(bodyHeight() - float(frozenRowCount) * style.rowHeight, 0.0f);
	return int(std::floor(scrolling / style.rowHeight));
}

int Grid::pageColumns() const
{
	const float band = localExtent(*this).x - frozenWidth();
	if (band <= 0.0f) {
		return 0;
	}
	float used = 0.0f;
	int count = 0;
	for (int column = left; column < columnCount(); ++column) {
		const float width = columnWidth(column);
		if (used + width > band) {
			break;
		}
		used += width;
		++count;
	}
	return count;
}

bool Grid::rowGeometry(int row, float& y) const
{
	if (row < 0 || row >= rowCount()) {
		return false;
	}
	const float height = localExtent(*this).y;
	const float bodyTop = style.headerHeight;
	if (row < frozenRowCount) {
		y = bodyTop + float(row) * style.rowHeight;
		return y < height;
	}
	if (row < top) {
		return false;
	}
	y = bodyTop + float(frozenRowCount) * style.rowHeight + float(row - top) * style.rowHeight;
	return y < height && y + style.rowHeight > bodyTop;
}

bool Grid::columnGeometry(int column, float& x, float& width) const
{
	if (column < 0 || column >= columnCount()) {
		return false;
	}
	width = columnWidth(column);
	if (column < frozenColumnCount) {
		x = 0.0f;
		for (int previous = 0; previous < column; ++previous) {
			x += columnWidth(previous);
		}
		return true;
	}
	if (column < left) {
		return false;
	}
	x = frozenWidth();
	for (int previous = left; previous < column; ++previous) {
		x += columnWidth(previous);
	}
	// A scrolling column whose left edge is past the widget is not part of the view.
	return x < localExtent(*this).x;
}

bool Grid::cellGeometry(int row, int column, glm::fvec2& topLeft, glm::fvec2& bottomRight) const
{
	float x = 0.0f;
	float width = 0.0f;
	float y = 0.0f;
	if (!columnGeometry(column, x, width) || !rowGeometry(row, y)) {
		topLeft = glm::fvec2(0.0f);
		bottomRight = glm::fvec2(0.0f);
		return false;
	}
	topLeft = glm::fvec2(x, y);
	bottomRight = glm::fvec2(x + width, y + style.rowHeight);
	return true;
}

bool Grid::cellRect(int row, int column, glm::fvec2& topLeft, glm::fvec2& bottomRight) const
{
	return cellGeometry(row, column, topLeft, bottomRight);
}

bool Grid::headerRect(int column, glm::fvec2& topLeft, glm::fvec2& bottomRight) const
{
	float x = 0.0f;
	float width = 0.0f;
	if (style.headerHeight <= 0.0f || !columnGeometry(column, x, width)) {
		topLeft = glm::fvec2(0.0f);
		bottomRight = glm::fvec2(0.0f);
		return false;
	}
	topLeft = glm::fvec2(x, 0.0f);
	bottomRight = glm::fvec2(x + width, style.headerHeight);
	return true;
}

GridCell Grid::cellAt(const glm::fvec2& offset) const
{
	const glm::fvec2 extent = localExtent(*this);
	if (offset.x < 0.0f || offset.y < 0.0f || offset.x >= extent.x || offset.y >= extent.y) {
		return {};
	}
	if (offset.y < style.headerHeight || style.rowHeight <= 0.0f) {
		return {};
	}
	const int rows = rowCount();
	const int columns = columnCount();
	if (rows == 0 || columns == 0) {
		return {};
	}
	int row = -1;
	const float bodyTop = style.headerHeight;
	for (int candidate = 0; candidate < frozenRowCount; ++candidate) {
		const float y = bodyTop + float(candidate) * style.rowHeight;
		if (offset.y >= y && offset.y < y + style.rowHeight) {
			row = candidate;
			break;
		}
	}
	if (row < 0) {
		const float scrollTop = bodyTop + float(frozenRowCount) * style.rowHeight;
		if (offset.y >= scrollTop) {
			const int candidate = top + int((offset.y - scrollTop) / style.rowHeight);
			if (candidate >= top && candidate < rows) {
				row = candidate;
			}
		}
	}
	if (row < 0) {
		return {};
	}
	int column = -1;
	float x = 0.0f;
	for (int candidate = 0; candidate < frozenColumnCount; ++candidate) {
		const float width = columnWidth(candidate);
		if (offset.x >= x && offset.x < x + width) {
			column = candidate;
			break;
		}
		x += width;
	}
	if (column < 0 && offset.x >= x) {
		for (int candidate = left; candidate < columns; ++candidate) {
			const float width = columnWidth(candidate);
			if (offset.x >= x && offset.x < x + width) {
				column = candidate;
				break;
			}
			x += width;
			if (x >= extent.x) {
				break;
			}
		}
	}
	if (column < 0) {
		return {};
	}
	return GridCell { row, column };
}

int Grid::visibleRowCount() const
{
	const int rows = rowCount();
	const int frozen = std::min(frozenRowCount, rows);
	const int scrolling = std::min(pageRows(), std::max(rows - top, 0));
	return frozen + scrolling;
}

int Grid::visibleColumnCount() const
{
	const int columns = columnCount();
	const int frozen = std::min(frozenColumnCount, columns);
	return frozen + pageColumns();
}

void Grid::setFrozenColumns(int count)
{
	frozenColumnCount = std::max(count, 0);
	clampView();
}

void Grid::setFrozenRows(int count)
{
	frozenRowCount = std::max(count, 0);
	clampView();
}

void Grid::setTopRow(int row)
{
	top = row;
	clampView();
}

void Grid::setLeftColumn(int column)
{
	left = column;
	clampView();
}

void Grid::ensureCellVisible(int row, int column)
{
	const int rows = rowCount();
	if (row >= frozenRowCount && row < rows) {
		const int perPage = std::max(pageRows(), 1);
		if (row < top) {
			top = row;
		} else if (row >= top + perPage) {
			top = row - perPage + 1;
		}
	}
	const int columns = columnCount();
	if (column >= frozenColumnCount && column < columns) {
		const float band = localExtent(*this).x - frozenWidth();
		if (column < left) {
			left = column;
		} else {
			// Pull `left` forward only while the columns from it to `column` would overflow.
			while (left < column) {
				float used = 0.0f;
				for (int candidate = left; candidate <= column; ++candidate) {
					used += columnWidth(candidate);
				}
				if (used <= band) {
					break;
				}
				++left;
			}
		}
	}
	clampView();
}

void Grid::setColumnWidth(int column, float width)
{
	if (column < 0 || width < 0.0f) {
		return;
	}
	if (width <= 0.0f) {
		columnWidths.erase(column);
	} else {
		columnWidths[column] = width;
	}
	clampView();
}

float Grid::columnWidth(int column) const noexcept
{
	const auto found = columnWidths.find(column);
	return found != columnWidths.end() ? found->second : style.columnWidth;
}

bool Grid::autoSizeColumn(int column)
{
	if (!measurer || column < 0 || column >= columnCount()) {
		return false;
	}
	const auto measure = [this](const std::string& text) {
		if (text.empty()) {
			return 0.0f;
		}
		return std::max(measurer(text, cellAttributes).x, 0.0f);
	};
	float width = style.minimumColumnWidth;
	if (itemModel != nullptr) {
		width = std::max(width,
			measure(itemModel->headerData(column, ItemOrientation::Horizontal, ItemRole::Display)));
	}
	// Only the rows in the view are sampled: a virtual grid cannot measure every row it owns.
	const int rows = rowCount();
	const int scrollingEnd = top + pageRows();
	for (int row = 0; row < rows; ++row) {
		if (row >= frozenRowCount && (row < top || row >= scrollingEnd)) {
			continue;
		}
		width = std::max(width, measure(cellText(row, column)));
	}
	columnWidths[column] = width + 2.0f * style.cellPadding;
	return true;
}

void Grid::autoSizeColumns()
{
	for (int column = 0; column < columnCount(); ++column) {
		autoSizeColumn(column);
	}
}

void Grid::setSelectionMode(SelectionMode value)
{
	const GridRange before = selectionRange();
	mode = value;
	if (mode != SelectionMode::MultiExtended) {
		anchor = current;
	}
	if (!restoringSelection) {
		rememberSelectionSource();
	}
	if (!(before == selectionRange())) {
		selectionChanged();
	}
}

GridRange Grid::selectionRange() const noexcept
{
	if (!current.isValid() || mode == SelectionMode::NoSelection) {
		return GridRange {};
	}
	if (mode == SelectionMode::MultiExtended && anchor.isValid()) {
		return GridRange { std::min(anchor.row, current.row), std::min(anchor.column, current.column),
			std::max(anchor.row, current.row), std::max(anchor.column, current.column) };
	}
	return GridRange { current.row, current.column, current.row, current.column };
}

bool Grid::isCellSelected(int row, int column) const noexcept
{
	return selectionRange().contains(row, column);
}

void Grid::applySelection(int row, int column, bool extend, bool scrollIntoView)
{
	const int rows = rowCount();
	const int columns = columnCount();
	if (rows == 0 || columns == 0 || row < 0 || column < 0 || row >= rows || column >= columns) {
		clearSelection();
		return;
	}
	const GridCell previousCurrent = current;
	const GridRange previousRange = selectionRange();
	const bool extendNow = extend && mode == SelectionMode::MultiExtended && anchor.isValid();
	if (!extendNow) {
		anchor = GridCell { row, column };
	}
	current = GridCell { row, column };
	if (!restoringSelection) {
		rememberSelectionSource();
	}
	if (scrollIntoView) {
		ensureCellVisible(row, column);
	}
	if (previousCurrent != current) {
		currentCellChanged(current.row, current.column);
	}
	if (!(previousRange == selectionRange())) {
		selectionChanged();
	}
}

void Grid::setCurrentCell(int row, int column, bool scrollIntoView)
{
	applySelection(row, column, false, scrollIntoView);
}

void Grid::selectCell(int row, int column, bool extend, bool scrollIntoView)
{
	applySelection(row, column, extend, scrollIntoView);
}

void Grid::selectRange(const GridCell& first, const GridCell& last)
{
	const int rows = rowCount();
	const int columns = columnCount();
	if (rows == 0 || columns == 0 || !first.isValid() || !last.isValid()) {
		clearSelection();
		return;
	}
	const GridCell clampedFirst { std::clamp(first.row, 0, rows - 1),
		std::clamp(first.column, 0, columns - 1) };
	const GridCell clampedLast { std::clamp(last.row, 0, rows - 1),
		std::clamp(last.column, 0, columns - 1) };
	const GridCell previousCurrent = current;
	const GridRange previousRange = selectionRange();
	anchor = clampedFirst;
	current = clampedLast;
	if (!restoringSelection) {
		rememberSelectionSource();
	}
	ensureCellVisible(current.row, current.column);
	if (previousCurrent != current) {
		currentCellChanged(current.row, current.column);
	}
	if (!(previousRange == selectionRange())) {
		selectionChanged();
	}
}

void Grid::clearSelection()
{
	const bool hadCurrent = current.isValid();
	const bool hadRange = selectionRange().isValid();
	current = GridCell {};
	anchor = GridCell {};
	currentSource.reset();
	anchorSource.reset();
	if (hadCurrent) {
		currentCellChanged(-1, -1);
	}
	if (hadRange) {
		selectionChanged();
	}
}

bool Grid::beginEdit()
{
	if (editing) {
		return true;
	}
	if (!current.isValid() || !isCellEditable(current.row, current.column)) {
		return false;
	}
	const ItemIndex index = cellIndex(current.row, current.column);
	if (!index.isValid()) {
		return false;
	}
	if (!editor) {
		editor = std::make_unique<TextInput>();
		editor->setPainter(painter);
		editor->setTextMeasurer(measurer);
		editor->setClipboard(clipboardRead, clipboardWrite);
	}
	const ItemData editData = itemModel->data(index, ItemRole::Edit);
	const std::string initial = editData.isValid() ? editData.sortText()
		: cellText(current.row, current.column);
	editor->setText(initial);
	// Whole text selected: typing replaces the value, which is how a grid cell edit starts.
	editor->selectAll();
	editor->setFocus(true);
	editingItem = index;
	editing = true;
	editError.clear();
	updateEditorGeometry();
	editStarted(editingItem);
	return true;
}

bool Grid::commitEdit()
{
	if (!editing) {
		return true;
	}
	const std::string value = editor ? editor->text() : std::string();
	if (validator) {
		std::string error;
		if (!validator(editingItem, value, &error)) {
			editError = error.empty() ? "the value was refused" : error;
			editRejected(editingItem);
			return false;
		}
	}
	if (!itemModel || !itemModel->setData(editingItem, ItemData(value), ItemRole::Edit)) {
		editError = "the model refused the value";
		editRejected(editingItem);
		return false;
	}
	const ItemIndex edited = editingItem;
	endEdit();
	editError.clear();
	cellEdited(edited);
	return true;
}

void Grid::cancelEdit()
{
	if (!editing) {
		return;
	}
	const ItemIndex cancelled = editingItem;
	endEdit();
	editError.clear();
	editCancelled(cancelled);
}

void Grid::endEdit()
{
	editing = false;
	editingItem = ItemIndex {};
	if (editor) {
		editor->setFocus(false);
	}
}

void Grid::insertText(std::string_view text)
{
	if (text.empty()) {
		return;
	}
	if (editing) {
		if (editor) {
			editor->insertText(text);
		}
		return;
	}
	// Typing on an editable cell starts editing and replaces the old value.
	if (beginEdit() && editor) {
		editor->insertText(text);
	}
}

void Grid::updateEditorGeometry()
{
	if (!editor || !current.isValid()) {
		return;
	}
	glm::fvec2 localTopLeft(0.0f);
	glm::fvec2 localBottomRight(0.0f);
	if (!cellGeometry(current.row, current.column, localTopLeft, localBottomRight)) {
		return;
	}
	const glm::fvec2 origin = glm::min(topLeft(), bottomRight());
	const glm::fvec2 extent = localExtent(*this);
	const glm::fvec2 top = origin + glm::max(localTopLeft, glm::fvec2(0.0f, style.headerHeight));
	const glm::fvec2 bottom = glm::min(origin + localBottomRight, origin + extent);
	editor->setPosition(top, glm::max(bottom, top));
}

void Grid::setClipboard(std::function<std::string()> read,
	std::function<void(std::string_view)> write)
{
	clipboardRead = std::move(read);
	clipboardWrite = std::move(write);
	if (editor) {
		editor->setClipboard(clipboardRead, clipboardWrite);
	}
}

std::string Grid::copySelection(bool includeHeaders) const
{
	const GridRange range = selectionRange();
	if (!range.isValid()) {
		return {};
	}
	std::string out;
	bool firstLine = true;
	const auto appendLine = [&out, &firstLine](const std::string& line) {
		if (!firstLine) {
			out += '\n';
		}
		out += line;
		firstLine = false;
	};
	if (includeHeaders) {
		std::string header;
		for (int column = range.firstColumn; column <= range.lastColumn; ++column) {
			if (column > range.firstColumn) {
				header += '\t';
			}
			if (itemModel != nullptr) {
				header += itemModel->headerData(column, ItemOrientation::Horizontal,
					ItemRole::Display);
			}
		}
		appendLine(header);
	}
	for (int row = range.firstRow; row <= range.lastRow; ++row) {
		std::string line;
		for (int column = range.firstColumn; column <= range.lastColumn; ++column) {
			if (column > range.firstColumn) {
				line += '\t';
			}
			line += cellText(row, column);
		}
		appendLine(line);
	}
	if (clipboardWrite) {
		clipboardWrite(out);
	}
	return out;
}

bool Grid::pasteFromClipboard()
{
	if (!clipboardRead) {
		return false;
	}
	const std::string text = clipboardRead();
	if (text.empty()) {
		return false;
	}
	return pasteText(text);
}

bool Grid::pasteText(std::string_view text)
{
	if (!itemModel || text.empty()) {
		return false;
	}
	GridCell origin { 0, 0 };
	const GridRange range = selectionRange();
	if (range.isValid()) {
		origin = GridCell { range.firstRow, range.firstColumn };
	}
	const int rows = rowCount();
	const int columns = columnCount();
	bool wrote = false;
	int rowOffset = 0;
	std::size_t lineStart = 0;
	while (lineStart < text.size()) {
		const std::size_t newline = text.find('\n', lineStart);
		std::string_view line = text.substr(lineStart,
			newline == std::string_view::npos ? std::string_view::npos : newline - lineStart);
		if (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		const int targetRow = origin.row + rowOffset;
		if (targetRow >= rows) {
			break;
		}
		int columnOffset = 0;
		std::size_t cellStart = 0;
		while (true) {
			const std::size_t tab = line.find('\t', cellStart);
			const std::string_view cell = line.substr(cellStart,
				tab == std::string_view::npos ? std::string_view::npos : tab - cellStart);
			const int targetColumn = origin.column + columnOffset;
			if (targetColumn < columns && isCellEditable(targetRow, targetColumn)) {
				const ItemIndex index = cellIndex(targetRow, targetColumn);
				if (itemModel->setData(index, ItemData(std::string(cell)), ItemRole::Edit)) {
					wrote = true;
				}
			}
			if (tab == std::string_view::npos) {
				break;
			}
			cellStart = tab + 1;
			++columnOffset;
		}
		++rowOffset;
		if (newline == std::string_view::npos) {
			break;
		}
		lineStart = newline + 1;
	}
	return wrote;
}

void Grid::sortByColumn(int column)
{
	if (column < 0 || column >= columnCount()) {
		return;
	}
	if (sortColumnValue == column) {
		sortAscendingValue = !sortAscendingValue;
	} else {
		sortColumnValue = column;
		sortAscendingValue = true;
	}
	if (auto* proxy = dynamic_cast<SortFilterProxyModel*>(itemModel.get())) {
		proxy->setSortColumn(column);
		proxy->setSortOrder(sortAscendingValue ? SortFilterProxyModel::SortOrder::Ascending
			: SortFilterProxyModel::SortOrder::Descending);
	}
	sortChanged(column, sortAscendingValue);
}

void Grid::setGridStyle(const GridStyle& value)
{
	style = value;
	clampView();
}

void Grid::setTextPainter(TextPainter value)
{
	painter = std::move(value);
	if (editor) {
		editor->setPainter(painter);
	}
}

void Grid::setTextMeasurer(TextMeasurer value)
{
	measurer = std::move(value);
	if (editor) {
		editor->setTextMeasurer(measurer);
	}
}

void Grid::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void Grid::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

bool Grid::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
	std::uint8_t clicks)
{
	if (hidden() || button != 0) {
		return false;
	}
	const glm::fvec2 extent = localExtent(*this);
	if (offset.x < 0.0f || offset.y < 0.0f || offset.x >= extent.x || offset.y >= extent.y) {
		return false;
	}
	if (editing && editor) {
		const glm::fvec2 origin = glm::min(topLeft(), bottomRight());
		const glm::fvec2 windowPoint = origin + offset;
		const glm::fvec2 editorMin = glm::min(editor->topLeft(), editor->bottomRight());
		const glm::fvec2 editorMax = glm::max(editor->topLeft(), editor->bottomRight());
		const bool insideEditor = windowPoint.x >= editorMin.x && windowPoint.x < editorMax.x
			&& windowPoint.y >= editorMin.y && windowPoint.y < editorMax.y;
		if (state == 0) {
			dragging = false;
			if (insideEditor) {
				editor->onClick(windowPoint - editorMin, button, 0, clicks);
				return true;
			}
			return false;
		}
		if (insideEditor) {
			editor->onClick(windowPoint - editorMin, button, state, clicks);
			return true;
		}
		// A press elsewhere commits the edit; a refused commit keeps editing and swallows it.
		if (!commitEdit()) {
			return true;
		}
	}
	if (state == 0) {
		dragging = false;
		return true;
	}
	if (offset.y < style.headerHeight) {
		const GridCell header = cellAt(glm::fvec2(offset.x, style.headerHeight + 0.5f));
		if (header.isValid()) {
			headerClicked(header.column);
			sortByColumn(header.column);
			return true;
		}
		return false;
	}
	const GridCell cell = cellAt(offset);
	if (!cell.isValid()) {
		return false;
	}
	const bool shift = hasModifier(pointerModifiers(), KeyModifier::Shift);
	applySelection(cell.row, cell.column, shift, false);
	dragging = mode == SelectionMode::MultiExtended;
	if (clicks >= 2) {
		beginEdit();
	}
	return true;
}

void Grid::onPointerMove(const glm::fvec2& offset)
{
	if (!dragging || !current.isValid()) {
		return;
	}
	const GridCell cell = cellAt(offset);
	if (!cell.isValid() || (cell.row == current.row && cell.column == current.column)) {
		return;
	}
	applySelection(cell.row, cell.column, mode == SelectionMode::MultiExtended, true);
}

bool Grid::onWheel(float notches, const glm::fvec2& offset)
{
	if (hidden() || editing || notches == 0.0f) {
		return false;
	}
	const glm::fvec2 extent = localExtent(*this);
	if (offset.x < 0.0f || offset.y < 0.0f || offset.x >= extent.x || offset.y >= extent.y) {
		return false;
	}
	// Positive notches are away from the user (wheel up), so the top row moves towards zero.
	setTopRow(top - int(std::lround(notches * 3.0f)));
	return true;
}

bool Grid::keyPress(const KeyEvent& event)
{
	if (!event.pressed || hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	if (editing && editor) {
		if (event.code == KeyCode::Escape) {
			cancelEdit();
			return true;
		}
		if (event.code == KeyCode::Enter) {
			commitEdit();
			return true;
		}
		return editor->keyPress(event);
	}
	const int rows = rowCount();
	const int columns = columnCount();
	if (rows == 0 || columns == 0) {
		return false;
	}
	if (event.code == KeyCode::Enter) {
		if (current.isValid() && isCellEditable(current.row, current.column)) {
			beginEdit();
			return true;
		}
		return false;
	}
	if (hasModifier(event.modifiers, KeyModifier::Control) && event.character != 0) {
		if (event.character == 'c') {
			copySelection(false);
			return true;
		}
		if (event.character == 'v') {
			pasteFromClipboard();
			return true;
		}
	}
	const bool shift = hasModifier(event.modifiers, KeyModifier::Shift);
	const bool control = hasModifier(event.modifiers, KeyModifier::Control);
	int row = current.isValid() ? current.row : 0;
	int column = current.isValid() ? current.column : 0;
	switch (event.code) {
		case KeyCode::Left:
			column = control ? 0 : column - 1;
			break;
		case KeyCode::Right:
			column = control ? columns - 1 : column + 1;
			break;
		case KeyCode::Up:
			row = control ? 0 : row - 1;
			break;
		case KeyCode::Down:
			row = control ? rows - 1 : row + 1;
			break;
		case KeyCode::Home:
			column = 0;
			if (control) {
				row = 0;
			}
			break;
		case KeyCode::End:
			column = columns - 1;
			if (control) {
				row = rows - 1;
			}
			break;
		case KeyCode::PageUp:
			row -= std::max(pageRows(), 1);
			break;
		case KeyCode::PageDown:
			row += std::max(pageRows(), 1);
			break;
		default:
			return false;
	}
	row = std::clamp(row, 0, rows - 1);
	column = std::clamp(column, 0, columns - 1);
	applySelection(row, column, shift, true);
	return true;
}

void Grid::fill(GuiRenderer& renderer, const glm::fvec2& topLeftCorner,
	const glm::fvec2& bottomRightCorner, const glm::fvec4& colour)
{
	ColouredQuad quad;
	quad.topLeft = glm::min(topLeftCorner, bottomRightCorner);
	quad.bottomRight = glm::max(topLeftCorner, bottomRightCorner);
	quad.colour = colour;
	renderer.render(quad);
}

void Grid::paintText(GuiRenderer& renderer, const std::string& text,
	const glm::fvec2& topLeftCorner, const glm::fvec2& bottomRightCorner,
	const glm::fvec4& colour) const
{
	if (!painter || text.empty()) {
		return;
	}
	TextBlock block;
	block.text = text;
	block.attributes = cellAttributes;
	block.attributes.colour = colour;
	block.topLeft = topLeftCorner;
	block.bottomRight = bottomRightCorner;
	block.align = LabelAlign::Left;
	painter(block, renderer);
}

void Grid::setCellDecoration(int row, int column, GridDecoration decoration)
{
	const std::uint64_t key = (std::uint64_t(std::uint32_t(row)) << 32) | std::uint32_t(column);
	decorations[key] = std::move(decoration);
}

void Grid::clearCellDecorations()
{
	decorations.clear();
}

void Grid::setDecorationProvider(GridDecorationProvider provider)
{
	decorationProvider = std::move(provider);
}

std::optional<GridDecoration> Grid::decorationAt(int row, int column) const
{
	const std::uint64_t key = (std::uint64_t(std::uint32_t(row)) << 32) | std::uint32_t(column);
	const auto found = decorations.find(key);
	if (found != decorations.end())
		return found->second;
	if (decorationProvider)
		return decorationProvider(row, column);
	return std::nullopt;
}

void Grid::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 origin = glm::min(topLeft(), bottomRight());
	const glm::fvec2 extent = localExtent(*this);
	const glm::fvec2 maximum = origin + extent;
	if (extent.x <= 0.0f || extent.y <= 0.0f) {
		return;
	}
	fill(renderer, origin, maximum, style.background);
	const float headerBottom = origin.y + style.headerHeight;
	if (style.headerHeight > 0.0f) {
		fill(renderer, origin, glm::fvec2(maximum.x, std::min(headerBottom, maximum.y)),
			style.headerBackground);
	}
	const GridRange selection = selectionRange();
	const int rows = rowCount();
	const int columns = columnCount();
	// The body is clipped below the header when the renderer can clip at all.
	const Gfx::PixelRect clip { origin.x, std::min(headerBottom, maximum.y), extent.x,
		std::max(maximum.y - headerBottom, 0.0f) };
	const bool clipped = renderer.supportsClipping() && clip.height > 0.0f;
	if (clipped) {
		renderer.pushClip(clip);
	}
	for (int row = 0; row < rows; ++row) {
		float localY = 0.0f;
		if (!rowGeometry(row, localY)) {
			continue;
		}
		for (int column = 0; column < columns; ++column) {
			float localX = 0.0f;
			float width = 0.0f;
			if (!columnGeometry(column, localX, width)) {
				continue;
			}
			// An edge cell may be only partially visible; clamp it to the widget so nothing is
			// drawn outside the control even when the renderer cannot clip.
			const glm::fvec2 cellTopLeft = glm::max(origin + glm::fvec2(localX, localY), origin);
			const glm::fvec2 cellBottomRight = glm::min(
				origin + glm::fvec2(localX + width, localY + style.rowHeight), maximum);
			if (cellBottomRight.x <= cellTopLeft.x || cellBottomRight.y <= cellTopLeft.y) {
				continue;
			}
			if (selection.contains(row, column)) {
				fill(renderer, cellTopLeft, cellBottomRight, style.selection);
			}
			const std::optional<GridDecoration> decoration = decorationAt(row, column);
			if (decoration && decoration->hasBackground) {
				fill(renderer, cellTopLeft, cellBottomRight, decoration->background);
			}
			// The editor covers the cell it edits.
			const bool coveredByEditor = editing && current.row == row && current.column == column;
			if (!coveredByEditor) {
				paintText(renderer, cellText(row, column),
					cellTopLeft + glm::fvec2(style.cellPadding, 0.0f),
					glm::max(cellBottomRight - glm::fvec2(style.cellPadding, 0.0f), cellTopLeft),
					decoration && decoration->hasForeground ? decoration->foreground : style.cellText);
			}
			if (decoration && decoration->error) {
				fill(renderer, glm::fvec2(cellBottomRight.x - 6.0f, cellTopLeft.y + 2.0f),
					glm::fvec2(cellBottomRight.x - 2.0f, cellTopLeft.y + 6.0f),
					glm::fvec4(0.90f, 0.22f, 0.22f, 1.0f));
			}
			if (style.gridLines) {
				fill(renderer, glm::fvec2(cellBottomRight.x - 1.0f, cellTopLeft.y), cellBottomRight,
					style.gridLine);
				fill(renderer, glm::fvec2(cellTopLeft.x, cellBottomRight.y - 1.0f), cellBottomRight,
					style.gridLine);
			}
		}
	}
	if (clipped) {
		renderer.popClip();
	}
	if (style.headerHeight > 0.0f && itemModel != nullptr) {
		for (int column = 0; column < columns; ++column) {
			float localX = 0.0f;
			float width = 0.0f;
			if (!columnGeometry(column, localX, width)) {
				continue;
			}
			const glm::fvec2 headerTopLeft = origin + glm::fvec2(localX, 0.0f);
			const glm::fvec2 headerBottomRight =
				origin + glm::fvec2(localX + width, std::min(style.headerHeight, extent.y));
			if (headerBottomRight.x <= origin.x || headerTopLeft.x >= maximum.x) {
				continue;
			}
			paintText(renderer,
				itemModel->headerData(column, ItemOrientation::Horizontal, ItemRole::Display),
				headerTopLeft + glm::fvec2(style.cellPadding, 0.0f),
				headerBottomRight - glm::fvec2(style.cellPadding, 0.0f), style.headerText);
		}
	}
	if (frozenColumnCount > 0 && frozenColumnCount < columns) {
		const float x = origin.x + frozenWidth();
		if (x > origin.x && x < maximum.x) {
			fill(renderer, glm::fvec2(x - 1.0f, origin.y), glm::fvec2(x + 1.0f, maximum.y),
				style.frozenSeparator);
		}
	}
	if (frozenRowCount > 0 && frozenRowCount < rows) {
		const float y = origin.y + style.headerHeight + float(frozenRowCount) * style.rowHeight;
		if (y > headerBottom && y < maximum.y) {
			fill(renderer, glm::fvec2(origin.x, y - 1.0f), glm::fvec2(maximum.x, y + 1.0f),
				style.frozenSeparator);
		}
	}
	if (current.isValid() && mode != SelectionMode::NoSelection) {
		glm::fvec2 localTopLeft(0.0f);
		glm::fvec2 localBottomRight(0.0f);
		if (cellGeometry(current.row, current.column, localTopLeft, localBottomRight)) {
			const glm::fvec2 a = glm::max(origin + localTopLeft, origin);
			const glm::fvec2 b = glm::min(origin + localBottomRight, maximum);
			if (b.x > a.x && b.y > a.y) {
				fill(renderer, a, glm::fvec2(b.x, a.y + 1.0f), style.currentBorder);
				fill(renderer, glm::fvec2(a.x, b.y - 1.0f), b, style.currentBorder);
				fill(renderer, a, glm::fvec2(a.x + 1.0f, b.y), style.currentBorder);
				fill(renderer, glm::fvec2(b.x - 1.0f, a.y), b, style.currentBorder);
			}
		}
	}
	if (editing && editor) {
		editor->render(renderer);
	}
}

AccessibleRole Grid::accessibleRole() const noexcept
{
	return AccessibleRole::Grid;
}

AccessibleInfo Grid::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	if (mode == SelectionMode::MultiSimple || mode == SelectionMode::MultiExtended) {
		info.states |= AccessibleStateFlag::MultiSelectable;
	}
	if (!editError.empty()) {
		// A refused commit keeps the edit open and the reason in lastEditError(); an assistive
		// technology has to hear the same sentence, or the grid is unusable from the keyboard.
		info.states |= AccessibleStateFlag::Invalid;
		info.errorText = editError;
	}
	return info;
}

void Grid::appendAccessibleChildren(std::vector<AccessibleNode>& out) const
{
	// cellRect answers only for cells the viewport (including the frozen bands) shows, so a
	// virtual model with a million rows still produces a bounded node list.
	const glm::fvec2 origin = glm::min(topLeft(), bottomRight());
	const int rows = rowCount();
	const int columns = columnCount();
	for (int row = 0; row < rows; ++row) {
		for (int column = 0; column < columns; ++column) {
			glm::fvec2 cellTopLeft;
			glm::fvec2 cellBottomRight;
			if (!cellRect(row, column, cellTopLeft, cellBottomRight)) {
				continue;
			}
			AccessibleNode node;
			node.ref = AccessibleNodeRef { this, row, column };
			node.role = AccessibleRole::GridCell;
			node.name = cellText(row, column);
			node.value = node.name;
			node.states = AccessibleStateFlag::Selectable | AccessibleStateFlag::Editable;
			if (const std::optional<GridDecoration> decoration = decorationAt(row, column);
				decoration && decoration->error) {
				node.states |= AccessibleStateFlag::Invalid;
				node.errorText = decoration->tooltip;
			}
			if (isCellSelected(row, column)) {
				node.states |= AccessibleStateFlag::Selected;
			}
			if (hasFocus() && current.row == row && current.column == column) {
				node.states |= AccessibleStateFlag::Focused;
			}
			node.actions.push_back(AccessibleAction::Select);
			node.actions.push_back(AccessibleAction::Activate);
			node.topLeft = origin + cellTopLeft;
			node.bottomRight = origin + cellBottomRight;
			out.push_back(node);
		}
	}
}

bool Grid::performAccessibleAction(AccessibleAction action, int row, int column)
{
	if (action == AccessibleAction::Select || action == AccessibleAction::Activate) {
		if (row < 0 || row >= rowCount() || column < 0 || column >= columnCount()) {
			return false;
		}
		setCurrentCell(row, column);
		if (action == AccessibleAction::Activate) {
			beginEdit();
		}
		return true;
	}
	return Widget::performAccessibleAction(action, row, column);
}

} // namespace Gui
} // namespace Lotte







