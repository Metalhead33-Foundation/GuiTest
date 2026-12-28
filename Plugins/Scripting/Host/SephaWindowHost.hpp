#ifndef MH_SCRIPTING_HOST_SEPHAWINDOWHOST_HPP
#define MH_SCRIPTING_HOST_SEPHAWINDOWHOST_HPP
/**
 * @file SephaWindowHost.hpp
 * @brief Header-only host facade exposing read-only `Sepha` metrics and policy-gated requests.
 *
 * Strictly header-only so `libMhScripting*.so` carries zero link dependency on `Sepha`.
 * Exposes read-only viewport, DPI, focus, and pointer-lock metrics plus deny-by-default
 * policy-gated requests for relative pointer lock, cursor presets/visibility, gamepad rumble,
 * and clipboard text access. Native OS window handles, `Kld::SystemWindowInfo`, IME/XIM
 * internals, and `AtSpiServer` stay strictly native per `Plugins/Scripting/README.md`.
 */
#include <Sepha/Platform/SphClipboard.hpp>
#include <Sepha/Platform/SphGamepad.hpp>
#include <Sepha/SphWindow.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace Mh::Scripting::Host::SephaWindow {

/** @brief Deny-by-default capability policy governing mutating/sensitive window requests. */
struct Policy {
	/** @brief Allows scripts to toggle relative pointer mode. */
	bool allowPointerLock = false;
	/** @brief Allows scripts to change hardware cursor shape or visibility. */
	bool allowCursorChange = false;
	/** @brief Allows scripts to trigger gamepad dual-motor rumble. */
	bool allowRumble = false;
	/** @brief Allows scripts to read UTF-8 text from the clipboard. */
	bool allowClipboardRead = false;
	/** @brief Allows scripts to write UTF-8 text to the clipboard. */
	bool allowClipboardWrite = false;
};

/** @brief Non-owning host pointers and capability policy backing `SephaWindow`. */
struct Context {
	/** @brief Optional active window queried for metrics and policy-gated requests. */
	Sph::Window* window = nullptr;
	/** @brief Optional gamepad manager used for policy-gated rumble requests. */
	Sph::GamepadManager* gamepads = nullptr;
	/** @brief Explicit capability flags (all denied by default). */
	Policy policy{};
	/** @brief Current focus state updated by the embedder on focus window events. */
	bool focused = true;
};

/** @brief Returns a mutable reference to the active `SephaWindow` host context pointer. */
inline Context*& activeHost() noexcept
{
	static Context* host = nullptr;
	return host;
}

/** @brief Installs the active `SephaWindow` host context (must outlive script calls). */
inline void setHost(Context& host) noexcept
{
	activeHost() = &host;
}

/** @brief Clears the active `SephaWindow` host context pointer. */
inline void clearHost() noexcept
{
	activeHost() = nullptr;
}

namespace detail {

inline bool parseCursorPreset(std::string_view name, Sph::PointerCursorShape& out) noexcept
{
	using Sph::PointerCursorShape;
	if (name == "arrow") { out = PointerCursorShape::Arrow; return true; }
	if (name == "text") { out = PointerCursorShape::Text; return true; }
	if (name == "hand") { out = PointerCursorShape::Hand; return true; }
	if (name == "crosshair") { out = PointerCursorShape::Crosshair; return true; }
	if (name == "wait") { out = PointerCursorShape::Wait; return true; }
	if (name == "progress") { out = PointerCursorShape::Progress; return true; }
	if (name == "resizeHorizontal") { out = PointerCursorShape::ResizeHorizontal; return true; }
	if (name == "resizeVertical") { out = PointerCursorShape::ResizeVertical; return true; }
	if (name == "resizeNwSe") { out = PointerCursorShape::ResizeNwSe; return true; }
	if (name == "resizeNeSw") { out = PointerCursorShape::ResizeNeSw; return true; }
	if (name == "resizeAll") { out = PointerCursorShape::ResizeAll; return true; }
	if (name == "notAllowed") { out = PointerCursorShape::NotAllowed; return true; }
	return false;
}

} // namespace detail

/** @brief Returns the client area width in physical pixels (`0` if no window). */
inline std::int32_t viewportWidth()
{
	const Context* c = activeHost();
	return (c != nullptr && c->window != nullptr) ? static_cast<std::int32_t>(c->window->clientSize().width) : 0;
}

/** @brief Returns the client area height in physical pixels (`0` if no window). */
inline std::int32_t viewportHeight()
{
	const Context* c = activeHost();
	return (c != nullptr && c->window != nullptr) ? static_cast<std::int32_t>(c->window->clientSize().height) : 0;
}

/** @brief Returns the display device scale factor (`1.0` if no window). */
inline float dpiScale()
{
	const Context* c = activeHost();
	return (c != nullptr && c->window != nullptr) ? c->window->scale().device : 1.0f;
}

/** @brief Returns the accessibility text multiplier (`1.0` if no window). */
inline float textScale()
{
	const Context* c = activeHost();
	return (c != nullptr && c->window != nullptr) ? c->window->scale().text : 1.0f;
}

/** @brief Returns true when the active window is visible. */
inline bool isVisible()
{
	const Context* c = activeHost();
	return c != nullptr && c->window != nullptr && c->window->isVisible();
}

/** @brief Returns true when the active window is fullscreen. */
inline bool isFullscreen()
{
	const Context* c = activeHost();
	return c != nullptr && c->window != nullptr && c->window->isFullscreen();
}

/** @brief Returns true when the embedder reports the window is focused. */
inline bool isFocused()
{
	const Context* c = activeHost();
	return c != nullptr && c->window != nullptr && c->focused;
}

/** @brief Returns true while relative pointer mode is active on the window. */
inline bool isRelativePointerLocked()
{
	const Context* c = activeHost();
	return c != nullptr && c->window != nullptr && c->window->isRelativePointerMode();
}

/** @brief Policy-gated request to enable or disable relative pointer mode. */
inline bool requestRelativePointerLock(bool enabled)
{
	Context* c = activeHost();
	if (c == nullptr || c->window == nullptr || !c->policy.allowPointerLock) {
		return false;
	}
	c->window->setRelativePointerMode(enabled);
	return true;
}

/** @brief Policy-gated request to select a named standard OS cursor preset. */
inline bool requestCursorPreset(std::string preset)
{
	Context* c = activeHost();
	if (c == nullptr || c->window == nullptr || !c->policy.allowCursorChange) {
		return false;
	}
	Sph::PointerCursorShape shape = Sph::PointerCursorShape::Arrow;
	if (!detail::parseCursorPreset(preset, shape)) {
		return false;
	}
	c->window->setCursorShape(shape);
	return true;
}

/** @brief Policy-gated request to show or hide the hardware cursor. */
inline bool requestCursorVisible(bool visible)
{
	Context* c = activeHost();
	if (c == nullptr || c->window == nullptr || !c->policy.allowCursorChange) {
		return false;
	}
	c->window->setCursorVisible(visible);
	return true;
}

/** @brief Policy-gated dual-motor gamepad rumble request. */
inline bool requestGamepadRumble(std::uint32_t pad, float lowFreq, float highFreq, std::uint32_t durationMs)
{
	Context* c = activeHost();
	if (c == nullptr || c->gamepads == nullptr || !c->policy.allowRumble) {
		return false;
	}
	Sph::GamepadRumble rumble;
	rumble.lowFrequency = std::clamp(lowFreq, 0.0f, 1.0f);
	rumble.highFrequency = std::clamp(highFreq, 0.0f, 1.0f);
	rumble.durationMs = durationMs;
	return c->gamepads->setRumble(pad, rumble);
}

/** @brief Policy-gated UTF-8 clipboard read (`""` when denied or unavailable). */
inline std::string readClipboardText()
{
	Context* c = activeHost();
	if (c == nullptr || c->window == nullptr || !c->policy.allowClipboardRead) {
		return {};
	}
	Sph::Clipboard* clip = c->window->clipboard();
	if (clip == nullptr) {
		return {};
	}
	return clip->read().text();
}

/** @brief Policy-gated UTF-8 clipboard write (`false` when denied or unavailable). */
inline bool writeClipboardText(std::string text)
{
	Context* c = activeHost();
	if (c == nullptr || c->window == nullptr || !c->policy.allowClipboardWrite) {
		return false;
	}
	Sph::Clipboard* clip = c->window->clipboard();
	if (clip == nullptr) {
		return false;
	}
	Sph::ClipboardPayload payload;
	payload.setText(std::move(text));
	return clip->write(payload);
}

} // namespace Mh::Scripting::Host::SephaWindow

#endif // MH_SCRIPTING_HOST_SEPHAWINDOWHOST_HPP
