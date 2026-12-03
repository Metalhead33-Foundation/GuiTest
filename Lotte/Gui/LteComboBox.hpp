#ifndef LTECOMBOBOX_HPP
#define LTECOMBOBOX_HPP
/**
 * @file LteComboBox.hpp
 * @brief A header button that drops a scrollable list of choices.
 *
 * The combo is three existing things stacked: a `Button` showing the current text, a `ScrollArea`
 * holding one `Button` per item, and a caption painter shared between them. There is no list
 * widget and no row drawing code - a row is a button whose `clicked` slot knows its index, the
 * same trick `Dialog` uses for its result row.
 *
 * @section lte_combobox_geometry Geometry
 *
 * The header occupies the top `headerHeight` pixels of the combo's rectangle and the popup fills
 * the rest. Nothing is drawn while the popup is closed, so the reserved rows are transparent - but
 * they *are* reserved: a popup that escaped the parent's rectangle would need the scene's hit test
 * to consider child rectangles, and it only considers root widgets. Reserving the space keeps the
 * list inside the area the scene routes to the combo.
 *
 * @section lte_combobox_zindex Drawing order
 *
 * `open()` adds `ComboBoxStyle::openZIndexBoost` to the combo's z-index, so the list draws over
 * its siblings; `close()` removes it. Raising the combo raises its children, which
 * `Renderable::updateRenderList` accumulates.
 *
 * @section lte_combobox_todos Deferred
 *
 * Keyboard selection (it needs the focus router), a type-ahead filter, and an "editable" header
 * with a `TextInput`. The first is the same TODO `Dialog` carries.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/LteButton.hpp>
#include <Lotte/Gui/LteGuiRenderer.hpp>
#include <Lotte/Gui/LteScrollArea.hpp>
#include <Lotte/Gui/LteWidget.hpp>
#include <Elvavena/Util/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The look a combo box falls back to. */
struct ComboBoxStyle {
	/** @brief Height of the header band, in pixels. */
	float headerHeight = 30.0f;
	/** @brief Height of one row, in pixels. */
	float rowHeight = 26.0f;
	/**
	 * @brief Space between a caption and its frame, in pixels.
	 *
	 * The theme paints its frame *inside* the widget rectangle, so a caption that starts at the
	 * rectangle's edge starts under the frame. These numbers are the widget's own answer to that:
	 * querying the skin from the caption's layout is what used to drop every themed skin in the
	 * application to its flat fallback, so the inset has to be data rather than a lookup.
	 */
	glm::fvec2 textPadding { 10.0f, 3.0f };
	/** @brief Z-index added while the list is open. */
	std::int32_t openZIndexBoost = 100;
};

/** @brief A header button with a drop-down list of choices. */
class MH_LOTTE_API ComboBox : public Widget {
public:
	/**
	 * @brief Creates a combo box.
	 * @param items Initial item texts, in list order.
	 * @param initialIndex Initially selected item, or `-1` for none.
	 */
	explicit ComboBox(std::vector<std::string> items = {}, int initialIndex = -1);

	/// @name Items
	///@{
	/**
	 * @brief Replaces the whole item list.
	 * @param items New item texts, in list order.
	 *
	 * The selection is clamped to the new list; it is not kept by text, because two items may share
	 * a caption. A selected index that still exists stays selected.
	 */
	void setItems(std::vector<std::string> items);
	/** @brief The item texts. */
	const std::vector<std::string>& items() const noexcept { return itemTexts; }
	/** @brief Number of items. */
	std::size_t itemCount() const noexcept { return itemTexts.size(); }
	/** @brief One item's text, or an empty string. */
	const std::string& itemText(int index) const noexcept;
	///@}

	/// @name Selection
	///@{
	/** @brief Index of the selected item, or `-1`. */
	int currentIndex() const noexcept { return current; }
	/** @brief Selects @p index; out-of-range clears the selection. */
	void setCurrentIndex(int index);
	/** @brief The selected item's text, or an empty string. */
	const std::string& currentText() const noexcept { return itemText(current); }
	///@}

	/// @name The popup
	///@{
	/** @brief Shows the list, raises the z-index and scrolls to the selection. */
	void open();
	/** @brief Hides the list and restores the z-index. */
	void close();
	/** @brief True while the list is shown. */
	bool isOpen() const noexcept { return opened; }
	/** @brief The list viewport, for its offset and its bars. */
	ScrollArea& popup() noexcept { return popupWidget; }
	/** @brief One row button, or null. */
	Button* row(int index) noexcept;
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const ComboBoxStyle& comboBoxStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look and relayouts. */
	void setComboBoxStyle(const ComboBoxStyle& value);
	/** @brief Installs the painter the header and the rows use. */
	void setTextPainter(TextPainter painter);
	/** @brief Draws the header and the rows through a theme. */
	void setTheme(const Theme* theme);
	/** @brief The header button. */
	Button& header() noexcept { return headerWidget; }
	///@}

	/// @name Widget
	///@{
	/** @brief Routes a click to the header or to the open list. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Forwards motion to the header or the open list. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Scrolls the open list; a closed combo leaves the wheel alone. */
	bool onWheel(float notches, const glm::fvec2& offset) override;
	/** @brief Lays the header and the list out; the children draw themselves. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields the header and the list. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the header and the list. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the new index whenever the selection changes. */
	Elv::Util::Signal<ComboBox*, int> currentChanged;

protected:
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Positions the header and the list from the combo's own rectangle. */
	void layout();
	/** @brief Rebuilds the row buttons from @ref itemTexts. */
	void rebuildRows();
	/** @brief Updates the header caption and emits when @p index differs from the current one. */
	void applyCurrent(int index);
	/** @brief Gives @p button the caption inset the combo style asks for. */
	void applyCaptionPadding(Button& button) const;

	/** @brief Item texts, index-aligned with @ref rows. */
	std::vector<std::string> itemTexts;
	/** @brief Row buttons, one per item. */
	std::vector<std::shared_ptr<Button>> rows;
	/** @brief The header button. */
	Button headerWidget;
	/** @brief The list viewport. */
	ScrollArea popupWidget;
	/** @brief Selected index, or `-1`. */
	int current = -1;
	/** @brief Whether the list is shown. */
	bool opened = false;
	/** @brief Z-index while closed, so `close()` can restore it. */
	std::int32_t closedZIndex = 0;
	/** @brief Fallback look. */
	ComboBoxStyle style;
	/** @brief The caption painter, applied to the header and every row. */
	TextPainter textPainter;
	/** @brief Theme applied to the header and the rows, or null. */
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTECOMBOBOX_HPP
