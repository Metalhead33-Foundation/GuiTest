#ifndef LTETABLELAYOUT_HPP
#define LTETABLELAYOUT_HPP
/**
 * @file LteTableLayout.hpp
 * @brief A grid container with explicit cells, column/row spans and sized/growing tracks.
 *
 * `GroupBox`'s grid is the small equal-columns grid a form needs; a settings matrix, a property
 * sheet or a dialog with a full-width footer needs more: cells at explicit coordinates, a cell
 * spanning several columns or rows, columns that take their width from their content or from a
 * percentage of the table, and columns that share whatever space is left. `TableLayout` is that
 * container.
 *
 * @section lte_table_layout_tracks Tracks
 *
 * Each column and each row has a `TableTrack` (`TableTrack` in the enum below):
 *
 * - **Auto** - the largest preferred size of the cells that touch the track;
 * - **Absolute** - a fixed pixel size;
 * - **Percent** - a percentage of the table's inner extent on that axis;
 * - **grow** - after everything else is sized, positive leftover space is shared among the grow
 *   tracks in proportion to their `weight`.
 *
 * Rows default to `Auto`, which is what a table of widgets usually wants; a grow row is how a
 * footer or a filler row takes the remaining height.
 *
 * @section lte_table_layout_spans Spans
 *
 * A cell names its first column/row and how many tracks it spans. When a spanning cell asks for
 * more room than the tracks it covers currently have, the shortfall is shared equally among the
 * *Auto* tracks in its span; a span with no Auto track is left alone (the cell overflows rather
 * than resizing a fixed track). Cells are settled by increasing span, so one-column cells fix
 * their tracks first and a wider cell only distributes what is still missing.
 *
 * @section lte_table_layout_cells Cell placement
 *
 * A child is placed at its cell's top-left corner at its preferred size clamped to the cell. A
 * cell marked `fill` gives the child the whole cell instead. Hidden children contribute no size
 * and are not placed. The table draws nothing of its own and forwards clicks like `FlowLayout`.
 *
 * @section lte_table_layout_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | child size | `Widget::preferredSize()`, current-size fallback | a per-cell size property |
 * | placement | `Widget::setPosition()` (guarded) | a second rectangle type |
 * | gaps and padding | the same `glm::fvec2` pair `FlowLayout` uses | a margin struct |
 * | layout pass | `Widget::layout()` via `layoutTree()` | a second pass |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief How a column or a row gets its size. */
enum class TableTrackMode : std::uint8_t {
	Auto,      /**< The largest preferred size of the cells using the track. */
	Absolute,  /**< A fixed pixel size from @ref TableTrack::value. */
	Percent,   /**< @ref TableTrack::value percent of the table's inner extent. */
	Count      /**< Number of modes; not a valid mode. */
};

/** @brief Sizing policy of one column or one row. */
struct TableTrack {
	/** @brief How the track is sized. */
	TableTrackMode mode = TableTrackMode::Auto;
	/** @brief Pixels for @ref TableTrackMode::Absolute, percent (0-100) for @ref TableTrackMode::Percent. */
	float value = 0.0f;
	/** @brief Whether the track shares positive leftover space. */
	bool grow = false;
	/** @brief Relative share of the leftover among grow tracks; must be positive to compete. */
	float weight = 1.0f;
};

/** @brief One child and the rectangle of tracks it occupies. */
struct TableCell {
	/** @brief The widget; null entries never get in. */
	std::shared_ptr<Widget> widget;
	/** @brief First column, zero-based. */
	int column = 0;
	/** @brief First row, zero-based. */
	int row = 0;
	/** @brief Number of columns the cell spans; at least one. */
	int columnSpan = 1;
	/** @brief Number of rows the cell spans; at least one. */
	int rowSpan = 1;
	/** @brief Give the child the cell's size instead of its preferred size. */
	bool fill = false;
};

/**
 * @brief A grid container with explicit cells, spans and sized or growing tracks.
 */
class MH_LOTTE_API TableLayout final : public Widget {
public:
	/** @brief Creates an empty table with no tracks. */
	TableLayout();

	/// @name Cells and children
	///@{
	/**
	 * @brief Adds a child at a cell and grows the track counts to cover the span.
	 * @param widget Child to own; null is ignored.
	 * @param column First column; negative values clamp to zero.
	 * @param row First row; negative values clamp to zero.
	 * @param columnSpan Columns spanned; clamped to at least one.
	 * @param rowSpan Rows spanned; clamped to at least one.
	 * @param fill Give the child the cell's size instead of its preferred size.
	 * @return Index of the new cell in @ref cells, or `-1` when @p widget was null.
	 */
	int addChild(std::shared_ptr<Widget> widget, int column, int row, int columnSpan = 1,
		int rowSpan = 1, bool fill = false);
	/** @brief Removes @p widget and clears its parent when this table owned it. */
	bool removeChild(const Widget* widget);
	/** @brief Removes every child and clears their parents. */
	void clear();
	/** @brief The cells in insertion order. */
	const std::vector<TableCell>& cells() const noexcept { return cellList; }
	///@}

	/// @name Tracks
	///@{
	/** @brief Number of columns. */
	int columnCount() const noexcept { return int(columns.size()); }
	/** @brief Number of rows. */
	int rowCount() const noexcept { return int(rows.size()); }
	/** @brief Resizes the column list; new columns are `Auto`, removed ones are forgotten. */
	void setColumnCount(int count);
	/** @brief Resizes the row list; new rows are `Auto`, removed ones are forgotten. */
	void setRowCount(int count);
	/** @brief Replaces the policy of column @p index; out-of-range indices are ignored. */
	void setColumn(int index, const TableTrack& track);
	/** @brief Replaces the policy of row @p index; out-of-range indices are ignored. */
	void setRow(int index, const TableTrack& track);
	/** @brief The policy of column @p index, or a default `Auto` track when out of range. */
	TableTrack column(int index) const noexcept;
	/** @brief The policy of row @p index, or a default `Auto` track when out of range. */
	TableTrack row(int index) const noexcept;
	///@}

	/// @name Gaps and padding
	///@{
	/** @brief Sets the gap between columns and between rows, in pixels. */
	void setGaps(float columnGap, float rowGap) noexcept;
	/** @brief Gap between columns. */
	float columnGap() const noexcept { return gap.x; }
	/** @brief Gap between rows. */
	float rowGap() const noexcept { return gap.y; }
	/** @brief Sets the inset between the table's rectangle and its tracks. */
	void setPadding(const glm::fvec2& value) noexcept;
	/** @brief Inset between the table's rectangle and its tracks. */
	const glm::fvec2& padding() const noexcept { return inset; }
	///@}

	/// @name Layout and Widget
	///@{
	/** @brief Sizes the tracks and places every visible child in its cell. */
	void layout() override;
	/** @brief The natural table: Auto tracks from content, Absolute from value, Percent zero. */
	glm::fvec2 preferredSize() const override;
	/** @brief Forwards the press or release to the topmost visible child under the pointer. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Draws nothing; the children are drawn by the render list. */
	void render(GuiRenderer& renderer) override;
	/** @brief A table is a layout, not a focus stop. */
	bool selectable() const noexcept override { return false; }
	/** @brief Yields the children, cell order. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the children, cell order. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

protected:
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief The topmost visible child under a window-space point. */
	Widget* childAt(const glm::fvec2& point) const;

	/** @brief The cells, insertion order. */
	std::vector<TableCell> cellList;
	/** @brief Column policies; size is the column count. */
	std::vector<TableTrack> columns;
	/** @brief Row policies; size is the row count. */
	std::vector<TableTrack> rows;
	/** @brief Column gap (x) and row gap (y). */
	glm::fvec2 gap { 8.0f, 6.0f };
	/** @brief Inset from the table's rectangle. */
	glm::fvec2 inset { 0.0f, 0.0f };
	/** @brief The child a press reached. */
	Widget* pressedChild = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETABLELAYOUT_HPP

