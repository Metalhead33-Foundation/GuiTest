#include "Lotte/Gui/Controls/LteListBox.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/** @brief Rows the wheel moves per notch, the number every desktop list uses. */
constexpr int WheelRows = 3;

} // namespace

ListBox::ListBox()
{
	setFlag<WidgetStateFlag::Enabled>(true);
	selectionPushLink = Elv::Util::ScopedConnection<>(
		selectionChanged.connect([this] { publishSharedSelection(); }));
}

void ListBox::setItems(std::vector<std::string> items)
{
	modelResetLink.disconnect();
	modelInsertedLink.disconnect();
	modelRemovedLink.disconnect();
	modelMovedLink.disconnect();
	modelDataLink.disconnect();
	modelLayoutLink.disconnect();
	itemModel.reset();
	rowTexts = std::move(items);
	clampView();
}

void ListBox::setModel(std::shared_ptr<AbstractItemModel> value)
{
	modelResetLink.disconnect();
	modelInsertedLink.disconnect();
	modelRemovedLink.disconnect();
	modelMovedLink.disconnect();
	modelDataLink.disconnect();
	modelLayoutLink.disconnect();
	itemModel = std::move(value);
	if (itemModel) {
		modelResetLink = Elv::Util::ScopedConnection<>(itemModel->modelReset.connect([this] {
			refreshModel();
		}));
		modelInsertedLink = Elv::Util::ScopedConnection<ItemIndex, int, int>(
			itemModel->rowsInserted.connect([this](ItemIndex, int, int) { refreshModel(); }));
		modelRemovedLink = Elv::Util::ScopedConnection<ItemIndex, int, int>(
			itemModel->rowsRemoved.connect([this](ItemIndex, int, int) { refreshModel(); }));
		modelMovedLink = Elv::Util::ScopedConnection<ItemIndex, int, int, ItemIndex, int>(
			itemModel->rowsMoved.connect([this](ItemIndex, int, int, ItemIndex, int) {
				refreshModel();
			}));
		modelDataLink = Elv::Util::ScopedConnection<ItemIndex, ItemIndex, std::vector<ItemRole>>(
			itemModel->dataChanged.connect([this](ItemIndex, ItemIndex, std::vector<ItemRole>) {
				refreshModel();
			}));
		modelLayoutLink = Elv::Util::ScopedConnection<>(itemModel->layoutChanged.connect([this] {
			refreshModel();
		}));
	}
	refreshModel();
}

void ListBox::setModelColumn(int column)
{
	textColumn = std::max(column, 0);
	refreshModel();
}

void ListBox::refreshModel()
{
	clampView();
}

const std::string& ListBox::itemText(int index) const noexcept
{
	static const std::string empty;
	return index >= 0 && index < rowCount() ? rowText(index) : empty;
}

void ListBox::setRowHeightProvider(RowHeightProvider provider)
{
	heightProvider = std::move(provider);
	clampView();
}

void ListBox::setRowIcons(std::vector<ListRowIcon> icons)
{
	rowIcons = std::move(icons);
	rowIcons.resize(std::size_t(std::max(rowCount(), 0)));
}

void ListBox::setRowIcon(int index, const ListRowIcon& icon)
{
	if (index < 0 || index >= rowCount()) {
		return;
	}
	rowIcons.resize(std::size_t(std::max(rowCount(), 0)));
	rowIcons[std::size_t(index)] = icon;
}

const ListRowIcon& ListBox::rowIcon(int index) const noexcept
{
	static const ListRowIcon empty;
	if (index < 0 || index >= rowCount()) {
		return empty;
	}
	if (index < int(rowIcons.size()) && rowIcons[std::size_t(index)].visible()) {
		return rowIcons[std::size_t(index)];
	}
	if (itemModel) {
		modelRowIcon = itemModel->data(itemModel->index(index, 0), ItemRole::Decoration).icon();
		return modelRowIcon;
	}
	return empty;
}

int ListBox::rowCount() const
{
	return itemModel ? std::max(itemModel->rowCount(), 0) : int(rowTexts.size());
}

const std::string& ListBox::rowText(int index) const
{
	static const std::string empty;
	if (itemModel) {
		if (index < 0 || index >= rowCount()) {
			return empty;
		}
		modelRowText = itemModel->data(itemModel->index(index, textColumn), ItemRole::Display).text();
		return modelRowText;
	}
	return index >= 0 && index < int(rowTexts.size()) ? rowTexts[std::size_t(index)] : empty;
}

int ListBox::visibleCount() const
{
	const float height = viewportHeight();
	if (height <= 0.0f) {
		return 0;
	}
	if (!heightProvider) {
		// Capacity, not "rows that exist": an empty list still has room for N rows, and the page
		// arithmetic, the combo box's popup height and the maximum top index all rely on that.
		return int(std::floor(height / std::max(style.itemHeight, 1.0f)));
	}
	const int rows = rowCount();
	if (rows == 0) {
		return int(std::floor(height / std::max(style.itemHeight, 1.0f)));
	}
	float remaining = height;
	int count = 0;
	for (int index = top; ; ++index) {
		// Beyond the last row the list keeps using the last row's height, so a short list still
		// reports the room it has for hypothetical rows (the same answer the fixed pitch gives).
		const float row = rowHeight(std::min(index, rows - 1));
		if (row > remaining + 0.5f) {
			break;
		}
		remaining -= row;
		++count;
	}
	return count;
}

float ListBox::viewportHeight() const noexcept
{
	const glm::fvec4 border = frameBorders();
	const float padding = std::max(style.contentPadding.y, 0.0f) * 2.0f;
	return std::max(size().y - border.y - border.w - padding - contentTopInset(), 0.0f);
}

int ListBox::multiRowsPerColumn() const
{
	const float height = viewportHeight();
	return std::max(1, int(std::floor(height / std::max(style.itemHeight, 1.0f))));
}

int ListBox::multiColumnCount() const
{
	const int rows = rowCount();
	if (rows == 0) {
		return 0;
	}
	const int perColumn = std::max(multiRowsPerColumn(), 1);
	return (rows + perColumn - 1) / perColumn;
}

int ListBox::visibleColumnCount() const
{
	const glm::fvec4 border = frameBorders();
	const float padding = std::max(style.contentPadding.x, 0.0f) * 2.0f;
	const float width = std::max(size().x - border.x - border.z - padding, 0.0f);
	return std::max(1, int(std::floor(width / std::max(style.columnWidth, 1.0f))));
}

void ListBox::clampColumn()
{
	if (!multiColumnMode) {
		firstColumnIndex = 0;
		return;
	}
	const int maximum = std::max(0, multiColumnCount() - visibleColumnCount());
	firstColumnIndex = std::clamp(firstColumnIndex, 0, maximum);
}

void ListBox::setMultiColumn(bool enabled)
{
	if (multiColumnMode == enabled) {
		return;
	}
	multiColumnMode = enabled;
	top = 0;
	firstColumnIndex = 0;
	clampView();
}

void ListBox::setFirstColumn(int column)
{
	if (overflow == ListOverflow::Truncate) {
		firstColumnIndex = 0;
		return;
	}
	firstColumnIndex = column;
	clampColumn();
}

float ListBox::rowHeight(int index) const
{
	if (heightProvider) {
		return std::max(heightProvider(index), 1.0f);
	}
	if (itemModel) {
		const double height = itemModel->data(itemModel->index(index, 0), ItemRole::SizeHint).number();
		if (height > 0.0) {
			return float(height);
		}
	}
	return std::max(style.itemHeight, 1.0f);
}

float ListBox::rowOffset(int index) const
{
	if (multiColumnMode) {
		const int row = index % std::max(multiRowsPerColumn(), 1);
		return float(std::max(row, 0)) * std::max(style.itemHeight, 1.0f);
	}
	const int rows = rowCount();
	if (!heightProvider) {
		// The fixed pitch is the common case and the virtual list's: a prefix sum is a product, not
		// a loop, or rendering row N of a million-row source would walk N rows per row.
		return float(std::clamp(index, 0, rows)) * std::max(style.itemHeight, 1.0f);
	}
	float offset = 0.0f;
	const int last = std::clamp(index, 0, rows);
	for (int row = 0; row < last; ++row) {
		offset += rowHeight(row);
	}
	return offset;
}

float ListBox::contentHeight() const
{
	const int rows = rowCount();
	if (multiColumnMode) {
		return float(std::max(multiRowsPerColumn(), 1)) * std::max(style.itemHeight, 1.0f);
	}
	if (!heightProvider) {
		return float(rows) * std::max(style.itemHeight, 1.0f);
	}
	float height = 0.0f;
	for (int index = 0; index < rows; ++index) {
		height += rowHeight(index);
	}
	return height;
}

int ListBox::maximumTopIndex() const
{
	if (overflow == ListOverflow::Truncate) {
		return 0;
	}
	const int rows = rowCount();
	if (multiColumnMode) {
		return 0;
	}
	if (heightProvider) {
		// Variable rows have no single "rows per viewport": the last row can always be the top one
		// and still be seen, so the list may scroll that far - unless everything fits, in which case
		// there is nothing to scroll and a stale top would leave blank space above the rows.
		if (contentHeight() <= viewportHeight()) {
			return 0;
		}
		return std::max(0, rows - 1);
	}
	const int visible = std::max(visibleCount(), 1);
	return std::max(0, rows - visible);
}

void ListBox::clampView()
{
	const int rows = rowCount();
	current = rows == 0 ? -1 : std::clamp(current, -1, rows - 1);
	top = std::clamp(top, 0, maximumTopIndex());
	hover = rows == 0 ? -1 : std::clamp(hover, -1, rows - 1);
	// The selection follows the item list: a row that no longer exists cannot stay selected, and a
	// list that grew has room for it again.
	selectedRows.resize(std::size_t(std::max(rowCount(), 0)), false);
	rowIcons.resize(std::size_t(std::max(rowCount(), 0)));
	anchor = rows == 0 ? -1 : std::clamp(anchor, -1, rows - 1);
	if (mode == SelectionMode::NoSelection) {
		std::fill(selectedRows.begin(), selectedRows.end(), false);
	}
	clampColumn();
}

void ListBox::selectRow(int index, bool extend, bool toggle, bool scrollIntoView)
{
	const int rows = rowCount();
	const int row = index >= 0 && index < rows ? index : -1;
	if (scrollIntoView && row >= 0) {
		ensureVisible(row);
	}
	const std::vector<bool> before = selectedRows;
	// What a press or a step means is the *mode's* answer, and this is the one place that answers
	// it: everything above (clicks, drags, keys) funnels here so the policies cannot disagree.
	switch (mode) {
		case SelectionMode::NoSelection:
			break;
		case SelectionMode::One:
			std::fill(selectedRows.begin(), selectedRows.end(), false);
			if (row >= 0) {
				selectedRows[std::size_t(row)] = true;
			}
			anchor = row;
			break;
		case SelectionMode::MultiSimple:
			if (row < 0) {
				break;
			}
			if (toggle) {
				selectedRows[std::size_t(row)] = !selectedRows[std::size_t(row)];
			} else {
				selectedRows[std::size_t(row)] = true;
			}
			anchor = row;
			break;
		case SelectionMode::MultiExtended:
			if (row < 0) {
				std::fill(selectedRows.begin(), selectedRows.end(), false);
				anchor = -1;
				break;
			}
			if (extend && anchor >= 0) {
				// A range always starts from the anchor, not from the current row: dragging a shift
				// selection back over its own anchor has to shrink it, not wander.
				std::fill(selectedRows.begin(), selectedRows.end(), false);
				const int first = std::min(anchor, row);
				const int last = std::max(anchor, row);
				for (int index = first; index <= last; ++index) {
					selectedRows[std::size_t(index)] = true;
				}
			} else if (toggle) {
				selectedRows[std::size_t(row)] = !selectedRows[std::size_t(row)];
				anchor = row;
			} else {
				std::fill(selectedRows.begin(), selectedRows.end(), false);
				selectedRows[std::size_t(row)] = true;
				anchor = row;
			}
			break;
	}
	const bool moved = row != current;
	current = row;
	if (selectedRows != before) {
		selectionChanged();
	}
	if (moved) {
		currentChanged(current);
	}
}

void ListBox::setCurrentIndex(int index, bool scrollIntoView)
{
	selectRow(index, false, false, scrollIntoView);
}

void ListBox::setSelectionMode(SelectionMode value)
{
	if (mode == value) {
		return;
	}
	mode = value;
	const std::vector<bool> before = selectedRows;
	switch (mode) {
		case SelectionMode::NoSelection:
			std::fill(selectedRows.begin(), selectedRows.end(), false);
			break;
		case SelectionMode::One:
			// Keep the current row, drop everything else: the mode the user switched to has to be
			// the mode the list is in, or the next press would leave rows selected that cannot be.
			std::fill(selectedRows.begin(), selectedRows.end(), false);
			if (current >= 0 && current < int(selectedRows.size())) {
				selectedRows[std::size_t(current)] = true;
			}
			anchor = current;
			break;
		case SelectionMode::MultiSimple:
		case SelectionMode::MultiExtended:
			anchor = current;
			break;
	}
	if (selectedRows != before) {
		selectionChanged();
	}
}

bool ListBox::isSelected(int index) const noexcept
{
	return index >= 0 && index < int(selectedRows.size()) && selectedRows[std::size_t(index)];
}

void ListBox::setSelected(int index, bool selected)
{
	if (index < 0 || index >= int(selectedRows.size()) || mode == SelectionMode::NoSelection) {
		return;
	}
	if (mode == SelectionMode::One) {
		// A single-selection list cannot hold two rows, so "select" here means "select this one".
		if (!selected) {
			if (isSelected(index)) {
				clearSelection();
			}
			return;
		}
		selectRow(index, false, false, false);
		return;
	}
	if (selectedRows[std::size_t(index)] == selected) {
		return;
	}
	selectedRows[std::size_t(index)] = selected;
	selectionChanged();
}

void ListBox::clearSelection()
{
	if (std::none_of(selectedRows.begin(), selectedRows.end(), [](bool value) { return value; })) {
		return;
	}
	std::fill(selectedRows.begin(), selectedRows.end(), false);
	selectionChanged();
}

void ListBox::selectAll()
{
	if (mode == SelectionMode::NoSelection || selectedRows.empty()) {
		return;
	}
	if (mode == SelectionMode::One) {
		if (current >= 0) {
			selectRow(current, false, false, false);
		}
		return;
	}
	const bool changed = std::any_of(selectedRows.begin(), selectedRows.end(),
									 [](bool value) { return !value; });
	std::fill(selectedRows.begin(), selectedRows.end(), true);
	if (changed) {
		selectionChanged();
	}
}

std::vector<int> ListBox::selectedIndices() const
{
	std::vector<int> indices;
	indices.reserve(selectedRows.size());
	for (std::size_t index = 0; index < selectedRows.size(); ++index) {
		if (selectedRows[index]) {
			indices.push_back(int(index));
		}
	}
	return indices;
}

int ListBox::selectedCount() const noexcept
{
	return int(std::count(selectedRows.begin(), selectedRows.end(), true));
}

void ListBox::setSelectionModel(std::shared_ptr<SelectionModel> value)
{
	sharedSelectionLink.disconnect();
	sharedSelection = std::move(value);
	if (!sharedSelection) {
		return;
	}
	if (sharedSelection->empty()) {
		sharedSelection->setRows(selectedIndices());
	} else {
		applySharedSelection();
	}
	sharedSelectionLink = Elv::Util::ScopedConnection<>(
		sharedSelection->changed.connect([this] { applySharedSelection(); }));
}

void ListBox::applySharedSelection()
{
	if (!sharedSelection || applyingSharedSelection) {
		return;
	}
	applyingSharedSelection = true;
	const std::vector<bool> before = selectedRows;
	selectedRows.assign(std::size_t(std::max(rowCount(), 0)), false);
	for (int row : sharedSelection->indices()) {
		if (row >= 0 && row < int(selectedRows.size())) {
			selectedRows[std::size_t(row)] = true;
		}
	}
	const bool changedNow = selectedRows != before;
	applyingSharedSelection = false;
	if (changedNow) {
		selectionChanged.emit();
	}
}

void ListBox::publishSharedSelection()
{
	if (sharedSelection && !applyingSharedSelection) {
		sharedSelection->setRows(selectedIndices());
	}
}

void ListBox::bindCurrentIndex(std::shared_ptr<BindingValue<int>> value)
{
	currentBinding.reset();
	if (!value) {
		return;
	}
	currentBinding = std::make_shared<TwoWayBinding<int>>(
		std::move(value), [this] { return current; },
		[this](const int& index) { setCurrentIndex(index); });
	currentBinding->attach(currentChanged);
}

glm::fvec4 ListBox::frameBorders() const noexcept
{
	return frameBordersAt(glm::max(size(), glm::fvec2(0.0f)));
}

glm::fvec4 ListBox::frameBordersAt(const glm::fvec2& destination) const noexcept
{
	if (themedTheme != nullptr) {
		const std::optional<ThemeSkin> body = themedTheme->skin(ThemeElement::TableView, state());
		if (body.has_value() && body->binding.texture != 0u) {
			// The same clamped bands `drawSkin` uses, so the rows start where the frame's inner edge
			// is - not where a proportional guess says it should be.
			return clampedBorders(*body, destination);
		}
	}
	return glm::fvec4(std::max(style.frameWidth, 0.0f));
}

void ListBox::setTopIndex(int index)
{
	top = std::clamp(index, 0, maximumTopIndex());
}

void ListBox::setOverflowPolicy(ListOverflow value)
{
	if (overflow == value) {
		return;
	}
	overflow = value;
	// A truncated list has no scroll position; the other modes keep the one they had.
	if (overflow == ListOverflow::Truncate) {
		top = 0;
		firstColumnIndex = 0;
	}
	clampView();
}

void ListBox::ensureVisible(int index)
{
	if (multiColumnMode) {
		const int perColumn = std::max(multiRowsPerColumn(), 1);
		const int column = std::max(index, 0) / perColumn;
		const int visible = visibleColumnCount();
		if (column < firstColumnIndex) {
			setFirstColumn(column);
		} else if (column >= firstColumnIndex + visible) {
			setFirstColumn(column - visible + 1);
		}
		return;
	}
	if (!heightProvider) {
		// Fixed pitch: the old O(1) arithmetic, and the only path a million-row virtual list takes.
		const int visible = std::max(visibleCount(), 1);
		if (index < top) {
			setTopIndex(index);
		} else if (index >= top + visible) {
			setTopIndex(index - visible + 1);
		}
		return;
	}
	const float viewport = viewportHeight();
	if (index < top) {
		setTopIndex(index);
		return;
	}
	if (rowOffset(index) + rowHeight(index) - rowOffset(top) <= viewport) {
		return;
	}
	// Walk *backwards* from the row until it and the rows above it fill the viewport. Walking
	// forwards from the current top would be O(index) iterations, each with its own prefix sum.
	int candidate = index;
	float span = rowHeight(index);
	while (candidate > 0 && span + rowHeight(candidate - 1) <= viewport) {
		--candidate;
		span += rowHeight(candidate);
	}
	setTopIndex(candidate);
}

void ListBox::setListBoxStyle(const ListBoxStyle& value)
{
	style = value;
	clampView();
}

void ListBox::rowRect(int index, glm::fvec2& topLeft, glm::fvec2& bottomRight) const
{
	const glm::fvec2 minimum = glm::min(this->topLeft(), this->bottomRight());
	const glm::fvec2 maximum = glm::max(this->topLeft(), this->bottomRight());
	const glm::fvec4 border = frameBorders();
	const glm::fvec2 padding = glm::max(style.contentPadding, glm::fvec2(0.0f));
	if (multiColumnMode) {
		const int perColumn = std::max(multiRowsPerColumn(), 1);
		const int column = std::max(index, 0) / perColumn;
		const int row = std::max(index, 0) % perColumn;
		const float x = minimum.x + border.x + padding.x
			+ float(column - firstColumnIndex) * std::max(style.columnWidth, 1.0f);
		const float y = minimum.y + border.y + padding.y + contentTopInset()
			+ float(row) * std::max(style.itemHeight, 1.0f);
		topLeft = glm::fvec2(x, y);
		bottomRight = glm::fvec2(x + std::max(style.columnWidth, 1.0f),
								 y + std::max(style.itemHeight, 1.0f));
		return;
	}
	const float y = minimum.y + border.y + padding.y + contentTopInset()
		+ (rowOffset(index) - rowOffset(top));
	topLeft = glm::fvec2(minimum.x + border.x + padding.x, y);
	bottomRight = glm::fvec2(maximum.x - border.z - padding.x, y + rowHeight(index));
}

bool ListBox::rowVisible(int index) const
{
	if (multiColumnMode) {
		const int perColumn = std::max(multiRowsPerColumn(), 1);
		const int column = std::max(index, 0) / perColumn;
		return index >= 0 && index < rowCount() && column >= firstColumnIndex
			&& column < firstColumnIndex + visibleColumnCount();
	}
	const float viewport = viewportHeight();
	const float start = rowOffset(index) - rowOffset(top);
	return index >= top && start >= -0.5f && start + rowHeight(index) <= viewport + 0.5f;
}

int ListBox::indexAt(const glm::fvec2& offset) const
{
	if (!contains(topLeft() + offset) || rowCount() == 0) {
		return -1;
	}
	const glm::fvec4 border = frameBorders();
	const float paddingY = std::max(style.contentPadding.y, 0.0f);
	const float paddingX = std::max(style.contentPadding.x, 0.0f);
	if (multiColumnMode) {
		const float localX = offset.x - border.x - paddingX;
		const float localY = offset.y - border.y - paddingY - contentTopInset();
		if (localX < 0.0f || localY < 0.0f) {
			return -1;
		}
		const int column = firstColumnIndex
			+ int(std::floor(localX / std::max(style.columnWidth, 1.0f)));
		const int row = int(std::floor(localY / std::max(style.itemHeight, 1.0f)));
		if (column < 0 || column >= multiColumnCount() || row < 0
			|| row >= multiRowsPerColumn()) {
			return -1;
		}
		const int index = column * multiRowsPerColumn() + row;
		return index < rowCount() ? index : -1;
	}
	// A point on the padding is no row: the gap exists so the first row does not start on the rim.
	const float local = offset.y - border.y - paddingY - contentTopInset();
	if (local < 0.0f) {
		return -1;
	}
	float cursor = 0.0f;
	for (int index = top; index < rowCount(); ++index) {
		const float height = rowHeight(index);
		if (local < cursor + height) {
			return index;
		}
		cursor += height;
	}
	return -1;
}

bool ListBox::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					  std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	const int row = indexAt(offset);
	if (state != 0) {
		// Press selects and starts the drag; the row under the pointer stays the target even if the
		// pointer leaves the rectangle, which is what a drag-select does.
		setFlag<WidgetStateFlag::Clicked>(true);
		const bool shift = hasModifier(pointerModifiers(), KeyModifier::Shift);
		const bool control = hasModifier(pointerModifiers(), KeyModifier::Control);
		// Shift means a range in `MultiExtended`; Control means a toggle there, and a plain press in
		// `MultiSimple` toggles because that is the whole of that mode.
		if (mode == SelectionMode::MultiSimple) {
			selectRow(row, false, true, true);
		} else if (mode == SelectionMode::MultiExtended) {
			selectRow(row, shift, control, true);
		} else {
			selectRow(row, false, false, true);
		}
		return true;
	}
	setFlag<WidgetStateFlag::Clicked>(false);
	// Releasing on the row that is already selected commits it, so a single click is a choice. A
	// drag that ended on a different row only moved the selection; that is a scrub, not a pick.
	if (row >= 0 && row == current) {
		activated(current);
	}
	return true;
}

void ListBox::onPointerMove(const glm::fvec2& offset)
{
	if (!getFlag(WidgetStateFlag::InMouseFocus) && !getFlag(WidgetStateFlag::Clicked)) {
		hover = -1;
		return;
	}
	const int row = indexAt(offset);
	hover = row;
	if (!getFlag(WidgetStateFlag::Clicked) || row < 0) {
		return;
	}
	if (mode == SelectionMode::MultiExtended) {
		// A drag is a Shift range that keeps growing: the anchor stays where the press put it.
		selectRow(row, true, false, true);
		return;
	}
	selectRow(row, false, false, true);
}

bool ListBox::onWheel(float notches, const glm::fvec2& offset)
{
	if (hidden() || notches == 0.0f || overflow == ListOverflow::Truncate
		|| !contains(topLeft() + offset)) {
		return false;
	}
	if (multiColumnMode) {
		setFirstColumn(firstColumnIndex + int(std::lround(notches * 3.0f)));
		return true;
	}
	// Positive notches are away from the user (wheel up), so the top row moves towards zero.
	setTopIndex(top - int(std::lround(notches * float(WheelRows))));
	return true;
}

bool ListBox::keyPress(const KeyEvent& event)
{
	if (!event.pressed || !getFlag(WidgetStateFlag::Enabled) || rowCount() == 0) {
		return false;
	}
	const int rows = rowCount();
	const int page = std::max(visibleCount() - 1, 1);
	if (event.code == KeyCode::Space) {
		// Space is the keyboard's toggle, and only a multi-select list has anything to toggle:
		// a single-selection list is not a toggle button, so the key stays unclaimed.
		if (mode != SelectionMode::MultiSimple && mode != SelectionMode::MultiExtended) {
			return false;
		}
		if (current < 0) {
			return false;
		}
		selectRow(current, false, true, false);
		return true;
	}
	const bool shift = hasModifier(event.modifiers, KeyModifier::Shift);
	if (current < 0) {
		// With nothing selected the first key has to *select*, not step from an implicit zero: Down
		// takes the first row and Up the last, which is the convention a keyboard user has.
		const bool fromTheEnd = event.code == KeyCode::Up || event.code == KeyCode::End ||
								event.code == KeyCode::PageUp;
		setCurrentIndex(fromTheEnd ? rows - 1 : 0);
		return event.code != KeyCode::Enter;
	}
	int candidate = current;
	switch (event.code) {
		case KeyCode::Up:
			candidate = std::max(0, candidate - 1);
			break;
		case KeyCode::Down:
			candidate = std::min(rows - 1, candidate + 1);
			break;
		case KeyCode::Home:
			candidate = 0;
			break;
		case KeyCode::End:
			candidate = rows - 1;
			break;
		case KeyCode::PageUp:
			candidate = std::max(0, candidate - page);
			break;
		case KeyCode::PageDown:
			candidate = std::min(rows - 1, candidate + page);
			break;
		case KeyCode::Enter:
			if (current >= 0) {
				activated(current);
			}
			return current >= 0;
		default:
			// Escape and Tab belong to whoever opened the list: a combo box closes on the first and
			// lets the form move focus on the second, which it can only do if this returns false.
			return false;
	}
	// Shift turns a step into a range in `MultiExtended` and is ignored everywhere else: the mode,
	// not the key, decides what extending means.
	selectRow(candidate, shift, false, true);
	return true;
}


void ListBox::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}

	// The body is a *panel*: one plate behind every row. The rows themselves are drawn like buttons
	// in their pressed (selected) and hovered states, because that is what those two skins already
	// are - and an idle row is deliberately transparent, so a list is text on a plate and not a
	// column of raised buttons.
	const auto bodySkin = [this] {
		return themedTheme != nullptr ? themedTheme->skin(ThemeElement::TableView, state())
									  : std::nullopt;
	};
	const auto quad = [&renderer](const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
								  const glm::fvec4& colour) {
		ColouredQuad filled;
		filled.topLeft = topLeft;
		filled.bottomRight = bottomRight;
		filled.colour = colour;
		renderer.render(filled);
	};

	// The body: the theme's slab when it has one, drawn nine-sliced so the frame keeps its authored
	// border; a flat panel otherwise. Rows are placed inside `frameBorders()`, which is the same
	// geometry the nine quads use - the two cannot disagree.
	if (const std::optional<ThemeSkin> body = bodySkin();
		body.has_value() && body->binding.texture != 0u) {
		drawSkin(renderer, *body, minimum, maximum);
	} else {
		quad(minimum, maximum, style.background);
		if (style.frameWidth > 0.0f) {
			const float width = style.frameWidth;
			quad(minimum, glm::fvec2(maximum.x, minimum.y + width), style.frame);
			quad(glm::fvec2(minimum.x, maximum.y - width), maximum, style.frame);
			quad(minimum, glm::fvec2(minimum.x + width, maximum.y), style.frame);
			quad(glm::fvec2(maximum.x - width, minimum.y), maximum, style.frame);
		}
	}

	// The theme's text for the element beats the fallback attributes; without this every row would
	// be drawn in the attribute default, which is black.
	Lotte::Text::TextAttributes attributes = rowAttributes;
	attributes.colour = style.itemText;
	if (themedTheme != nullptr) {
		// The element's own text style wins; the theme's *label* role is the next best answer, and a
		// theme that has neither leaves the fallback colour in place. Without the role fallback the
		// rows were drawn in the attribute default, which is black on a stone plate.
		if (const std::optional<Lotte::Text::TextAttributes> styled =
				themedTheme->elementTextStyle(ThemeElement::TableView, state())) {
			attributes = *styled;
		} else {
			Lotte::Text::TextAttributes role =
				themedTheme->textStyle(ThemeTextRole::Label, state());
			role.colour = style.itemText;
			attributes = role;
		}
	}

	// What sits above the rows is the subclass's business (a list view's header), and it is drawn
	// before them so a row can never paint over it. It starts where the *content* starts - after the
	// frame's band and the padding - so a header is inside the frame like a row, not on its art.
	const glm::fvec4 edges = frameBorders();
	const glm::fvec2 padding = glm::max(style.contentPadding, glm::fvec2(0.0f));
	const glm::fvec2 contentTopLeft(minimum.x + edges.x + padding.x, minimum.y + edges.y + padding.y);
	const glm::fvec2 contentBottomRight(maximum.x - edges.z - padding.x,
										maximum.y - edges.w - padding.y);
	// The legacy `Expand` mode is the only one allowed to paint outside the rectangle. The other
	// two bracket the rows with the renderer's clip; without a clip-capable renderer they skip a
	// partially visible row instead, which is the same guarantee at the cost of one fewer row.
	const bool clipRows = overflow != ListOverflow::Expand;
	const bool clipSupported = clipRows && renderer.supportsClipping();
	if (clipSupported) {
		const glm::fvec2 extent = glm::max(contentBottomRight - contentTopLeft, glm::fvec2(0.0f));
		renderer.pushClip(Gfx::PixelRect { contentTopLeft.x, contentTopLeft.y,
										  extent.x, extent.y });
	}
	paintAboveRows(renderer, contentTopLeft,
				   glm::fvec2(contentBottomRight.x,
							  contentTopLeft.y + contentTopInset()),
				   attributes);

	const int lastRow = overflow == ListOverflow::Truncate && !multiColumnMode
		? std::min(rowCount(), top + visibleCount()) : rowCount();
	for (int index = top; index < lastRow; ++index) {
		glm::fvec2 rowTopLeft;
		glm::fvec2 rowBottomRight;
		rowRect(index, rowTopLeft, rowBottomRight);
		const glm::fvec2 limitMin = clipRows ? contentTopLeft : minimum;
		const glm::fvec2 limitMax = clipRows ? contentBottomRight : maximum;
		if (rowTopLeft.x >= limitMax.x) {
			break;
		}
		if (rowBottomRight.x <= limitMin.x) {
			continue;
		}
		if (rowTopLeft.y >= limitMax.y) {
			break;
		}
		if (rowBottomRight.y <= limitMin.y) {
			continue;
		}
		const bool partial = rowTopLeft.x < limitMin.x || rowTopLeft.y < limitMin.y
			|| rowBottomRight.x > limitMax.x || rowBottomRight.y > limitMax.y;
		if (clipRows && !clipSupported && partial) {
			// No scissor: a partial row would spill, which is the bug this mode exists to avoid.
			continue;
		}
		const bool selected = isSelected(index);
		const bool hovered = index == hover;
		// Two hooks, not one: the background and the content are answered by different owners - a
		// list view inherits the highlight bar and replaces the cells.
		paintRowBackground(renderer, index, rowTopLeft, rowBottomRight, selected, hovered);
		paintRowContent(renderer, index, rowTopLeft, rowBottomRight, selected, hovered, attributes);
	}

	// The scroll indicator: a track and a thumb, drawn only when the content is taller than the
	// viewport. A full scroll bar is the `ScrollArea`'s job; a drop-down needs an indicator, not a
	// second widget to lay out. It lives in the content rect like the rows do, so it never sits on
	// the frame's art either.
	const float total = contentHeight();
	const float innerTop = minimum.y + edges.y + padding.y + contentTopInset();
	const float innerBottom = maximum.y - edges.w - padding.y;
	const float viewport = std::max(innerBottom - innerTop, 0.0f);
	if (overflow != ListOverflow::Truncate && style.scrollIndicator > 0.0f && !multiColumnMode
		&& total > viewport && maximumTopIndex() > 0) {
		const float trackRight = maximum.x - edges.z - padding.x - 2.0f;
		const float trackLeft = trackRight - style.scrollIndicator;
		quad(glm::fvec2(trackLeft, innerTop), glm::fvec2(trackRight, innerBottom),
			 glm::fvec4(0.05f, 0.06f, 0.09f, 0.65f));
		const float thumbHeight = std::max(12.0f, viewport * viewport / total);
		const float travel = viewport - thumbHeight;
		const float fraction = total > 0.0f ? std::clamp(rowOffset(top) / total, 0.0f, 1.0f) : 0.0f;
		const float thumbTop = innerTop + travel * fraction;
		quad(glm::fvec2(trackLeft, thumbTop),
			 glm::fvec2(trackRight, thumbTop + thumbHeight),
			 glm::fvec4(0.88f, 0.80f, 0.52f, 0.90f));
	}
	if (clipSupported) {
		renderer.popClip();
	}
}

void ListBox::paintRowBackground(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
								const glm::fvec2& bottomRight, bool selected, bool hovered)
{
	(void)index;
	if (!selected && !hovered) {
		return;
	}
	// Inset from the row's own edges so the bar reads as a highlight *inside* the frame, never as a
	// block that touches - let alone crosses - the border art.
	ColouredQuad bar;
	bar.topLeft = glm::fvec2(topLeft.x + style.highlightInset, topLeft.y + 1.0f);
	bar.bottomRight = glm::fvec2(bottomRight.x - style.highlightInset, bottomRight.y - 1.0f);
	bar.colour = selected ? style.selection : style.hover;
	renderer.render(bar);
}

void ListBox::paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
							 const glm::fvec2& bottomRight, bool selected, bool hovered,
							 const Lotte::Text::TextAttributes& attributes)
{
	(void)selected;
	if (index < 0 || index >= rowCount()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(this->topLeft(), this->bottomRight());
	const glm::fvec2 maximum = glm::max(this->topLeft(), this->bottomRight());
	const glm::fvec4 edges = frameBorders();
	const glm::fvec2 padding = glm::max(style.contentPadding, glm::fvec2(0.0f));
	const float contentLeft = minimum.x + edges.x + padding.x;
	const float contentTop = minimum.y + edges.y + padding.y + contentTopInset();
	const float contentRight = maximum.x - edges.z - padding.x;
	const float contentBottom = maximum.y - edges.w - padding.y;
	const bool clampToContent = overflow != ListOverflow::Expand;
	const bool canClip = renderer.supportsClipping();
	// A renderer without a scissor drops partially visible rows so glyphs cannot leave the list.
	// When clipping is available, keep the row and its un-squished bounds so the text pass clips
	// at the exact content rectangle without jumping the baseline.
	const bool complete = topLeft.x >= contentLeft - 0.5f && topLeft.y >= contentTop - 0.5f
		&& bottomRight.x <= contentRight + 0.5f && bottomRight.y <= contentBottom + 0.5f;
	if (!complete && clampToContent && !canClip) {
		return;
	}
	// The icon is content, not decoration: it is drawn before the caption and the caption starts
	// after it. A row without an icon costs one all-zero struct and no quad.
	float textLeft = topLeft.x + style.textPadding;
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
		textLeft += width + std::max(style.rowIconGap, 0.0f);
	}
	if (!textPainter || rowText(index).empty()) {
		return;
	}
	TextBlock block;
	block.text = rowText(index);
	block.attributes = attributes;
	if (hovered) {
		// The pointer's row is the target of the next click, so it says so: brighter, and underlined
		// the way a link is - one attribute the text renderer already draws.
		block.attributes.colour = style.itemTextHover;
		block.attributes.underline = true;
	}
	if (clampToContent && !canClip) {
		block.topLeft = glm::fvec2(textLeft, std::max(topLeft.y, contentTop));
		block.bottomRight = glm::fvec2(
			std::min(bottomRight.x - style.textPadding, contentRight),
			std::min(bottomRight.y, contentBottom));
	} else {
		block.topLeft = glm::fvec2(textLeft, topLeft.y);
		block.bottomRight = glm::fvec2(bottomRight.x - style.textPadding, bottomRight.y);
	}
	block.align = LabelAlign::Left;
	if (block.bottomRight.x <= block.topLeft.x || block.bottomRight.y <= block.topLeft.y) {
		return;
	}
	textPainter(block, renderer);
}

void ListBox::paintAboveRows(GuiRenderer& renderer, const glm::fvec2& topLeft,
							const glm::fvec2& bottomRight, const Lotte::Text::TextAttributes& attributes)
{
	(void)renderer;
	(void)topLeft;
	(void)bottomRight;
	(void)attributes;
}

void ListBox::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void ListBox::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}


AccessibleRole ListBox::accessibleRole() const noexcept
{
	return AccessibleRole::List;
}

AccessibleRole ListBox::accessibleItemRole() const noexcept
{
	return AccessibleRole::ListItem;
}

AccessibleStates ListBox::accessibleItemStates(int index) const
{
	AccessibleStates states = AccessibleStates(AccessibleStateFlag::Selectable);
	if (isSelected(index)) {
		states |= AccessibleStateFlag::Selected;
	}
	if (index == current && hasFocus()) {
		states |= AccessibleStateFlag::Focused;
	}
	return states;
}

AccessibleInfo ListBox::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	if (mode == SelectionMode::MultiSimple || mode == SelectionMode::MultiExtended) {
		info.states |= AccessibleStateFlag::MultiSelectable;
	}
	return info;
}

void ListBox::appendAccessibleChildren(std::vector<AccessibleNode>& out) const
{
	const int rows = rowCount();
	for (int index = 0; index < rows; ++index) {
		AccessibleNode node;
		node.ref = AccessibleNodeRef { this, index, -1 };
		node.role = accessibleItemRole();
		node.name = rowText(index);
		node.value = node.name;
		node.states = accessibleItemStates(index);
		node.actions.push_back(AccessibleAction::Select);
		node.actions.push_back(AccessibleAction::Activate);
		rowRect(index, node.topLeft, node.bottomRight);
		out.push_back(node);
	}
}

bool ListBox::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)column;
	if (action == AccessibleAction::Select || action == AccessibleAction::Activate) {
		if (row < 0 || row >= rowCount()) {
			return false;
		}
		setCurrentIndex(row);
		if (action == AccessibleAction::Activate) {
			activated.emit(row);
		}
		return true;
	}
	return Widget::performAccessibleAction(action, row, column);
}

} // namespace Gui
} // namespace Lotte
