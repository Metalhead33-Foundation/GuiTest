#ifndef LTELISTVIEW_HPP
#define LTELISTVIEW_HPP
/**
 * @file LteListView.hpp
 * @brief A list whose rows are columns: a header strip, per-column widths and one cell per column.
 *
 * @section lte_listview_why Why this is a `ListBox`
 *
 * Every hard part of a list is already the list's: the selection set and its modes, the viewport
 * arithmetic, the scroll indicator, the frame's nine-slice, the keyboard, the drag-select. A list
 * view differs in exactly two places - it draws a header above the rows and it draws each row as
 * several texts instead of one - so it inherits the widget and overrides those two hooks. The
 * alternative, a second row engine that copies the first, is what `docs/REUSE.md` exists to stop.
 *
 * @section lte_listview_geometry Geometry
 *
 * Columns are laid out left to right from the rows' inner rectangle: a column with a `width` keeps
 * it, and a column with zero width takes whatever is left - which is how "the last column fills the
 * window" is expressed without a layout pass. The header strip is reported to the list through
 * `contentTopInset()`, so `visibleCount()`, `rowRect()`, `indexAt()` and the scroll indicator all
 * start below it; there is no second copy of the row arithmetic.
 *
 * @section lte_listview_text Text
 *
 * Each cell is one `TextBlock`, so the painter that draws a list's rows draws a column's cells with
 * no new interface. A cell's text is drawn inside its column minus the padding, which is what keeps
 * long text from starting the next column's glyphs where this one's should be.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Core/LteLabelEdit.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One column of a list view. */
struct ListViewColumn {
	/** @brief Caption drawn in the header strip. */
	std::string caption;
	/** @brief Width in pixels; zero means "take what is left", which is usually the last column. */
	float width = 120.0f;
	/** @brief Horizontal placement of the header caption and of the cells. */
	LabelAlign align = LabelAlign::Left;
};

/** @brief A named row group; the view inserts its header before the listed rows. */
struct ListViewGroup {
	/** @brief Header caption, drawn across the row. */
	std::string header;
	/** @brief Item rows in this group, in display order; invalid indices are ignored. */
	std::vector<int> rows;
};

/**
 * @brief A spanning caption above a run of columns: the list view's second header block.
 *
 * The per-column captions remain the second band; this block is the top band that groups them
 * (``Contact`` over First/Last, ``Address`` over Street/City). A view without blocks has only the
 * ordinary header, so the feature costs one empty vector.
 */
struct ListViewColumnBlock {
	/** @brief Caption drawn across the run. */
	std::string caption;
	/** @brief First logical column in the run. */
	int firstColumn = 0;
	/** @brief Number of logical columns covered; zero means "through the last column". */
	int columnCount = 0;
};

/** @brief The parts of a list view that a plain list does not have. */
struct ListViewStyle {
	/** @brief Height of the header strip, in pixels; zero hides the header entirely. */
	float headerHeight = 24.0f;
	/** @brief Height of the optional spanning column-block band above the header. */
	float blockHeaderHeight = 20.0f;
	/** @brief Fill of the block band. */
	glm::fvec4 blockBackground { 0.16f, 0.18f, 0.25f, 1.0f };
	/** @brief Caption colour of the block band. */
	glm::fvec4 blockText { 0.98f, 0.94f, 0.82f, 1.0f };
	/** @brief Fill of a row-group header. */
	glm::fvec4 groupBackground { 0.18f, 0.20f, 0.27f, 1.0f };
	/** @brief Caption colour of a row-group header. */
	glm::fvec4 groupText { 0.94f, 0.90f, 0.78f, 1.0f };
	/** @brief Fill of the header strip. */
	glm::fvec4 headerBackground { 0.20f, 0.22f, 0.30f, 1.0f };
	/** @brief Caption colour of the header. */
	glm::fvec4 headerText { 0.94f, 0.90f, 0.78f, 1.0f };
	/** @brief Line under the header and between the columns. */
	glm::fvec4 separator { 0.45f, 0.47f, 0.58f, 0.45f };
	/** @brief Space between a column's edges and its text, in pixels. */
	float columnPadding = 6.0f;
	/** @brief Whether the header underline and the column separators are drawn. */
	bool separators = true;
	/**
	 * @brief Whether text too wide for its column is shortened instead of overflowing.
	 *
	 * A cell that runs past its column starts the next column's glyphs in the wrong place, which is the
	 * one thing a viewer reads as broken rather than tight. Shortening needs a @ref Lotte::Gui::TextMeasurer;
	 * without one the view draws the text as it is, because guessing a width is worse than overflowing.
	 */
	bool ellipsize = true;
};

/**
 * @brief A multi-column list with a header row.
 *
 * Selection, scrolling and input are the list's; the two overrides draw the header and the cells.
 * A row's text for the base class is its first cell, so `itemText()`, `currentChanged()` and every
 * inherited behaviour keep meaning something.
 */
class MH_LOTTE_API ListView : public ListBox {
public:
	/** @brief Creates a view with no columns and no rows. */
	ListView();

	/// @name Columns
	///@{
	/** @brief Replaces the column list and re-lays the rows out. */
	void setColumns(std::vector<ListViewColumn> columns);
	/** @brief The columns, left to right. */
	const std::vector<ListViewColumn>& columns() const noexcept { return columnList; }
	/** @brief How many columns the view has. */
	int columnCount() const noexcept { return int(columnList.size()); }
	/** @brief Replaces one column's width; zero makes it the filling column. */
	void setColumnWidth(int index, float width);
	/**
	 * @brief Horizontal extent of one column, in widget-local pixels.
	 * @param index Column index; out of range gives an empty span at the right edge.
	 * @param left Receives the left edge.
	 * @param right Receives the right edge.
	 */
	void columnRect(int index, float& left, float& right) const;
	/**
	 * @brief The column under a widget-local x.
	 * @param x Position relative to the widget's left edge, in pixels.
	 * @return Column index, or `-1` when the point is past the last column.
	 */
	int columnAt(float x) const;
	/** @brief Replaces the logical display order; must be a permutation of the columns. */
	void setColumnOrder(std::vector<int> order);
	/** @brief The logical column at each display position. */
	const std::vector<int>& columnOrder() const noexcept { return columnOrderIndex; }
	/** @brief Moves logical column @p from to display position @p to. */
	bool moveColumn(int from, int to);
	/** @brief Replaces the spanning column-block captions; empty removes the band. */
	void setColumnBlocks(std::vector<ListViewColumnBlock> blocks);
	/** @brief The column blocks, left to right. */
	const std::vector<ListViewColumnBlock>& columnBlocks() const noexcept { return columnBlockList; }
	/** @brief Horizontal extent of one column block, in widget-local pixels. */
	void columnBlockRect(int index, float& left, float& right) const;
	///@}

	/// @name Rows and cells
	///@{
	/**
	 * @brief Replaces every row.
	 * @param rows One vector of cells per row; a short row is padded with empty cells.
	 *
	 * The first cell becomes the row's text for the base class, so a list view can be handed to
	 * anything that expects a list.
	 */
	void setRows(std::vector<std::vector<std::string>> rows);
	/** @brief Replaces the row groups; empty restores one flat row list. */
	void setGroups(std::vector<ListViewGroup> groups);
	/** @brief The row groups, in display order. */
	const std::vector<ListViewGroup>& groups() const noexcept { return groupList; }
	/** @brief True when a display row is a group header rather than an item row. */
	bool isGroupRow(int displayRow) const noexcept;
	/** @brief Replaces the row source with a shared model; it clears the virtual block. */
	void setModel(std::shared_ptr<AbstractItemModel> value) override;
	/** @brief Re-clamps and discards the cached cells after a model changed. */
	void refreshModel() override;
	/** @brief Number of rows: the stored ones, or the virtual source's count. */
	int rowCount() const override;
	/**
	 * @brief Writes one cell.
	 * @param row Row index; ignored when it does not exist.
	 * @param column Column index; a column past the list is appended to that row.
	 * @param text New cell text.
	 */
	void setCellText(int row, int column, std::string text);
	/** @brief One cell's text, or an empty string for an index that does not exist. */
	const std::string& cellText(int row, int column) const;
	/**
	 * @brief Sets one cell's image.
	 * @param row Row index; out-of-range is ignored.
	 * @param column Column index; out-of-range is ignored.
	 * @param icon Atlas region and drawn size; an all-zero icon removes it.
	 *
	 * The icon is drawn at the start of the cell and the text starts after it. Icons live in a map
	 * keyed by `(row, column)`, so a virtual view can provide them for the rows it is about to paint
	 * without the view holding the rows themselves.
	 */
	void setCellIcon(int row, int column, const ListRowIcon& icon);
	/** @brief Removes every per-cell image. */
	void clearCellIcons();
	/** @brief One cell's image, or an all-zero icon. */
	const ListRowIcon& cellIcon(int row, int column) const noexcept;
	/**
	 * @brief Answers "the cells of row N" for a virtual view.
	 *
	 * The return is by value because the source owns the row; a view that kept a reference would be
	 * a view that can only draw data it has already copied, which is the thing virtual mode exists to
	 * avoid.
	 */
	using RowProvider = std::function<std::vector<std::string>(int index)>;
	/**
	 * @brief Makes the view virtual: it holds no rows, it asks for them.
	 * @param count Number of rows the source has.
	 * @param provider Called with a row index; returns that row's cells.
 *
 * A virtual view is how a list shows a hundred thousand rows: the widget keeps the selection,
 * the viewport and nothing else, and `rowCount()` is the source's number rather than a vector's
 * size. Only the rows being drawn are asked for - twice at most per row per frame, because the
 * answer is cached while one row is painted.
 *
 * @ref setRows leaves virtual mode again; @ref setCellText does nothing while it is on, because
 * writing a row the view does not own is the source's business.
	 */
	void setVirtualRows(int count, RowProvider provider);
	/** @brief True when the rows come from a provider instead of from @ref setRows. */
	bool isVirtual() const noexcept { return virtualMode; }
	///@}

	/// @name Appearance
	///@{
	/** @brief The header and separator look. */
	const ListViewStyle& listViewStyle() const noexcept { return viewStyle; }
	/** @brief Replaces the header and separator look. */
	void setListViewStyle(const ListViewStyle& value);
	/**
	 * @brief Installs the measurer cells are shortened with.
	 *
	 * The view does not own a font any more than the list owns a painter: it asks the host to measure,
	 * so a cell is shortened against exactly the face and size it will be drawn with.
	 */
	void setTextMeasurer(TextMeasurer value) noexcept { measurer = std::move(value); }
	/** @brief The measurer, empty when the view draws text as it is. */
	const TextMeasurer& textMeasurer() const noexcept { return measurer; }
	///@}

	/** @brief Enter starts editing when @ref setLabelEditable is on; printable keys search rows. */
	bool keyPress(const KeyEvent& event) override;
	/// @name Label editing and incremental search
	///@{
	/// @brief Enables Enter-to-edit of the current row's first cell (virtual rows stay read-only).
	void setLabelEditable(bool enabled) noexcept { labelEditable = enabled; }
	/// @brief True when the label edit gesture is enabled.
	[[nodiscard]] bool isLabelEditable() const noexcept { return labelEditable; }
	/// @brief Opens an edit on the current row; false when not editable or the row is virtual/group.
	bool beginLabelEdit();
	/// @brief Commits the edit buffer into the first cell and emits @ref labelEdited.
	bool commitLabelEdit();
	/// @brief Drops the edit buffer without changing the row.
	void cancelLabelEdit();
	/// @brief True while an edit is open.
	[[nodiscard]] bool isEditingLabel() const noexcept { return labelEdit.editing; }
	/// @brief The text being edited, or an empty string.
	[[nodiscard]] const std::string& labelEditText() const noexcept { return labelEdit.buffer; }
	/// @brief Emitted with the row index after a committed label edit.
	Elv::Util::Signal<int> labelEdited;
	///@}

	/** @brief A view answers the pointer for its header as well as for its rows. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;

	/** @brief Emitted with the column index when the header strip is pressed. */
	Elv::Util::Signal<int> columnClicked;

protected:
	/** @brief One row's text: the first cell, fetched from the source in virtual mode. */
	const std::string& rowText(int index) const override;
	/** @brief The header strip, when there is a header to draw. */
	float contentTopInset() const noexcept override;
	/** @brief Draws the header strip: its fill, its captions and its separators. */
	void paintAboveRows(GuiRenderer& renderer, const glm::fvec2& topLeft,
						const glm::fvec2& bottomRight,
						const Lotte::Text::TextAttributes& attributes) override;
	/** @brief Draws one row's cells, one text block per column. */
	void paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
						 const glm::fvec2& bottomRight, bool selected, bool hovered,
						 const Lotte::Text::TextAttributes& attributes) override;

private:
	/** @brief Rebuilds the base class's row texts from the first cell of every row. */
	void syncRowTexts();
	/** @brief The cells of one row, from storage or from the provider (cached for the current row). */
	const std::vector<std::string>& cellsOf(int index) const;
	/** @brief Shortens @p text to fit @p width, marking the cut with an ellipsis. */
	std::string fitText(const std::string& text, const Lotte::Text::TextAttributes& attributes,
						float width) const;
	/** @brief The map key of one cell. */
	static std::uint64_t cellKey(int row, int column) noexcept;
	/** @brief Rebuilds @ref displayRows from the groups, or clears it when flat. */
	void rebuildDisplayRows();
	/** @brief The item row behind a display row, or `-1` for a group header. */
	int itemRow(int displayRow) const noexcept;
	/** @brief The display row of an item row, or `-1` when it is not displayed. */
	int displayRowOfItem(int itemRow) const noexcept;
	/** @brief Resets a missing or invalid column order to the identity permutation. */
	void rebuildColumnOrder();

	/** @brief Columns, left to right. */
	std::vector<ListViewColumn> columnList;
	/** @brief Logical column at each display position; identity until reordered. */
	std::vector<int> columnOrderIndex;
	/** @brief Optional spanning captions above the column header. */
	std::vector<ListViewColumnBlock> columnBlockList;
	/** @brief Optional row groups. */
	std::vector<ListViewGroup> groupList;
	/** @brief Display rows: `-1` is a group header, otherwise an item row. */
	std::vector<int> displayRows;
	/** @brief Group index of each display row, or `-1` for an ungrouped item. */
	std::vector<int> displayGroups;
	/** @brief One vector of cell texts per row. */
	std::vector<std::vector<std::string>> cellRows;
	/** @brief Header and separator look. */
	ListViewStyle viewStyle;
	/** @brief Row source for virtual mode; empty when the rows are stored. */
	RowProvider rowProvider;
	/** @brief Rows the provider has, when it is in use. */
	int virtualRowCount = 0;
	/** @brief Whether the rows come from @ref rowProvider. */
	bool virtualMode = false;
	/** @brief Appends text to the incremental-search buffer and selects a matching row. */
	bool typeAhead(std::string_view text);
	/** @brief Clears the incremental-search buffer. */
	void clearTypeAhead() noexcept { typeBuffer.clear(); }
	/** @brief Whether Enter starts an in-place edit of the current row. */
	bool labelEditable = false;
	/** @brief Edit buffer and row of the in-place label edit. */
	LabelEditState labelEdit;
	/** @brief Incremental-search prefix accumulated since the last clear. */
	std::string typeBuffer;
	/** @brief Scratch cells of the row being drawn. */
	mutable std::vector<std::string> drawnCells;
	/** @brief Which row @ref drawnCells holds, or `-1`. */
	mutable int drawnCellsRow = -1;
	/** @brief Host-provided text measurement; empty when none was installed. */
	TextMeasurer measurer;
	/** @brief Per-cell images, keyed by `(row, column)`. */
	std::unordered_map<std::uint64_t, ListRowIcon> cellIcons;
};

} // namespace Gui
} // namespace Lotte

#endif // LTELISTVIEW_HPP
