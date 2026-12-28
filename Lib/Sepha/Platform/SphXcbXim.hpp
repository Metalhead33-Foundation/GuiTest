#ifndef SPHXCBXIM_HPP
#define SPHXCBXIM_HPP
/**
 * @file SphXcbXim.hpp
 * @brief The XCB input-method client: `xcb-imdkit`'s XIM protocol implementation.
 *
 * Xlib's XIM API cannot be used from an XCB connection without a second connection, so the XCB
 * backend speaks the XIM protocol directly through `xcb-imdkit` (LGPL-2.1, optional: the build
 * defines `MH_SEPHA_HAS_IMDKIT` when the library is present and the class is a stub otherwise).
 * The client finds the input method through the XIM selection, opens it, creates one input
 * context for the window, filters the window's events through it and forwards key events back so
 * the IM sees trigger keys. Committed text arrives as UTF-8 (`xcb_xim_set_use_utf8_string`); an
 * in-progress pre-edit goes through the preedit callbacks, which the window reports as a
 * `TextEditing` event.
 */
#include <Sepha/SephaLib.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

namespace Sph {

class MH_SEPHA_API XcbXim {
public:
/** @brief Where committed text and the pre-edit go. */
struct Callbacks {
/** @brief UTF-8 text the input method committed. */
std::function<void(std::string_view utf8)> commit;
	/** @brief The pre-edit string and its caret in bytes; an empty string cancels it. */
	std::function<void(std::string_view utf8, std::int32_t caret)> preedit;
	/** @brief A key event the input method returned unconsumed (XIM `forward_event`). */
	std::function<void(const void* keyEvent)> forward;
};

XcbXim();
~XcbXim();
XcbXim(const XcbXim&) = delete;
XcbXim& operator=(const XcbXim&) = delete;
XcbXim(XcbXim&&) noexcept;
XcbXim& operator=(XcbXim&&) noexcept;

/**
 * @brief Creates the client for @p window on @p connection.
 * @param connection `xcb_connection_t*` of the owning window.
 * @param screenNumber Screen index the connection was opened on.
 * @param window The window the input context is created for.
 * @param callbacks Commit and pre-edit sinks.
 * @return The client; `isValid()` is false when the library is not built in or the client
 *         could not be created.
 */
[[nodiscard]] static std::unique_ptr<XcbXim> create(void* connection, int screenNumber,
std::uint32_t window, Callbacks callbacks);

	/** @brief True when the client exists and the XIM connection was created. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief True only when the XIM server opened the connection and created an input context. */
	[[nodiscard]] bool isConnected() const noexcept;
	/** @brief Lets the input method inspect an event; true when it consumed it. */
	[[nodiscard]] bool filterEvent(void* event);
	/**
	 * @brief Forwards a key press/release to the IM (XIM's `forward_event`).
	 * @param keyEvent Pointer to `xcb_key_press_event_t` (also valid for key release).
	 * @return True when the event was forwarded to a connected input context, false otherwise.
	 */
	[[nodiscard]] bool forwardEvent(const void* keyEvent);
	/** @brief Tells the IM whether the window has keyboard focus. */
	void setFocus(bool focused);
	/** @brief Updates the candidate-window spot anchor in client pixels. */
	void setSpotLocation(std::int16_t x, std::int16_t y);

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace Sph

#endif // SPHXCBXIM_HPP
