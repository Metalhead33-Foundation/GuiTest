#include <Lotte/Gui/Core/LteTableLayout.hpp>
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

/// @brief One cell's demand on one axis: preference across a span of tracks.
struct SpanDemand {
	/** @brief First track index. */
	int index = 0;
	/** @brief Number of tracks covered; at least one. */
	int span = 1;
	/** @brief Preferred size along this axis. */
	float preferred = 0.0f;
};

/**
 * @brief Sizes one axis's tracks.
 * @param tracks Track policies.
 * @param demands Visible cells' preferences on this axis.
 * @param extent Inner extent along this axis; ignored when @p growToExtent is false.
 * @param gap Gap between adjacent tracks.
 * @param growToExtent Whether Percent tracks resolve and leftover space grows tracks.
 * @return One size per track.
 */
std::vector<float> solveTracks(const std::vector<TableTrack>& tracks,
	const std::vector<SpanDemand>& demands, float extent, float gap, bool growToExtent)
{
	const std::size_t count = tracks.size();
	std::vector<float> sizes(count, 0.0f);
	// 1. Fixed and percentage tracks start from their declared size; Auto starts at zero.
	for (std::size_t index = 0; index < count; ++index) {
		switch (tracks[index].mode) {
			case TableTrackMode::Absolute:
				sizes[index] = std::max(tracks[index].value, 0.0f);
				break;
			case TableTrackMode::Percent:
				sizes[index] = growToExtent
					? std::max(tracks[index].value, 0.0f) * 0.01f * std::max(extent, 0.0f)
					: 0.0f;
				break;
			case TableTrackMode::Auto:
			case TableTrackMode::Count:
			default:
				break;
		}
	}
	// 2. Auto tracks from cell demands, settled by increasing span: one-column cells fix their
	//    tracks first, wider cells only distribute what is still missing.
	int maxSpan = 1;
	for (const SpanDemand& demand : demands) {
		maxSpan = std::max(maxSpan, demand.span);
	}
	for (int span = 1; span <= maxSpan; ++span) {
		for (const SpanDemand& demand : demands) {
			if (demand.span != span) {
				continue;
			}
			float current = 0.0f;
			std::vector<std::size_t> autoTracks;
			for (int offset = 0; offset < demand.span; ++offset) {
				const std::size_t track = std::size_t(demand.index + offset);
				if (track >= count) {
					continue;
				}
				current += sizes[track];
				if (offset > 0) {
					current += gap;
				}
				if (tracks[track].mode == TableTrackMode::Auto) {
					autoTracks.push_back(track);
				}
			}
			const float deficit = std::max(demand.preferred, 0.0f) - current;
			if (deficit > 0.0f && !autoTracks.empty()) {
				const float share = deficit / float(autoTracks.size());
				for (const std::size_t track : autoTracks) {
					sizes[track] += share;
				}
			}
		}
	}
	// 3. Grow tracks share positive leftover space in proportion to their weight.
	if (growToExtent) {
		float used = 0.0f;
		for (const float size : sizes) {
			used += size;
		}
		if (count > 1) {
			used += gap * float(count - 1);
		}
		const float leftover = extent - used;
		if (leftover > 0.0f) {
			float totalWeight = 0.0f;
			for (const TableTrack& track : tracks) {
				if (track.grow && track.weight > 0.0f) {
					totalWeight += track.weight;
				}
			}
			if (totalWeight > 0.0f) {
				for (std::size_t index = 0; index < count; ++index) {
					if (tracks[index].grow && tracks[index].weight > 0.0f) {
						sizes[index] += leftover * (tracks[index].weight / totalWeight);
					}
				}
			}
		}
	}
	return sizes;
}

} // namespace

TableLayout::TableLayout()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

int TableLayout::addChild(std::shared_ptr<Widget> widget, int column, int row, int columnSpan,
	int rowSpan, bool fill)
{
	if (!widget) {
		return -1;
	}
	column = std::max(column, 0);
	row = std::max(row, 0);
	columnSpan = std::max(columnSpan, 1);
	rowSpan = std::max(rowSpan, 1);
	while (int(columns.size()) < column + columnSpan) {
		columns.push_back(TableTrack {});
	}
	while (int(rows.size()) < row + rowSpan) {
		rows.push_back(TableTrack {});
	}
	widget->setParent(this);
	TableCell cell;
	cell.widget = std::move(widget);
	cell.column = column;
	cell.row = row;
	cell.columnSpan = columnSpan;
	cell.rowSpan = rowSpan;
	cell.fill = fill;
	cellList.push_back(std::move(cell));
	layout();
	return int(cellList.size()) - 1;
}

bool TableLayout::removeChild(const Widget* widget)
{
	const auto found = std::find_if(cellList.begin(), cellList.end(),
		[widget](const TableCell& cell) { return cell.widget.get() == widget; });
	if (found == cellList.end()) {
		return false;
	}
	if (pressedChild == widget) {
		pressedChild = nullptr;
	}
	if (found->widget && found->widget->parent() == this) {
		found->widget->setParent(nullptr);
	}
	cellList.erase(found);
	layout();
	return true;
}

void TableLayout::clear()
{
	for (const TableCell& cell : cellList) {
		if (cell.widget && cell.widget->parent() == this) {
			cell.widget->setParent(nullptr);
		}
	}
	cellList.clear();
	pressedChild = nullptr;
}

void TableLayout::setColumnCount(int count)
{
	columns.resize(std::size_t(std::max(count, 0)), TableTrack {});
	layout();
}

void TableLayout::setRowCount(int count)
{
	rows.resize(std::size_t(std::max(count, 0)), TableTrack {});
	layout();
}

void TableLayout::setColumn(int index, const TableTrack& track)
{
	if (index < 0 || index >= int(columns.size())) {
		return;
	}
	columns[std::size_t(index)] = track;
	layout();
}

void TableLayout::setRow(int index, const TableTrack& track)
{
	if (index < 0 || index >= int(rows.size())) {
		return;
	}
	rows[std::size_t(index)] = track;
	layout();
}

TableTrack TableLayout::column(int index) const noexcept
{
	if (index < 0 || index >= int(columns.size())) {
		return TableTrack {};
	}
	return columns[std::size_t(index)];
}

TableTrack TableLayout::row(int index) const noexcept
{
	if (index < 0 || index >= int(rows.size())) {
		return TableTrack {};
	}
	return rows[std::size_t(index)];
}

void TableLayout::setGaps(float columnGapValue, float rowGapValue) noexcept
{
	gap = glm::fvec2(std::max(columnGapValue, 0.0f), std::max(rowGapValue, 0.0f));
}

void TableLayout::setPadding(const glm::fvec2& value) noexcept
{
	inset = glm::fvec2(std::max(value.x, 0.0f), std::max(value.y, 0.0f));
}

void TableLayout::layout()
{
	if (hidden() || layoutSuspended()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y || columns.empty() || rows.empty()) {
		return;
	}
	const glm::fvec2 innerMin = minimum + inset;
	const glm::fvec2 innerMax = glm::max(maximum - inset, innerMin);
	const float innerWidth = innerMax.x - innerMin.x;
	const float innerHeight = innerMax.y - innerMin.y;

	// Measure the visible, in-range cells and collect what each axis is asked for.
	struct Measured {
		TableCell* cell;
		glm::fvec2 size;
	};
	std::vector<Measured> measured;
	measured.reserve(cellList.size());
	std::vector<SpanDemand> columnDemands;
	std::vector<SpanDemand> rowDemands;
	for (TableCell& cell : cellList) {
		if (!cell.widget || cell.widget->hidden() || cell.column < 0 || cell.row < 0
			|| cell.column >= int(columns.size()) || cell.row >= int(rows.size())) {
			continue;
		}
		const glm::fvec2 size = wantedSize(*cell.widget);
		measured.push_back(Measured { &cell, size });
		columnDemands.push_back(SpanDemand { cell.column,
			std::clamp(cell.columnSpan, 1, int(columns.size()) - cell.column), size.x });
		rowDemands.push_back(SpanDemand { cell.row,
			std::clamp(cell.rowSpan, 1, int(rows.size()) - cell.row), size.y });
	}
	const std::vector<float> widths = solveTracks(columns, columnDemands, innerWidth, gap.x, true);
	const std::vector<float> heights = solveTracks(rows, rowDemands, innerHeight, gap.y, true);

	// Where each track starts; the gaps sit between tracks, never before the first.
	std::vector<float> columnX(columns.size(), innerMin.x);
	for (std::size_t index = 1; index < columns.size(); ++index) {
		columnX[index] = columnX[index - 1] + widths[index - 1] + gap.x;
	}
	std::vector<float> rowY(rows.size(), innerMin.y);
	for (std::size_t index = 1; index < rows.size(); ++index) {
		rowY[index] = rowY[index - 1] + heights[index - 1] + gap.y;
	}

	for (const Measured& entry : measured) {
		TableCell& cell = *entry.cell;
		const std::size_t column = std::size_t(cell.column);
		const std::size_t row = std::size_t(cell.row);
		const int columnSpan = std::clamp(cell.columnSpan, 1, int(columns.size()) - cell.column);
		const int rowSpan = std::clamp(cell.rowSpan, 1, int(rows.size()) - cell.row);
		float cellWidth = 0.0f;
		for (int offset = 0; offset < columnSpan; ++offset) {
			cellWidth += widths[column + std::size_t(offset)];
			if (offset > 0) {
				cellWidth += gap.x;
			}
		}
		float cellHeight = 0.0f;
		for (int offset = 0; offset < rowSpan; ++offset) {
			cellHeight += heights[row + std::size_t(offset)];
			if (offset > 0) {
				cellHeight += gap.y;
			}
		}
		const glm::fvec2 origin(columnX[column], rowY[row]);
		const glm::fvec2 cellSize(std::max(cellWidth, 0.0f), std::max(cellHeight, 0.0f));
		const glm::fvec2 size = cell.fill ? cellSize : glm::min(entry.size, cellSize);
		place(*cell.widget, origin, origin + glm::max(size, glm::fvec2(0.0f)));
	}
}

glm::fvec2 TableLayout::preferredSize() const
{
	if (columns.empty() || rows.empty()) {
		return glm::fvec2(inset.x * 2.0f, inset.y * 2.0f);
	}
	std::vector<SpanDemand> columnDemands;
	std::vector<SpanDemand> rowDemands;
	for (const TableCell& cell : cellList) {
		if (!cell.widget || cell.widget->hidden() || cell.column < 0 || cell.row < 0
			|| cell.column >= int(columns.size()) || cell.row >= int(rows.size())) {
			continue;
		}
		const glm::fvec2 size = wantedSize(*cell.widget);
		columnDemands.push_back(SpanDemand { cell.column,
			std::clamp(cell.columnSpan, 1, int(columns.size()) - cell.column), size.x });
		rowDemands.push_back(SpanDemand { cell.row,
			std::clamp(cell.rowSpan, 1, int(rows.size()) - cell.row), size.y });
	}
	// No inner extent to resolve percentages against and nothing to grow into: the natural size.
	const std::vector<float> widths = solveTracks(columns, columnDemands, 0.0f, gap.x, false);
	const std::vector<float> heights = solveTracks(rows, rowDemands, 0.0f, gap.y, false);
	const auto total = [](const std::vector<float>& sizes, float trackGap) {
		float sum = 0.0f;
		for (const float size : sizes) {
			sum += size;
		}
		if (sizes.size() > 1) {
			sum += trackGap * float(sizes.size() - 1);
		}
		return sum;
	};
	return glm::fvec2(inset.x * 2.0f + total(widths, gap.x),
		inset.y * 2.0f + total(heights, gap.y));
}

bool TableLayout::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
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

void TableLayout::render(GuiRenderer& renderer)
{
	(void)renderer;
}

void TableLayout::iterateOverChildren(const ChildIterator& iterator)
{
	for (const TableCell& cell : cellList) {
		if (cell.widget) {
			iterator(*cell.widget);
		}
	}
}

void TableLayout::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const TableCell& cell : cellList) {
		if (cell.widget) {
			iterator(*cell.widget);
		}
	}
}

Widget* TableLayout::childAt(const glm::fvec2& point) const
{
	for (auto cell = cellList.rbegin(); cell != cellList.rend(); ++cell) {
		if (cell->widget && !cell->widget->hidden() && cell->widget->contains(point)) {
			return cell->widget.get();
		}
	}
	return nullptr;
}

} // namespace Gui
} // namespace Lotte



