#ifndef LTEGAMEOPTIONS_HPP
#define LTEGAMEOPTIONS_HPP
/**
 * @file LteGameOptions.hpp
 * @brief Gamepad-friendly @ref Lotte::Gui::OptionCycler and @ref Lotte::Gui::KeyBindButton controls.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Visual style for @ref Lotte::Gui::OptionCycler. */
struct OptionCyclerStyle {
	glm::fvec4 background { 0.12f, 0.14f, 0.18f, 0.94f };
	glm::fvec4 hoverBackground { 0.18f, 0.21f, 0.28f, 0.96f };
	glm::fvec4 arrowBackground { 0.18f, 0.20f, 0.26f, 0.95f };
	glm::fvec4 arrowHoverBackground { 0.30f, 0.34f, 0.44f, 1.0f };
	glm::fvec4 borderColour { 0.48f, 0.50f, 0.58f, 1.0f };
	glm::fvec4 textColour { 0.96f, 0.94f, 0.88f, 1.0f };
	glm::fvec4 disabledTextColour { 0.52f, 0.52f, 0.55f, 1.0f };
	float arrowWidth = 28.0f;
	float cornerRadius = 4.0f;
};

/** @brief Horizontal `< Choice >` carousel suited to gamepad and keyboard option menus. */
class MH_LOTTE_API OptionCycler : public Widget {
public:
	OptionCycler() { setFlag(true, WidgetStateFlag::Enabled); }

	void setOptions(std::vector<std::string> options);
	const std::vector<std::string>& options() const noexcept { return options_; }
	void setSelectedIndex(std::size_t index);
	std::size_t selectedIndex() const noexcept { return selectedIndex_; }
	const std::string& selectedText() const noexcept;
	void setWrap(bool wrap) noexcept { wrap_ = wrap; }
	bool wrap() const noexcept { return wrap_; }

	bool stepPrevious();
	bool stepNext();

	const OptionCyclerStyle& optionCyclerStyle() const noexcept { return style_; }
	void setOptionCyclerStyle(const OptionCyclerStyle& value) noexcept { style_ = value; }
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }

	AccessibleRole accessibleRole() const noexcept override { return AccessibleRole::ComboBox; }
	bool selectable() const noexcept override { return true; }
	bool activate() override { return stepNext(); }
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	bool keyPress(const KeyEvent& event) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

	/** @brief Emitted when the selected option index changes. */
	Elv::Util::Signal<std::size_t, const std::string&> selectionChanged;

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	std::vector<std::string> options_;
	std::size_t selectedIndex_ = 0;
	bool wrap_ = true;
	bool hoverLeft_ = false;
	bool hoverRight_ = false;
	bool hovered_ = false;
	OptionCyclerStyle style_;
	TextPainter textPainter_;
};

/** @brief Captured keyboard chord or gamepad button binding. */
struct InputBinding {
	KeyCode key = KeyCode::Unknown;
	char32_t character = 0;
	KeyModifiers modifiers = 0;
	std::string gamepadButton;
	std::string displayText;

	bool empty() const noexcept
	{
		return key == KeyCode::Unknown && character == 0 && gamepadButton.empty();
	}
	bool operator==(const InputBinding& other) const noexcept
	{
		return key == other.key && character == other.character
			&& modifiers == other.modifiers && gamepadButton == other.gamepadButton;
	}
};

/** @brief Formats an @ref Lotte::Gui::InputBinding into a human-readable caption. */
MH_LOTTE_API std::string formatInputBinding(const InputBinding& binding);

/** @brief Visual style for @ref Lotte::Gui::KeyBindButton. */
struct KeyBindButtonStyle {
	glm::fvec4 background { 0.12f, 0.14f, 0.18f, 0.94f };
	glm::fvec4 listeningBackground { 0.30f, 0.24f, 0.10f, 0.96f };
	glm::fvec4 hoverBackground { 0.18f, 0.21f, 0.28f, 0.96f };
	glm::fvec4 borderColour { 0.48f, 0.50f, 0.58f, 1.0f };
	glm::fvec4 listeningBorderColour { 0.96f, 0.80f, 0.28f, 1.0f };
	glm::fvec4 textColour { 0.96f, 0.94f, 0.88f, 1.0f };
	std::string listeningPrompt = "Press any key...";
};

/** @brief Press-any-key / gamepad-button capture control with conflict callback. */
class MH_LOTTE_API KeyBindButton : public Widget {
public:
	KeyBindButton() { setFlag(true, WidgetStateFlag::Enabled); }

	void setBinding(InputBinding binding);
	const InputBinding& binding() const noexcept { return binding_; }
	void clearBinding();

	void startListening();
	void cancelListening();
	bool isListening() const noexcept { return listening_; }

	void setAllowClearOnRightClick(bool allow) noexcept { allowClearOnRightClick_ = allow; }
	/** @brief Conflict callback returning `true` to accept @p candidate or `false` to reject. */
	using ConflictResolver = std::function<bool(const InputBinding& candidate)>;
	void setConflictResolver(ConflictResolver resolver) { conflictResolver_ = std::move(resolver); }

	/** @brief Captures a gamepad button name while listening. */
	bool captureGamepadButton(std::string buttonName);

	const KeyBindButtonStyle& keyBindButtonStyle() const noexcept { return style_; }
	void setKeyBindButtonStyle(const KeyBindButtonStyle& value) noexcept { style_ = value; }
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }

	AccessibleRole accessibleRole() const noexcept override { return AccessibleRole::Button; }
	bool selectable() const noexcept override { return true; }
	bool activate() override;
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	bool keyPress(const KeyEvent& event) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

	/** @brief Emitted when listening mode starts or ends. */
	Elv::Util::Signal<bool> listeningChanged;
	/** @brief Emitted when the binding changes. */
	Elv::Util::Signal<const InputBinding&> bindingChanged;
	/** @brief Emitted when @ref ConflictResolver rejects a candidate binding. */
	Elv::Util::Signal<const InputBinding&> bindingConflict;

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	bool commitCandidate(InputBinding candidate);

	InputBinding binding_;
	bool listening_ = false;
	bool hovered_ = false;
	bool allowClearOnRightClick_ = true;
	ConflictResolver conflictResolver_;
	KeyBindButtonStyle style_;
	TextPainter textPainter_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEGAMEOPTIONS_HPP
