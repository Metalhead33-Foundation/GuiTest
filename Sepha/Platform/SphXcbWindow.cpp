/**
 * @file SphXcbWindow.cpp
 * @brief The XCB backend: cookies, replies and the same event vocabulary as the Xlib one.
 *
 * Everything protocol-level is shared with `SphX11Window.cpp` through `SphX11Keysyms.hpp`; what is
 * different is the shape of the API. Extents are a round trip here, so `clientSize()` and
 * `position()` are answered from one `xcb_get_geometry` reply rather than from cached state, and
 * the event loop is `xcb_poll_for_event()` instead of Xlib's queue.
 */
#include "SphXcbWindow.hpp"
#include "SphXcbClipboard.hpp"
#include "SphDisplayScale.hpp"
#include <Sepha/Platform/SphX11Keysyms.hpp>
#include <xcb/xcb.h>
#include <xcb/xcb_keysyms.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <poll.h>
#include <stdexcept>
#include <vector>
#include <string>

namespace Sph {
namespace {

/** @brief Events this backend asks the server for; everything else stays off. */
constexpr std::uint32_t kEventMask = XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE
	| XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE
	| XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_STRUCTURE_NOTIFY
	| XCB_EVENT_MASK_FOCUS_CHANGE | XCB_EVENT_MASK_EXPOSURE;

/** @brief Largest gap between two presses that still counts as one multi-click, in milliseconds. */
constexpr long kMultiClickMilliseconds = 400;
/** @brief Largest pointer travel between two presses that still counts as one multi-click. */
constexpr int kMultiClickSlop = 4;

/** @brief `PSize` from ICCCM's size-hints flags. */
constexpr std::uint32_t kSizeHintPSize = 1u << 3;
/** @brief `USPosition` from ICCCM's size-hints flags: "the program placed the window". */
constexpr std::uint32_t kSizeHintUSPosition = 1u << 0;

/** @brief Interns @p name, or @ref XCB_ATOM_NONE when the server refuses. */
xcb_atom_t internAtom(xcb_connection_t* connection, const char* name)
{
	const xcb_intern_atom_cookie_t cookie =
		xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen(name)), name);
	xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(connection, cookie, nullptr);
	if (reply == nullptr) {
		return XCB_ATOM_NONE;
	}
	const xcb_atom_t atom = reply->atom;
	std::free(reply);
	return atom;
}

/**
 * @brief Reads the `Xft.dpi` number out of the root window's `RESOURCE_MANAGER` property.
 * @return The dots-per-inch value, or `std::nullopt` when the property, the atom or the entry
 *         is missing or malformed.
 */
std::optional<float> rootXftDpi(xcb_connection_t* connection, xcb_window_t root)
{
	const xcb_atom_t resourceManager = internAtom(connection, "RESOURCE_MANAGER");
	if (resourceManager == XCB_ATOM_NONE) {
		return std::nullopt;
	}
	// The resource manager is a handful of lines; 64 KiB is far more than a session writes and
	// still one request.
	const xcb_get_property_cookie_t cookie = xcb_get_property(connection, 0, root,
		resourceManager, XCB_ATOM_STRING, 0, 64 * 1024 / 4);
	xcb_get_property_reply_t* reply = xcb_get_property_reply(connection, cookie, nullptr);
	if (reply == nullptr) {
		return std::nullopt;
	}
	std::optional<float> dpi;
	if (reply->format == 8) {
		const int length = xcb_get_property_value_length(reply);
		const char* value = static_cast<const char*>(xcb_get_property_value(reply));
		if (value != nullptr && length > 0) {
			dpi = xftDpiFromResourceString(std::string_view(value, static_cast<std::size_t>(length)));
		}
	}
	std::free(reply);
	return dpi;
}

/** @brief Maps an X11 button number to Sepha's button. */
MouseButton buttonFromNumber(std::uint8_t button) noexcept
{
	switch (button) {
		case 1: return MouseButton::Left;
		case 2: return MouseButton::Middle;
		case 3: return MouseButton::Right;
		case 8: return MouseButton::Extra1;
		default: return MouseButton::Extra2;
	}
}

/**
 * @brief Publishes ICCCM `WM_NORMAL_HINTS` by hand.
 *
 * `xcb-icccm` would do this in one call, but it is a separate library and the property is a fixed
 * array of eighteen CARD32s - writing it here keeps a backend that needs one property from
 * dragging in a second dependency.
 */
void setSizeHints(xcb_connection_t* connection, xcb_window_t window, const WindowState& state)
{
	std::uint32_t hints[18] = {};
	hints[0] = kSizeHintPSize;         // flags
	hints[1] = 0;                      // x
	hints[2] = 0;                      // y
	hints[3] = static_cast<std::uint32_t>(state.size.width);
	hints[4] = static_cast<std::uint32_t>(state.size.height);
	if (state.position.x >= 0 && state.position.y >= 0) {
		hints[0] |= kSizeHintUSPosition;
		hints[1] = static_cast<std::uint32_t>(state.position.x);
		hints[2] = static_cast<std::uint32_t>(state.position.y);
	}
	xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_NORMAL_HINTS,
			    XCB_ATOM_WM_SIZE_HINTS, 32, 18, hints);
}

/** @brief Frees an event returned by xcb, whatever happens in between. */
struct EventReleaser {
	/** @brief Releases @p event. */
	void operator()(xcb_generic_event_t* event) const noexcept { std::free(event); }
};
/** @brief Owning handle for one polled event. */
using RawEvent = std::unique_ptr<xcb_generic_event_t, EventReleaser>;

} // namespace

/** @brief xcb handles, the lazily opened Xlib connection and the input bookkeeping. */
struct XcbWindow::Impl {
	/** @brief Connection to the server. */
	xcb_connection_t* connection = nullptr;
	/** @brief The screen this window was created on. */
	xcb_screen_t* screen = nullptr;
	/** @brief The server-side window id. */
	xcb_window_t window = XCB_WINDOW_NONE;
	/** @brief Keyboard mapping, so a keycode can become a keysym. */
	xcb_key_symbols_t* symbols = nullptr;
	/** @brief `WM_PROTOCOLS`. */
	xcb_atom_t wmProtocols = XCB_ATOM_NONE;
	/** @brief `WM_DELETE_WINDOW`. */
	xcb_atom_t wmDelete = XCB_ATOM_NONE;
	/** @brief `_NET_WM_STATE`. */
	xcb_atom_t netWmState = XCB_ATOM_NONE;
	/** @brief `_NET_WM_STATE_FULLSCREEN`. */
	xcb_atom_t netWmStateFullscreen = XCB_ATOM_NONE;
	/** @brief `WM_TRANSIENT_FOR`. */
	xcb_atom_t wmTransientFor = XCB_ATOM_NONE;
	/** @brief `_NET_WM_STATE_MODAL`. */
	xcb_atom_t netWmStateModal = XCB_ATOM_NONE;
	/** @brief `_NET_WM_NAME`. */
	xcb_atom_t netWmName = XCB_ATOM_NONE;
	/** @brief XDND version advertisement and message atoms. */
	xcb_atom_t xdndAware = XCB_ATOM_NONE, xdndEnter = XCB_ATOM_NONE, xdndPosition = XCB_ATOM_NONE;
	xcb_atom_t xdndStatus = XCB_ATOM_NONE, xdndLeave = XCB_ATOM_NONE, xdndDrop = XCB_ATOM_NONE;
	xcb_atom_t xdndFinished = XCB_ATOM_NONE, xdndActionCopy = XCB_ATOM_NONE;
	int lastDragX = 0, lastDragY = 0;
	xcb_window_t dragSource = XCB_WINDOW_NONE;
	/** @brief `UTF8_STRING`. */
	xcb_atom_t utf8String = XCB_ATOM_NONE;
	/** @brief 1x1 blank cursor; created the first time the pointer is hidden. */
	xcb_cursor_t blankCursor = XCB_CURSOR_NONE;
	/** @brief Translated events waiting for the host. */
	std::deque<Event> ready;
	/** @brief Last keycode seen, for detectable auto-repeat. */
	unsigned lastKeycode = 0;
	/** @brief True when the last key event was a press. */
	bool lastWasPress = false;
	/** @brief Where the pointer was, so a move can report a delta. */
	int lastPointerX = 0;
	/** @brief See @ref lastPointerX. */
	int lastPointerY = 0;
	/** @brief True once a motion event has been seen. */
	bool hasPointer = false;
	/** @brief True while the pointer is held in relative mode (`setRelativePointerMode`). */
	bool relativePointer = false;
	/** @brief The point the pointer is warped back to while relative mode is on. */
	int relativeX = 0;
	/** @brief See @ref relativeX. */
	int relativeY = 0;
	/** @brief Server time of the last button press, for multi-click counting. */
	std::uint32_t lastClickTime = 0;
	/** @brief Pointer position of the last button press. */
	int lastClickX = 0;
	/** @brief See @ref lastClickX. */
	int lastClickY = 0;
	/** @brief Button of the last press. */
	std::uint8_t lastClickButton = 0;
	/** @brief How many clicks the current press completes. */
	std::uint8_t clickCount = 0;

	/** @brief Appends every event the server has already queued. */
	void pump(WindowState& state);
	/** @brief Translates one raw event into zero, one or two Sepha events. */
	void translate(const xcb_generic_event_t& raw, WindowState& state);
	/** @brief Translates a key press or release, including the text it would insert. */
	void translateKey(const xcb_key_press_event_t& event, bool pressed, WindowState& state);
	/** @brief Translates a button press or release, including the wheel. */
	void translateButton(const xcb_button_press_event_t& event, bool pressed, WindowState& state);
};

void XcbWindow::Impl::pump(WindowState& state)
{
	while (RawEvent raw { xcb_poll_for_event(connection) }) {
		translate(*raw, state);
	}
}

void XcbWindow::Impl::translateKey(const xcb_key_press_event_t& event, bool pressed,
				  WindowState& state)
{
	// With detectable auto-repeat (which XCB servers implement the same way) a held key sends
	// repeated presses and no releases, so a repeat is "the previous key event was a press of
	// this same keycode".
	// xcb calls the keycode `detail`; Xlib calls it `keycode`, and this is the same number.
	const bool repeated = pressed && lastWasPress && lastKeycode == event.detail;
	lastKeycode = event.detail;
	lastWasPress = pressed;

	const KeyModifiers modifiers = x11::modifiersFromState(event.state);
	// Shift toggles the level and Caps Lock toggles it too for the alphabetic group.
	const bool shifted = ((event.state & x11::shiftMask) != 0)
		!= ((event.state & x11::lockMask) != 0);
	const xcb_keysym_t keysym = symbols != nullptr
		? xcb_key_symbols_get_keysym(symbols, event.detail, shifted ? 1 : 0)
		: 0;
	const x11::X11KeyTranslation key = x11::translateKeysym(static_cast<std::uint32_t>(keysym));

	// The unshifted symbol names the physical position; it is only consulted when the keycode
	// is not the `evdev + 8` an X server on Linux reports.
	const xcb_keysym_t unshifted = symbols != nullptr
		? xcb_key_symbols_get_keysym(symbols, event.detail, 0)
		: 0;

	Event keyEvent;
	keyEvent.kind = EventKind::Key;
	keyEvent.key.code = key.code;
	keyEvent.key.scancode = x11::scancodeFromX11Keycode(event.detail,
							      static_cast<std::uint32_t>(unshifted));
	keyEvent.key.character = key.character;
	keyEvent.key.modifiers = modifiers;
	keyEvent.key.pressed = pressed;
	keyEvent.key.repeat = repeated;
	ready.push_back(keyEvent);

	// Text is what a *field* wants and a chord is not typing, so a press only types while text
	// input is enabled and no Control/Alt/Super is held. Releases never type.
	if (!pressed || key.text == 0 || x11::chordConsumesText(modifiers) || !state.textInputEnabled) {
		return;
	}
	TextEvent text;
	text.length = x11::encodeUtf8(key.text, text.text);
	if (text.length == 0) {
		return;
	}
	Event textEvent;
	textEvent.kind = EventKind::Text;
	textEvent.text = text;
	ready.push_back(textEvent);
}

void XcbWindow::Impl::translateButton(const xcb_button_press_event_t& event, bool pressed,
				      WindowState&)
{
	const std::uint8_t button = event.detail;
	const KeyModifiers modifiers = x11::modifiersFromState(event.state);

	// Buttons 4-7 are the wheel: 4/5 vertical, 6/7 horizontal. One press is one notch.
	if (button >= 4 && button <= 7) {
		if (!pressed) {
			return;
		}
		Event wheel;
		wheel.kind = EventKind::MouseWheel;
		wheel.mouseWheel.x = event.event_x;
		wheel.mouseWheel.y = event.event_y;
		wheel.mouseWheel.deltaY = (button == 4) ? 1.0f : (button == 5) ? -1.0f : 0.0f;
		wheel.mouseWheel.deltaX = (button == 7) ? 1.0f : (button == 6) ? -1.0f : 0.0f;
		wheel.mouseWheel.modifiers = modifiers;
		ready.push_back(wheel);
		return;
	}

	// X11 has no click counter, so a double click is inferred: same button, within a few pixels
	// and within the multi-click window.
	if (pressed) {
		const bool sameButton = lastClickButton == button;
		const bool nearEnough = std::abs(int(event.event_x) - lastClickX) <= kMultiClickSlop
			&& std::abs(int(event.event_y) - lastClickY) <= kMultiClickSlop;
		const std::uint32_t elapsed = event.time - lastClickTime;
		const bool inTime = event.time >= lastClickTime
			&& elapsed <= static_cast<std::uint32_t>(kMultiClickMilliseconds);
		if (sameButton && nearEnough && inTime && clickCount > 0) {
			clickCount = static_cast<std::uint8_t>(clickCount < 3 ? clickCount + 1 : 1);
		} else {
			clickCount = 1;
		}
		lastClickTime = event.time;
		lastClickX = event.event_x;
		lastClickY = event.event_y;
		lastClickButton = button;
	}

	Event click;
	click.kind = EventKind::MouseButton;
	click.mouseButton.x = event.event_x;
	click.mouseButton.y = event.event_y;
	click.mouseButton.button = buttonFromNumber(button);
	click.mouseButton.pressed = pressed;
	click.mouseButton.clicks = clickCount == 0 ? 1 : clickCount;
	click.mouseButton.modifiers = modifiers;
	ready.push_back(click);
}

void XcbWindow::Impl::translate(const xcb_generic_event_t& raw, WindowState& state)
{
	// The high bit is the "this was sent by another client" flag, not part of the type.
	switch (raw.response_type & 0x7f) {
		case XCB_CLIENT_MESSAGE: {
			const auto& message = reinterpret_cast<const xcb_client_message_event_t&>(raw);
			// The window manager's close button: it asks, it does not destroy.
			if (message.type == wmProtocols && message.data.data32[0] == wmDelete) {
				state.quitRequested = true;
				Event event;
				event.kind = EventKind::Quit;
				ready.push_back(event);
			} else if (message.type == xdndEnter) {
				dragSource = message.data.data32[0];
				Event event;
				event.kind = EventKind::DragEnter;
				event.drag.allowed = static_cast<DragDropEffects>(DragDropEffect::Copy);
				ready.push_back(event);
			} else if (message.type == xdndPosition) {
				dragSource = message.data.data32[0];
				const int rootX = static_cast<std::int16_t>((message.data.data32[2] >> 16) & 0xffff);
				const int rootY = static_cast<std::int16_t>(message.data.data32[2] & 0xffff);
				int localX = rootX, localY = rootY;
				if (screen != nullptr) {
					const xcb_translate_coordinates_cookie_t cookie = xcb_translate_coordinates(
						connection, screen->root, window, rootX, rootY);
					xcb_translate_coordinates_reply_t* reply = xcb_translate_coordinates_reply(
						connection, cookie, nullptr);
					if (reply != nullptr) {
						localX = reply->dst_x;
						localY = reply->dst_y;
						std::free(reply);
					}
				}
				lastDragX = localX;
				lastDragY = localY;
				Event event;
				event.kind = EventKind::DragOver;
				event.drag.x = localX;
				event.drag.y = localY;
				event.drag.allowed = static_cast<DragDropEffects>(DragDropEffect::Copy);
				event.drag.proposed = event.drag.allowed;
				ready.push_back(event);
				xcb_client_message_event_t status {};
				status.response_type = XCB_CLIENT_MESSAGE;
				status.format = 32;
				status.window = static_cast<xcb_window_t>(message.data.data32[0]);
				status.type = xdndStatus;
				status.data.data32[0] = window;
				status.data.data32[1] = 1;
				status.data.data32[4] = xdndActionCopy;
				xcb_send_event(connection, 0, static_cast<xcb_window_t>(message.data.data32[0]),
					XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char*>(&status));
				xcb_flush(connection);
			} else if (message.type == xdndLeave) {
				Event event;
				event.kind = EventKind::DragLeave;
				ready.push_back(event);
			} else if (message.type == xdndDrop) {
				Event event;
				event.kind = EventKind::Drop;
				event.drag.x = lastDragX;
				event.drag.y = lastDragY;
				event.drag.allowed = static_cast<DragDropEffects>(DragDropEffect::Copy);
				event.drag.proposed = event.drag.allowed;
				ready.push_back(event);
				if (dragSource != XCB_WINDOW_NONE) {
					xcb_client_message_event_t finished {};
					finished.response_type = XCB_CLIENT_MESSAGE;
					finished.format = 32;
					finished.window = dragSource;
					finished.type = xdndFinished;
					finished.data.data32[0] = window;
					finished.data.data32[4] = xdndActionCopy;
					xcb_send_event(connection, 0, dragSource, XCB_EVENT_MASK_NO_EVENT,
						reinterpret_cast<const char*>(&finished));
					xcb_flush(connection);
				}
			}
			break;
		}
		case XCB_CONFIGURE_NOTIFY: {
			const auto& configure = reinterpret_cast<const xcb_configure_notify_event_t&>(raw);
			state.size = Extent { configure.width, configure.height };
			state.position = Position { configure.x, configure.y };
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::Resized;
			event.window.size = state.size;
			event.window.position = state.position;
			ready.push_back(event);
			break;
		}
		case XCB_EXPOSE: {
			const auto& expose = reinterpret_cast<const xcb_expose_event_t&>(raw);
			if (expose.count != 0) {
				break; // one event per damaged rectangle; only the last one is "the drawable"
			}
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::Exposed;
			event.window.size = state.size;
			ready.push_back(event);
			break;
		}
		case XCB_FOCUS_IN: {
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::FocusGained;
			ready.push_back(event);
			break;
		}
		case XCB_FOCUS_OUT: {
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::FocusLost;
			ready.push_back(event);
			break;
		}
		case XCB_MAP_NOTIFY:
			state.visible = true;
			break;
		case XCB_UNMAP_NOTIFY:
			state.visible = false;
			break;
		case XCB_DESTROY_NOTIFY:
			state.quitRequested = true;
			{
				Event event;
				event.kind = EventKind::Quit;
				ready.push_back(event);
			}
			break;
		case XCB_MOTION_NOTIFY: {
			const auto& motion = reinterpret_cast<const xcb_motion_notify_event_t&>(raw);
			int x = motion.event_x;
			int y = motion.event_y;
			const int reportedX = x;
			const int reportedY = y;
			if (relativePointer) {
				// A warp makes the server send *another* motion event, which would warp again: a feedback
				// loop that floods this queue and pins the pointer at the centre for ever. So the echo of
				// our own warp is recognised - a motion that lands on the centre we chose - and dropped
				// without emitting anything. Only real movement is warped back.
				const bool echo = std::abs(reportedX - relativeX) <= 1 && std::abs(reportedY - relativeY) <= 1;
				if (echo) {
					lastPointerX = reportedX;
					lastPointerY = reportedY;
					hasPointer = true;
					break;
				}
				x = relativeX;
				y = relativeY;
				xcb_warp_pointer(connection, XCB_NONE, window, 0, 0, 0, 0, relativeX, relativeY);
				xcb_flush(connection);
			}
			Event event;
			event.kind = EventKind::MouseMove;
			event.mouseMove.x = x;
			event.mouseMove.y = y;
			event.mouseMove.dx = hasPointer ? reportedX - lastPointerX : 0;
			event.mouseMove.dy = hasPointer ? reportedY - lastPointerY : 0;
			// A flood guard: a pointer that is being warped can, in the worst case, produce events
			// faster than the host drains them. Dropping motion is the right answer - the newest
			// position is the one that matters - and it keeps the queue from growing without bound.
			if (ready.size() > 1024)
				break;
			event.mouseMove.modifiers = x11::modifiersFromState(motion.state);
			lastPointerX = x;
			lastPointerY = y;
			hasPointer = true;
			ready.push_back(event);
			break;
		}
		case XCB_BUTTON_PRESS:
			translateButton(reinterpret_cast<const xcb_button_press_event_t&>(raw), true, state);
			break;
		case XCB_BUTTON_RELEASE:
			translateButton(reinterpret_cast<const xcb_button_press_event_t&>(raw), false, state);
			break;
		case XCB_KEY_PRESS:
			translateKey(reinterpret_cast<const xcb_key_press_event_t&>(raw), true, state);
			break;
		case XCB_KEY_RELEASE:
			translateKey(reinterpret_cast<const xcb_key_press_event_t&>(raw), false, state);
			break;
		default:
			break;
	}
}

XcbWindow::XcbWindow(const WindowDescriptor& descriptor)
	: impl_(std::make_unique<Impl>()), state_(windowStateFrom(descriptor))
{
	int screenNumber = 0;
	impl_->connection = xcb_connect(nullptr, &screenNumber);
	if (impl_->connection == nullptr || xcb_connection_has_error(impl_->connection) != 0) {
		throw std::runtime_error(
			"Sph::XcbWindow: cannot connect to the X server (is DISPLAY set, and the server running?)");
	}
	// Walk the screen list to the one the connection selected; there is no accessor for it.
	const xcb_setup_t* setup = xcb_get_setup(impl_->connection);
	impl_->screen = nullptr;
	for (xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(setup); iterator.rem > 0;
	     xcb_screen_next(&iterator)) {
		if (screenNumber == 0) {
			impl_->screen = iterator.data;
			break;
		}
		--screenNumber;
	}
	if (impl_->screen == nullptr) {
		throw std::runtime_error("Sph::XcbWindow: the connection reported no screen");
	}
	// The same `Xft.dpi` hint the Xlib backend reads, through the root window's property.
	if (const std::optional<float> dpi = rootXftDpi(impl_->connection, impl_->screen->root)) {
		state_.scale = windowScaleFromXftDpi(*dpi);
	}

	const std::uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
	const std::uint32_t values[] = { impl_->screen->black_pixel, kEventMask };
	impl_->window = xcb_generate_id(impl_->connection);
	// `XCB_COPY_FROM_PARENT` for the depth and the visual: the drawable then uses the screen's
	// default visual, the one a GLX backend probes for its framebuffer configuration.
	xcb_create_window(impl_->connection, XCB_COPY_FROM_PARENT, impl_->window, impl_->screen->root,
			  state_.position.x >= 0 ? state_.position.x : 0,
			  state_.position.y >= 0 ? state_.position.y : 0,
			  static_cast<std::uint16_t>(state_.size.width > 0 ? state_.size.width : 1),
			  static_cast<std::uint16_t>(state_.size.height > 0 ? state_.size.height : 1),
			  0, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, mask, values);

	impl_->symbols = xcb_key_symbols_alloc(impl_->connection);
	impl_->wmProtocols = internAtom(impl_->connection, "WM_PROTOCOLS");
	impl_->wmDelete = internAtom(impl_->connection, "WM_DELETE_WINDOW");
	impl_->netWmState = internAtom(impl_->connection, "_NET_WM_STATE");
	impl_->netWmStateFullscreen = internAtom(impl_->connection, "_NET_WM_STATE_FULLSCREEN");
	impl_->wmTransientFor = internAtom(impl_->connection, "WM_TRANSIENT_FOR");
	impl_->netWmStateModal = internAtom(impl_->connection, "_NET_WM_STATE_MODAL");
	impl_->netWmName = internAtom(impl_->connection, "_NET_WM_NAME");
	impl_->utf8String = internAtom(impl_->connection, "UTF8_STRING");
	impl_->xdndAware = internAtom(impl_->connection, "XdndAware");
	impl_->xdndEnter = internAtom(impl_->connection, "XdndEnter");
	impl_->xdndPosition = internAtom(impl_->connection, "XdndPosition");
	impl_->xdndStatus = internAtom(impl_->connection, "XdndStatus");
	impl_->xdndLeave = internAtom(impl_->connection, "XdndLeave");
	impl_->xdndDrop = internAtom(impl_->connection, "XdndDrop");
	impl_->xdndFinished = internAtom(impl_->connection, "XdndFinished");
	impl_->xdndActionCopy = internAtom(impl_->connection, "XdndActionCopy");
	// `WM_PROTOCOLS` carries the close request, so the window manager asks instead of killing us.
	if (impl_->wmProtocols != XCB_ATOM_NONE && impl_->wmDelete != XCB_ATOM_NONE) {
		xcb_change_property(impl_->connection, XCB_PROP_MODE_REPLACE, impl_->window,
				    impl_->wmProtocols, XCB_ATOM_ATOM, 32, 1, &impl_->wmDelete);
	}
	if (impl_->xdndAware != XCB_ATOM_NONE) {
		const std::uint32_t xdndVersion = 5;
		xcb_change_property(impl_->connection, XCB_PROP_MODE_REPLACE, impl_->window,
			impl_->xdndAware, XCB_ATOM_ATOM, 32, 1, &xdndVersion);
	}
	setSizeHints(impl_->connection, impl_->window, state_);

	setTitle(descriptor.title);
	// The window must be mapped before the EWMH request; see the Xlib backend's note.
	if (state_.visible) {
		show();
	}
	if (state_.fullscreen) {
		setFullscreen(true);
	}
	xcb_flush(impl_->connection);
}

XcbWindow::~XcbWindow()
{
	if (impl_ == nullptr || impl_->connection == nullptr) {
		return;
	}
	if (impl_->symbols != nullptr) {
		xcb_key_symbols_free(impl_->symbols);
	}
	if (impl_->blankCursor != XCB_CURSOR_NONE) {
		xcb_free_cursor(impl_->connection, impl_->blankCursor);
	}
	if (impl_->window != XCB_WINDOW_NONE) {
		xcb_destroy_window(impl_->connection, impl_->window);
	}
	xcb_disconnect(impl_->connection);
}

const char* XcbWindow::backendName() const noexcept
{
	return "xcb";
}

Kld::WindowSystem XcbWindow::system() const noexcept
{
	return Kld::WindowSystem::Xcb;
}

bool XcbWindow::isValid() const noexcept
{
	return impl_ != nullptr && impl_->connection != nullptr
		&& xcb_connection_has_error(impl_->connection) == 0
		&& impl_->window != XCB_WINDOW_NONE;
}

Kld::SystemWindowInfo XcbWindow::nativeWindowInfo() const
{
	Kld::SystemWindowInfo info;
	if (!isValid()) {
		info.unsupportedReason = "the XCB window was not created";
		return info;
	}
	// The connection and the window id, exactly as an XCB-native renderer wants them:
	// `EGL_EXT_platform_xcb` takes the connection, `VK_KHR_xcb_surface` takes both. A GLX renderer
	// opens its own Xlib connection to the same server, which is its business and not this one's.
	info.system = Kld::WindowSystem::Xcb;
	info.display = impl_->connection;
	info.window = reinterpret_cast<void*>(static_cast<uintptr_t>(impl_->window));
	return info;
}

Extent XcbWindow::clientSize() const
{
	if (!isValid()) {
		return state_.size;
	}
	const xcb_get_geometry_cookie_t cookie = xcb_get_geometry(impl_->connection, impl_->window);
	xcb_get_geometry_reply_t* reply =
		xcb_get_geometry_reply(impl_->connection, cookie, nullptr);
	if (reply == nullptr) {
		return state_.size;
	}
	const Extent size { reply->width, reply->height };
	std::free(reply);
	return size;
}

WindowScale XcbWindow::scale() const
{
	return state_.scale;
}

void XcbWindow::resize(const Extent& size)
{
	if (!isValid()) {
		return;
	}
	state_.size = size;
	const std::uint32_t values[] = {
		static_cast<std::uint32_t>(size.width > 0 ? size.width : 1),
		static_cast<std::uint32_t>(size.height > 0 ? size.height : 1)
	};
	xcb_configure_window(impl_->connection, impl_->window,
			     XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, values);
	// The size hints travel with every resize: a window manager reads them on each configure.
	setSizeHints(impl_->connection, impl_->window, state_);
	xcb_flush(impl_->connection);
}

Position XcbWindow::position() const
{
	if (!isValid()) {
		return state_.position;
	}
	// X11 has no "where is my window": the answer is a coordinate translation against the root,
	// and unlike the geometry reply (whose `x`/`y` are relative to the parent, i.e. to a
	// reparenting window manager's frame) this one is absolute.
	const xcb_translate_coordinates_cookie_t cookie = xcb_translate_coordinates(
		impl_->connection, impl_->window, impl_->screen->root, 0, 0);
	xcb_translate_coordinates_reply_t* reply =
		xcb_translate_coordinates_reply(impl_->connection, cookie, nullptr);
	if (reply == nullptr) {
		return state_.position;
	}
	const Position position { reply->dst_x, reply->dst_y };
	std::free(reply);
	return position;
}

void XcbWindow::move(const Position& position)
{
	if (!isValid()) {
		return;
	}
	state_.position = position;
	const std::uint32_t values[] = { static_cast<std::uint32_t>(position.x),
					 static_cast<std::uint32_t>(position.y) };
	xcb_configure_window(impl_->connection, impl_->window,
			     XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, values);
	// A move the application asked for has to be claimed, or the window manager re-places it.
	setSizeHints(impl_->connection, impl_->window, state_);
	xcb_flush(impl_->connection);
}

void XcbWindow::setTitle(std::string_view title)
{
	if (!isValid()) {
		return;
	}
	state_.title.assign(title);
	xcb_change_property(impl_->connection, XCB_PROP_MODE_REPLACE, impl_->window,
			    XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
			    static_cast<std::uint32_t>(state_.title.size()), state_.title.c_str());
	if (impl_->netWmName != XCB_ATOM_NONE && impl_->utf8String != XCB_ATOM_NONE) {
		xcb_change_property(impl_->connection, XCB_PROP_MODE_REPLACE, impl_->window,
				    impl_->netWmName, impl_->utf8String, 8,
				    static_cast<std::uint32_t>(state_.title.size()),
				    state_.title.c_str());
	}
	xcb_flush(impl_->connection);
}

void XcbWindow::show()
{
	if (!isValid()) {
		return;
	}
	state_.visible = true;
	xcb_map_window(impl_->connection, impl_->window);
	xcb_flush(impl_->connection);
}

void XcbWindow::hide()
{
	if (!isValid()) {
		return;
	}
	state_.visible = false;
	xcb_unmap_window(impl_->connection, impl_->window);
	xcb_flush(impl_->connection);
}

bool XcbWindow::isVisible() const
{
	return state_.visible;
}

void XcbWindow::setFullscreen(bool fullscreen)
{
	if (!isValid()) {
		return;
	}
	state_.fullscreen = fullscreen;
	if (impl_->netWmState == XCB_ATOM_NONE || impl_->netWmStateFullscreen == XCB_ATOM_NONE) {
		return; // no EWMH atoms on this server: nothing to ask
	}
	// EWMH: a client message to the root, which a window manager with the substructure redirect
	// selected will act on. A bare X server selects none of it, so the request is simply not
	// answered and the size never changes - the same behaviour as the Xlib backend.
	xcb_client_message_event_t request {};
	request.response_type = XCB_CLIENT_MESSAGE;
	request.format = 32;
	request.window = impl_->window;
	request.type = impl_->netWmState;
	request.data.data32[0] = fullscreen ? 1 : 0; // _NET_WM_STATE_ADD / _NET_WM_STATE_REMOVE
	request.data.data32[1] = impl_->netWmStateFullscreen;
	request.data.data32[2] = 0;
	request.data.data32[3] = 1; // source indication: a normal application
	xcb_send_event(impl_->connection, 0, impl_->screen->root,
		       XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
		       reinterpret_cast<const char*>(&request));
	xcb_flush(impl_->connection);
}

bool XcbWindow::isFullscreen() const
{
	return state_.fullscreen;
}

Clipboard* XcbWindow::clipboard()
{
	if (!clipboard_)
		clipboard_ = std::make_unique<XcbClipboard>();
	return clipboard_.get();
}

bool XcbWindow::beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects)
{
	if (!clipboard_)
		clipboard_ = std::make_unique<XcbClipboard>();
	return clipboard_->beginDrag(payload, static_cast<std::uint8_t>(allowedEffects));
}


void XcbWindow::setOwner(Window* owner)
{
	state_.owner = owner;
	if (!isValid() || impl_->wmTransientFor == XCB_ATOM_NONE) {
		return;
	}
	xcb_window_t transient = XCB_WINDOW_NONE;
	if (owner != nullptr) {
		const Kld::SystemWindowInfo info = owner->nativeWindowInfo();
		if (info.window != nullptr) {
			transient = static_cast<xcb_window_t>(reinterpret_cast<std::uintptr_t>(info.window));
		}
	}
	if (transient != XCB_WINDOW_NONE) {
		xcb_change_property(impl_->connection, XCB_PROP_MODE_REPLACE, impl_->window,
			impl_->wmTransientFor, XCB_ATOM_WINDOW, 32, 1, &transient);
	} else {
		xcb_delete_property(impl_->connection, impl_->window, impl_->wmTransientFor);
	}
	xcb_flush(impl_->connection);
}

Window* XcbWindow::owner() const
{
	return state_.owner;
}

void XcbWindow::setModal(bool modal)
{
	state_.modal = modal;
	if (!isValid() || impl_->netWmState == XCB_ATOM_NONE || impl_->netWmStateModal == XCB_ATOM_NONE) {
		return;
	}
	std::vector<xcb_atom_t> states;
	const xcb_get_property_cookie_t cookie = xcb_get_property(impl_->connection, 0,
		impl_->window, impl_->netWmState, XCB_ATOM_ATOM, 0, 64);
	xcb_get_property_reply_t* reply = xcb_get_property_reply(impl_->connection, cookie, nullptr);
	if (reply != nullptr) {
		const int length = xcb_get_property_value_length(reply);
		const xcb_atom_t* atoms = static_cast<const xcb_atom_t*>(xcb_get_property_value(reply));
		const int count = length / static_cast<int>(sizeof(xcb_atom_t));
		for (int index = 0; atoms != nullptr && index < count; ++index) {
			if (atoms[index] != impl_->netWmStateModal) {
				states.push_back(atoms[index]);
			}
		}
		std::free(reply);
	}
	if (modal) {
		states.push_back(impl_->netWmStateModal);
	}
	xcb_change_property(impl_->connection, XCB_PROP_MODE_REPLACE, impl_->window, impl_->netWmState,
		XCB_ATOM_ATOM, 32, static_cast<std::uint32_t>(states.size()),
		states.empty() ? nullptr : states.data());
	xcb_flush(impl_->connection);
}

bool XcbWindow::isModal() const
{
	return state_.modal;
}

void XcbWindow::setCursorVisible(bool visible)
{
	if (!isValid()) {
		return;
	}
	state_.cursorVisible = visible;
	if (visible) {
		const std::uint32_t noCursor = XCB_CURSOR_NONE;
		xcb_change_window_attributes(impl_->connection, impl_->window, XCB_CW_CURSOR, &noCursor);
		xcb_flush(impl_->connection);
		return;
	}
	// X11 has no "hide the pointer": the way to hide it is to select an invisible cursor.
	if (impl_->blankCursor == XCB_CURSOR_NONE) {
		const xcb_pixmap_t pixmap = xcb_generate_id(impl_->connection);
		xcb_create_pixmap(impl_->connection, 1, pixmap, impl_->screen->root, 1, 1);
		impl_->blankCursor = xcb_generate_id(impl_->connection);
		xcb_create_cursor(impl_->connection, impl_->blankCursor, pixmap, pixmap, 0, 0, 0, 0, 0, 0,
				  0, 0);
		xcb_free_pixmap(impl_->connection, pixmap);
	}
	const std::uint32_t cursor = impl_->blankCursor;
	xcb_change_window_attributes(impl_->connection, impl_->window, XCB_CW_CURSOR, &cursor);
	xcb_flush(impl_->connection);
}

void XcbWindow::setRelativePointerMode(bool enabled)
{
	if (!isValid()) {
		return;
	}
	impl_->relativePointer = enabled;
	if (!enabled) {
		return;
	}
	// Re-centre from here on; the first warp also fixes where the deltas are measured from, so a
	// host that was reading absolute positions does not see one enormous jump across the window.
	auto* geometry = xcb_get_geometry_reply(impl_->connection,
			xcb_get_geometry(impl_->connection, impl_->window), nullptr);
	if (geometry == nullptr) {
		return;
	}
	impl_->relativeX = geometry->width / 2;
	impl_->relativeY = geometry->height / 2;
	std::free(geometry);
	impl_->hasPointer = false;
	xcb_warp_pointer(impl_->connection, XCB_NONE, impl_->window, 0, 0, 0, 0, impl_->relativeX,
			 impl_->relativeY);
	xcb_flush(impl_->connection);
}

void XcbWindow::setTextInputEnabled(bool enabled)
{
	state_.textInputEnabled = enabled;
}

bool XcbWindow::supportsTextComposition() const
{
	// XIM is an Xlib API and this backend deliberately does not link Xlib, so there is
	// no input context to compose with.
	return false;
}

void XcbWindow::injectEvent(const Event& event)
{
	impl_->ready.push_back(event);
}

bool XcbWindow::pollEvent(Event& event)
{
	if (clipboard_)
		clipboard_->pump();
	if (!isValid()) {
		return false;
	}
	if (impl_->ready.empty()) {
		impl_->pump(state_);
	}
	if (impl_->ready.empty()) {
		return false;
	}
	event = impl_->ready.front();
	impl_->ready.pop_front();
	return true;
}

void XcbWindow::waitForEvents(int timeoutMilliseconds)
{
	if (clipboard_)
		clipboard_->pump();
	if (!isValid()) {
		return;
	}
	if (!impl_->ready.empty()) {
		return;
	}
	if (timeoutMilliseconds < 0) {
		// Blocking: wait for one event and let pump() collect whatever came with it. The event is
		// translated by hand because `xcb_wait_for_event` already dequeued it.
		if (RawEvent raw { xcb_wait_for_event(impl_->connection) }) {
			impl_->translate(*raw, state_);
		}
		impl_->pump(state_);
		return;
	}
	pollfd descriptor {};
	descriptor.fd = xcb_get_file_descriptor(impl_->connection);
	descriptor.events = POLLIN;
	if (poll(&descriptor, 1, timeoutMilliseconds) > 0) {
		impl_->pump(state_);
	}
}

void XcbWindow::requestClose()
{
	if (!isValid()) {
		return;
	}
	state_.quitRequested = true;
	Event event;
	event.kind = EventKind::Quit;
	impl_->ready.push_back(event);
}

}
