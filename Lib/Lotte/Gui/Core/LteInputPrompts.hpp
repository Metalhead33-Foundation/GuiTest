#ifndef LTEINPUTPROMPTS_HPP
#define LTEINPUTPROMPTS_HPP
/**
 * @file LteInputPrompts.hpp
 * @brief Device-aware inline input prompt glyph registry (`[action:interact]` -> `[E]` / `(A)`).
 *
 * Maps logical action names to display text and optional icon IDs per input device class so
 * HUD labels and MML transcripts hot-swap prompts cleanly when the player switches between
 * keyboard/mouse and gamepad.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteMml.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Lotte {
namespace Gui {

/** @brief Active input device class used to choose prompt glyphs. */
enum class InputDeviceKind : std::uint8_t {
	KeyboardMouse = 0,  /**< Keyboard and mouse bindings (e.g. `[E]`, `LMB`). */
	GamepadGeneric = 1, /**< Generic gamepad fallback used by vendor kinds when unset. */
	GamepadXbox = 2,    /**< Xbox controller glyphs (e.g. `(A)`, `(X)`). */
	GamepadPlayStation = 3, /**< PlayStation controller glyphs (e.g. `(Cross)`). */
	GamepadNintendo = 4 /**< Nintendo controller glyphs (e.g. `(B)`). */
};

/** @brief Number of @ref Lotte::Gui::InputDeviceKind enumerators. */
inline constexpr std::size_t InputDeviceKindCount = 5;

/** @brief Display text and optional atlas/icon identifier for one action binding. */
struct InputPromptGlyph {
	/** @brief Plain text fallback or bracketed key label (e.g. `"[E]"` or `"(A)"`). */
	std::string text;
	/** @brief Optional icon identifier for hosts rendering prompt sprites (e.g. `"xbox_a"`). */
	std::string iconId;
};

/** @brief Registry mapping logical actions to device-specific inline prompt glyphs. */
class MH_LOTTE_API InputPromptRegistry {
public:
	/** @brief Switches the active device class, emitting @ref deviceChanged when it changes. */
	void setActiveDevice(InputDeviceKind device);
	/** @brief Currently active input device class. */
	InputDeviceKind activeDevice() const noexcept { return activeDevice_; }

	/** @brief Binds @p glyph for @p action on @p device (ASCII case-insensitive action name). */
	void bindAction(std::string action, InputDeviceKind device, InputPromptGlyph glyph);
	/** @brief Convenience helper binding text-only prompt @p text for @p action on @p device. */
	void bindActionText(std::string action, InputDeviceKind device, std::string text);
	/** @brief Removes all device bindings for @p action. Returns true if an entry existed. */
	bool unbindAction(std::string_view action);
	/** @brief Clears all registered action bindings. */
	void clear();

	/**
	 * @brief Resolves @p action for a specific @p device.
	 *
	 * Vendor gamepad kinds (`GamepadXbox`, `GamepadPlayStation`, `GamepadNintendo`) fall back
	 * to `GamepadGeneric` when no vendor-specific glyph is bound.
	 */
	std::optional<InputPromptGlyph> resolveFor(std::string_view action,
						   InputDeviceKind device) const;
	/** @brief Resolves @p action for @ref activeDevice(). */
	std::optional<InputPromptGlyph> resolve(std::string_view action) const;

	/**
	 * @brief Expands inline `[action:<name>]` and `[action=<name>]` tokens in plain text.
	 *
	 * Unknown actions and malformed tokens are preserved verbatim.
	 * @warning Do not pass the expanded result into `Text::MmlParser`, because bracketed text
	 *          such as `[E]` would be interpreted as an MML tag; use @ref makeMmlActionResolver()
	 *          for MML documents instead.
	 */
	std::string expandText(std::string_view input) const;

	/**
	 * @brief Builds an @ref Lotte::Text::MmlParser::ActionResolver backed by this registry.
	 * @note The registry must outlive any `MmlParser` invoking the returned callback.
	 */
	Text::MmlParser::ActionResolver makeMmlActionResolver() const;

	/** @brief Emitted when @ref setActiveDevice() changes the active device class. */
	Elv::Util::Signal<InputDeviceKind> deviceChanged;

private:
	using DeviceTable = std::array<std::optional<InputPromptGlyph>, InputDeviceKindCount>;

	static std::string normalizeKey(std::string_view action);

	InputDeviceKind activeDevice_ = InputDeviceKind::KeyboardMouse;
	std::unordered_map<std::string, DeviceTable> bindings_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEINPUTPROMPTS_HPP
