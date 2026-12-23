#ifndef LTECHECKEDLISTBOX_HPP
#define LTECHECKEDLISTBOX_HPP
/**
 * @file LteCheckedListBox.hpp
 * @brief A `ListBox` whose rows carry a three-state check mark.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteCheckState.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The check column's size and colours. */
struct CheckedListBoxStyle {
	/** @brief Box side in pixels. */
	float checkSize = 14.0f;
	/** @brief Air between the box and the row's text. */
	float checkGap = 6.0f;
	/** @brief Box fill. */
	glm::fvec4 box { 0.10f, 0.12f, 0.16f, 1.0f };
	/** @brief Box border. */
	glm::fvec4 border { 0.72f, 0.68f, 0.50f, 1.0f };
	/** @brief Check/dash colour. */
	glm::fvec4 mark { 0.92f, 0.90f, 0.72f, 1.0f };
};

/** @brief A list row with a check mark; selection and scrolling are the base list's. */
class MH_LOTTE_API CheckedListBox : public ListBox
{
public:
	/** @brief Creates an empty checked list. */
	CheckedListBox();

	/// @name Checks
	///@{
	/** @brief The state of a row; an out-of-range row is unchecked. */
	CheckState checkState(int row) const noexcept;
	/** @brief Sets one row's state and emits @ref itemCheckStateChanged when it changes. */
	void setCheckState(int row, CheckState state);
	/** @brief Toggles one row between checked and unchecked. */
	void toggleCheck(int row);
	/** @brief Every row's state, re-sized to the current row count. */
	std::vector<CheckState> checkStates() const;
	/** @brief Number of rows in the checked state. */
	int checkedCount() const;
	/** @brief Item states: ListBox states plus Checkable and Checked when set. */
	AccessibleStates accessibleItemStates(int index) const override;
	/** @brief Toggle flips one row's check state; Select/Activate stay the list's. */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	/** @brief The check box rectangle of a row, in widget-local pixels. */
	Gfx::PixelRect checkRect(int row) const;
	///@}

	/// @name Appearance
	///@{
	/** @brief The check column's look. */
	const CheckedListBoxStyle& checkedStyle() const noexcept { return checkStyle; }
	/** @brief Replaces the check column's look. */
	void setCheckedStyle(const CheckedListBoxStyle& value) noexcept { checkStyle = value; }
	///@}

	/// @name Widget
	///@{
	/** @brief A press on the box toggles; every other press is the list's. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Draws the box, the optional row icon and the caption. */
	void paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
						 const glm::fvec2& bottomRight, bool selected, bool hovered,
						 const Lotte::Text::TextAttributes& attributes) override;
	///@}

	/** @brief Emitted with the row and its new state. */
	Elv::Util::Signal<CheckedListBox*, int, CheckState> itemCheckStateChanged;

private:
	/** @brief Ensures the state vector has one entry per row. */
	void resizeChecks();

	/** @brief One state per row; missing entries are unchecked. */
	std::vector<CheckState> checks;
	/** @brief Check column look. */
	CheckedListBoxStyle checkStyle;
	/** @brief True after a press toggled a row, so its release is swallowed. */
	bool suppressRelease = false;
};

} // namespace Gui
} // namespace Lotte

#endif // LTECHECKEDLISTBOX_HPP
