#ifndef LTECOMBOBOX_HPP
#define LTECOMBOBOX_HPP
/**
 * @file LteComboBox.hpp
 * @brief A header button with a list that drops *over* the page instead of inside the rectangle.
 *
 * @section lte_combo_why Why the list is not a child that draws in place
 *
 * The first version of this control reserved its list inside its own rectangle: the popup filled
 * the space below the header, so the list could never be longer than the control and every screen
 * using it had to leave a hole where the list would eventually appear. That is not what a drop-down
 * is. A drop-down is a *second surface*: it hangs below (or above) the header, it is as long as its
 * items need, it paints over whatever it covers and it takes the input that lands on it.
 *
 * So the control is two widgets: a @ref Lotte::Gui::Button header, which is a child, and a
 * @ref Lotte::Gui::ListBox that is handed to a @ref Lotte::Gui::PopupHost while the list is open.
 * The header is the only child the combo owns; the list belongs to the host, which is what lets it
 * escape the rectangle without any of the *layout* rules changing. A combo without a host still
 * computes @ref Lotte::Gui::ComboBox::popupRect "popupRect()" and still tracks its selection, so a unit
 * test can drive it headless.
 *
 * @section lte_combo_placement Placement
 *
 * The list is `min(itemCount, maxVisibleItems)` rows tall, which is the "as long as it needs, but
 * not longer than N" rule every desktop drop-down uses. It opens downwards when it fits inside the
 * host's bounds, upwards when only the space above is large enough, and stays put (clamped) when
 * neither is. Its width is the header's, unless
 * @ref Lotte::Gui::ComboBoxStyle::dropDownWidth asks for a wider list - a column of file names is
 * routinely wider than the field that selects it.
 *
 * @section lte_combo_input Input
 *
 * A press on the header toggles the list; a press inside the list selects and commits; a press
 * anywhere else dismisses it without activating what it landed on (the host guarantees that). The
 * wheel scrolls the open list. The keys are split by state: while open the list has them (arrows
 * move the selection, Enter commits, Escape closes), and while closed Up/Down change the selection
 * in place and Enter opens the list, which is what a keyboard user expects from a combo.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LtePopupHost.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Completion mode vocabulary, shared with @ref AutoComplete (defined in `LteAutoComplete.hpp`). */
enum class AutoCompleteMode : std::uint8_t;

/** @brief How the combo presents its list. */
enum class ComboBoxMode : std::uint8_t {
	DropDown,     /**< Editable-looking header with a pop-up list. */
	DropDownList, /**< Header is a selector; the list still pops up. */
	Simple        /**< The list is inline below the header and always visible. */
};

/** @brief The look a combo box falls back to. */
struct ComboBoxStyle {
	/** @brief Presentation mode. */
	ComboBoxMode mode = ComboBoxMode::DropDownList;
	/**
	 * @brief Height of the header band, in pixels.
	 *
	 * The header *is* the widget's rectangle - the drop-down lives on a popup surface, so a control
	 * has nothing else to be - and this is chiefly the height a wrapper asks for when it creates
	 * one. It is tall enough for a themed frame to nine-slice around a caption: a field shorter than
	 * its own border plus a line of text cannot show the border at all, because the bands yield to
	 * the text.
	 */
	float headerHeight = 40.0f;
	/** @brief Height of one list row, in pixels. */
	float itemHeight = 26.0f;
	/** @brief Rows the open list shows before it starts scrolling. */
	int maxVisibleItems = 8;
	/** @brief List width in pixels; zero means "as wide as the header". */
	float dropDownWidth = 0.0f;
	/**
	 * @brief Inset of a row's text from its frame, and the header's vertical padding, in pixels.
	 *
	 * The list inherits the horizontal number as its row text inset. The vertical one is the air
	 * above and below the caption, which the marker shares: a header whose text touches the band is
	 * the same bug as a row whose text does.
	 */
	glm::fvec2 textPadding { 18.0f, 3.0f };
	/**
	 * @brief Air between the header's inner edge and the caption or the drop-down marker, in pixels.
	 *
	 * A frame's inner corners are rounded, so a marker drawn flush into them shows the corner's
	 * curve cutting through it. This is the margin that keeps both the text and the button clear of
	 * the art without pushing either of them into the middle of the field.
	 */
	float captionPadding = 6.0f;
	/** @brief Field fill when the theme has no combo frame. */
	glm::fvec4 background { 0.10f, 0.11f, 0.14f, 1.0f };
	/** @brief The drop-down triangle when the theme has no arrow skin. */
	glm::fvec4 arrow { 0.86f, 0.88f, 0.94f, 1.0f };
	/** @brief Caption colour, and the row colour the list inherits. */
	glm::fvec4 itemText { 0.88f, 0.90f, 0.96f, 1.0f };

	/** @brief Returns a copy with pixel dimensions scaled by @p factor (and row/header height by @p rowFactor). */
	[[nodiscard]] ComboBoxStyle scaled(float factor, float rowFactor = 0.0f) const noexcept
	{
		const float k = factor > 0.0f ? factor : 1.0f;
		const float rk = rowFactor > 0.0f ? rowFactor : k;
		ComboBoxStyle out = *this;
		out.headerHeight *= rk;
		out.itemHeight *= rk;
		if (out.dropDownWidth > 0.0f) {
			out.dropDownWidth *= k;
		}
		out.textPadding *= k;
		out.captionPadding *= k;
		return out;
	}
};
/** @brief A header button with a drop-down list of choices. */
class MH_LOTTE_API ComboBox : public Widget
{
public:
	/**
	 * @brief Creates a combo box.
	 * @param items Initial item texts, in list order.
	 * @param initialIndex Initially selected item, or `-1` for none.
	 */
	explicit ComboBox(std::vector<std::string> items = {}, int initialIndex = -1);
	/** @brief Closes the list if this combo still owns the popup. */
	~ComboBox() override;

	/// @name Items
	///@{
	/** @brief Replaces the whole item list and leaves any model source. */
	void setItems(std::vector<std::string> items);
	/**
	 * @brief Uses a model column as the combo's rows and committed value.
	 *
	 * The list is the same `ListBox`; this only selects the model and the display column. A null
	 * model returns to the string path. `setItems()` also returns to it.
	 */
	void setModel(std::shared_ptr<AbstractItemModel> value, int column = 0);
	/** @brief The installed model, or null when the combo owns strings. */
	const std::shared_ptr<AbstractItemModel>& model() const noexcept { return comboModel; }
	/** @brief Selects the model column the caption and rows read. */
	void setModelColumn(int column);
	/** @brief The display column used by @ref model(). */
	int modelColumn() const noexcept { return comboModelColumn; }
	/** @brief The item texts. */
	const std::vector<std::string>& items() const noexcept { return listWidget->items(); }
	/** @brief Number of items. */
	std::size_t itemCount() const noexcept { return listWidget->itemCount(); }
	/** @brief One item's text, or an empty string. */
	const std::string& itemText(int index) const noexcept { return listWidget->itemText(index); }
	///@}

	/// @name Selection
	///@{
	/** @brief Index of the selected item, or `-1`. */
	int currentIndex() const noexcept { return current; }
	/** @brief Selects @p index; out-of-range clears the selection. */
	void setCurrentIndex(int index);
	/** @brief The selected item's text, or an empty string. */
	const std::string& currentText() const noexcept;
	/** @brief The displayed value (free text when active, else the selected item). */
	const std::string& text() const noexcept { return currentText(); }
	/** @brief Enables free text in `DropDown` mode; disabling drops free text. */
	void setEditable(bool value) noexcept;
	/** @brief True when free text is accepted in `DropDown` mode. */
	bool isEditable() const noexcept { return editableField; }
	/** @brief Sets free text (editable `DropDown` mode only). */
	void setText(std::string value);
	/**
	 * @brief Binds @ref currentIndex to an observable integer, in both directions.
	 *
	 * The combo is the first writer when the binding is installed. This is the same object the
	 * drop-down list uses; a model change still clamps the index through @ref setModel().
	 */
	void bindCurrentIndex(std::shared_ptr<BindingValue<int>> value);
	///@}

	/// @name The drop-down
	///@{
	/**
	 * @brief Installs the surface the list is shown on.
	 * @param host Host to open onto; null keeps the list closed (headless use).
	 *
	 * The scene owns one host and hands it to every control that needs a popup, which is why this
	 * is a setter rather than a constructor argument: a widget tree can be built before the scene
	 * exists.
	 */
	void setPopupHost(PopupHost* host);
	/** @brief Shows the list, sized and placed from @ref popupRect(). */
	void open();
	/** @brief Hides the list and restores the header. */
	void close();
	/**
	 * @brief True while the list is on screen.
	 *
	 * Not "while this control believes it is open": the host is the thing that actually shows the
	 * list, and a scene may take it away for its own reasons (a screen switch, a window teardown).
	 * Asking the host keeps the header's marker honest instead of pointing up at nothing.
	 */
	bool isOpen() const noexcept;
	/**
	 * @brief The rectangle the open list occupies, in window pixels.
	 *
	 * Computed from the header, the item count, the style and the host's bounds - so it is also the
	 * answer for "does this fit below the header", which is the question placement is built on.
	 */
	Gfx::PixelRect popupRect() const;
	/** @brief The list the popup shows. */
	ListBox& list() noexcept { return *listWidget; }
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const ComboBoxStyle& comboBoxStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look and relayouts. */
	void setComboBoxStyle(const ComboBoxStyle& value);
	/** @brief How the list is presented. */
	ComboBoxMode mode() const noexcept { return style.mode; }
	/** @brief Switches modes; leaving Simple closes any pop-up. */
	void setMode(ComboBoxMode value);
	/** @brief Installs the painter the header and the rows use. */
	void setTextPainter(TextPainter painter);
	/** @brief Draws the header and the list through a theme. */
	void setTheme(const Theme* theme);
	/** @brief The caption the header shows: the selected item's text, or empty. */
	const std::string& captionText() const noexcept { return currentText(); }
	///@}

	///@name Type-ahead
	///@{
	/**
	 * @brief Enables type-ahead over the combo's own items (`AutoCompleteSource::ListItems`).
	 *
	 * A combo header is a button, not an editable field, so there is nothing to append or to
	 * suggest with a caret: the mode's role here is the `ListItems` completion source - printable
	 * keys accumulate a prefix and the first item that starts with it becomes current, and a
	 * repeated single character cycles through the items that start with it. The mode names are
	 * shared with @ref AutoComplete so a form can configure both with the same value; `None`
	 * turns type-ahead off. Matching is ASCII case-insensitive.
	 */
	void setAutoCompleteMode(AutoCompleteMode value);
	/** @brief The installed type-ahead mode. */
	AutoCompleteMode autoCompleteMode() const noexcept;
	/** @brief Clears the accumulated type-ahead prefix. */
	void clearTypeAhead() noexcept;
	///@}

	/// @name Accessibility
	///@{
	/** @brief ComboBox role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Current text as value, Expanded/Collapsed, Expand or Collapse. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief Expand opens, Collapse closes; other actions fall through to Widget. */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	///@}

	/// @name Widget
	///@{
	/** @brief A press on the header toggles the list. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Keeps the header's hover state honest. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief A drop-down is a Tab stop; its list is the pop-up's business. */
	bool selectable() const noexcept override { return true; }
	/** @brief Enter opens the list, like a click on the header. */
	bool activate() override;
	/** @brief The marker is the visible sign of focus, so the header needs no ring. */
	bool wantsFocusRing() const noexcept override { return true; }
	/** @brief Up/Down change the selection while closed; Enter opens; printable keys type ahead. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Clears the type-ahead prefix when the combo loses focus. */
	void onFocusChanged(bool value) override;
	/** @brief Lays the header out; the list is drawn by the popup host. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields the header. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the header. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the new index whenever the selection changes. */
	Elv::Util::Signal<ComboBox*, int> currentChanged;
	/** @brief Emitted when Enter commits free text in an editable combo. */
	Elv::Util::Signal<ComboBox*, const std::string&> textCommitted;

protected:
	/** @brief No animation; the header and the list repaint on input only. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief The header band in window pixels. */
	Gfx::PixelRect headerRect() const;
	/** @brief The inline list rectangle in Simple mode. */
	Gfx::PixelRect simpleListRect() const;
	/** @brief Places the inline list from the current rectangle. */
	void layoutSimpleList();
	/** @brief Updates the header caption and emits when @p index differs from the current one. */
	void applyCurrent(int index);
	/** @brief Handles one printable key for type-ahead; true when the key belongs to the search. */
	bool typeAheadKey(const KeyEvent& event);

	/** @brief True while the pointer is over the header. */
	bool headerHover = false;
	/** @brief True while a press that started on the header is still down. */
	bool headerPressed = false;
	/** @brief The drop-down list; owned here, shown by the host. */
	std::shared_ptr<ListBox> listWidget;
	/** @brief Model source when the combo reads one, or null. */
	std::shared_ptr<AbstractItemModel> comboModel;
	/** @brief Model column the list displays. */
	int comboModelColumn = 0;
	/** @brief The host the list is shown on, or null. */
	PopupHost* popupHost = nullptr;
	/** @brief Whether the list is shown. */
	bool opened = false;
	/** @brief Selected index, or `-1`. */
	int current = -1;
	/** @brief Whether free text editing is enabled in DropDown mode. */
	bool editableField = false;
	/** @brief True while @ref freeText overrides the selected item. */
	bool freeTextActive = false;
	/** @brief Free text typed into an editable combo. */
	std::string freeText;
	/** @brief Type-ahead mode as its underlying value; zero is `None`. */
	std::uint8_t typeAheadMode = 0;
	/** @brief Printable characters typed since the last selection or focus loss. */
	std::string typeAheadPrefix;
	/** @brief Fallback look. */
	ComboBoxStyle style;
	/** @brief The caption painter, applied to the header and the rows. */
	TextPainter textPainter;
	/** @brief Theme applied to the header and the rows, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief Disconnects the host's dismissal from this combo. */
	Elv::Util::ScopedConnection<> dismissalLink;
	/** @brief Disconnects the host's per-level close notification from this combo. */
	Elv::Util::ScopedConnection<Widget*> levelLink;
	/** @brief Optional two-way binding of @ref current. */
	std::shared_ptr<TwoWayBinding<int>> currentBinding;
	/** @brief Forwards @ref currentChanged into the binding. */
	Elv::Util::ScopedConnection<ComboBox*, int> currentBindingLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTECOMBOBOX_HPP
