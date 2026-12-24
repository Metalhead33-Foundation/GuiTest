#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

CheckBox::CheckBox(ButtonStyle style, CheckBoxStyle glyphStyle)
	: AbstractButton(std::move(style)), glyph(std::move(glyphStyle))
{
	// A check box is checkable by definition; the base's text-button default is not.
	setCheckable(true);
	setCaptionAlign(LabelAlign::Left);
	setTheme(nullptr, ThemeElement::CheckBox);
}

glm::fvec2 CheckBox::glyphSize() const noexcept
{
	const glm::fvec2 extent = glm::abs(bottomRight() - topLeft());
	const glm::fvec2 inset = glm::max(buttonStyle().contentPadding, glm::fvec2(0.0f));
	const float available = std::max(extent.y - 2.0f * inset.y, 0.0f);
	const float size = glyph.glyphSize > 0.0f ? glyph.glyphSize : available;
	return glm::fvec2(std::max(size, 0.0f));
}

void CheckBox::glyphRect(glm::fvec2& boxTopLeft, glm::fvec2& boxBottomRight) const noexcept
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec2 inset = glm::max(buttonStyle().contentPadding, glm::fvec2(0.0f));
	const glm::fvec2 size = glyphSize();
	// Vertically centred in the inner rect; horizontally flush with the padding, which is where
	// a caption's own inset starts too, so a column of check boxes lines up.
	const float y = minimum.y + inset.y + (maximum.y - minimum.y - 2.0f * inset.y - size.y) * 0.5f;
	boxTopLeft = glm::fvec2(minimum.x + inset.x, y);
	boxBottomRight = boxTopLeft + size;
}

glm::fvec2 CheckBox::captionInset() const noexcept
{
	// Past the glyph and its gap; the gap is part of the glyph style so the two cannot drift.
	const glm::fvec2 base = AbstractButton::captionInset();
	return glm::fvec2(base.x + glyphSize().x + std::max(glyph.glyphGap, 0.0f), base.y);
}

void CheckBox::paintContent(GuiRenderer& renderer)
{
	paintGlyph(renderer);
	AbstractButton::paintContent(renderer);
}

void CheckBox::paintGlyph(GuiRenderer& renderer)
{
	glm::fvec2 boxTopLeft;
	glm::fvec2 boxBottomRight;
	glyphRect(boxTopLeft, boxBottomRight);

	// A theme that has the part draws it; `TickBox` is the checked variant of the same skin pair,
	// which is how the theme vocabulary already models it.
	if (themedBy() != nullptr) {
		const ThemeElement element =
			isChecked() ? ThemeElement::TickBox : ThemeElement::CheckBox;
		// `AbstractButton::state()` describes the pointer interaction, not the check state:
		// `Clicked` means "held down". The theme's `tick_box` checked variant is selected by
		// that same bit, so a checked check box has to project its check state into the skin
		// state or the theme always resolves the idle (empty) glyph.
		WidgetState skinState = state();
		if (isChecked()) {
			skinState |= static_cast<WidgetState>(WidgetStateFlag::Clicked);
		}
		if (const auto skin = themedBy()->skin(element, skinState);
			skin.has_value() && skin->binding.texture != 0u) {
			// Nine quads when the part is a framed box: its border keeps its authored width at any
			// box size, and a part without bands still draws as the single quad it always was.
			drawSkin(renderer, *skin, boxTopLeft, boxBottomRight);
			return;
		}
	}

	ColouredQuad box;
	box.topLeft = boxTopLeft;
	box.bottomRight = boxBottomRight;
	box.colour = !isEnabled() ? glyph.boxDisabled
							  : (checkState() == ButtonCheckState::Unchecked ? glyph.box
																			 : glyph.boxChecked);
	renderer.render(box);

	if (checkState() == ButtonCheckState::Unchecked) {
		return;
	}

	const glm::fvec2 size = boxBottomRight - boxTopLeft;
	const glm::fvec2 centre = (boxTopLeft + boxBottomRight) * 0.5f;
	ColouredQuad mark;
	mark.colour = glyph.mark;
	if (checkState() == ButtonCheckState::PartiallyChecked) {
		// A dash: a short horizontal bar across the middle of the box.
		const glm::fvec2 half(std::max(size.x * glyph.markInset * 0.5f, 1.0f),
							  std::max(size.y * 0.08f, 1.0f));
		mark.topLeft = centre - half;
		mark.bottomRight = centre + half;
	} else {
		const glm::fvec2 half = glm::max(size * glyph.markInset * 0.5f, glm::fvec2(1.0f));
		mark.topLeft = centre - half;
		mark.bottomRight = centre + half;
	}
	renderer.render(mark);
}

RadioButton::RadioButton(ButtonStyle style, CheckBoxStyle glyphStyle)
	: CheckBox(std::move(style), std::move(glyphStyle))
{
	setAutoExclusive(true);
	setTheme(nullptr, ThemeElement::RadioButton);
}

void RadioButton::onClicked()
{
	// Clicking the checked member of an exclusive set leaves it checked; that is the difference
	// between a radio button and a toggle.
	if (!isChecked()) {
		setCheckState(ButtonCheckState::Checked);
	}
}

void RadioButton::paintGlyph(GuiRenderer& renderer)
{
	glm::fvec2 boxTopLeft;
	glm::fvec2 boxBottomRight;
	glyphRect(boxTopLeft, boxBottomRight);

	if (themedBy() != nullptr) {
		if (const auto skin = themedBy()->skin(ThemeElement::RadioButton, state())) {
			drawSkin(renderer, *skin, boxTopLeft, boxBottomRight);
			return;
		}
	}

	ColouredQuad box;
	box.topLeft = boxTopLeft;
	box.bottomRight = boxBottomRight;
	box.colour = !isEnabled() ? checkBoxStyle().boxDisabled
							  : (isChecked() ? checkBoxStyle().boxChecked
											 : checkBoxStyle().box);
	renderer.render(box);
	if (!isChecked()) {
		return;
	}
	// The dot: a smaller box in the middle. The theme is what makes it round; the fallback is
	// deliberately the cheapest shape that still reads as "filled".
	const glm::fvec2 size = boxBottomRight - boxTopLeft;
	const glm::fvec2 centre = (boxTopLeft + boxBottomRight) * 0.5f;
	const glm::fvec2 half = glm::max(size * (0.5f - checkBoxStyle().markInset * 0.5f), glm::fvec2(1.0f));
	ColouredQuad dot;
	dot.topLeft = centre - half;
	dot.bottomRight = centre + half;
	dot.colour = checkBoxStyle().mark;
	renderer.render(dot);
}

RadioGroup::RadioGroup() = default;

RadioGroup::~RadioGroup()
{
	clear();
}

void RadioGroup::add(AbstractButton& button)
{
	for (const Member& member : members) {
		if (member.button == &button) {
			return;
		}
	}
	button.setCheckable(true);
	button.setAutoExclusive(true);

	Member member;
	member.button = &button;
	// The lambda captures the group, not the member, so a `vector` reallocation cannot leave it
	// pointing at a moved slot.
	member.connection = Elv::Util::ScopedConnection<AbstractButton*, bool>(
		button.toggled.connect([this](AbstractButton* sender, bool isChecked) {
			memberToggled(sender, isChecked);
		}));
	const bool newcomerWasChecked = button.isChecked();
	members.push_back(std::move(member));
	if (newcomerWasChecked) {
		// The invariant is "at most one checked member", and the newcomer asserted it last.
		uncheckOthers(&button);
	}
}

bool RadioGroup::remove(AbstractButton& button)
{
	const auto found = std::find_if(members.begin(), members.end(),
									[&button](const Member& member) {
										return member.button == &button;
									});
	if (found == members.end()) {
		return false;
	}
	found->connection.disconnect();
	members.erase(found);
	return true;
}

void RadioGroup::clear()
{
	for (Member& member : members) {
		member.connection.disconnect();
	}
	members.clear();
}

AbstractButton* RadioGroup::at(std::size_t index) const noexcept
{
	return index < members.size() ? members[index].button : nullptr;
}

AbstractButton* RadioGroup::checkedButton() const noexcept
{
	for (const Member& member : members) {
		if (member.button != nullptr && member.button->isChecked()) {
			return member.button;
		}
	}
	return nullptr;
}

int RadioGroup::checkedIndex() const noexcept
{
	for (std::size_t index = 0; index < members.size(); ++index) {
		if (members[index].button != nullptr && members[index].button->isChecked()) {
			return static_cast<int>(index);
		}
	}
	return -1;
}

void RadioGroup::setCheckedIndex(int index)
{
	if (index < 0 || static_cast<std::size_t>(index) >= members.size()) {
		updating = true;
		for (Member& member : members) {
			if (member.button != nullptr) {
				member.button->setCheckState(ButtonCheckState::Unchecked);
			}
		}
		updating = false;
		selectionChanged(this, nullptr);
		return;
	}
	AbstractButton* chosen = members[static_cast<std::size_t>(index)].button;
	if (chosen == nullptr) {
		return;
	}
	// `setCheckState` emits `toggled`, and `memberToggled` unchecks the rest - so the group has
	// one code path whether the press came from a button or from the caller.
	chosen->setCheckState(ButtonCheckState::Checked);
	uncheckOthers(chosen);
	selectionChanged(this, chosen);
}

void RadioGroup::memberToggled(AbstractButton* button, bool isChecked)
{
	if (updating || !isChecked) {
		return;
	}
	uncheckOthers(button);
	selectionChanged(this, button);
}

void RadioGroup::uncheckOthers(AbstractButton* keep)
{
	if (updating) {
		return;
	}
	updating = true;
	for (Member& member : members) {
		if (member.button != nullptr && member.button != keep) {
			member.button->setCheckState(ButtonCheckState::Unchecked);
		}
	}
	updating = false;
}

AccessibleRole RadioButton::accessibleRole() const noexcept
{
	return AccessibleRole::RadioButton;
}

} // namespace Gui
} // namespace Lotte
