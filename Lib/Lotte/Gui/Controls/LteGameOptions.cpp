#include <Lotte/Gui/Controls/LteGameOptions.hpp>
#include <algorithm>
#include <cctype>

namespace Lotte {
namespace Gui {

namespace {

const std::string kEmptyOption;

const char* keyCodeLabel(KeyCode code) noexcept
{
	switch (code) {
	case KeyCode::Backspace: return "Backspace";
	case KeyCode::Delete:    return "Delete";
	case KeyCode::Left:      return "Left";
	case KeyCode::Right:     return "Right";
	case KeyCode::Up:        return "Up";
	case KeyCode::Down:      return "Down";
	case KeyCode::Home:      return "Home";
	case KeyCode::End:       return "End";
	case KeyCode::PageUp:    return "PageUp";
	case KeyCode::PageDown:  return "PageDown";
	case KeyCode::Enter:     return "Enter";
	case KeyCode::Tab:       return "Tab";
	case KeyCode::Escape:    return "Escape";
	case KeyCode::Space:     return "Space";
	case KeyCode::F10:       return "F10";
	case KeyCode::F3:        return "F3";
	case KeyCode::Unknown:   break;
	}
	return "";
}

} // namespace

void OptionCycler::setOptions(std::vector<std::string> options)
{
	options_ = std::move(options);
	if (options_.empty()) {
		selectedIndex_ = 0;
	} else if (selectedIndex_ >= options_.size()) {
		selectedIndex_ = options_.size() - 1;
	}
}

void OptionCycler::setSelectedIndex(std::size_t index)
{
	if (options_.empty()) {
		return;
	}
	const std::size_t clamped = std::min(index, options_.size() - 1);
	if (selectedIndex_ == clamped) {
		return;
	}
	selectedIndex_ = clamped;
	selectionChanged.emit(selectedIndex_, options_[selectedIndex_]);
}

const std::string& OptionCycler::selectedText() const noexcept
{
	return selectedIndex_ < options_.size() ? options_[selectedIndex_] : kEmptyOption;
}

bool OptionCycler::stepPrevious()
{
	if (options_.empty()) {
		return false;
	}
	std::size_t next = selectedIndex_;
	if (selectedIndex_ > 0) {
		next = selectedIndex_ - 1;
	} else if (wrap_) {
		next = options_.size() - 1;
	} else {
		return false;
	}
	if (next == selectedIndex_) {
		return false;
	}
	selectedIndex_ = next;
	selectionChanged.emit(selectedIndex_, options_[selectedIndex_]);
	return true;
}

bool OptionCycler::stepNext()
{
	if (options_.empty()) {
		return false;
	}
	std::size_t next = selectedIndex_;
	if (selectedIndex_ + 1 < options_.size()) {
		next = selectedIndex_ + 1;
	} else if (wrap_) {
		next = 0;
	} else {
		return false;
	}
	if (next == selectedIndex_) {
		return false;
	}
	selectedIndex_ = next;
	selectionChanged.emit(selectedIndex_, options_[selectedIndex_]);
	return true;
}

bool OptionCycler::onClick(const glm::fvec2& offset, std::uint8_t button,
			   std::uint8_t state, std::uint8_t clicks)
{
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled) || button != 1 || state == 0 || !contains(offset)) {
		return false;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float arrowW = std::min(std::max(12.0f, style_.arrowWidth), (br.x - tl.x) * 0.45f);
	if (offset.x <= tl.x + arrowW) {
		stepPrevious();
		return true;
	}
	stepNext();
	return true;
}

void OptionCycler::onPointerMove(const glm::fvec2& offset)
{
	hovered_ = contains(offset);
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float arrowW = std::min(std::max(12.0f, style_.arrowWidth), (br.x - tl.x) * 0.45f);
	hoverLeft_ = hovered_ && offset.x <= tl.x + arrowW;
	hoverRight_ = hovered_ && offset.x >= br.x - arrowW;
}

bool OptionCycler::keyPress(const KeyEvent& event)
{
	if (!getFlag(WidgetStateFlag::Enabled) || !event.pressed) {
		return false;
	}
	switch (event.code) {
	case KeyCode::Left:  return stepPrevious();
	case KeyCode::Right:
	case KeyCode::Enter:
	case KeyCode::Space: return stepNext();
	default:             return false;
	}
}

void OptionCycler::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}
	const float arrowW = std::min(std::max(12.0f, style_.arrowWidth), (br.x - tl.x) * 0.45f);

	SdfRect frame;
	frame.topLeft = tl;
	frame.bottomRight = br;
	frame.cornerRadii = glm::fvec4(std::max(0.0f, style_.cornerRadius));
	frame.fillColour = hovered_ ? style_.hoverBackground : style_.background;
	frame.borderWidth = 1.5f;
	frame.borderColour = style_.borderColour;
	renderer.render(frame);

	ColouredQuad leftBtn;
	leftBtn.topLeft = tl;
	leftBtn.bottomRight = glm::fvec2(tl.x + arrowW, br.y);
	leftBtn.colour = hoverLeft_ ? style_.arrowHoverBackground : style_.arrowBackground;
	renderer.render(leftBtn);

	ColouredQuad rightBtn;
	rightBtn.topLeft = glm::fvec2(br.x - arrowW, tl.y);
	rightBtn.bottomRight = br;
	rightBtn.colour = hoverRight_ ? style_.arrowHoverBackground : style_.arrowBackground;
	renderer.render(rightBtn);

	if (textPainter_) {
		const bool enabled = getFlag(WidgetStateFlag::Enabled);
		const glm::fvec4 col = enabled ? style_.textColour : style_.disabledTextColour;

		TextBlock l;
		l.text = "<";
		l.attributes.colour = col;
		l.attributes.size = 14.0f;
		l.attributes.bold = true;
		l.topLeft = leftBtn.topLeft;
		l.bottomRight = leftBtn.bottomRight;
		l.align = LabelAlign::Centre;
		textPainter_(l, renderer);

		TextBlock r = l;
		r.text = ">";
		r.topLeft = rightBtn.topLeft;
		r.bottomRight = rightBtn.bottomRight;
		textPainter_(r, renderer);

		TextBlock label;
		label.text = selectedText();
		label.attributes.colour = col;
		label.attributes.size = 14.0f;
		label.topLeft = glm::fvec2(tl.x + arrowW + 4.0f, tl.y);
		label.bottomRight = glm::fvec2(br.x - arrowW - 4.0f, br.y);
		label.align = LabelAlign::Centre;
		textPainter_(label, renderer);
	}
}

std::string formatInputBinding(const InputBinding& binding)
{
	if (!binding.displayText.empty()) {
		return binding.displayText;
	}
	if (binding.empty()) {
		return "Unbound";
	}
	if (!binding.gamepadButton.empty()) {
		return "Gamepad: " + binding.gamepadButton;
	}
	std::string out;
	if (hasModifier(binding.modifiers, KeyModifier::Control)) out += "Ctrl+";
	if (hasModifier(binding.modifiers, KeyModifier::Shift)) out += "Shift+";
	if (hasModifier(binding.modifiers, KeyModifier::Alt)) out += "Alt+";
	if (hasModifier(binding.modifiers, KeyModifier::Super)) out += "Super+";

	const char* named = keyCodeLabel(binding.key);
	if (named[0] != '\0') {
		out += named;
	} else if (binding.character > 0 && binding.character < 128) {
		out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(binding.character))));
	}
	return out.empty() ? "Unbound" : out;
}

void KeyBindButton::setBinding(InputBinding binding)
{
	binding_ = std::move(binding);
	if (binding_.displayText.empty() && !binding_.empty()) {
		binding_.displayText = formatInputBinding(binding_);
	}
	bindingChanged.emit(binding_);
}

void KeyBindButton::clearBinding()
{
	if (binding_.empty()) {
		return;
	}
	binding_ = InputBinding {};
	bindingChanged.emit(binding_);
}

void KeyBindButton::startListening()
{
	if (listening_) {
		return;
	}
	listening_ = true;
	listeningChanged.emit(true);
}

void KeyBindButton::cancelListening()
{
	if (!listening_) {
		return;
	}
	listening_ = false;
	listeningChanged.emit(false);
}

bool KeyBindButton::commitCandidate(InputBinding candidate)
{
	if (candidate.displayText.empty()) {
		candidate.displayText = formatInputBinding(candidate);
	}
	if (conflictResolver_ && !conflictResolver_(candidate)) {
		cancelListening();
		bindingConflict.emit(candidate);
		return false;
	}
	binding_ = std::move(candidate);
	cancelListening();
	bindingChanged.emit(binding_);
	return true;
}

bool KeyBindButton::captureGamepadButton(std::string buttonName)
{
	if (!listening_ || buttonName.empty()) {
		return false;
	}
	InputBinding candidate;
	candidate.gamepadButton = std::move(buttonName);
	return commitCandidate(std::move(candidate));
}

bool KeyBindButton::activate()
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	startListening();
	return true;
}

bool KeyBindButton::onClick(const glm::fvec2& offset, std::uint8_t button,
			    std::uint8_t state, std::uint8_t clicks)
{
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled) || state == 0 || !contains(offset)) {
		return false;
	}
	if (button == 1) {
		if (listening_) {
			cancelListening();
		} else {
			startListening();
		}
		return true;
	}
	if (button == 3 && allowClearOnRightClick_) {
		cancelListening();
		clearBinding();
		return true;
	}
	return false;
}

void KeyBindButton::onPointerMove(const glm::fvec2& offset)
{
	hovered_ = contains(offset);
}

bool KeyBindButton::keyPress(const KeyEvent& event)
{
	if (!getFlag(WidgetStateFlag::Enabled) || !event.pressed) {
		return false;
	}
	if (!listening_) {
		if (event.code == KeyCode::Enter || event.code == KeyCode::Space) {
			startListening();
			return true;
		}
		return false;
	}
	if (event.code == KeyCode::Escape) {
		cancelListening();
		return true;
	}
	InputBinding candidate;
	candidate.key = event.code;
	candidate.character = event.character;
	candidate.modifiers = event.modifiers;
	if (candidate.empty()) {
		return false;
	}
	commitCandidate(std::move(candidate));
	return true;
}

void KeyBindButton::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}
	SdfRect frame;
	frame.topLeft = tl;
	frame.bottomRight = br;
	frame.cornerRadii = glm::fvec4(4.0f);
	frame.fillColour = listening_ ? style_.listeningBackground
		: (hovered_ ? style_.hoverBackground : style_.background);
	frame.borderWidth = 1.5f;
	frame.borderColour = listening_ ? style_.listeningBorderColour : style_.borderColour;
	renderer.render(frame);

	if (textPainter_) {
		TextBlock block;
		block.text = listening_ ? style_.listeningPrompt : formatInputBinding(binding_);
		block.attributes.colour = style_.textColour;
		block.attributes.size = 14.0f;
		block.topLeft = tl;
		block.bottomRight = br;
		block.align = LabelAlign::Centre;
		textPainter_(block, renderer);
	}
}

} // namespace Gui
} // namespace Lotte
