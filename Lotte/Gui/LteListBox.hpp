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
 * @section lte_listbox_theme Theme
 *
 * The frame and the rows are drawn from `ThemeElement::TableView`, asked for in three states: idle
 * for the body, `InMouseFocus` for a hovered row and `Clicked` for the selected one. A theme can
 * therefore style a list without a new element existing for it, and the fallback in
 * @ref Lotte::Gui::ListBoxStyle keeps an unthemed list readable.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/LteGuiRenderer.hpp>
#include <Lotte/Gui/LteLabel.hpp>
#include <Lotte/Gui/LteKeyEvent.hpp>
#include <Lotte/Gui/LteTheme.hpp>
#include <Lotte/Gui/LteWidget.hpp>
#include <Elvavena/Util/ElvSignal.hpp>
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
};

/**
 * @brief One row's optional image: an atlas region drawn at the row's left.
 *
 * The list does not own textures - the host binds one per quad - so an icon is the same pair of
 * values a label's atlas content already uses: a binding plus a UV rectangle. A zero binding or a
 * zero-size rectangle means "no icon", which is why a list that never sets one costs a struct that
 * is all zeros.
 */
struct ListRowIcon {
	/** @brief Texture and sampler to draw through. */
	GuiTextureBinding binding;
	/** @brief Atlas region, in normalized UVs. */
	TextureCoordDuo coordinates;
	/** @brief Drawn size in pixels; the UV rectangle's aspect is not forced. */
	glm::fvec2 size { 0.0f };

	/** @brief True when the icon has a texture, a non-empty UV rectangle and a visible size. */
	bool visible() const noexcept
	{
		return binding.texture != 0u && coordinates.second.x > coordinates.first.x
			&& coordinates.second.y > coordinates.first.y && size.x > 0.0f && size.y > 0.0f;
	}
};

/**
 * @brief Read-only row source a list-like control can display without owning the strings.
 *
 * The default list still stores its own `std::vector<std::string>`; this interface is for a host
 * that already has a model (a document, a database page, a script object). The list asks only for
 * the rows it is about to draw, exactly like the virtual-row provider, but the model also answers
 * icons, per-row heights and the cells a `ListView` shows.
 *
 * A model is shared and const. Mutating the backing store is the host's business; after such a
 * change it calls @ref ListBox::refreshModel() so the selection and the viewport re-clamp.
 */
class MH_LOTTE_API ItemModel
{
public:
	virtual ~ItemModel() = default;

	/** @brief Number of rows. */
	virtual int count() const = 0;
	/** @brief One row's text. */
	virtual std::string text(int index) const = 0;
	/** @brief One row's icon; the default is no icon. */
	virtual ListRowIcon icon(int index) const
	{
		(void)index;
		return {};
	}
	/** @brief A row height in pixels; zero or less means the list's fixed pitch. */
	virtual float height(int index) const
	{
		(void)index;
		return 0.0f;
	}
	/** @brief One row's cells for a list view; the default is the row's text as one cell. */
	virtual std::vector<std::string> cells(int index) const { return { text(index) }; }
};

/** @brief The default `ItemModel`: a vector of strings owned by the model. */
class MH_LOTTE_API StringItemModel : public ItemModel
{
public:
	/** @brief Creates an empty model. */
	StringItemModel() = default;
	/** @brief Creates a model from explicit rows. */
	explicit StringItemModel(std::vector<std::string> rows) : rowTexts(std::move(rows)) {}

	/** @brief Replaces the rows. */
	void setItems(std::vector<std::string> rows) { rowTexts = std::move(rows); }
	/** @brief The stored rows. */
	const std::vector<std::string>& items() const noexcept { return rowTexts; }

	int count() const override { return int(rowTexts.size()); }
	std::string text(int index) const override
	{
		return index >= 0 && index < int(rowTexts.size()) ? rowTexts[std::size_t(index)]
														 : std::string();
	}

private:
	std::vector<std::string> rowTexts;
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
	 * A model is not copied. Its `count()`, `text()`, `icon()` and `height()` answers are asked
	 * lazily, and `setItems()` clears it, because a list has one row source at a time.
	 */
	virtual void setModel(std::shared_ptr<const ItemModel> value);
	/** @brief The installed model, or null when the list owns its strings. */
	const std::shared_ptr<const ItemModel>& model() const noexcept { return itemModel; }
	/** @brief Re-clamps the selection and viewport after a model changed its contents. */
	void refreshModel();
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
	/** @brief The first fully visible row. */
	int topIndex() const noexcept { return top; }
	/** @brief Scrolls so @p index is the first visible row, clamped. */
	void setTopIndex(int index);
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

	/** @brief Row texts, in display order. */
	std::vector<std::string> rowTexts;
	/** @brief Optional shared row source; when set, @ref rowTexts is ignored. */
	std::shared_ptr<const ItemModel> itemModel;
	/** @brief Scratch storage for @ref rowText when the model answers by value. */
	mutable std::string modelRowText;
	/** @brief Scratch icon for @ref rowIcon when the model answers by value. */
	mutable ListRowIcon modelRowIcon;
	/** @brief One flag per row: the selection is a set, and the row count is its size. */
	std::vector<bool> selectedRows;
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
