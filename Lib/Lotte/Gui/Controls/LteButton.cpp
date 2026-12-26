#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <Lotte/Gui/Core/LteThemeContrast.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

AbstractButton::AbstractButton(ButtonStyle style_)
	: style(std::move(style_))
{
	// `Widget` starts with every bit clear, which would mean "disabled" for a control that never
	// opted in. A new button is enabled; the caller turns it off explicitly.
	setFlag(true, WidgetStateFlag::Enabled);
}

void AbstractButton::setEnabled(bool enabled)
{
	setFlag(enabled, WidgetStateFlag::Enabled);
	if (!enabled) {
		setFlag(false, WidgetStateFlag::Clicked);
		setHovered(false);
	}
}

void AbstractButton::setHovered(bool hovered)
{
	const bool wasHovered = isHovered();
	setFlag(hovered, WidgetStateFlag::InMouseFocus);
	if (wasHovered != isHovered()) {
		hoverChanged(this, isHovered());
	}
}

void AbstractButton::setCheckable(bool value)
{
	checkable = value;
	if (!checkable) {
		setCheckState(ButtonCheckState::Unchecked);
	}
}

void AbstractButton::setTristate(bool value) noexcept
{
	tristate = value;
	if (!tristate && checkedState == ButtonCheckState::PartiallyChecked) {
		// Without the third state a partially checked button can only mean "on".
		checkedState = ButtonCheckState::Checked;
	}
}

void AbstractButton::setCheckState(ButtonCheckState value)
{
	if (!checkable) {
		value = ButtonCheckState::Unchecked;
	}
	if (value == ButtonCheckState::PartiallyChecked && !tristate) {
		value = ButtonCheckState::Checked;
	}
	if (value == checkedState) {
		return;
	}
	const bool wasChecked = isChecked();
	checkedState = value;
	checkStateChanged(this, checkedState);
	if (wasChecked != isChecked()) {
		toggled(this, isChecked());
	}
}

void AbstractButton::toggle()
{
	switch (checkedState) {
	case ButtonCheckState::Unchecked:
		setCheckState(ButtonCheckState::Checked);
		break;
	case ButtonCheckState::Checked:
		setCheckState(tristate ? ButtonCheckState::PartiallyChecked
							   : ButtonCheckState::Unchecked);
		break;
	case ButtonCheckState::PartiallyChecked:
		setCheckState(ButtonCheckState::Unchecked);
		break;
	}
}

void AbstractButton::setCaptionText(std::string value)
{
	captionLabel.setText(std::move(value));
	if (sizesToContent) {
		adjustSize();
	}
}

void AbstractButton::setTheme(const Theme* theme, ThemeElement element) noexcept
{
	themedTheme = theme;
	themedElement = element;
}

bool AbstractButton::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
							 std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (!isEnabled()) {
		return false;
	}
	if (state != 0) {
		setFlag(true, WidgetStateFlag::Clicked);
		setHovered(true);
		onPress();
		pressed(this);
		return true;
	}
	if (!isDown()) {
		// A release for a press this button never saw (the pointer started elsewhere).
		return false;
	}
	setFlag(false, WidgetStateFlag::Clicked);
	// `offset` is relative to this widget (`Widget::onClick`); `contains()` takes window pixels.
	const bool inside = contains(topLeft() + offset);
	setHovered(inside);
	if (inside) {
		// Toggled first, then `clicked`: a slot on either signal sees the same state.
		onClicked();
		clicked(this);
	}
	released(this);
	return true;
}

bool AbstractButton::activate()
{
	if (!isEnabled()) {
		return false;
	}
	// Same order as the release path: a checkable button toggles first, so a slot on either signal
	// sees the same state.
	onClicked();
	clicked(this);
	return true;
}

void AbstractButton::onPointerMove(const glm::fvec2& offset)
{
	// The offset is widget-local, the rectangle is in window pixels.
	setHovered(contains(topLeft() + offset));
}

void AbstractButton::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	paintFace(renderer);
	paintContent(renderer);
}

void AbstractButton::paintFace(GuiRenderer& renderer)
{
	(void)renderer;
	// The abstract base has no face: a bare `AbstractButton` is a text button.
}

void AbstractButton::paintContent(GuiRenderer& renderer)
{
	paintCaption(renderer);
}

void AbstractButton::paintCaption(GuiRenderer& renderer)
{
	if (captionLabel.text().empty() || captionLabel.hidden()) {
		return;
	}
	// The caption follows the theme's *label* role, not the button's face: a themed button's
	// caption is the same type as any other label next to it, and a disabled one has to dim with
	// the rest. Applying it here means every composed control that inherits a caption (check box,
	// radio, spin box, tab, combo row) gets the rule once.
	if (themedTheme != nullptr) {
		captionLabel.setAttributes(themedTheme->textStyle(ThemeTextRole::Label, state()));
	}
	glm::fvec2 captionTopLeft;
	glm::fvec2 captionBottomRight;
	captionRect(captionTopLeft, captionBottomRight);
	captionLabel.setPosition(captionTopLeft, captionBottomRight);
	captionLabel.setAlign(captionAlignment);
	captionLabel.setColour(captionColour());
	captionLabel.render(renderer);
}

void AbstractButton::onPress()
{
}

void AbstractButton::onClicked()
{
	if (checkable) {
		toggle();
	}
}

glm::fvec2 AbstractButton::captionInset() const noexcept
{
	return glm::max(style.contentPadding, glm::fvec2(0.0f));
}

void AbstractButton::setAutoSize(bool value)
{
	sizesToContent = value;
	if (value) {
		adjustSize();
	}
}

glm::fvec2 AbstractButton::preferredSize() const
{
	// Measured, then grown by the same inset the caption is placed with: a button sized from its
	// caption should be as tight around it as a hand-placed one.
	const TextMeasurer& measurer = captionLabel.textMeasurer();
	const std::string& text = captionLabel.text();
	if (!measurer || text.empty()) {
		return size();
	}
	const glm::fvec2 inset = captionInset();
	const glm::fvec2 measured = glm::max(measurer(text, captionLabel.attributes()), glm::fvec2(0.0f));
	return glm::fvec2(measured.x + 2.0f * inset.x, measured.y + 2.0f * inset.y);
}

void AbstractButton::adjustSize()
{
	const glm::fvec2 corner = glm::min(topLeft(), bottomRight());
	setPosition(corner, corner + preferredSize());
}

void AbstractButton::captionRect(glm::fvec2& topLeft_, glm::fvec2& bottomRight_) const noexcept
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec2 inset = captionInset();
	// Deliberately *not* insetting by the skin's nine-slice bands: querying the theme from here
	// (a caption is laid out during rendering) made every skin in the application fall back to its
	// flat quads, so the margins have to be solved with the widget's own metrics. The combo box
	// header and row heights are where that happens now.
	topLeft_ = minimum + inset;
	bottomRight_ = glm::max(maximum - inset, topLeft_);
}

glm::fvec4 AbstractButton::faceColour() const noexcept
{
	if (!isEnabled()) {
		return style.faceDisabled;
	}
	if (isDown()) {
		return style.facePressed;
	}
	if (checkable && checkedState != ButtonCheckState::Unchecked) {
		return style.faceChecked;
	}
	if (hoverHighlighting && isHovered()) {
		return style.faceHover;
	}
	return style.face;
}

glm::fvec4 AbstractButton::captionColour() const noexcept
{
	if (!isEnabled()) {
		if (themedTheme != nullptr) {
			// The theme's caption colour is the starting point; the shared disabled policy keeps
			// it legible against the face it sits on instead of dropping to a fixed grey that
			// knows nothing about the theme. The style's disabled face is the best surface this
			// widget knows, because a themed face is a texture and has no single colour.
			Text::TextAttributes base = themedTheme->textStyle(ThemeTextRole::Label, state());
			if (const auto elementStyle = themedTheme->elementTextStyle(themedElement, styleClass(), state())) {
				base = *elementStyle;
			}
			return disabledForeground(base.colour, style.faceDisabled, minimumDisabledTextContrast);
		}
		return style.textDisabled;
	}
	if (themedTheme != nullptr) {
		// An element-specific caption style wins over the generic label role, exactly like
		// `Theme::elementTextStyle` documents.
		if (const auto elementStyle = themedTheme->elementTextStyle(themedElement, styleClass(), state())) {
			return elementStyle->colour;
		}
		return themedTheme->textStyle(ThemeTextRole::Label, state()).colour;
	}
	if (hoverHighlighting && isHovered()) {
		return style.textHover;
	}
	return style.text;
}

void AbstractButton::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void AbstractButton::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

void AbstractButton::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
}

Button::Button(ButtonStyle style_)
	: AbstractButton(std::move(style_))
{
	setTheme(nullptr, ThemeElement::PushButton);
}

void Button::paintFace(GuiRenderer& renderer)
{
	if (!buttonStyle().drawFace) {
		return;
	}
	if (themedBy() != nullptr) {
		if (const auto skin = themedBy()->skin(themeElement(), styleClass(), state());
			skin.has_value() && (skin->binding.texture != 0u || !skin->layers.empty())) {
			// Nine quads, so the bevel keeps its authored width however wide the button is.
			drawSkin(renderer, *skin, topLeft(), bottomRight());
			return;
		}
	}
	ColouredQuad quad;
	quad.topLeft = glm::min(topLeft(), bottomRight());
	quad.bottomRight = glm::max(topLeft(), bottomRight());
	quad.colour = faceColour();
	renderer.render(quad);
}

AccessibleRole AbstractButton::accessibleRole() const noexcept
{
	return checkable ? AccessibleRole::CheckBox : AccessibleRole::Button;
}

AccessibleInfo AbstractButton::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	info.name = captionLabel.text();
	if (checkable) {
		info.states |= AccessibleStateFlag::Checkable;
		if (checkedState == ButtonCheckState::Checked) {
			info.states |= AccessibleStateFlag::Checked;
		}
		// One action, not two: Activate and Toggle are the same click for a checkable button, and
		// listing both would let a client toggle twice.
		info.actions.push_back(AccessibleAction::Toggle);
	} else {
		info.actions.push_back(AccessibleAction::Activate);
	}
	return info;
}

bool AbstractButton::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)row;
	(void)column;
	if (action == AccessibleAction::Activate) {
		return activate();
	}
	if (action == AccessibleAction::Toggle && checkable) {
		return activate();
	}
	return false;
}

} // namespace Gui
} // namespace Lotte
