#ifndef LTEGRID_HPP
#define LTEGRID_HPP
/**
 * @file LteGrid.hpp
 * @brief The Grid 1.0 subset: a virtual table control on the item-model stack.
 *
 * A list view is a list whose rows happen to have columns; a grid is a table the user can *move
 * inside*. The difference is not more pixels - it is that the selection is a rectangle addressed
 * by `(row, column)`, a cell can be edited through a validator, and rows/columns can be pinned
 * while the rest scrolls. That is the 1.0 subset this header defines; it is deliberately a subset
 * rather than a port of a 97k-line reference control (the study's §6.1 decision).
 *
 * @section lte_grid_10 What Grid 1.0 does
 *
 * | Feature | 1.0 behaviour |
 * |---|---|
 * | model | one `AbstractItemModel`; never copies rows, asks only for what it draws or measures |
 * | selection | `SelectionMode` from `ListBox`: `NoSelection`, `One`, `MultiExtended` (a rectangle); `MultiSimple` behaves as `One` |
 * | keyboard | arrows, Home/End, PageUp/PageDown, Shift extends; Enter edits; Escape cancels; Control+C/V |
 * | editing | an owned `TextInput` overlays the current cell; `ItemFlag::Editable` gates it; a validator can refuse the commit |
 * | clipboard | host callbacks like `TextInput::setClipboard`; TSV text, optional header row |
 * | sorting | header click toggles a `SortFilterProxyModel`'s column and order |
 * | sizing | per-column widths, `autoSizeColumn()` over the visible rows through the host measurer |
 * | freezing | `setFrozenRows()` / `setFrozenColumns()` pin the leading bands |
 * | addressing | `cellRect`, `cellAt`, `cellIndex`, `cellText`, `selectionRange` - the hooks an accessibility adapter maps |
 *
 * Deliberately not in 1.0 (recorded, not missing): variable row heights, column reordering,
 * cell types beyond text, Ctrl-toggle disjoint cell selection, row/column selection modes,
 * styled header sort arrows, themed skins, and the accessibility tree adapter (item 4).
 *
 * @section lte_grid_geometry Geometry
 *
 * The widget rectangle is normalised. The header occupies `[0, headerHeight)`. Frozen rows sit
 * directly under it and frozen columns at the left; `topRow`/`leftColumn` are the first visible
 * *scrolling* row/column and never point into a frozen band. `cellRect()` reports a cell only when
 * it is inside that visible region; row height is uniform (`GridStyle::rowHeight`).
 *
 * @section lte_grid_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | data | `AbstractItemModel`, `ItemIndex`, `ItemData`, `ItemRole`, `ItemFlag` | a second model contract |
 * | selection modes | `SelectionMode` (`LteListBox.hpp`) | a second mode enum |
 * | editing | `TextInput` (owned member, overlaid on the cell) | a second text editor |
 * | measuring | `TextMeasurer` (`LteTextMeasureCache.hpp`) | a private font metric |
 * | painting text | `TextBlock` / `TextPainter` (`LteLabel.hpp`) | a second text call |
 * | sorting | `SortFilterProxyModel` | a private sort network |
 * | clipboard | the host-callback shape of `TextInput::setClipboard` | a platform clipboard |
 * | geometry constants | `GridStyle` colours like `ListBoxStyle` | a private colour type |
 */
#include <Lotte/LotteLib.hpp>
#include <optional>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Core/LteTextMeasureCache.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

class TextInput;

/** @brief One cell address, `(row, column)`; default-constructed is invalid. */
struct GridCell {
	/** @brief Row index, or `-1` when invalid. */
	int row = -1;
	/** @brief Column index, or `-1` when invalid. */
	int column = -1;

	/** @brief True when both coordinates are non-negative. */
	bool isValid() const noexcept { return row >= 0 && column >= 0; }
	/** @brief Compares both coordinates. */
	bool operator==(const GridCell&) const = default;
};

/** @brief A normalised inclusive rectangle of cells; default-constructed is invalid. */
struct GridRange {
	/** @brief Smallest row in the range. */
	int firstRow = -1;
	/** @brief Smallest column in the range. */
	int firstColumn = -1;
	/** @brief Largest row in the range. */
	int lastRow = -1;
	/** @brief Largest column in the range. */
	int lastColumn = -1;

	/** @brief True when the rectangle is non-empty and ordered. */
	bool isValid() const noexcept
	{
		return firstRow >= 0 && firstColumn >= 0 && lastRow >= firstRow && lastColumn >= firstColumn;
	}
	/** @brief True when @p row and @p column fall inside the rectangle. */
	bool contains(int row, int column) const noexcept
	{
		return isValid() && row >= firstRow && row <= lastRow && column >= firstColumn
			&& column <= lastColumn;
	}
	/** @brief Compares every edge. */
	bool operator==(const GridRange&) const = default;
};

/** @brief The fallback look and pitch of a grid. */
struct GridStyle {
	/** @brief Body fill. */
	glm::fvec4 background { 0.10f, 0.12f, 0.16f, 1.0f };
	/** @brief Header strip fill. */
	glm::fvec4 headerBackground { 0.20f, 0.22f, 0.30f, 1.0f };
	/** @brief Header caption colour. */
	glm::fvec4 headerText { 0.94f, 0.90f, 0.78f, 1.0f };
	/** @brief Cell text colour. */
	glm::fvec4 cellText { 0.86f, 0.88f, 0.94f, 1.0f };
	/** @brief Grid-line colour. */
	glm::fvec4 gridLine { 0.45f, 0.47f, 0.58f, 0.40f };
	/** @brief Selected-cell fill. */
	glm::fvec4 selection { 0.55f, 0.62f, 0.85f, 0.35f };
	/** @brief Outline of the current cell. */
	glm::fvec4 currentBorder { 0.90f, 0.94f, 1.00f, 0.90f };
	/** @brief Separator drawn at the end of a frozen band. */
	glm::fvec4 frozenSeparator { 0.80f, 0.74f, 0.52f, 0.90f };
	/** @brief Header strip height in pixels. */
	float headerHeight = 24.0f;
	/** @brief Uniform row height in pixels. */
	float rowHeight = 22.0f;
	/** @brief Default column width in pixels. */
	float columnWidth = 100.0f;
	/** @brief Smallest width an autosized column may end at. */
	float minimumColumnWidth = 24.0f;
	/** @brief Horizontal inset of a cell's text from its edges. */
	float cellPadding = 6.0f;
	/** @brief Whether cell grid lines are drawn. */
	bool gridLines = true;
};

/** @brief Per-cell visual decoration: background, foreground, error marker and tooltip. */
struct GridDecoration {
	bool hasBackground = false;              ///< Whether @ref background is used.
	glm::fvec4 background { 0.0f };          ///< Cell fill override.
	bool hasForeground = false;              ///< Whether @ref foreground is used.
	glm::fvec4 foreground { 0.0f };          ///< Cell text colour override.
	bool error = false;                      ///< Draws the error marker and sets accessible Invalid.
	std::string tooltip;                     ///< Accessible error/tooltip text.
};

/** @brief Callback returning an optional decoration for a cell. */
using GridDecorationProvider = std::function<std::optional<GridDecoration>(int row, int column)>;

/**
 * @brief A virtual table control over an @ref AbstractItemModel with cell selection and editing.
 */
class MH_LOTTE_API Grid final : public Widget {
public:
	/** @brief Validates a pending edit before it is written to the model. */
	using CellValidator = std::function<bool(const ItemIndex&, const std::string&, std::string*)>;

	/** @brief Creates an empty grid with no model. */
	Grid();
	/** @brief Disconnects the model and destroys the editor. */
	~Grid() override;

	/// @name Model
	///@{
	/** @brief Installs the table model; null empties the grid. */
	void setModel(std::shared_ptr<AbstractItemModel> value);
	/** @brief The installed model, or null. */
	const std::shared_ptr<AbstractItemModel>& model() const noexcept { return itemModel; }
	/** @brief Re-clamps selection and scroll after the model changed. */
	void refreshModel();
	/** @brief Number of rows the model reports, or zero. */
	int rowCount() const;
	/** @brief Number of columns the model reports, or zero. */
	int columnCount() const;
	/** @brief The display text of one cell, or an empty string when it does not exist. */
	std::string cellText(int row, int column) const;
	/** @brief Stores one cell decoration (overrides the provider for that cell). */
	void setCellDecoration(int row, int column, GridDecoration decoration);
	/// @brief Removes every stored cell decoration.
	void clearCellDecorations();
	/// @brief Installs the fallback decoration provider.
	void setDecorationProvider(GridDecorationProvider provider);
	/// @brief Decoration of a cell from storage or the provider, or null.
	[[nodiscard]] std::optional<GridDecoration> decorationAt(int row, int column) const;
	/** @brief The model index of one cell, or an invalid index. */
	ItemIndex cellIndex(int row, int column) const;
	/** @brief True when the model marks the cell editable. */
	bool isCellEditable(int row, int column) const;
	///@}

	/// @name Geometry and sizing
	///@{
	/** @brief Replaces one column's width; clamped to `[0, ...]`, zero falls back to the style. */
	void setColumnWidth(int column, float width);
	/** @brief Width of one column: the override, or `GridStyle::columnWidth`. */
	float columnWidth(int column) const noexcept;
	/**
	 * @brief Sizes @p column to its header and its visible cells.
	 * @param column Column to size.
	 * @return True when a measurer was installed and the width was updated.
	 *
	 * The sample is the header caption plus the rows currently in the viewport (frozen and
	 * scrolling): a virtual grid cannot measure every row it owns.
	 */
	bool autoSizeColumn(int column);
	/** @brief Runs @ref autoSizeColumn() for every column. */
	void autoSizeColumns();
	/**
	 * @brief Widget-local rectangle of one cell.
	 * @param row Row index.
	 * @param column Column index.
	 * @param topLeft Receives the cell's top-left corner.
	 * @param bottomRight Receives the cell's bottom-right corner.
	 * @return False when the cell is outside the visible region; the outputs are then empty.
	 */
	bool cellRect(int row, int column, glm::fvec2& topLeft, glm::fvec2& bottomRight) const;
	/** @brief Widget-local rectangle of one column header, or false when hidden. */
	bool headerRect(int column, glm::fvec2& topLeft, glm::fvec2& bottomRight) const;
	/** @brief The cell under a widget-local offset, or an invalid cell. */
	GridCell cellAt(const glm::fvec2& offset) const;
	/** @brief Frozen plus scrolling rows that fit completely in the body. */
	int visibleRowCount() const;
	/** @brief Frozen plus scrolling columns that fit completely in the width. */
	int visibleColumnCount() const;
	///@}

	/// @name Freezing and scrolling
	///@{
	/** @brief Pins the first @p count columns at the left; clamped to the column count. */
	void setFrozenColumns(int count);
	/** @brief Number of pinned columns. */
	int frozenColumns() const noexcept { return frozenColumnCount; }
	/** @brief Pins the first @p count rows under the header; clamped to the row count. */
	void setFrozenRows(int count);
	/** @brief Number of pinned rows. */
	int frozenRows() const noexcept { return frozenRowCount; }
	/** @brief First visible scrolling row; never inside the frozen rows. */
	int topRow() const noexcept { return top; }
	/** @brief Scrolls the non-frozen rows so @p row is first; clamped. */
	void setTopRow(int row);
	/** @brief First visible scrolling column; never inside the frozen columns. */
	int leftColumn() const noexcept { return left; }
	/** @brief Scrolls the non-frozen columns so @p column is first; clamped. */
	void setLeftColumn(int column);
	/** @brief Scrolls the minimum amount so the cell is visible; pinned bands always are. */
	void ensureCellVisible(int row, int column);
	/** @brief Rows that fit in the scrolling band. */
	int pageRows() const;
	/** @brief Scrolling columns that fit beside the frozen band. */
	int pageColumns() const;
	///@}

	/// @name Selection
	///@{
	/** @brief Replaces the selection policy; `MultiSimple` behaves as `One` in 1.0. */
	void setSelectionMode(SelectionMode value);
	/** @brief The selection policy in force. */
	SelectionMode selectionMode() const noexcept { return mode; }
	/** @brief The current cell, or an invalid cell. */
	GridCell currentCell() const noexcept { return current; }
	/** @brief The cell a Shift extension grows from, or an invalid cell. */
	GridCell anchorCell() const noexcept { return anchor; }
	/** @brief The normalised selected rectangle, or an invalid range when nothing is selected. */
	GridRange selectionRange() const noexcept;
	/** @brief True when @p row and @p column are inside the selection. */
	bool isCellSelected(int row, int column) const noexcept;
	/** @brief Selects one cell, collapsing the selection to it. */
	void setCurrentCell(int row, int column, bool scrollIntoView = true);
	/** @brief Selects a cell; @p extend keeps the anchor and grows the rectangle. */
	void selectCell(int row, int column, bool extend = false, bool scrollIntoView = true);
	/** @brief Selects an explicit rectangle; both corners are clamped to the model. */
	void selectRange(const GridCell& first, const GridCell& last);
	/** @brief Clears the selection and the current cell. */
	void clearSelection();
	///@}

	/// @name Editing
	///@{
	/** @brief Starts editing the current cell when the model marks it editable. */
	bool beginEdit();
	/**
	 * @brief Validates and writes the editor's text into the model.
	 * @return True when the edit ended (or no edit was active); false keeps editing on the cell.
	 *
	 * A validator refusal or a model refusal leaves the grid in edit mode and stores the reason in
	 * @ref lastEditError().
	 */
	bool commitEdit();
	/** @brief Leaves edit mode without touching the model. */
	void cancelEdit();
	/** @brief True while the editor overlays a cell. */
	bool isEditing() const noexcept { return editing; }
	/** @brief The index being edited, or an invalid index. */
	ItemIndex editingIndex() const noexcept { return editingItem; }
	/** @brief Why the last commit was refused; empty after a success or a cancel. */
	const std::string& lastEditError() const noexcept { return editError; }
	/** @brief Routes typed text to the editor, or starts an edit with it on an editable cell. */
	void insertText(std::string_view text);
	/** @brief Installs the commit validator; empty accepts every value. */
	void setCellValidator(CellValidator value) { validator = std::move(value); }
	/** @brief The commit validator, empty when none is installed. */
	const CellValidator& cellValidator() const noexcept { return validator; }
	///@}

	/// @name Clipboard and sorting
	///@{
	/** @brief Installs the host clipboard callbacks, exactly like `TextInput::setClipboard`. */
	void setClipboard(std::function<std::string()> read,
		std::function<void(std::string_view)> write);
	/**
	 * @brief Serialises the selection as tab-separated rows.
	 * @param includeHeaders Prefix the selected columns' header captions as the first line.
	 * @return The TSV text (empty without a selection); a host writer is called with it too.
	 */
	std::string copySelection(bool includeHeaders = false) const;
	/** @brief Reads the host clipboard and passes it to @ref pasteText. */
	bool pasteFromClipboard();
	/** @brief Writes TSV text from the selection's top-left corner, cell by cell. */
	bool pasteText(std::string_view text);
	/** @brief Sorts by @p column, toggling direction when it is already the sort column. */
	void sortByColumn(int column);
	/** @brief Sort column in force, or `-1` when unsorted. */
	int sortColumn() const noexcept { return sortColumnValue; }
	/** @brief Whether the sort is ascending. */
	bool sortAscending() const noexcept { return sortAscendingValue; }
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look and pitch. */
	const GridStyle& gridStyle() const noexcept { return style; }
	/** @brief Replaces the look and re-clamps the view. */
	void setGridStyle(const GridStyle& value);
	/** @brief Cell attributes the text painter draws with. */
	const Lotte::Text::TextAttributes& textAttributes() const noexcept { return cellAttributes; }
	/** @brief Replaces the cell attributes. */
	void setTextAttributes(const Lotte::Text::TextAttributes& value) noexcept { cellAttributes = value; }
	/** @brief Installs the painter the header and cell texts are drawn through. */
	void setTextPainter(TextPainter value);
	/** @brief Installs the measurer autosize and the editor use. */
	void setTextMeasurer(TextMeasurer value);
	///@}

	/// @name Accessibility
	///@{
	/** @brief Grid role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Grid role; MultiSelectable when the selection mode allows several cells. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief One GridCell node per visible cell; virtual rows off-screen are not listed. */
	void appendAccessibleChildren(std::vector<AccessibleNode>& out) const override;
	/** @brief Select sets the current cell; Activate also calls @ref beginEdit(). */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	///@}

	/// @name Widget
	///@{
	/** @brief Selects the pressed cell, begins editing on a double click, sorts from the header. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Extends the rectangle while a press is dragged in `MultiExtended`. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Scrolls the non-frozen rows three at a time. */
	bool onWheel(float notches, const glm::fvec2& offset) override;
	/** @brief Navigation, editing keys and Control+C/V. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws the header, cells, selection, grid lines and the editor. */
	void render(GuiRenderer& renderer) override;
	/** @brief A grid is a focus stop. */
	bool selectable() const noexcept override { return true; }
	/** @brief Leaves: the editor is painted by the grid itself. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: the editor is painted by the grid itself. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the new row and column whenever the current cell moves. */
	Elv::Util::Signal<int, int> currentCellChanged;
	/** @brief Emitted whenever the selected rectangle changes. */
	Elv::Util::Signal<> selectionChanged;
	/** @brief Emitted when editing starts on a cell. */
	Elv::Util::Signal<ItemIndex> editStarted;
	/** @brief Emitted when an edited value was written to the model. */
	Elv::Util::Signal<ItemIndex> cellEdited;
	/** @brief Emitted when a commit was refused; see @ref lastEditError. */
	Elv::Util::Signal<ItemIndex> editRejected;
	/** @brief Emitted when an edit was abandoned. */
	Elv::Util::Signal<ItemIndex> editCancelled;
	/** @brief Emitted with the column index when the header strip is pressed. */
	Elv::Util::Signal<int> headerClicked;
	/** @brief Emitted with the column and the new direction when the sort changed. */
	Elv::Util::Signal<int, bool> sortChanged;

protected:
	/** @brief No animation; a grid repaints on input only. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief Disconnects every model signal. */
	void disconnectModel();
	/** @brief Clamps the selection and the scroll positions into the model. */
	void clampView();
	/** @brief Remembers the current and anchor cells as source indexes for a proxy reset. */
	void rememberSelectionSource();
	/** @brief Maps remembered source indexes back into the proxy rows after a reset. */
	void restoreSelectionFromSource();
	/** @brief The one place a cell becomes the current selection. */
	void applySelection(int row, int column, bool extend, bool scrollIntoView);
	/** @brief Widget-local rectangle of a cell, in the visible region or not. */
	bool cellGeometry(int row, int column, glm::fvec2& topLeft, glm::fvec2& bottomRight) const;
	/** @brief Widget-local left edge and width of a column, visible or not. */
	bool columnGeometry(int column, float& x, float& width) const;
	/** @brief Widget-local top edge of a row, or false when it is not in the view. */
	bool rowGeometry(int row, float& y) const;
	/** @brief Combined width of the frozen columns. */
	float frozenWidth() const;
	/** @brief Height of the body below the header. */
	float bodyHeight() const;
	/** @brief Places the editor over the cell being edited. */
	void updateEditorGeometry();
	/** @brief Leaves edit mode without touching the model or emitting. */
	void endEdit();
	/** @brief Emits a solid quad. */
	static void fill(GuiRenderer& renderer, const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
		const glm::fvec4& colour);
	/** @brief Hands one line of text to the painter. */
	void paintText(GuiRenderer& renderer, const std::string& text, const glm::fvec2& topLeft,
		const glm::fvec2& bottomRight, const glm::fvec4& colour) const;

	/** @brief The installed model, or null. */
	std::shared_ptr<AbstractItemModel> itemModel;
	/** @brief Model reset connection. */
	Elv::Util::ScopedConnection<> resetLink;
	/** @brief Model insertion connection. */
	Elv::Util::ScopedConnection<ItemIndex, int, int> insertedLink;
	/** @brief Model removal connection. */
	Elv::Util::ScopedConnection<ItemIndex, int, int> removedLink;
	/** @brief Model row-move connection. */
	Elv::Util::ScopedConnection<ItemIndex, int, int, ItemIndex, int> movedLink;
	/** @brief Model layout-change connection. */
	Elv::Util::ScopedConnection<> layoutLink;
	/** @brief Stored per-cell decorations keyed by `(row, column)`. */
	std::unordered_map<std::uint64_t, GridDecoration> decorations;
	/** @brief Fallback decoration provider. */
	GridDecorationProvider decorationProvider;
	/** @brief Fallback look and pitch. */
	GridStyle style;
	/** @brief Attributes cell text is drawn with. */
	Lotte::Text::TextAttributes cellAttributes;
	/** @brief Host text painter, empty when cells draw no glyphs. */
	TextPainter painter;
	/** @brief Host measurer for autosize and the editor. */
	TextMeasurer measurer;
	/** @brief Per-column width overrides. */
	std::unordered_map<int, float> columnWidths;
	/** @brief The current cell. */
	GridCell current;
	/** @brief The cell a Shift extension grows from. */
	GridCell anchor;
	/** @brief Selection policy. */
	SelectionMode mode = SelectionMode::One;
	/** @brief First visible scrolling row. */
	int top = 0;
	/** @brief First visible scrolling column. */
	int left = 0;
	/** @brief Number of pinned columns. */
	int frozenColumnCount = 0;
	/** @brief Number of pinned rows. */
	int frozenRowCount = 0;
	/** @brief True while a pointer press is dragging a selection. */
	bool dragging = false;
	/** @brief The cell editor, created on first edit. */
	std::unique_ptr<TextInput> editor;
	/** @brief True while the editor is open. */
	bool editing = false;
	/** @brief The index being edited. */
	ItemIndex editingItem;
	/** @brief Reason of the last refused commit. */
	std::string editError;
	/** @brief Optional commit validator. */
	CellValidator validator;
	/** @brief Host clipboard reader. */
	std::function<std::string()> clipboardRead;
	/** @brief Host clipboard writer. */
	std::function<void(std::string_view)> clipboardWrite;
	/** @brief Sort column in force, or `-1`. */
	int sortColumnValue = -1;
	/** @brief Sort direction in force. */
	bool sortAscendingValue = true;
	/** @brief Source index of the current cell when the model is a proxy. */
	std::optional<ItemIndex> currentSource;
	/** @brief Source index of the anchor cell when the model is a proxy. */
	std::optional<ItemIndex> anchorSource;
	/** @brief True while a proxy restore is writing the selection. */
	bool restoringSelection = false;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEGRID_HPP





