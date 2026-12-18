#ifndef LTECHECKBOX_HPP
#define LTECHECKBOX_HPP
/**
 * @file LteCheckBox.hpp
 * @brief `CheckBox`, `RadioButton` and `RadioGroup`: a glyph, a caption and a check state.
 *
 * This is the first control built entirely out of the primitives, and it is worth reading as the
 * pattern for the rest: **it is a button plus a glyph plus a label**, and nothing else. The
 * press/release/click machine, the hover and disabled bits and the check state all come from
 * @ref Lotte::Gui::AbstractButton; the text is the composed @ref Lotte::Gui::Label of the button's caption; the only new
 * code is "draw a box on the left and move the caption past it".
 *
 * @section lte_checkbox_radio What a radio button adds
 *
 * Exactly one thing: the *group*. A radio button is a check box whose glyph is a dot instead of
 * a tick, plus @ref Lotte::Gui::RadioGroup, which listens to each member's @ref Lotte::Gui::AbstractButton::toggled
 * signal and unchecks the others. That is why exclusivity is not a sibling list inside the
 * widget: a group can span a dialog's two panels, a signal connection cannot be expressed as
 * "the next widget in the parent's array", and the members do not have to share a parent at all.
 *
 * A group is also where "one of these stays on" is enforced: clicking the checked radio button
 * again leaves it checked, which is what every desktop toolkit does for an exclusive set.
 *
 * @section lte_checkbox_tristate Partial state
 *
 * `AbstractButton::setTristate(true)` adds `PartiallyChecked` to the cycle, drawn as a dash in
 * the box. It is a check *box* feature only: a radio button is On or Off by definition, and its
 * @ref Lotte::Gui::RadioButton constructor leaves tri-state off.
 *
 * @section lte_checkbox_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the click state machine | `AbstractButton` | a second press/release implementation |
 * | the caption | `AbstractButton::caption()` (a `Label`) | a check-box caption field |
 * | the glyph quads | `GuiRenderer::render(const ColouredQuad&)` and `Theme::skin` | a glyph rasteriser |
 * | the group membership | `Elv::Util::Signal` / `ScopedConnection` | a private observer list with its own lifetime rules |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief The glyph a check box draws when no theme skin covers it.
 *
 * `glyphSize` of zero derives the box from the control's height (a square, at most the inner
 * height), which keeps one check box looking right in a 20 px row and in a 48 px one.
 */
struct CheckBoxStyle {
	/// @brief Box fill when unchecked.
	glm::fvec4 box { 0.14f, 0.16f, 0.20f, 1.0f };
	/// @brief Box fill when checked.
	glm::fvec4 boxChecked { 0.30f, 0.34f, 0.44f, 1.0f };
	/// @brief Box fill when disabled.
	glm::fvec4 boxDisabled { 0.16f, 0.16f, 0.18f, 0.60f };
	/// @brief Colour of the tick/dot inside a checked box.
	glm::fvec4 mark { 0.90f, 0.93f, 1.0f, 1.0f };
	/// @brief Box edge length in pixels; zero derives it from the control's height.
	float glyphSize = 0.0f;
	/// @brief Gap between the glyph and the caption, in pixels.
	float glyphGap = 6.0f;
	/// @brief Mark size as a fraction of the box, `(0, 1)`.
	float markInset = 0.55f;
};

/** @brief A boolean control: a box with a mark, plus a caption. */
class MH_LOTTE_API CheckBox : public AbstractButton {
public:
	/** @brief Creates an unchecked check box. */
	explicit CheckBox(ButtonStyle style = {}, CheckBoxStyle glyphStyle = {});

	/// @name Appearance
	///@{
	/** @brief The glyph's fallback look. */
	const CheckBoxStyle& checkBoxStyle() const noexcept { return glyph; }
	/** @brief Replaces the glyph's look. */
	void setCheckBoxStyle(const CheckBoxStyle& value) noexcept { glyph = value; }
	/** @brief Box size in pixels for the current geometry. */
	glm::fvec2 glyphSize() const noexcept;
	/**
	 * @brief The box's rectangle in window pixels.
	 * @param topLeft Receives the top-left corner.
	 * @param bottomRight Receives the bottom-right corner.
	 */
	void glyphRect(glm::fvec2& topLeft, glm::fvec2& bottomRight) const noexcept;
	///@}

	/** @brief Draws the glyph and then the caption. */
	void paintContent(GuiRenderer& renderer) override;

protected:
	/** @brief The caption starts after the glyph and its gap. */
	/**
	 * @brief The caption starts past the glyph, so the glyph is part of the inset.
	 *
	 * Expressing it here rather than shifting the rectangle afterwards is what lets a self-sizing box
	 * account for its own glyph: one number, asked by both the layout and the size.
	 */
	glm::fvec2 captionInset() const noexcept override;
	/** @brief Draws the box and its mark; a subclass changes the mark, not the layout. */
	virtual void paintGlyph(GuiRenderer& renderer);

private:
	/** @brief Glyph appearance. */
	CheckBoxStyle glyph;
};

/**
 * @brief A check box whose mark is a dot and whose members are mutually exclusive.
 *
 * The glyph is the only visual difference; the exclusivity comes from @ref Lotte::Gui::RadioGroup. A radio
 * button on its own behaves like a check box that cannot be switched off by clicking it again,
 * which is the single-button degenerate case of the same rule.
 */
class MH_LOTTE_API RadioButton : public CheckBox {
public:
	/** @brief Creates an unchecked radio button. */
	explicit RadioButton(ButtonStyle style = {}, CheckBoxStyle glyphStyle = {});

	/** @brief RadioButton role; the check state and Activate/Toggle come from AbstractButton. */
	AccessibleRole accessibleRole() const noexcept override;

protected:
	/** @brief The click logic: a checked radio button stays checked. */
	void onClicked() override;
	/** @brief Draws a box with a dot. */
	void paintGlyph(GuiRenderer& renderer) override;
};

/**
 * @brief Keeps one of a set of @ref Lotte::Gui::AbstractButton members checked.
 *
 * Not a widget: a group has no geometry and is not in the render tree. It owns one signal
 * connection per member (@ref Elv::Util::ScopedConnection, so a destroyed button cannot be
 * delivered to) and nothing else.
 */
class RadioGroup {
public:
	/** @brief Creates an empty group. */
	RadioGroup();
	/** @brief Disconnects from every member. */
	~RadioGroup();

	RadioGroup(const RadioGroup&) = delete;
	RadioGroup& operator=(const RadioGroup&) = delete;

	/**
	 * @brief Adds a button to the group.
	 * @param button Member to add; must outlive the group or be removed first.
	 *
	 * The button is made checkable and exclusive. Adding a checked button to a group that already
	 * has a checked member unchecks the newcomer, so the group's invariant holds from the first
	 * frame.
	 */
	void add(AbstractButton& button);
	/**
	 * @brief Removes a member.
	 * @param button Member to remove.
	 * @return True when it was a member.
	 */
	bool remove(AbstractButton& button);
	/** @brief Removes every member. */
	void clear();

	/** @brief Number of members. */
	std::size_t count() const noexcept { return members.size(); }
	/** @brief The member at @p index, or null. */
	AbstractButton* at(std::size_t index) const noexcept;
	/** @brief The checked member, or null when the group is empty. */
	AbstractButton* checkedButton() const noexcept;
	/** @brief Index of the checked member, or `-1`. */
	int checkedIndex() const noexcept;
	/**
	 * @brief Checks the member at @p index and unchecks the rest.
	 * @param index Member to check; out-of-range clears the whole group.
	 */
	void setCheckedIndex(int index);

	/** @brief Emitted with the newly checked member; null when the group was cleared. */
	Elv::Util::Signal<RadioGroup*, AbstractButton*> selectionChanged;

private:
	/** @brief One member and its connection. */
	struct Member {
		AbstractButton* button = nullptr; /**< The member. */
		/** @brief Its `toggled` slot; disconnects with the group. */
		Elv::Util::ScopedConnection<AbstractButton*, bool> connection;
	};
	/** @brief Called for every member's `toggled` signal. */
	void memberToggled(AbstractButton* button, bool isChecked);
	/** @brief Unchecks every member except @p keep. */
	void uncheckOthers(AbstractButton* keep);

	/** @brief Members in registration order. */
	std::vector<Member> members;
	/** @brief Set while the group is unchecking members, so a slot cannot re-enter. */
	bool updating = false;
};

} // namespace Gui
} // namespace Lotte

#endif // LTECHECKBOX_HPP
