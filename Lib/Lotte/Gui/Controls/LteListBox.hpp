#ifndef LTELISTBOX_HPP
#define LTELISTBOX_HPP
/**
 * @file LteListBox.hpp
 * @brief A scrollable, keyboard-driven list of text items with one current row.
 *
 * A list is the second control every form needs and the first one that is *about* its contents: a
 * scrolling viewport, a row index that survives scrolling, a selection that moves with the arrows,
 * and a click that has to know which row it landed on. None of that is a button with more text on
 * it, which is why this is a control of its own and not a column of `Button`s.
 *
 * @section lte_listbox_model The model
 *
 * The list owns three numbers and never more than three:
 *
 * - `currentIndex` - the selected row, `-1` when nothing is selected;
 * - `topIndex` - the first *fully visible* row, which is what scrolling actually changes;
 * - `itemHeight` - the default row pitch, from @ref Lotte::Gui::ListBoxStyle.
 *
 * A row-height provider replaces the default pitch per row (an image list, a wrapped caption); the
 * derived numbers then become sums rather than `count * pitch`, and a row is still identified by its
 * index, so selection, keyboard and hit-testing keep their contracts. A list with no items, or one
 * shorter than its viewport, needs no special case anywhere - the derived numbers are simply zero or
 * equal.
 *
 * @section lte_listbox_input Input
 *
 * Pressing a row selects it (that is the same gesture every desktop list has), dragging keeps
 * selecting the row under the pointer, the wheel scrolls three rows per notch, and the arrows,
 * Home/End and PageUp/PageDown move the selection with the view following it. `activated` is a
 * separate signal from `currentChanged`: a combo box wants "the arrow moved" and "the user
 * committed" to be different events, and so does a dialog that opens on double-click.
 *
 * @section lte_listbox_overflow Overflow
 *
 * Row geometry is always computed in full; @ref Lotte::Gui::ListOverflow decides how much of it
 * reaches the screen. `Scroll` (the default) clips the rows to the content rectangle and lets the
 * wheel and keys move the viewport, `Truncate` clips and draws only complete rows while pinning the
 * viewport to the top, and `Expand` is the legacy unclipped mode for a host that deliberately
 * overdraws. The clip is what keeps a partially visible last row's glyphs inside the frame; a
 * renderer without a scissor falls back to skipping that row rather than spilling it.
 *
 * @section lte_listbox_theme Theme
 *
 * The frame and the rows are drawn from `ThemeElement::TableView`, asked for in three states: idle
 * for the body, `InMouseFocus` for a hovered row and `Clicked` for the selected one. A theme can
 * therefore style a list without a new element existing for it, and the fallback in
 * @ref Lotte::Gui::ListBoxStyle keeps an unthemed list readable.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Lotte/Gui/Models/LteBinding.hpp>
#include <Lotte/Gui/Models/LteSelectionModel.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief How many rows a list lets the user select, and what a modifier does to that.
 *
 * A *selection mode*, not a menu of callbacks: every mode is the same row model with a different
 * answer to "what does this press mean", so a list view, a combo box's drop-down and a file picker
 * can share one implementation and the caller picks a policy instead of writing one.
 */
enum class SelectionMode : std::uint8_t {
	/**
	 * @brief Nothing is ever selected; the current row only marks the keyboard position.
	 *
	 * Deliberately not called `None`: X11's `Xlib.h` defines that as a macro, and a header that a
	 * windowed application links against should not depend on which order the includes came in.
	 */
	NoSelection,
	One,          /**< One row at a time, which is what a combo box's drop-down needs. */
	MultiSimple,  /**< Any number of rows: a press toggles the row under it. */
	MultiExtended /**< Shift extends a range from the anchor, Control toggles, a plain press picks one. */
};

/**
 * @brief What a list does when its rows are taller than its viewport.
 *
 * The row geometry always exists in full; the policy only decides how much of it reaches the
 * screen. Every mode is a property of the list rather than of the caller, so a combo box's
 * drop-down, a form's list and a debug dump can share one control.
 */
enum class ListOverflow : std::uint8_t {
	/**
	 * @brief Clip to the content rectangle and let the wheel/keys scroll.
	 *
	 * The last row may be partially visible as a clipped highlight, but its content is withheld:
	 * the text pass has no scissor of its own, so a glyph centred in the sliver would leave the
	 * list. This is the ordinary list.
	 */
	Scroll,
	/**
	 * @brief Clip and draw only the rows that fit completely.
	 *
	 * The viewport never moves: `topIndex()` stays zero and the wheel is not consumed. A list
	 * that is a status readout rather than a browser wants this, because it cannot silently
	 * hide a row behind a scroll position nobody told the user about.
	 */
	Truncate,
	/**
	 * @brief Legacy behaviour: no clip, so a partial row can paint over its neighbours.
	 *
	 * Kept for a host that deliberately overdraws (a marquee, a debug overlay). It is never the
	 * default, because the text of an ordinary list must not leave the list's rectangle.
	 */
	Expand
};

/** @brief The look a list falls back to when no theme covers it. */
struct ListBoxStyle {
	/** @brief Body fill when unfocused. */
	glm::fvec4 background { 0.10f, 0.12f, 0.16f, 1.0f };
	/** @brief Highlight bar of the selected row; kept translucent so the art shows. */
	glm::fvec4 selection { 0.55f, 0.62f, 0.85f, 0.35f };
	/** @brief Highlight bar of the row under the pointer. */
	glm::fvec4 hover { 0.75f, 0.68f, 0.45f, 0.22f };
	/** @brief Frame colour. */
	glm::fvec4 frame { 0.55f, 0.50f, 0.32f, 1.0f };
	/** @brief Frame width in pixels; the inner area starts after it. */
	float frameWidth = 2.0f;
	/** @brief Text colour of an unselected row. */
	glm::fvec4 itemText { 0.86f, 0.88f, 0.94f, 1.0f };
	/** @brief Text colour of the row under the pointer; it is underlined as well. */
	glm::fvec4 itemTextHover { 1.00f, 0.92f, 0.62f, 1.0f };
	/** @brief Row pitch in pixels. */
	float itemHeight = 26.0f;
	/** @brief Width of one column in @ref Lotte::Gui::ListBox::setMultiColumn mode. */
	float columnWidth = 140.0f;
	/**
	 * @brief Breathing room between the frame's inner edge and the rows, in pixels.
	 *
	 * A nine-sliced frame's band is *art*: rows drawn against it look like they are on the frame,
	 * and a highlight that touches it looks like it crosses it. The padding is the gap that keeps
	 * the first and the last row off the rim, and it is part of the geometry - `visibleCount()`,
	 * `rowRect()` and the popup's height all agree on it.
	 */
	glm::fvec2 contentPadding { 3.0f, 4.0f };
	/** @brief Horizontal padding between the frame and the text, in pixels. */
	float textPadding = 8.0f;
	/** @brief Gap between a row's icon and its text, in pixels. */
	float rowIconGap = 6.0f;
	/** @brief Inset of a row highlight from the row edges, so it never touches the frame. */
	float highlightInset = 3.0f;
	/** @brief Width of the scroll indicator, in pixels; zero hides it. */
	float scrollIndicator = 4.0f;

	/** @brief Returns a copy with pixel dimensions scaled by @p factor (and row height by @p rowFactor). */
	[[nodiscard]] ListBoxStyle scaled(float factor, float rowFactor = 0.0f) const noexcept
	{
		const float k = factor > 0.0f ? factor : 1.0f;
		const float rk = rowFactor > 0.0f ? rowFactor : k;
		ListBoxStyle out = *this;
		out.frameWidth *= k;
		out.itemHeight *= rk;
		out.columnWidth *= k;
		out.contentPadding *= k;
		out.textPadding *= k;
		out.rowIconGap *= k;
		out.highlightInset *= k;
		out.scrollIndicator *= k;
		return out;
	}
};

/**
 * @brief A vertical list of text rows with one current row.
 *
 * Input arrives through @ref onClick() for a press and for the drag in between, through
 * @ref onWheel() for the wheel and through @ref keyPress() for the keyboard. A combo box puts one
 * of these inside a @ref Lotte::Gui::PopupHost; a form uses one directly.
 */
class MH_LOTTE_API ListBox : public Widget
{
public:
	/** @brief Height of one row, in pixels; a provider is asked for every row the list needs. */
	using RowHeightProvider = std::function<float(int)>;

	/** @brief Creates an empty list. */
	ListBox();

	/// @name Items
	///@{
	/**
	 * @brief Replaces the rows.
	 * @param items Row texts, in display order.
	 *
	 * The selection is clamped to the new list rather than cleared, and the top row is re-clamped so
	 * a shorter list cannot leave the viewport past its end.
	 */
	void setItems(std::vector<std::string> items);
	/** @brief The stored row texts; empty when a model or a virtual source supplies the rows. */
	const std::vector<std::string>& items() const noexcept { return rowTexts; }
	/**
	 * @brief Replaces the row source with a shared model; null returns to the stored strings.
	 *
	 * A model is not copied. Its indexes, roles and row count are asked lazily, and its
	 * @ref Lotte::Gui::AbstractItemModel::modelReset "modelReset", insertion, removal and
	 * `dataChanged` signals re-clamp the view. `setItems()` clears it, because a list has one row
	 * source at a time.
	 */
	virtual void setModel(std::shared_ptr<AbstractItemModel> value);
	/** @brief The installed model, or null when the list owns its strings. */
	const std::shared_ptr<AbstractItemModel>& model() const noexcept { return itemModel; }
	/** @brief Selects which model column supplies the row text; zero is the list default. */
	void setModelColumn(int column);
	/** @brief The model column used by @ref rowText(). */
	int modelColumn() const noexcept { return textColumn; }
	/** @brief Re-clamps the selection and viewport after a model changed its contents. */
	virtual void refreshModel();
	/** @brief Number of rows, stored or virtual. */
	std::size_t itemCount() const { return std::size_t(std::max(rowCount(), 0)); }
	/** @brief One row's text, or an empty string for an index that does not exist. */
	const std::string& itemText(int index) const noexcept;
	/**
	 * @brief Replaces the per-row height function; an empty function restores the fixed pitch.
	 *
	 * The provider is asked in row order whenever the list needs a geometry sum, so it may compute
	 * from the row's content or return a constant. It is clamped to at least one pixel; a provider
	 * that returns zero for a hidden row would collapse the list's arithmetic.
	 */
	void setRowHeightProvider(RowHeightProvider provider);
	/** @brief The per-row height function, empty when the fixed pitch is used. */
	const RowHeightProvider& rowHeightProvider() const noexcept { return heightProvider; }
	/** @brief The height of @p index in pixels: the provider's answer, or the style pitch. */
	float rowHeight(int index) const;
	///@}

	/// @name Row icons
	///@{
	/** @brief Replaces every row icon; extra entries are ignored and missing ones mean "no icon". */
	void setRowIcons(std::vector<ListRowIcon> icons);
	/** @brief Sets one row's icon; out-of-range is ignored. */
	void setRowIcon(int index, const ListRowIcon& icon);
	/** @brief One row's icon; an all-zero icon for an index that does not exist. */
	const ListRowIcon& rowIcon(int index) const noexcept;
	///@}

	/// @name Selection and scrolling
	///@{
	/** @brief The current row, or `-1`: the one the keyboard works from. */
	int currentIndex() const noexcept { return current; }
	/**
	 * @brief Selects @p index.
	 * @param index Row to select; out of range clears the selection.
	 * @param scrollIntoView True to move the viewport so the row is fully visible.
	 *
	 * A plain selection - the row and nothing else - whatever the mode, which is what a caller
	 * setting a value wants. `MultiExtended` extends this when the user says so, not when the
	 * program does. Emits @ref currentChanged only when the index really changes.
	 */
	void setCurrentIndex(int index, bool scrollIntoView = true);
	/** @brief How many rows may be selected, and what a modifier means. */
	SelectionMode selectionMode() const noexcept { return mode; }
	/**
	 * @brief Replaces the selection mode.
	 *
	 * The selection is clamped to the new policy - switching a multi-select list to @ref
	 * SelectionMode::One keeps the current row and drops the rest - because a mode that left rows
	 * selected would be a mode the user cannot undo.
	 */
	void setSelectionMode(SelectionMode value);
	/** @brief True when @p index is part of the selection. */
	bool isSelected(int index) const noexcept;
	/** @brief Selects or deselects one row without moving the current one. */
	void setSelected(int index, bool selected);
	/** @brief Deselects every row. The current row stays where it is. */
	void clearSelection();
	/** @brief Selects every row; a no-op in @ref SelectionMode::NoSelection. */
	void selectAll();
	/** @brief The selected rows, ascending. */
	std::vector<int> selectedIndices() const;
	/** @brief How many rows are selected. */
	int selectedCount() const noexcept;
	/**
	 * @brief Shares this list's selection set with other views.
	 *
	 * The list keeps its own row policy and current row; only the selected row *set* is shared. The
	 * first writer is this list: installing an empty model publishes the list's current selection.
	 * A model that already has rows wins, and a null model detaches.
	 */
	void setSelectionModel(std::shared_ptr<SelectionModel> value);
	/** @brief The shared selection model, or null. */
	const std::shared_ptr<SelectionModel>& selectionModel() const noexcept { return sharedSelection; }
	/**
	 * @brief Binds @ref currentIndex to an observable integer, in both directions.
	 *
	 * The widget is the first writer: installing a binding pushes the source's current value into
	 * the list. A null value removes the binding.
	 */
	void bindCurrentIndex(std::shared_ptr<BindingValue<int>> value);
	/** @brief The first fully visible row. */
	int topIndex() const noexcept { return top; }
	/** @brief Scrolls so @p index is the first visible row, clamped. */
	void setTopIndex(int index);
	/** @brief How the list treats content taller than its viewport. */
	ListOverflow overflowPolicy() const noexcept { return overflow; }
	/**
	 * @brief Replaces the overflow policy.
	 *
	 * Switching to @ref ListOverflow::Truncate re-clamps the viewport to its top, because a
	 * truncated list has no scroll position to preserve. The other two modes keep it.
	 */
	void setOverflowPolicy(ListOverflow value);
	/** @brief True when rows flow top-to-bottom and then into the next column. */
	bool multiColumn() const noexcept { return multiColumnMode; }
	/** @brief Enables flowing columns; the viewport keeps its row pitch and uses style.columnWidth. */
	void setMultiColumn(bool enabled);
	/** @brief The first column shown, for horizontal paging. */
	int firstColumn() const noexcept { return firstColumnIndex; }
	/** @brief Scrolls so @p column is the first visible column, clamped. */
	void setFirstColumn(int column);
	/** @brief How many whole rows fit in the current rectangle. */
	int visibleCount() const;
	/** @brief Total height of all rows, in pixels. */
	float contentHeight() const;
	/** @brief The largest legal @ref topIndex(). */
	int maximumTopIndex() const;
	/** @brief The row under @p offset, or `-1` outside the rows. */
	int indexAt(const glm::fvec2& offset) const;
	/**
	 * @brief The border widths the row art occupies at the current size, in pixels.
	 *
	 * A list is drawn inside a themed frame, and the frame is painted *inside* the rectangle - 
	 * so every row, the highlight bar and the scroll indicator live in the area this leaves.
	 * Returning zero when there is no theme keeps an unthemed list using its whole rectangle.
	 */
	glm::fvec4 frameBorders() const noexcept;
	/** @brief The same borders for a destination size the list does not have yet. */
	glm::fvec4 frameBordersAt(const glm::fvec2& destination) const noexcept;
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const ListBoxStyle& listBoxStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look and re-clamps the viewport. */
	void setListBoxStyle(const ListBoxStyle& value);
	/** @brief The attributes rows are drawn with; a theme element style overrides them. */
	const Lotte::Text::TextAttributes& textAttributes() const noexcept { return rowAttributes; }
	/** @brief Replaces the row attributes. */
	void setTextAttributes(const Lotte::Text::TextAttributes& value) noexcept { rowAttributes = value; }
	/** @brief Installs the painter the rows are drawn through. */
	void setTextPainter(TextPainter painter) { textPainter = std::move(painter); }
	/** @brief Draws the frame and the rows through a theme. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	/** @brief The theme the list draws through, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	///@}

	/// @name Accessibility
	///@{
	/** @brief The role one row reports: ListItem, TreeItem in a tree. */
	virtual AccessibleRole accessibleItemRole() const noexcept;
	/** @brief The state mask of one row: Selectable, Selected, Focused. */
	virtual AccessibleStates accessibleItemStates(int index) const;
	/** @brief List role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief List role; MultiSelectable when the mode allows several rows. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief One node per row with its row rectangle and selection state. */
	void appendAccessibleChildren(std::vector<AccessibleNode>& out) const override;
	/** @brief Select makes the row current; Activate also emits @ref activated. */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	///@}

	/// @name Widget
	///@{
	/** @brief Selects the row under the press, and follows the drag. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Tracks the row under the pointer. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Scrolls three rows per notch. */
	bool onWheel(float notches, const glm::fvec2& offset) override;
	/** @brief Arrows, Home/End, PageUp/PageDown and Enter. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws the frame, the rows and the scroll indicator. */
	void render(GuiRenderer& renderer) override;
	/** @brief The list takes the keys for its rows, so it takes focus. */
	bool selectable() const noexcept override { return true; }
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/**
	 * @brief Rectangle of one row, in widget-local pixels.
	 * @param index Row index in the item list (not in the viewport).
	 * @param topLeft Receives the top-left corner.
	 * @param bottomRight Receives the bottom-right corner.
	 *
	 * The rectangle is already inside the frame's band *and* the content padding, which is why the
	 * highlight bar is drawn in it: a row that reached the frame's art would be a row on the border.
	 * A host that owner-draws its rows (a list view with columns, an image list) lays them out here.
	 */
	void rowRect(int index, glm::fvec2& topLeft, glm::fvec2& bottomRight) const;

	/** @brief Emitted with the new row whenever the selection moves. */
	Elv::Util::Signal<int> currentChanged;
	/** @brief Emitted when the user commits a row (Enter, or a press-release on it). */
	Elv::Util::Signal<int> activated;
	/** @brief Emitted whenever the *set* of selected rows changes, however it changed. */
	Elv::Util::Signal<> selectionChanged;

protected:
	/** @brief No animation; a list repaints on input only. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

	/// @name Drawing hooks
	///@{
	/** @brief The painter the rows are drawn through, for a subclass that draws its own content. */
	const TextPainter& rowPainter() const noexcept { return textPainter; }
	/**
	 * @brief Height of a strip above the rows that a subclass draws, in pixels.
	 *
	 * The list geometry - `visibleCount()`, `rowRect()`, `indexAt()` and the scroll indicator - all
	 * start below this strip, so a subclass that adds a header (a list view) gets the arithmetic for
	 * free instead of re-deriving it. The default has no strip.
	 */
	virtual float contentTopInset() const noexcept { return 0.0f; }
	/**
	 * @brief Draws one row's background.
	 * @param renderer Target renderer.
	 * @param index Row index in the item list.
	 * @param topLeft Row's top-left corner, in window pixels.
	 * @param bottomRight Row's bottom-right corner.
	 * @param selected Whether this row is part of the selection.
	 * @param hovered Whether the pointer is over this row.
	 *
	 * The default is the highlight bar: translucent over the selected row and over the hovered one,
	 * inset from the row's edges so it never touches the frame's art.
	 */
	virtual void paintRowBackground(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
									const glm::fvec2& bottomRight, bool selected, bool hovered);
	/**
	 * @brief Draws one row's content.
	 * @param renderer Target renderer.
	 * @param index Row index in the item list.
	 * @param topLeft Row's top-left corner, in window pixels.
	 * @param bottomRight Row's bottom-right corner.
	 * @param selected Whether this row is part of the selection.
	 * @param hovered Whether the pointer is over this row.
	 * @param attributes Text attributes the list resolved for the whole list (theme or fallback).
	 *
	 * The default is the row's single text, drawn with the same padding `rowRect()` leaves. A list
	 * view replaces this with one block per column, which is the whole difference between the two
	 * widgets.
	 */
	virtual void paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
								 const glm::fvec2& bottomRight, bool selected, bool hovered,
								 const Lotte::Text::TextAttributes& attributes);
	/**
	 * @brief Draws the strip above the rows; the default draws nothing.
	 * @param renderer Target renderer.
	 * @param topLeft Strip's top-left corner: the frame's inner corner plus the content padding.
	 * @param bottomRight Strip's bottom-right corner.
	 * @param attributes Text attributes the list resolved, so a header uses the same font and colour
	 *        source the rows do instead of re-deriving them.
	 */
	virtual void paintAboveRows(GuiRenderer& renderer, const glm::fvec2& topLeft,
								const glm::fvec2& bottomRight,
								const Lotte::Text::TextAttributes& attributes);
	///@}

protected:
	/// @name Row source
	///@{
	/**
	 * @brief Number of rows.
	 *
	 * The default is the item vector's size. A *virtual* list overrides this and
	 * @ref rowText(): its rows live wherever the caller keeps them, and the list only ever asks for
	 * the ones it is about to draw. Nothing else in the widget assumes the rows are here.
	 */
	virtual int rowCount() const;
	/** @brief One row's text; valid until the next call on a virtual list. */
	virtual const std::string& rowText(int index) const;
	/** @brief Clamps the selection and the top row into the item list; a virtual list calls it after
	 *         its row count changed. */
	void clampView();
	///@}

private:
	/** @brief Scrolls so @p index is fully visible. */
	void ensureVisible(int index);
	/** @brief True when @p index is inside the viewport. */
	bool rowVisible(int index) const;
	/** @brief The sum of every row's height before @p index, in pixels. */
	float rowOffset(int index) const;
	/** @brief The height the rows may occupy, in pixels. */
	float viewportHeight() const noexcept;
	/** @brief Rows that fit in one MultiColumn column. */
	int multiRowsPerColumn() const;
	/** @brief Total columns in MultiColumn mode. */
	int multiColumnCount() const;
	/** @brief Columns that fit across the viewport. */
	int visibleColumnCount() const;
	/** @brief Clamps @ref firstColumnIndex to the current rows and width. */
	void clampColumn();

	/**
	 * @brief The one place a press or a step becomes a selection change.
	 * @param index Row being picked or stepped to; out of range clears in every mode that can.
	 * @param extend Range from the anchor (Shift), `MultiExtended` only.
	 * @param toggle Flip one row (Control, or a plain press in `MultiSimple`).
	 * @param scrollIntoView True to move the viewport so the row is fully visible.
	 */
	void selectRow(int index, bool extend, bool toggle, bool scrollIntoView);
	/** @brief Copies the shared selection model into @ref selectedRows. */
	void applySharedSelection();
	/** @brief Publishes @ref selectedRows into the shared selection model. */
	void publishSharedSelection();

	/** @brief Row texts, in display order. */
	std::vector<std::string> rowTexts;
	/** @brief Optional shared row source; when set, @ref rowTexts is ignored. */
	std::shared_ptr<AbstractItemModel> itemModel;
	/** @brief Model column used for the row's single text. */
	int textColumn = 0;
	/** @brief Scratch storage for @ref rowText when the model answers by value. */
	mutable std::string modelRowText;
	/** @brief Scratch icon for @ref rowIcon when the model answers by value. */
	mutable ListRowIcon modelRowIcon;
	/** @brief Disconnects the model's reset signal. */
	Elv::Util::ScopedConnection<> modelResetLink;
	/** @brief Disconnects the model's insertion signal. */
	Elv::Util::ScopedConnection<ItemIndex, int, int> modelInsertedLink;
	/** @brief Disconnects the model's removal signal. */
	Elv::Util::ScopedConnection<ItemIndex, int, int> modelRemovedLink;
	/** @brief Disconnects the model's row-move signal. */
	Elv::Util::ScopedConnection<ItemIndex, int, int, ItemIndex, int> modelMovedLink;
	/** @brief Disconnects the model's cell-change signal. */
	Elv::Util::ScopedConnection<ItemIndex, ItemIndex, std::vector<ItemRole>> modelDataLink;
	/** @brief Disconnects the model's layout signal. */
	Elv::Util::ScopedConnection<> modelLayoutLink;
	/** @brief Optional two-way binding of @ref current. */
	std::shared_ptr<TwoWayBinding<int>> currentBinding;
	/** @brief One flag per row: the selection is a set, and the row count is its size. */
	std::vector<bool> selectedRows;
	/** @brief Optional selection set shared with other views. */
	std::shared_ptr<SelectionModel> sharedSelection;
	/** @brief Keeps @ref selectedRows in step with @ref sharedSelection. */
	Elv::Util::ScopedConnection<> sharedSelectionLink;
	/** @brief Publishes local selection changes into @ref sharedSelection. */
	Elv::Util::ScopedConnection<> selectionPushLink;
	/** @brief True while a shared selection is being copied into the list. */
	bool applyingSharedSelection = false;
	/** @brief Optional per-row heights; empty means the style's fixed pitch. */
	RowHeightProvider heightProvider;
	/** @brief Optional per-row images; short or empty means "no icon". */
	std::vector<ListRowIcon> rowIcons;
	/** @brief How many rows may be selected; see @ref selectionMode. */
	SelectionMode mode = SelectionMode::One;
	/** @brief The row a Shift range grows from, or `-1`. */
	int anchor = -1;
	/** @brief The current row, or `-1`. */
	int current = -1;
	/** @brief The first fully visible row. */
	int top = 0;
	/** @brief What happens when the rows are taller than the viewport. */
	ListOverflow overflow = ListOverflow::Scroll;
	/** @brief True when rows flow into columns instead of one vertical strip. */
	bool multiColumnMode = false;
	/** @brief First visible column in MultiColumn mode. */
	int firstColumnIndex = 0;
	/** @brief The row under the pointer, or `-1`. */
	int hover = -1;
	/** @brief The painter the rows are drawn through. */
	TextPainter textPainter;
	/** @brief Theme the list draws through, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief Fallback look. */
	ListBoxStyle style;
	/** @brief Row text attributes when the theme has none for the element. */
	Lotte::Text::TextAttributes rowAttributes;
};

} // namespace Gui
} // namespace Lotte

#endif // LTELISTBOX_HPP
