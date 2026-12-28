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
#include "SphXcbXim.hpp"
#include "SphDisplayScale.hpp"
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <Sepha/Platform/SphX11Keysyms.hpp>
#include <Sepha/Platform/SphTextCompose.hpp>
#include <xcb/xcb.h>
#include <xcb/xcb_keysyms.h>
#if defined(MH_SEPHA_HAS_XCB_RANDR)
#include <xcb/randr.h>
#endif
#if defined(MH_SEPHA_HAS_XCB_XINPUT)
#include <xcb/xinput.h>
#endif
#if defined(MH_SEPHA_HAS_XCB_CURSOR)
#include <xcb/xcb_cursor.h>
#endif
#if defined(MH_SEPHA_HAS_XCB_RENDER)
#include <xcb/render.h>
#endif
#if defined(MH_SEPHA_HAS_XCB_XKB)
#define explicit xcb_explicit_field
#include <xcb/xkb.h>
#undef explicit
#endif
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
	| XCB_EVENT_MASK_FOCUS_CHANGE | XCB_EVENT_MASK_EXPOSURE
	| XCB_EVENT_MASK_PROPERTY_CHANGE | XCB_EVENT_MASK_VISIBILITY_CHANGE;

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
	/** @brief `_NET_WM_STATE_HIDDEN`, `_NET_WM_STATE_MAXIMIZED_{HORZ,VERT}` and bypass atom. */
	xcb_atom_t netWmStateHidden = XCB_ATOM_NONE;
	xcb_atom_t netWmStateMaxHorz = XCB_ATOM_NONE;
	xcb_atom_t netWmStateMaxVert = XCB_ATOM_NONE;
	xcb_atom_t netWmBypassCompositor = XCB_ATOM_NONE;
#if defined(MH_SEPHA_HAS_XCB_XKB)
	bool xkbAvailable = false;
	std::uint8_t xkbEventBase = 0;
	std::uint8_t lastXkbGroup = 0xFFu;
#endif
	/** @brief Queries the active XKB group name and emits `InputLanguageChanged` when it changes. */
	void refreshInputLanguage(WindowState& state, bool emitEvent);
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
	/** @brief Currently installed shape or custom hardware cursor; `XCB_CURSOR_NONE` means default. */
	xcb_cursor_t activeCursor = XCB_CURSOR_NONE;
#if defined(MH_SEPHA_HAS_XCB_CURSOR)
	/** @brief Lazily initialized xcb-cursor theme context. */
	xcb_cursor_context_t* cursorCtx = nullptr;
#endif
	/** @brief Applies either the blank cursor (hidden) or @ref activeCursor to @ref window. */
	void applyWindowCursor(const WindowState& state);
	/** @brief Replaces @ref activeCursor, freeing any previous cursor. */
	void replaceActiveCursor(xcb_cursor_t cursor);
	/** @brief Translated events waiting for the host. */
	std::deque<Event> ready;
	/** @brief Dead-key composition used when XIM is not available. */
	TextCompose compose;
	/** @brief Pointer to the owning window's state for XIM callbacks. */
	WindowState* statePtr = nullptr;
	/** @brief Screen index the connection was opened on (XIM needs it). */
	int screenNumber = 0;
#if defined(MH_SEPHA_HAS_IMDKIT)
	/** @brief The XIM client, created once the window id exists. */
	std::unique_ptr<XcbXim> xim;
#endif
	/** @brief Creates the XIM client and wires commit/preedit to the event queue. */
	void ensureXim();
	/** @brief Queues one `Text` event per UTF-8 code point of @p utf8. */
	void queueText(std::string_view utf8);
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
	/** @brief True while `xcb_grab_pointer` confines the pointer to @ref window. */
	bool pointerGrabbed = false;
	/** @brief True while `XCB_INPUT_XI_EVENT_MASK_RAW_MOTION` is selected on the root window. */
	bool xiRawMotionSelected = false;
	/** @brief True while the window has keyboard focus. */
	bool focused = true;
	/** @brief Accumulates fractional XI2 raw deltas into integer steps without drift. */
	RelativePointerAccumulator rawAccumulator;
	/** @brief The point the pointer is warped back to while relative mode is on. */
	int relativeX = 0;
	/** @brief See @ref relativeX. */
	int relativeY = 0;
	/** @brief True when a deferred pointer re-center warp should run after draining @ref pump. */
	bool pendingPointerWarp = false;
	/** @brief Lazily creates and returns the 1x1 invisible cursor. */
	xcb_cursor_t ensureBlankCursor();
	/** @brief Selects or deselects `RAW_MOTION` on the root window. */
	void selectRawMotion(bool enabled);
	/** @brief Acquires pointer confinement and raw motion when relative mode is active. */
	void acquirePointerCapture(const WindowState& state);
	/** @brief Releases pointer confinement and raw motion. */
	void releasePointerCapture();
	/** @brief Appends or coalesces a consecutive relative `MouseMove` event into @ref ready. */
	void pushRelativeMouseMove(const Event& event);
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
#if defined(MH_SEPHA_HAS_XCB_RANDR)
	/** @brief True when the connection's RandR extension is available. */
	bool randrAvailable = false;
	/** @brief Event type base of RandR events. */
	std::uint8_t randrEventBase = 0;
#endif
	/** @brief Recomputes the monitor-local scale and emits `ScaleChanged` when it moves. */
	void refreshMonitorScale(WindowState& state);
#if defined(MH_SEPHA_HAS_XCB_XINPUT)
	/** @brief True when XInput2 touch events were selected. */
	bool xiTouch = false;
	/** @brief XInput extension major opcode, for generic event dispatch. */
	std::uint8_t xiOpcode = 0;
#endif

	/** @brief Appends every event the server has already queued. */
	void pump(WindowState& state);
	/** @brief Filters one raw event through XIM (when active) before translating it. */
	void handleRawEvent(xcb_generic_event_t& raw, WindowState& state);
	/** @brief Translates one raw event into zero, one or two Sepha events. */
	void translate(const xcb_generic_event_t& raw, WindowState& state);
	/** @brief Translates a key press or release, including the text it would insert. */
	void translateKey(const xcb_key_press_event_t& event, bool pressed, WindowState& state,
			  bool fromXimForward = false);
	/** @brief Appends one pre-edit event, truncated on a UTF-8 boundary. */
	void emitPreeditString(std::string_view text, std::int32_t caret);
	/** @brief Translates a button press or release, including the wheel. */
	void translateButton(const xcb_button_press_event_t& event, bool pressed, WindowState& state);
};

void XcbWindow::Impl::pushRelativeMouseMove(const Event& event)
{
	if (!ready.empty() && ready.back().kind == EventKind::MouseMove
	    && ready.back().mouseMove.raw == event.mouseMove.raw) {
		MouseMoveEvent& tail = ready.back().mouseMove;
		tail.x = event.mouseMove.x;
		tail.y = event.mouseMove.y;
		tail.dx += event.mouseMove.dx;
		tail.dy += event.mouseMove.dy;
		tail.rawDx += event.mouseMove.rawDx;
		tail.rawDy += event.mouseMove.rawDy;
		tail.modifiers = event.mouseMove.modifiers;
		return;
	}
	if (ready.size() <= 1024) {
		ready.push_back(event);
	}
}

void XcbWindow::Impl::handleRawEvent(xcb_generic_event_t& raw, WindowState& state)
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (xim && xim->isValid()) {
		// The input method sees every event first; a consumed event (an XIM protocol reply,
		// a trigger key, or an edit to the pre-edit) never reaches the key translation.
		if (xim->filterEvent(&raw)) {
			return;
		}
		const std::uint8_t type = raw.response_type & 0x7fu;
		// Only forward keys when the IM server actually opened and created an input context.
		// Unconsumed keys bounce back through `callbacks.forward` with `fromXimForward = true`.
		if (xim->isConnected() && state.textInputEnabled
		    && (type == XCB_KEY_PRESS || type == XCB_KEY_RELEASE)) {
			if (xim->forwardEvent(&raw)) {
				return;
			}
		}
	}
#endif
	translate(raw, state);
}

void XcbWindow::Impl::pump(WindowState& state)
{
	constexpr int kMaxEventsPerPump = 4096;
	int processed = 0;
	while (processed < kMaxEventsPerPump) {
		RawEvent raw { xcb_poll_for_event(connection) };
		if (!raw) {
			break;
		}
		++processed;
		handleRawEvent(*raw, state);
	}
	if (pendingPointerWarp && relativePointer && (focused || pointerGrabbed)) {
		pendingPointerWarp = false;
		lastPointerX = relativeX;
		lastPointerY = relativeY;
		hasPointer = true;
		xcb_warp_pointer(connection, XCB_NONE, window, 0, 0, 0, 0, relativeX, relativeY);
		xcb_flush(connection);
	}
}

void XcbWindow::Impl::ensureXim()
{
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (xim || connection == nullptr || window == XCB_WINDOW_NONE) {
		return;
	}
	XcbXim::Callbacks callbacks;
	callbacks.commit = [this](std::string_view utf8) {
		if (statePtr != nullptr && statePtr->textInputEnabled) {
			queueText(utf8);
		}
	};
	callbacks.preedit = [this](std::string_view utf8, std::int32_t caret) {
		if (statePtr != nullptr && statePtr->textInputEnabled) {
			emitPreeditString(utf8, caret);
		}
	};
	callbacks.forward = [this](const void* rawKey) {
		if (rawKey == nullptr || statePtr == nullptr) {
			return;
		}
		const auto* key = static_cast<const xcb_key_press_event_t*>(rawKey);
		const std::uint8_t type = key->response_type & 0x7fu;
		if (type == XCB_KEY_PRESS || type == XCB_KEY_RELEASE) {
			translateKey(*key, type == XCB_KEY_PRESS, *statePtr, true);
		}
	};
	xim = XcbXim::create(connection, screenNumber, window, std::move(callbacks));
#endif
}

void XcbWindow::Impl::queueText(std::string_view utf8)
{
	std::size_t offset = 0;
	while (offset < utf8.size()) {
		const unsigned char lead = static_cast<unsigned char>(utf8[offset]);
		std::size_t length = 1;
		if ((lead & 0x80u) == 0)
			length = 1;
		else if ((lead & 0xE0u) == 0xC0u)
			length = 2;
		else if ((lead & 0xF0u) == 0xE0u)
			length = 3;
		else if ((lead & 0xF8u) == 0xF0u)
			length = 4;
		if (offset + length > utf8.size())
			length = utf8.size() - offset;
		if (length > maxTextBytes)
			length = maxTextBytes;
		// Filter out C0 control characters and DEL while keeping printable UTF-8 intact.
		if (length == 1 && (lead < 0x20u || lead == 0x7fu)) {
			offset += length;
			continue;
		}
		Event event;
		event.kind = EventKind::Text;
		std::memcpy(event.text.text, utf8.data() + offset, length);
		event.text.text[length] = '\0';
		event.text.length = static_cast<std::uint8_t>(length);
		ready.push_back(event);
		offset += length;
	}
}

void XcbWindow::Impl::refreshMonitorScale(WindowState& state)
{
#if defined(MH_SEPHA_HAS_XCB_RANDR)
	if (!randrAvailable || connection == nullptr || screen == nullptr
	    || window == XCB_WINDOW_NONE) {
		return;
	}
	const xcb_randr_get_monitors_cookie_t cookie =
		xcb_randr_get_monitors(connection, screen->root, 1);
	xcb_randr_get_monitors_reply_t* reply =
		xcb_randr_get_monitors_reply(connection, cookie, nullptr);
	if (reply == nullptr) {
		return;
	}
	int rootX = 0;
	int rootY = 0;
	xcb_translate_coordinates_reply_t* translated = xcb_translate_coordinates_reply(
		connection, xcb_translate_coordinates(connection, window, screen->root, 0, 0),
		nullptr);
	if (translated != nullptr) {
		rootX = translated->dst_x;
		rootY = translated->dst_y;
		std::free(translated);
	}
	const xcb_randr_monitor_info_t* chosen = nullptr;
	xcb_randr_monitor_info_iterator_t iterator =
		xcb_randr_get_monitors_monitors_iterator(reply);
	while (iterator.rem > 0) {
		const xcb_randr_monitor_info_t* monitor = iterator.data;
		if (chosen == nullptr) {
			chosen = monitor;
		}
		const int x = monitor->x;
		const int y = monitor->y;
		const int width = monitor->width;
		const int height = monitor->height;
		if (rootX >= x && rootX < x + width && rootY >= y && rootY < y + height) {
			chosen = monitor;
			break;
		}
		xcb_randr_monitor_info_next(&iterator);
	}
	if (chosen == nullptr) {
		std::free(reply);
		return;
	}
	const WindowScale next = windowScaleFromMonitorSize(
		static_cast<int>(chosen->width),
		static_cast<int>(chosen->width_in_millimeters), state.scale);
	std::free(reply);
	if (next.device != state.scale.device) {
		state.scale = next;
		Event event;
		event.kind = EventKind::Window;
		event.window.kind = WindowEventKind::ScaleChanged;
		event.window.scale = next;
		ready.push_back(event);
	}
#else
	(void)state;
#endif
}

void XcbWindow::Impl::translateKey(const xcb_key_press_event_t& event, bool pressed,
				  WindowState& state, bool fromXimForward)
{
	// With detectable auto-repeat (which XCB servers implement the same way) a held key sends
	// repeated presses and no releases, so a repeat is "the previous key event was a press of
	// this same keycode".
	// xcb calls the keycode `detail`; Xlib calls it `keycode`, and this is the same number.
	const bool repeated = pressed && lastWasPress && lastKeycode == event.detail;
	lastKeycode = event.detail;
	lastWasPress = pressed;

	const KeyModifiers modifiers = x11::modifiersFromState(event.state);
	const int group = static_cast<int>((event.state >> 13) & 3u);
	const int groupCol = group * 2;
	const bool shiftHeld = (event.state & x11::shiftMask) != 0;
	const bool lockHeld = (event.state & x11::lockMask) != 0;
	const bool altGrHeld = (event.state & x11::mod5Mask) != 0;

	const auto lookupKeysym = [&](int col) -> xcb_keysym_t {
		return symbols != nullptr
			? xcb_key_symbols_get_keysym(symbols, event.detail, col)
			: XCB_NO_SYMBOL;
	};
	xcb_keysym_t unshifted = lookupKeysym(groupCol);
	if (unshifted == XCB_NO_SYMBOL && groupCol != 0) {
		unshifted = lookupKeysym(0);
	}
	bool isAlpha = false;
#if defined(MH_SEPHA_HAS_XKBCOMMON)
	isAlpha = unshifted != XCB_NO_SYMBOL
		&& xkb_keysym_to_upper(static_cast<xkb_keysym_t>(unshifted))
			!= xkb_keysym_to_lower(static_cast<xkb_keysym_t>(unshifted));
#else
	isAlpha = (unshifted >= 'a' && unshifted <= 'z') || (unshifted >= 'A' && unshifted <= 'Z');
#endif
	// Caps Lock only inverts the shift level on alphabetic keys.
	const bool shifted = isAlpha ? (shiftHeld != lockHeld) : shiftHeld;
	xcb_keysym_t keysym = XCB_NO_SYMBOL;
	if (altGrHeld) {
		keysym = lookupKeysym(4 + (shifted ? 1 : 0));
	}
	if (keysym == XCB_NO_SYMBOL) {
		keysym = lookupKeysym(groupCol + (shifted ? 1 : 0));
	}
	if (keysym == XCB_NO_SYMBOL && shifted) {
		keysym = lookupKeysym(groupCol);
	}
	if (keysym == XCB_NO_SYMBOL) {
		keysym = unshifted;
	}
	x11::X11KeyTranslation key = x11::translateKeysym(static_cast<std::uint32_t>(keysym));
#if defined(MH_SEPHA_HAS_XKBCOMMON)
	// Handle non-Latin-1 keysyms (e.g. Hungarian Latin-2 ő/ű) through xkbcommon.
	if (key.text == 0 && key.code == KeyCode::Unknown && keysym != XCB_NO_SYMBOL) {
		const std::uint32_t cp = xkb_keysym_to_utf32(static_cast<xkb_keysym_t>(keysym));
		if (cp >= 0x20u && cp != 0x7fu) {
			key.text = static_cast<char32_t>(cp);
			const std::uint32_t lower = xkb_keysym_to_utf32(
				xkb_keysym_to_lower(static_cast<xkb_keysym_t>(keysym)));
			key.character = static_cast<char32_t>(lower != 0 ? lower : cp);
		}
	}
#endif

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
	if (!pressed || x11::chordConsumesText(modifiers) || !state.textInputEnabled) {
		return;
	}
#if defined(MH_SEPHA_HAS_IMDKIT)
	// Only suppress local compose/keysym text when an IM server is actually connected and this
	// key was not already bounced back via `forward_event`.
	if (!fromXimForward && xim && xim->isConnected()) {
		return;
	}
#else
	(void)fromXimForward;
#endif
	if (compose.available()) {
		const ComposeStatus status = compose.feed(static_cast<std::uint32_t>(keysym));
		if (status == ComposeStatus::Composing) {
			emitPreeditString(compose.preedit(),
					  static_cast<std::int32_t>(compose.preedit().size()));
			return;
		}
		if (status == ComposeStatus::Composed) {
			emitPreeditString({}, -1);
			const std::string_view result = compose.committed();
			TextEvent composed;
			composed.length = static_cast<std::uint8_t>(
				std::min<std::size_t>(result.size(), maxTextBytes));
			if (composed.length > 0) {
				std::memcpy(composed.text, result.data(), composed.length);
				Event composedEvent;
				composedEvent.kind = EventKind::Text;
				composedEvent.text = composed;
				ready.push_back(composedEvent);
			}
			return;
		}
		if (status == ComposeStatus::Cancelled) {
			emitPreeditString({}, -1);
			return;
		}
	}
	if (key.text == 0) {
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

void XcbWindow::Impl::emitPreeditString(std::string_view text, std::int32_t caret)
{
	Event event;
	event.kind = EventKind::TextEditing;
	std::size_t length = text.size();
	if (length > maxTextBytes) {
		length = maxTextBytes;
		while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xc0u) == 0x80u) {
			--length;
		}
	}
	if (length > 0) {
		std::memcpy(event.textEditing.text, text.data(), length);
	}
	event.textEditing.length = static_cast<std::uint8_t>(length);
	event.textEditing.cursor = caret;
	ready.push_back(event);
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
	click.mouseButton.button = x11::mouseButtonFromNumber(button);
	click.mouseButton.pressed = pressed;
	click.mouseButton.clicks = clickCount == 0 ? 1 : clickCount;
	click.mouseButton.modifiers = modifiers;
	ready.push_back(click);
}

void XcbWindow::Impl::translate(const xcb_generic_event_t& raw, WindowState& state)
{
	// The high bit is the "this was sent by another client" flag, not part of the type.
	const int type = raw.response_type & 0x7f;
#if defined(MH_SEPHA_HAS_XCB_XINPUT)
	if (xiTouch && type == XCB_GE_GENERIC) {
		const auto& generic = reinterpret_cast<const xcb_ge_generic_event_t&>(raw);
		if (generic.extension == xiOpcode) {
			if (generic.event_type == XCB_INPUT_TOUCH_BEGIN
			    || generic.event_type == XCB_INPUT_TOUCH_UPDATE
			    || generic.event_type == XCB_INPUT_TOUCH_END) {
				const auto& touch =
					reinterpret_cast<const xcb_input_touch_begin_event_t&>(raw);
				Event event;
				event.kind = EventKind::Touch;
				event.touch.id = static_cast<std::uint32_t>(touch.detail);
				event.touch.x = static_cast<int>(
					static_cast<double>(touch.event_x) / 65536.0);
				event.touch.y = static_cast<int>(
					static_cast<double>(touch.event_y) / 65536.0);
				event.touch.phase = generic.event_type == XCB_INPUT_TOUCH_BEGIN
					? TouchPhase::Began
					: (generic.event_type == XCB_INPUT_TOUCH_END
						   ? TouchPhase::Ended : TouchPhase::Moved);
				event.touch.modifiers = x11::modifiersFromState(
					static_cast<unsigned>(touch.mods.effective));
				ready.push_back(event);
			} else if (generic.event_type == XCB_INPUT_RAW_MOTION
				   && relativePointer && (focused || pointerGrabbed)) {
				const auto* rawEv =
					reinterpret_cast<const xcb_input_raw_motion_event_t*>(&raw);
				const std::uint32_t* maskPtr =
					xcb_input_raw_button_press_valuator_mask(
						reinterpret_cast<const xcb_input_raw_button_press_event_t*>(rawEv));
				const xcb_input_fp3232_t* values =
					xcb_input_raw_button_press_axisvalues_raw(
						reinterpret_cast<const xcb_input_raw_button_press_event_t*>(rawEv));
				const int maskBytes = rawEv->valuators_len * 4;
				const int axisValueCount = xcb_input_raw_button_press_axisvalues_raw_length(
					reinterpret_cast<const xcb_input_raw_button_press_event_t*>(rawEv));
				double rawDx = 0.0;
				double rawDy = 0.0;
				if (maskPtr != nullptr && values != nullptr && axisValueCount > 0) {
					const auto* maskBytesPtr = reinterpret_cast<const std::uint8_t*>(maskPtr);
					int valIndex = 0;
					for (int axis = 0; axis < maskBytes * 8 && valIndex < axisValueCount; ++axis) {
						if ((maskBytesPtr[axis / 8] & (1u << (axis % 8))) == 0) {
							continue;
						}
						const xcb_input_fp3232_t v = values[valIndex++];
						const double d = static_cast<double>(v.integral)
							+ static_cast<double>(v.frac) / 4294967296.0;
						if (axis == 0) {
							rawDx = d;
						} else if (axis == 1) {
							rawDy = d;
						}
					}
				}
				const RelativePointerAccumulator::Delta delta = rawAccumulator.push(rawDx, rawDy);
				if (delta.rawDx != 0.0f || delta.rawDy != 0.0f || delta.dx != 0 || delta.dy != 0) {
					Event event;
					event.kind = EventKind::MouseMove;
					event.mouseMove.x = relativeX;
					event.mouseMove.y = relativeY;
					event.mouseMove.dx = delta.dx;
					event.mouseMove.dy = delta.dy;
					event.mouseMove.rawDx = delta.rawDx;
					event.mouseMove.rawDy = delta.rawDy;
					event.mouseMove.raw = true;
					pushRelativeMouseMove(event);
				}
			}
			return;
		}
	}
#endif
#if defined(MH_SEPHA_HAS_XCB_XKB)
	if (xkbAvailable && type == xkbEventBase) {
		const std::uint8_t xkbType = raw.pad0;
		if (xkbType == XCB_XKB_STATE_NOTIFY) {
			const auto& stateEv = reinterpret_cast<const xcb_xkb_state_notify_event_t&>(raw);
			if ((stateEv.changed & XCB_XKB_STATE_PART_GROUP_STATE) != 0
			    && stateEv.group != lastXkbGroup) {
				refreshInputLanguage(state, true);
			}
		} else if (xkbType == XCB_XKB_NAMES_NOTIFY) {
			refreshInputLanguage(state, true);
		}
		return;
	}
#endif
#if defined(MH_SEPHA_HAS_XCB_RANDR)
	if (randrAvailable && type == randrEventBase + XCB_RANDR_SCREEN_CHANGE_NOTIFY) {
		refreshMonitorScale(state);
		return;
	}
#endif
	switch (type) {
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
			const Extent nextSize { configure.width, configure.height };
			const Position nextPos { configure.x, configure.y };
			const bool sizeChanged = (nextSize.width != state.size.width || nextSize.height != state.size.height);
			const bool posChanged = (nextPos.x != state.position.x || nextPos.y != state.position.y);
			state.size = nextSize;
			state.position = nextPos;
			if (state.size.width > 0 && state.size.height > 0) {
				relativeX = state.size.width / 2;
				relativeY = state.size.height / 2;
			}
			if (sizeChanged) {
				Event event;
				event.kind = EventKind::Window;
				event.window.kind = WindowEventKind::Resized;
				event.window.size = state.size;
				event.window.position = state.position;
				ready.push_back(event);
			} else if (posChanged) {
				Event event;
				event.kind = EventKind::Window;
				event.window.kind = WindowEventKind::Moved;
				event.window.size = state.size;
				event.window.position = state.position;
				ready.push_back(event);
			}
			if (sizeChanged || posChanged) {
				refreshMonitorScale(state);
			}
			break;
		}
		case XCB_PROPERTY_NOTIFY: {
			const auto& prop = reinterpret_cast<const xcb_property_notify_event_t&>(raw);
			if (prop.atom == netWmState && netWmState != XCB_ATOM_NONE) {
				bool nextHidden = false;
				bool nextMaxHorz = false;
				bool nextMaxVert = false;
				const xcb_get_property_cookie_t cookie = xcb_get_property(connection, 0,
					window, netWmState, XCB_ATOM_ATOM, 0, 64);
				xcb_get_property_reply_t* reply = xcb_get_property_reply(connection, cookie, nullptr);
				if (reply != nullptr) {
					const int count = xcb_get_property_value_length(reply) / static_cast<int>(sizeof(xcb_atom_t));
					const auto* atoms = static_cast<const xcb_atom_t*>(xcb_get_property_value(reply));
					for (int i = 0; atoms != nullptr && i < count; ++i) {
						if (atoms[i] == netWmStateHidden) nextHidden = true;
						if (atoms[i] == netWmStateMaxHorz) nextMaxHorz = true;
						if (atoms[i] == netWmStateMaxVert) nextMaxVert = true;
					}
					std::free(reply);
				}
				const bool nextMaximized = nextMaxHorz && nextMaxVert;
				if (nextHidden != state.minimized) {
					state.minimized = nextHidden;
					Event ev;
					ev.kind = EventKind::Window;
					ev.window.kind = nextHidden ? WindowEventKind::Minimized : WindowEventKind::Restored;
					ready.push_back(ev);
				}
				if (nextMaximized != state.maximized) {
					state.maximized = nextMaximized;
					Event ev;
					ev.kind = EventKind::Window;
					ev.window.kind = nextMaximized ? WindowEventKind::Maximized : WindowEventKind::Restored;
					ready.push_back(ev);
				}
			}
			break;
		}
		case XCB_VISIBILITY_NOTIFY: {
			const auto& vis = reinterpret_cast<const xcb_visibility_notify_event_t&>(raw);
			const bool nextOccluded = (vis.state == XCB_VISIBILITY_FULLY_OBSCURED);
			if (nextOccluded != state.occluded) {
				state.occluded = nextOccluded;
				Event ev;
				ev.kind = EventKind::Window;
				ev.window.kind = WindowEventKind::Occluded;
				ev.window.occluded = nextOccluded;
				ready.push_back(ev);
			}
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
			const auto& focus = reinterpret_cast<const xcb_focus_in_event_t&>(raw);
			if (focus.mode == XCB_NOTIFY_MODE_GRAB || focus.mode == XCB_NOTIFY_MODE_UNGRAB
			    || focus.detail == XCB_NOTIFY_DETAIL_POINTER) {
				break;
			}
			focused = true;
			state.focused = true;
			if (relativePointer) {
				acquirePointerCapture(state);
			}
#if defined(MH_SEPHA_HAS_IMDKIT)
			if (xim) {
				xim->setFocus(state.textInputEnabled);
			}
#endif
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::FocusGained;
			ready.push_back(event);
			break;
		}
		case XCB_FOCUS_OUT: {
			const auto& focus = reinterpret_cast<const xcb_focus_out_event_t&>(raw);
			if (focus.mode == XCB_NOTIFY_MODE_GRAB || focus.mode == XCB_NOTIFY_MODE_UNGRAB
			    || focus.detail == XCB_NOTIFY_DETAIL_POINTER) {
				break;
			}
			focused = false;
			state.focused = false;
			if (relativePointer) {
				releasePointerCapture();
			}
#if defined(MH_SEPHA_HAS_IMDKIT)
			if (xim) {
				xim->setFocus(false);
			}
#endif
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
				const bool echo = std::abs(reportedX - relativeX) <= 1 && std::abs(reportedY - relativeY) <= 1;
				if (echo) {
					lastPointerX = reportedX;
					lastPointerY = reportedY;
					hasPointer = true;
					break;
				}
				if (xiRawMotionSelected && pointerGrabbed) {
					const int marginX = std::max(32, state.size.width / 4);
					const int marginY = std::max(32, state.size.height / 4);
					if (std::abs(reportedX - relativeX) > marginX
					    || std::abs(reportedY - relativeY) > marginY) {
						pendingPointerWarp = true;
					}
					lastPointerX = reportedX;
					lastPointerY = reportedY;
					hasPointer = true;
					break;
				}
				Event event;
				event.kind = EventKind::MouseMove;
				event.mouseMove.x = relativeX;
				event.mouseMove.y = relativeY;
				event.mouseMove.dx = hasPointer ? reportedX - lastPointerX : 0;
				event.mouseMove.dy = hasPointer ? reportedY - lastPointerY : 0;
				event.mouseMove.modifiers = x11::modifiersFromState(motion.state);
				lastPointerX = reportedX;
				lastPointerY = reportedY;
				hasPointer = true;
				pendingPointerWarp = true;
				pushRelativeMouseMove(event);
				break;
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
	impl_->statePtr = &state_;
	int screenNumber = 0;
	impl_->connection = xcb_connect(nullptr, &screenNumber);
	impl_->screenNumber = screenNumber;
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

	impl_->ensureXim();
	impl_->symbols = xcb_key_symbols_alloc(impl_->connection);
	impl_->wmProtocols = internAtom(impl_->connection, "WM_PROTOCOLS");
	impl_->wmDelete = internAtom(impl_->connection, "WM_DELETE_WINDOW");
	impl_->netWmState = internAtom(impl_->connection, "_NET_WM_STATE");
	impl_->netWmStateFullscreen = internAtom(impl_->connection, "_NET_WM_STATE_FULLSCREEN");
	impl_->netWmStateHidden = internAtom(impl_->connection, "_NET_WM_STATE_HIDDEN");
	impl_->netWmStateMaxHorz = internAtom(impl_->connection, "_NET_WM_STATE_MAXIMIZED_HORZ");
	impl_->netWmStateMaxVert = internAtom(impl_->connection, "_NET_WM_STATE_MAXIMIZED_VERT");
	impl_->netWmBypassCompositor = internAtom(impl_->connection, "_NET_WM_BYPASS_COMPOSITOR");
#if defined(MH_SEPHA_HAS_XCB_XKB)
	if (const xcb_query_extension_reply_t* xkbExt =
			xcb_get_extension_data(impl_->connection, &xcb_xkb_id);
		xkbExt != nullptr && xkbExt->present != 0) {
		xcb_xkb_use_extension_reply_t* reply = xcb_xkb_use_extension_reply(
			impl_->connection,
			xcb_xkb_use_extension(impl_->connection, XCB_XKB_MAJOR_VERSION, XCB_XKB_MINOR_VERSION),
			nullptr);
		if (reply != nullptr && reply->supported != 0) {
			impl_->xkbAvailable = true;
			impl_->xkbEventBase = xkbExt->first_event;
			const std::uint16_t mask = XCB_XKB_EVENT_TYPE_STATE_NOTIFY | XCB_XKB_EVENT_TYPE_NAMES_NOTIFY;
			xcb_xkb_select_events_details_t details {};
			details.affectState = XCB_XKB_STATE_PART_GROUP_STATE;
			details.stateDetails = XCB_XKB_STATE_PART_GROUP_STATE;
			details.affectNames = XCB_XKB_NAME_DETAIL_GROUP_NAMES;
			details.namesDetails = XCB_XKB_NAME_DETAIL_GROUP_NAMES;
			xcb_xkb_select_events_aux(impl_->connection, XCB_XKB_ID_USE_CORE_KBD,
				mask, 0, 0, 0, 0, &details);
			impl_->refreshInputLanguage(state_, false);
		}
		if (reply != nullptr) std::free(reply);
	}
#endif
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

#if defined(MH_SEPHA_HAS_XCB_RANDR)
	const xcb_query_extension_reply_t* extension =
		xcb_get_extension_data(impl_->connection, &xcb_randr_id);
	if (extension != nullptr && extension->present != 0) {
		impl_->randrAvailable = true;
		impl_->randrEventBase = extension->first_event;
		xcb_randr_select_input(impl_->connection, impl_->screen->root,
				       XCB_RANDR_SCREEN_CHANGE_NOTIFY);
	}
#endif
#if defined(MH_SEPHA_HAS_XCB_XINPUT)
	const xcb_query_extension_reply_t* inputExtension =
		xcb_get_extension_data(impl_->connection, &xcb_input_id);
	if (inputExtension != nullptr && inputExtension->present != 0) {
		xcb_input_xi_query_version_reply_t* version = xcb_input_xi_query_version_reply(
			impl_->connection, xcb_input_xi_query_version(impl_->connection, 2, 2),
			nullptr);
		if (version != nullptr
		    && (version->major_version > 2
			|| (version->major_version == 2 && version->minor_version >= 2))) {
			struct {
				xcb_input_event_mask_t head;
				std::uint32_t bits;
			} mask {};
			mask.head.deviceid = XCB_INPUT_DEVICE_ALL;
			mask.head.mask_len = 1;
			mask.bits = static_cast<std::uint32_t>(
				XCB_INPUT_XI_EVENT_MASK_TOUCH_BEGIN
				| XCB_INPUT_XI_EVENT_MASK_TOUCH_UPDATE
				| XCB_INPUT_XI_EVENT_MASK_TOUCH_END);
			xcb_input_xi_select_events(impl_->connection, impl_->window, 1,
						   &mask.head);
			impl_->xiTouch = true;
			impl_->xiOpcode = inputExtension->major_opcode;
		}
		if (version != nullptr) {
			std::free(version);
		}
	}
#endif

	setTitle(descriptor.title);
	// The window must be mapped before the EWMH request; see the Xlib backend's note.
	if (state_.visible) {
		show();
	}
	if (state_.fullscreen) {
		setFullscreen(true);
	}
	impl_->refreshMonitorScale(state_);
	xcb_flush(impl_->connection);
}

XcbWindow::~XcbWindow()
{
	if (impl_ == nullptr || impl_->connection == nullptr) {
		return;
	}
	impl_->releasePointerCapture();
#if defined(MH_SEPHA_HAS_IMDKIT)
	// Tear down the XIM client while the window and XCB connection are still alive.
	impl_->xim.reset();
#endif
	if (impl_->symbols != nullptr) {
		xcb_key_symbols_free(impl_->symbols);
	}
	if (impl_->activeCursor != XCB_CURSOR_NONE) {
		xcb_free_cursor(impl_->connection, impl_->activeCursor);
	}
#if defined(MH_SEPHA_HAS_XCB_CURSOR)
	if (impl_->cursorCtx != nullptr) {
		xcb_cursor_context_free(impl_->cursorCtx);
	}
#endif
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

void XcbWindow::Impl::refreshInputLanguage(WindowState& state, bool emitEvent)
{
#if defined(MH_SEPHA_HAS_XCB_XKB)
	if (!xkbAvailable || connection == nullptr) {
		return;
	}
	xcb_xkb_get_state_reply_t* stateReply = xcb_xkb_get_state_reply(
		connection, xcb_xkb_get_state(connection, XCB_XKB_ID_USE_CORE_KBD), nullptr);
	if (stateReply == nullptr) {
		return;
	}
	const std::uint8_t group = stateReply->group;
	std::free(stateReply);
	lastXkbGroup = group;

	xcb_xkb_get_names_reply_t* namesReply = xcb_xkb_get_names_reply(
		connection,
		xcb_xkb_get_names(connection, XCB_XKB_ID_USE_CORE_KBD, XCB_XKB_NAME_DETAIL_GROUP_NAMES),
		nullptr);
	if (namesReply == nullptr) {
		return;
	}
	xcb_xkb_get_names_value_list_t list {};
	xcb_xkb_get_names_value_list_unpack(
		xcb_xkb_get_names_value_list(namesReply),
		namesReply->nTypes, namesReply->indicators, namesReply->virtualMods,
		namesReply->groupNames, namesReply->nKeys, namesReply->nKeyAliases,
		namesReply->nRadioGroups, namesReply->which, &list);
	const xcb_atom_t groupAtom = (list.groups != nullptr && group < 4)
		? list.groups[group] : static_cast<xcb_atom_t>(XCB_ATOM_NONE);
	std::string nextTag;
	if (groupAtom != XCB_ATOM_NONE) {
		xcb_get_atom_name_reply_t* atomReply = xcb_get_atom_name_reply(
			connection, xcb_get_atom_name(connection, groupAtom), nullptr);
		if (atomReply != nullptr) {
			const int len = xcb_get_atom_name_name_length(atomReply);
			const char* text = xcb_get_atom_name_name(atomReply);
			if (text != nullptr && len > 0) {
				nextTag = bcp47FromXkbGroupName(std::string_view(text, static_cast<std::size_t>(len)));
			}
			std::free(atomReply);
		}
	}
	std::free(namesReply);
	if (nextTag.empty() || nextTag == state.inputLanguage) {
		return;
	}
	state.inputLanguage = nextTag;
	if (emitEvent) {
		Event ev;
		ev.kind = EventKind::Window;
		ev.window.kind = WindowEventKind::InputLanguageChanged;
		const std::size_t len = std::min(nextTag.size(), maxLanguageBytes);
		std::memcpy(ev.window.language.language, nextTag.data(), len);
		ev.window.language.length = static_cast<std::uint8_t>(len);
		ready.push_back(ev);
	}
#else
	(void)state;
	(void)emitEvent;
#endif
}

void XcbWindow::setFullscreen(bool fullscreen)
{
	setFullscreenMode(fullscreen ? FullscreenMode::BorderlessFullscreen : FullscreenMode::Windowed);
}

void XcbWindow::setFullscreenMode(FullscreenMode mode)
{
	state_.fullscreenMode = mode;
	const bool fullscreen = (mode != FullscreenMode::Windowed);
	state_.fullscreen = fullscreen;
	if (!isValid()) {
		return;
	}
	if (impl_->netWmBypassCompositor != XCB_ATOM_NONE) {
		const std::uint32_t bypass = (mode == FullscreenMode::ExclusiveFullscreen) ? 1u : 0u;
		xcb_change_property(impl_->connection, XCB_PROP_MODE_REPLACE, impl_->window,
			impl_->netWmBypassCompositor, XCB_ATOM_CARDINAL, 32, 1, &bypass);
	}
	if (impl_->netWmState == XCB_ATOM_NONE || impl_->netWmStateFullscreen == XCB_ATOM_NONE) {
		xcb_flush(impl_->connection);
		return;
	}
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

FullscreenMode XcbWindow::fullscreenMode() const
{
	return state_.fullscreenMode;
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

xcb_cursor_t XcbWindow::Impl::ensureBlankCursor()
{
	if (blankCursor == XCB_CURSOR_NONE) {
		const xcb_pixmap_t pixmap = xcb_generate_id(connection);
		xcb_create_pixmap(connection, 1, pixmap, screen->root, 1, 1);
		blankCursor = xcb_generate_id(connection);
		xcb_create_cursor(connection, blankCursor, pixmap, pixmap, 0, 0, 0, 0, 0, 0, 0, 0);
		xcb_free_pixmap(connection, pixmap);
	}
	return blankCursor;
}

void XcbWindow::Impl::selectRawMotion(bool enabled)
{
#if defined(MH_SEPHA_HAS_XCB_XINPUT)
	if (connection == nullptr || !xiTouch || xiOpcode == 0 || xiRawMotionSelected == enabled) {
		return;
	}
	struct {
		xcb_input_event_mask_t head;
		std::uint32_t bits;
	} mask {};
	mask.head.deviceid = XCB_INPUT_DEVICE_ALL_MASTER;
	mask.head.mask_len = 1;
	mask.bits = enabled ? static_cast<std::uint32_t>(XCB_INPUT_XI_EVENT_MASK_RAW_MOTION) : 0u;
	xcb_input_xi_select_events(connection, screen->root, 1, &mask.head);
	xiRawMotionSelected = enabled;
	xcb_flush(connection);
#else
	(void)enabled;
#endif
}

void XcbWindow::Impl::acquirePointerCapture(const WindowState& state)
{
	if (connection == nullptr || window == XCB_WINDOW_NONE) {
		return;
	}
	if (state.size.width > 0 && state.size.height > 0) {
		relativeX = state.size.width / 2;
		relativeY = state.size.height / 2;
	} else {
		auto* geometry = xcb_get_geometry_reply(connection, xcb_get_geometry(connection, window), nullptr);
		if (geometry != nullptr) {
			relativeX = geometry->width / 2;
			relativeY = geometry->height / 2;
			std::free(geometry);
		}
	}
	pendingPointerWarp = false;
	hasPointer = false;
	rawAccumulator.reset();
	if (!pointerGrabbed) {
		xcb_grab_pointer_reply_t* reply = xcb_grab_pointer_reply(
			connection,
			xcb_grab_pointer(connection, 1, window,
				XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE
					| XCB_EVENT_MASK_POINTER_MOTION,
				XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, window,
				ensureBlankCursor(), XCB_CURRENT_TIME),
			nullptr);
		if (reply != nullptr) {
			pointerGrabbed = (reply->status == XCB_GRAB_STATUS_SUCCESS);
			std::free(reply);
		}
	}
	selectRawMotion(true);
	xcb_warp_pointer(connection, XCB_NONE, window, 0, 0, 0, 0, relativeX, relativeY);
	xcb_flush(connection);
}

void XcbWindow::Impl::releasePointerCapture()
{
	pendingPointerWarp = false;
	if (connection == nullptr) {
		return;
	}
	selectRawMotion(false);
	if (pointerGrabbed) {
		xcb_ungrab_pointer(connection, XCB_CURRENT_TIME);
		pointerGrabbed = false;
	}
	xcb_flush(connection);
}

void XcbWindow::Impl::replaceActiveCursor(xcb_cursor_t cursor)
{
	if (connection != nullptr && activeCursor != XCB_CURSOR_NONE) {
		xcb_free_cursor(connection, activeCursor);
	}
	activeCursor = cursor;
}

void XcbWindow::Impl::applyWindowCursor(const WindowState& state)
{
	if (connection == nullptr || window == XCB_WINDOW_NONE) {
		return;
	}
	const std::uint32_t cursor =
		!state.cursorVisible ? ensureBlankCursor() : activeCursor;
	xcb_change_window_attributes(connection, window, XCB_CW_CURSOR, &cursor);
	xcb_flush(connection);
}

void XcbWindow::setCursorVisible(bool visible)
{
	if (!isValid()) {
		return;
	}
	state_.cursorVisible = visible;
	impl_->applyWindowCursor(state_);
}

void XcbWindow::setCursorShape(PointerCursorShape shape)
{
	state_.cursorShape = shape;
	state_.customCursor = false;
	state_.customCursorSize = Extent {};
	state_.customCursorHotspot = Position {};
	if (!isValid()) {
		return;
	}
	xcb_cursor_t cursor = XCB_CURSOR_NONE;
#if defined(MH_SEPHA_HAS_XCB_CURSOR)
	if (impl_->cursorCtx == nullptr) {
		xcb_cursor_context_new(impl_->connection, impl_->screen, &impl_->cursorCtx);
	}
	if (impl_->cursorCtx != nullptr) {
		cursor = xcb_cursor_load_cursor(impl_->cursorCtx, x11CursorThemeName(shape));
	}
#endif
	if (cursor == XCB_CURSOR_NONE) {
		const xcb_font_t font = xcb_generate_id(impl_->connection);
		static constexpr char kCursorFont[] = "cursor";
		xcb_open_font(impl_->connection, font, sizeof(kCursorFont) - 1, kCursorFont);
		cursor = xcb_generate_id(impl_->connection);
		const std::uint16_t glyph = static_cast<std::uint16_t>(x11CursorFontGlyph(shape));
		xcb_create_glyph_cursor(impl_->connection, cursor, font, font, glyph, glyph + 1,
			0, 0, 0, 0xFFFF, 0xFFFF, 0xFFFF);
		xcb_close_font(impl_->connection, font);
	}
	impl_->replaceActiveCursor(cursor);
	impl_->applyWindowCursor(state_);
}

PointerCursorShape XcbWindow::cursorShape() const
{
	return state_.cursorShape;
}

bool XcbWindow::setCustomCursor(const CursorBitmap& bitmap)
{
	if (!bitmap.valid() || !isValid()) {
		return false;
	}
#if defined(MH_SEPHA_HAS_XCB_RENDER)
	const std::vector<std::uint32_t> argb = premultiplyCursorArgb32(bitmap);
	if (argb.empty()) {
		return false;
	}
	xcb_render_query_pict_formats_reply_t* formats = xcb_render_query_pict_formats_reply(
		impl_->connection, xcb_render_query_pict_formats(impl_->connection), nullptr);
	if (formats == nullptr) {
		return false;
	}
	xcb_render_pictformat_t argbFormat = XCB_NONE;
	for (xcb_render_pictforminfo_iterator_t it =
			 xcb_render_query_pict_formats_formats_iterator(formats);
		 it.rem != 0; xcb_render_pictforminfo_next(&it)) {
		const xcb_render_pictforminfo_t* info = it.data;
		if (info->type == XCB_RENDER_PICT_TYPE_DIRECT && info->depth == 32
		    && info->direct.alpha_shift == 24 && info->direct.red_shift == 16
		    && info->direct.green_shift == 8 && info->direct.blue_shift == 0) {
			argbFormat = info->id;
			break;
		}
	}
	std::free(formats);
	if (argbFormat == XCB_NONE) {
		return false;
	}
	const std::uint16_t width = static_cast<std::uint16_t>(bitmap.width);
	const std::uint16_t height = static_cast<std::uint16_t>(bitmap.height);
	const xcb_pixmap_t pixmap = xcb_generate_id(impl_->connection);
	xcb_create_pixmap(impl_->connection, 32, pixmap, impl_->screen->root, width, height);
	const xcb_gcontext_t gc = xcb_generate_id(impl_->connection);
	xcb_create_gc(impl_->connection, gc, pixmap, 0, nullptr);
	xcb_put_image(impl_->connection, XCB_IMAGE_FORMAT_Z_PIXMAP, pixmap, gc, width, height,
		0, 0, 0, 32, static_cast<std::uint32_t>(argb.size() * sizeof(std::uint32_t)),
		reinterpret_cast<const std::uint8_t*>(argb.data()));
	xcb_free_gc(impl_->connection, gc);

	const xcb_render_picture_t picture = xcb_generate_id(impl_->connection);
	xcb_render_create_picture(impl_->connection, picture, pixmap, argbFormat, 0, nullptr);
	const Position hotspot = clampedCursorHotspot(bitmap);
	const xcb_cursor_t cursor = xcb_generate_id(impl_->connection);
	xcb_render_create_cursor(impl_->connection, cursor, picture,
		static_cast<std::uint16_t>(hotspot.x), static_cast<std::uint16_t>(hotspot.y));
	xcb_render_free_picture(impl_->connection, picture);
	xcb_free_pixmap(impl_->connection, pixmap);

	impl_->replaceActiveCursor(cursor);
	state_.customCursor = true;
	state_.customCursorSize = Extent { bitmap.width, bitmap.height };
	state_.customCursorHotspot = hotspot;
	impl_->applyWindowCursor(state_);
	return true;
#else
	return false;
#endif
}

void XcbWindow::clearCustomCursor()
{
	if (!state_.customCursor) {
		return;
	}
	setCursorShape(state_.cursorShape);
}

bool XcbWindow::hasCustomCursor() const
{
	return state_.customCursor;
}

void XcbWindow::setRelativePointerMode(bool enabled)
{
	state_.relativePointerMode = enabled;
	if (!isValid()) {
		return;
	}
	impl_->relativePointer = enabled;
	if (!enabled) {
		impl_->pendingPointerWarp = false;
		impl_->rawAccumulator.reset();
		impl_->releasePointerCapture();
		impl_->applyWindowCursor(state_);
		return;
	}
	impl_->acquirePointerCapture(state_);
}

bool XcbWindow::isRelativePointerMode() const
{
	return state_.relativePointerMode;
}

void XcbWindow::setTextInputEnabled(bool enabled)
{
	state_.textInputEnabled = enabled;
	if (impl_ != nullptr) {
		if (enabled) {
			impl_->ensureXim();
		} else {
			impl_->compose.reset();
		}
#if defined(MH_SEPHA_HAS_IMDKIT)
		if (impl_->xim && impl_->focused) {
			impl_->xim->setFocus(enabled);
		}
#endif
	}
}

bool XcbWindow::supportsTextComposition() const
{
	if (impl_ == nullptr) {
		return false;
	}
#if defined(MH_SEPHA_HAS_IMDKIT)
	// Only a connected XIM server with an input context counts as a live input method.
	if (impl_->xim && impl_->xim->isConnected()) {
		return true;
	}
#endif
	return impl_->compose.available();
}

void XcbWindow::setTextInputCursor(const TextInputCursor& cursor)
{
	state_.textInputCursor = cursor;
#if defined(MH_SEPHA_HAS_IMDKIT)
	if (impl_ != nullptr && impl_->xim) {
		impl_->xim->setSpotLocation(
			static_cast<std::int16_t>(cursor.x),
			static_cast<std::int16_t>(cursor.y + cursor.height));
	}
#endif
}

std::string_view XcbWindow::inputLanguage() const
{
	return state_.inputLanguage;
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
		// filtered and translated through the same path as `pump()`.
		if (RawEvent raw { xcb_wait_for_event(impl_->connection) }) {
			impl_->handleRawEvent(*raw, state_);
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
