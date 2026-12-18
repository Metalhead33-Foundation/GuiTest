#ifndef ELVINPUTMAPPING_HPP
#define ELVINPUTMAPPING_HPP
/**
 * @file ElvInputMapping.hpp
 * @brief Action/axis input mapping with contexts, tap/hold/double-tap and text round-trip.
 *
 * `InputMap` binds device codes (key, mouse button, wheel, gamepad button/axis) to named button
 * or axis actions inside named contexts. Only bindings whose context is on the context stack are
 * active. `apply` feeds one raw event and returns every action's state; `tick` advances hold and
 * double-tap timers. `serialize`/`deserialize` round-trip the binding table as text.
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Elv {
namespace Input {

/** @brief Device family of a binding or event. */
enum class InputDevice : std::uint8_t { Key, MouseButton, MouseWheel, GamepadButton, GamepadAxis };

/// @brief Stable lower-case name of a device.
[[nodiscard]] MH_UTIL_API std::string_view inputDeviceName(InputDevice device) noexcept;
/// @brief Parses a device name; false when unknown.
[[nodiscard]] MH_UTIL_API bool parseInputDevice(std::string_view name, InputDevice& device) noexcept;

/** @brief Whether an action is a button (pressed/released) or an analog axis value. */
enum class InputActionKind : std::uint8_t { Button, Axis };

/// @brief Stable lower-case name of an action kind.
[[nodiscard]] MH_UTIL_API std::string_view inputActionKindName(InputActionKind kind) noexcept;
/// @brief Parses an action kind name; false when unknown.
[[nodiscard]] MH_UTIL_API bool parseInputActionKind(std::string_view name,
InputActionKind& kind) noexcept;

/** @brief One device code bound to an action with an optional scale. */
struct InputBinding {
InputDevice device = InputDevice::Key; ///< Device family.
std::uint16_t code = 0;                ///< Device-specific code.
float scale = 1.0f;                    ///< Axis contribution multiplier (and sign).
/// @brief Field-wise equality.
[[nodiscard]] bool operator==(const InputBinding& other) const noexcept
{
return device == other.device && code == other.code && scale == other.scale;
}
};

/** @brief One raw input event. */
struct InputEvent {
InputDevice device = InputDevice::Key; ///< Device family.
std::uint16_t code = 0;                ///< Device-specific code.
float value = 1.0f;                    ///< 1 pressed / 0 released for buttons; delta for axes.
};

/** @brief Snapshot of one action after an @ref InputMap::apply or @ref InputMap::tick call. */
struct InputActionValue {
std::string action;                 ///< Action name.
InputActionKind kind = InputActionKind::Button; ///< Declared kind.
float value = 0.0f;                ///< Button: 0 or 1; axis: sum of `scale * raw`.
bool pressed = false;              ///< Button held; axis: `|value| > 1e-4`.
bool justPressed = false;          ///< Pressed during this call.
bool justReleased = false;         ///< Released during this call.
bool holdTriggered = false;        ///< Held for at least the hold threshold (this tick).
bool doubleTap = false;            ///< Second press within the double-tap window.
};

/** @brief Action/axis mapping with contexts, thresholds and serialization. */
class InputMap {
public:
/// @brief Sets the hold and double-tap thresholds (both clamped to `>= 0`; 0 disables a timer).
void setThresholds(float holdSeconds, float doubleTapSeconds) noexcept;
/// @brief Declares an action; false for an empty/duplicate name.
bool defineAction(std::string name, InputActionKind kind);
/// @brief Whether @p name is declared.
[[nodiscard]] bool hasAction(std::string_view name) const noexcept;
/// @brief Binds @p binding to @p action inside @p context; false for unknown action, empty
///        context or an exact duplicate.
bool bind(std::string context, std::string action, InputBinding binding);
/// @brief Removes a matching binding; false when no exact binding exists.
bool unbind(std::string_view context, std::string_view action, InputBinding binding);
/// @brief Pushes a context on top of the stack (highest priority for completion order only).
void pushContext(std::string context);
/// @brief Pops the top context (no-op when empty).
void popContext() noexcept;
/// @brief Active context stack, bottom first.
[[nodiscard]] const std::vector<std::string>& contexts() const noexcept { return contexts_; }
/// @brief Feeds one event and returns every action's state; transient flags are per call.
	[[nodiscard]] std::vector<InputActionValue> apply(const InputEvent& event);
	/// @brief Advances hold/double-tap timers and returns every action's state.
[[nodiscard]] std::vector<InputActionValue> tick(float deltaSeconds);
/// @brief Current snapshot of one action, or null when undeclared.
[[nodiscard]] std::optional<InputActionValue> state(std::string_view action) const;
/// @brief Number of bindings across all contexts.
[[nodiscard]] std::size_t bindingCount() const noexcept { return bindings_.size(); }
/// @brief Sorted conflict lines `context device:code -> action,action` for codes bound to two or
///        more distinct actions in the same context.
[[nodiscard]] std::vector<std::string> conflicts() const;
/// @brief Deterministic text form: sorted `context action device code scale` lines.
[[nodiscard]] std::string serialize() const;
/// @brief Replaces all bindings from @ref serialize text; false (and no change) on any malformed
///        line, unknown device/action kind or undeclared context/action.
bool deserialize(std::string_view text);

private:
struct ActionDef {
std::string name;
InputActionKind kind = InputActionKind::Button;
};
struct BindingEntry {
std::string context;
std::string action;
InputBinding binding;
float raw = 0.0f;
};
struct State {
float value = 0.0f;
bool pressed = false;
bool justPressed = false;
bool justReleased = false;
bool holdTriggered = false;
bool doubleTap = false;
float heldSeconds = 0.0f;
bool holdEmitted = false;
float sinceTap = 0.0f;
bool tapPending = false;
};
[[nodiscard]] bool contextActive(std::string_view context) const noexcept;
[[nodiscard]] const ActionDef* findAction(std::string_view name) const noexcept;
ActionDef* findActionMutable(std::string_view name) noexcept;
[[nodiscard]] std::vector<InputActionValue> snapshot() const;
[[nodiscard]] InputActionValue snapshotOf(const ActionDef& action) const;
void clearTransient();
void recompute();
std::vector<ActionDef> actions_;
std::vector<BindingEntry> bindings_;
std::vector<std::string> contexts_;
std::vector<std::pair<std::string, State>> states_;
float holdSeconds_ = 0.5f;
float doubleTapSeconds_ = 0.3f;
};

} // namespace Input
} // namespace Elv
#endif // ELVINPUTMAPPING_HPP
