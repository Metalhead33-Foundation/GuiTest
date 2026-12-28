/**
 * @file SphX11Window.cpp
 * @brief The Xlib backend: window creation, ICCCM/EWMH requests and event translation.
 *
 * This is the only file in the tree that needs `<X11/Xlib.h>` for a window, and it is where all
 * of Xlib's quirks are paid for once:
 *
 * - **Auto-repeat is detected by the server.** `XkbSetDetectableAutoRepeat` makes a held key send
 *   repeated presses with no releases in between, so `KeyEvent::repeat` is "the previous event
 *   was a press of this keycode" instead of guessing from Release/Press timestamp pairs.
 * - **X11 has no click counter.** A double click is two presses of the same button at almost the
 *   same place in quick succession, so the backend counts them itself.
 * - **Buttons 4-7 are the wheel**, not buttons: they arrive as press/release pairs and become one
 *   `MouseWheelEvent` per notch.
 * - **Fullscreen is a request to the window manager**, not a window flag (`_NET_WM_STATE`), and a
 *   display with no EWMH manager - which is exactly what a bare `Xvfb` is - answers it by doing
 *   nothing at all.
 * - **Composition is XIM with a compose fallback.** `XOpenIM` asks the session's input-method
 *   server; when there is one, the pre-edit arrives through four callbacks and becomes
 *   `TextEditingEvent`, and committed text comes from `Xutf8LookupString` so the IM's own result
 *   is what an editor inserts. When there is none - a bare `Xvfb`, `XMODIFIERS` unset - the
 *   shared `xkbcommon-compose` state (`SphTextCompose.hpp`) still handles dead-key sequences, and
 *   the keysym table handles ordinary typing.
 */
#include "SphX11Window.hpp"
#include "SphX11Clipboard.hpp"
#include "SphDisplayScale.hpp"
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <Sepha/Platform/SphX11Keysyms.hpp>
#include <Sepha/Platform/SphTextCompose.hpp>
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#if defined(MH_SEPHA_HAS_XRANDR)
#include <X11/extensions/Xrandr.h>
#endif
#if defined(MH_SEPHA_HAS_XI2)
#include <X11/extensions/XInput2.h>
#endif
#if defined(MH_SEPHA_HAS_XCURSOR)
#include <X11/Xcursor/Xcursor.h>
#endif
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <poll.h>
#include <stdexcept>
#include <vector>
#include <string>

namespace Sph {
namespace {

/** @brief Events this backend asks the server for; everything else stays off. */
constexpr long kEventMask = KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask
	| PointerMotionMask | StructureNotifyMask | FocusChangeMask | ExposureMask
	| PropertyChangeMask | VisibilityChangeMask;

/** @brief Largest gap between two presses that still counts as one multi-click, in milliseconds. */
constexpr long kMultiClickMilliseconds = 400;
/** @brief Largest pointer travel between two presses that still counts as one multi-click. */
constexpr int kMultiClickSlop = 4;

/**
 * @brief Byte offset of the @p index -th character of a UTF-8 string.
 *
 * XIM counts pre-edit positions in *characters*, while `TextEditingEvent::cursor` counts bytes,
 * so every callback position goes through this. An index past the end answers the string length,
 * which is what makes a `chg_length` that overshoots harmless.
 *
 * @param text UTF-8 string to index into.
 * @param index Character index; a negative value counts as zero.
 * @return Byte offset of that character, or `text.size()` when it is past the end.
 */
std::size_t byteOffsetOfCharacter(const std::string& text, int index) noexcept
{
	if (index <= 0) {
		return 0;
	}
	std::size_t byte = 0;
	for (int character = 0; character < index && byte < text.size(); ++character) {
		// Skip the continuation bytes (`10xxxxxx`) of this character; the next lead byte is the
		// start of the following one.
		++byte;
		while (byte < text.size() && (static_cast<unsigned char>(text[byte]) & 0xc0u) == 0x80u) {
			++byte;
		}
	}
	return byte;
}

/** @brief Maps an X11 button number to Sepha's button. */
} // namespace

/** @brief Xlib handles, the translated-event queue and the pointer/click bookkeeping. */
struct X11Window::Impl {
	/** @brief Connection to the server; null while the constructor has not opened it. */
	Display* display = nullptr;
	/** @brief The server-side window id. */
	::Window window = 0;
	/** @brief Screen the window lives on. */
	int screen = 0;
	/** @brief `WM_PROTOCOLS`, the property that carries close requests. */
	Atom wmProtocols = 0;
	/** @brief `WM_DELETE_WINDOW`, what the window manager sends on close. */
	Atom wmDelete = 0;
	/** @brief `_NET_WM_STATE`, the EWMH request property. */
	Atom netWmState = 0;
	/** @brief `_NET_WM_STATE_FULLSCREEN`, the value fullscreen sets. */
	Atom netWmStateFullscreen = 0;
	/** @brief `_NET_WM_STATE_HIDDEN`, `_NET_WM_STATE_MAXIMIZED_{HORZ,VERT}` and bypass atom. */
	Atom netWmStateHidden = 0;
	Atom netWmStateMaxHorz = 0;
	Atom netWmStateMaxVert = 0;
	Atom netWmBypassCompositor = 0;
	/** @brief XKB event base when the extension is active; -1 otherwise. */
	int xkbEventBase = -1;
	/** @brief Queries the active XKB group name and emits `InputLanguageChanged` when it changes. */
	void refreshInputLanguage(WindowState& state, bool emitEvent);
	/** @brief `WM_TRANSIENT_FOR`, the owner link property. */
	Atom wmTransientFor = 0;
	/** @brief `_NET_WM_STATE_MODAL`, the modal state value. */
	Atom netWmStateModal = 0;
	/** @brief `_NET_WM_NAME`, the UTF-8 title modern window managers read. */
	Atom netWmName = 0;
	/** @brief XDND version advertisement and message atoms. */
	Atom xdndAware = 0, xdndEnter = 0, xdndPosition = 0, xdndStatus = 0, xdndLeave = 0;
	Atom xdndDrop = 0, xdndFinished = 0, xdndActionCopy = 0;
	/** @brief Last drag positions and source window. */
	int lastDragX = 0, lastDragY = 0;
	::Window dragSource = 0;
	/** @brief `UTF8_STRING`, the type `_NET_WM_NAME` must have. */
	Atom utf8String = 0;
	/** @brief 1x1 transparent cursor used to hide the pointer; 0 until first needed. */
	Cursor blankCursor = 0;
	/** @brief Currently installed shape or custom hardware cursor; 0 means default root cursor. */
	Cursor activeCursor = 0;
	/** @brief Applies either the blank cursor (hidden) or @ref activeCursor to @ref window. */
	void applyWindowCursor(const WindowState& state);
	/** @brief Replaces @ref activeCursor, freeing any previous cursor. */
	void replaceActiveCursor(Cursor cursor);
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
	bool relativePointer_ = false;
	/** @brief True while `XGrabPointer` currently confines the pointer to @ref window. */
	bool pointerGrabbed = false;
	/** @brief True while `XI_RawMotion` is selected on the root window. */
	bool xiRawMotionSelected = false;
	/** @brief True while the window has keyboard focus. */
	bool focused = true;
	/** @brief Accumulates fractional XI2 raw deltas into integer steps without drift. */
	RelativePointerAccumulator rawAccumulator;
	/** @brief The point the pointer is warped back to while relative mode is on. */
	int relativeX_ = 0;
	/** @brief See @ref relativeX_. */
	int relativeY_ = 0;
	/** @brief Last observed XKB group index, to avoid redundant synchronous queries. */
	int lastXkbGroup = -1;
	/** @brief True when a deferred pointer re-center warp should run after draining @ref pump. */
	bool pendingPointerWarp = false;
	/** @brief Lazily creates and returns the 1x1 invisible cursor. */
	Cursor ensureBlankCursor();
	/** @brief Selects or deselects `XI_RawMotion` on the root window. */
	void selectRawMotion(bool enabled);
	/** @brief Acquires pointer confinement and raw motion when relative mode is active. */
	void acquirePointerCapture();
	/** @brief Releases pointer confinement and raw motion. */
	void releasePointerCapture();
	/** @brief Appends or coalesces a consecutive relative `MouseMove` event into @ref ready. */
	void pushRelativeMouseMove(const Event& event);
	/** @brief Server time of the last button press, for multi-click counting. */
	Time lastClickTime = 0;
	/** @brief Pointer position of the last button press. */
	int lastClickX = 0;
	/** @brief See @ref lastClickX. */
	int lastClickY = 0;
	/** @brief Button of the last press. */
	unsigned lastClickButton = 0;
	/** @brief How many clicks the current press completes. */
	std::uint8_t clickCount = 0;
#if defined(MH_SEPHA_HAS_XRANDR)
	/** @brief True when the server answered the RandR extension query. */
	bool randrAvailable = false;
	/** @brief Event type base of RandR events, for `RRScreenChangeNotify`. */
	int randrEventBase = 0;
#endif
	/** @brief Recomputes the monitor-local scale and emits `ScaleChanged` when it moves. */
	void refreshMonitorScale(WindowState& state);
#if defined(MH_SEPHA_HAS_XI2)
	/** @brief XInput2 extension opcode, or -1 when unavailable. */
	int xiOpcode = -1;
#endif

	/** @brief The input method, or null when the session has no IM server. */
	XIM im = nullptr;
	/** @brief The input context created from @ref im, or null. */
	XIC ic = nullptr;
	/** @brief Back-pointer, so the IM callbacks can see whether composition is wanted. */
	WindowState* state = nullptr;
	/**
	 * @brief The composition in progress, as UTF-8.
	 *
	 * XIM reports a pre-edit as *edits* against the previous one (`chg_first`/`chg_length`), so
	 * the backend keeps the string and applies them, exactly as a text buffer would.
	 */
	std::string preedit;

	/** @brief Appends every event the server has already queued. */
	void pump(WindowState& state);
	/** @brief Translates one raw event into zero, one or two Sepha events. */
	void translate(const XEvent& xevent, WindowState& state);
	/** @brief Translates a key press or release, including the text it would insert. */
	void translateKey(const XEvent& xevent, WindowState& state);
	/** @brief Translates a button press or release, including the wheel. */
	void translateButton(const XEvent& xevent, WindowState& state);

	/** @brief Asks the session for an input method and creates the context from it. */
	void openInputMethod();
	/** @brief Releases the context and the input method. */
	void closeInputMethod();
	/** @brief Reports the composition in progress as a @ref EventKind::TextEditing event. */
	void emitPreedit(std::int32_t caret);
	/** @brief Emits a pre-edit string, truncating on a UTF-8 boundary. */
	void emitPreeditString(std::string_view text, std::int32_t caret);
	/** @brief Replaces part of @ref preedit, the way a `preedit_draw` callback asks. */
	void applyPreeditEdit(int first, int length, const std::string& insert);
	/** @brief Dead-key composition state used when XIM is unavailable. */
	TextCompose compose;

	/**
	 * @brief XIM calls these four; each one is a static hook that forwards to the instance.
	 *
	 * They are static because a C callback has no `this`, and they take the `client_data` Xlib
	 * hands back - which is the `X11Window::Impl` the callback was registered from.
	 */
	static void onPreeditStart(XIM im, XPointer clientData, XPointer callData);
	static void onPreeditDraw(XIM im, XPointer clientData, XPointer callData);
	static void onPreeditCaret(XIM im, XPointer clientData, XPointer callData);
	static void onPreeditDone(XIM im, XPointer clientData, XPointer callData);
};

void X11Window::Impl::pushRelativeMouseMove(const Event& event)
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

void X11Window::Impl::pump(WindowState& state)
{
	constexpr int kMaxEventsPerPump = 4096;
	int processed = 0;
	while (processed < kMaxEventsPerPump && XPending(display) > 0) {
		++processed;
		XEvent xevent {};
		XNextEvent(display, &xevent); // cannot block: XPending said one is waiting
		translate(xevent, state);
	}
	if (pendingPointerWarp && relativePointer_ && (focused || pointerGrabbed)) {
		pendingPointerWarp = false;
		lastPointerX = relativeX_;
		lastPointerY = relativeY_;
		hasPointer = true;
		XWarpPointer(display, None, window, 0, 0, 0, 0, relativeX_, relativeY_);
		XFlush(display);
	}
}

void X11Window::Impl::refreshMonitorScale(WindowState& state)
{
#if defined(MH_SEPHA_HAS_XRANDR)
	if (!randrAvailable || display == nullptr || window == 0) {
		return;
	}
	int monitorCount = 0;
	XRRMonitorInfo* monitors = XRRGetMonitors(display, DefaultRootWindow(display), True,
						  &monitorCount);
	if (monitors == nullptr || monitorCount <= 0) {
		if (monitors != nullptr) {
			XRRFreeMonitors(monitors);
		}
		return;
	}
	int rootX = 0;
	int rootY = 0;
	::Window child = 0;
	XTranslateCoordinates(display, window, DefaultRootWindow(display), 0, 0, &rootX, &rootY,
			      &child);
	const XRRMonitorInfo* chosen = &monitors[0];
	for (int index = 0; index < monitorCount; ++index) {
		const XRRMonitorInfo& monitor = monitors[index];
		if (rootX >= monitor.x && rootX < monitor.x + monitor.width
		    && rootY >= monitor.y && rootY < monitor.y + monitor.height) {
			chosen = &monitor;
			break;
		}
	}
	const WindowScale next = windowScaleFromMonitorSize(chosen->width, chosen->mwidth,
							    state.scale);
	XRRFreeMonitors(monitors);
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

void X11Window::Impl::openInputMethod()
{
	// `XMODIFIERS` names the IM server; `XSetLocaleModifiers("")` fills it in from the locale
	// the application already selected, which is what makes `XOpenIM` find the session's IM.
	XSetLocaleModifiers("");
	im = XOpenIM(display, nullptr, nullptr, nullptr);
	if (im == nullptr) {
		// No IM server: no composition, and `supportsTextComposition()` says so. Typing still
		// works through the keysym table, so nothing else changes.
		return;
	}

	// Pre-edit callbacks let the host draw the composition itself. Not every IM implements them,
	// which is why the style is negotiated: callbacks first, the IM-draws-it style second.
	XIMCallback startCallback { reinterpret_cast<XPointer>(this), &onPreeditStart };
	XIMCallback drawCallback { reinterpret_cast<XPointer>(this), &onPreeditDraw };
	XIMCallback caretCallback { reinterpret_cast<XPointer>(this), &onPreeditCaret };
	XIMCallback doneCallback { reinterpret_cast<XPointer>(this), &onPreeditDone };
	XVaNestedList preeditAttributes = XVaCreateNestedList(0,
		XNPreeditStartCallback, &startCallback,
		XNPreeditDrawCallback, &drawCallback,
		XNPreeditCaretCallback, &caretCallback,
		XNPreeditDoneCallback, &doneCallback,
		nullptr);
	ic = XCreateIC(im, XNInputStyle, XIMPreeditCallbacks | XIMStatusNothing,
		       XNClientWindow, window, XNFocusWindow, window,
		       XNPreeditAttributes, preeditAttributes,
		       nullptr);
	XFree(preeditAttributes);
	if (ic == nullptr) {
		ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
			       XNClientWindow, window, XNFocusWindow, window, nullptr);
	}
	if (ic == nullptr) {
		XCloseIM(im);
		im = nullptr;
		return;
	}
	unsigned long filterEvents = 0;
	if (XGetICValues(ic, XNFilterEvents, &filterEvents, nullptr) == nullptr
	    && filterEvents != 0) {
		XSelectInput(display, window, kEventMask | static_cast<long>(filterEvents));
	}
}

void X11Window::Impl::closeInputMethod()
{
	if (ic != nullptr) {
		XDestroyIC(ic);
		ic = nullptr;
	}
	if (im != nullptr) {
		XCloseIM(im);
		im = nullptr;
	}
	preedit.clear();
}

void X11Window::Impl::emitPreeditString(std::string_view text, std::int32_t caret)
{
	// A pre-edit is a text-field event; a game that never asked for text input must not see it.
	if (state != nullptr && !state->textInputEnabled) {
		return;
	}
	Event event;
	event.kind = EventKind::TextEditing;
	std::size_t length = text.size();
	if (length > maxTextBytes) {
		// Truncate, but never in the middle of a UTF-8 sequence.
		length = maxTextBytes;
		while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xc0u) == 0x80u) {
			--length;
		}
	}
	std::memcpy(event.textEditing.text, text.data(), length);
	event.textEditing.length = static_cast<std::uint8_t>(length);
	event.textEditing.cursor = caret;
	ready.push_back(event);
}

void X11Window::Impl::emitPreedit(std::int32_t caret)
{
	emitPreeditString(preedit, caret);
}

void X11Window::Impl::applyPreeditEdit(int first, int length, const std::string& insert)
{
	const std::size_t begin = byteOffsetOfCharacter(preedit, first);
	const std::size_t end = byteOffsetOfCharacter(preedit, first + length);
	preedit.replace(begin, end > begin ? end - begin : 0, insert);
}

void X11Window::Impl::onPreeditStart(XIM, XPointer clientData, XPointer)
{
	auto* self = reinterpret_cast<Impl*>(clientData);
	if (self == nullptr) {
		return;
	}
	self->preedit.clear();
	self->emitPreedit(-1);
}

void X11Window::Impl::onPreeditDraw(XIM, XPointer clientData, XPointer callData)
{
	auto* self = reinterpret_cast<Impl*>(clientData);
	auto* draw = reinterpret_cast<XIMPreeditDrawCallbackStruct*>(callData);
	if (self == nullptr || draw == nullptr) {
		return;
	}
	std::string insert;
	if (draw->text != nullptr) {
		if (draw->text->encoding_is_wchar) {
			// A wide-char pre-edit is counted in characters, and the rest of this file is UTF-8.
			for (std::size_t index = 0; index < draw->text->length; ++index) {
				char buffer[8] = {};
				const std::size_t written = std::wcstombs(buffer,
					&draw->text->string.wide_char[index], sizeof(buffer));
				if (written == static_cast<std::size_t>(-1)) {
					break;
				}
				insert.append(buffer, written);
			}
		} else if (draw->text->string.multi_byte != nullptr) {
			const std::size_t length = draw->text->length != 0
				? draw->text->length
				: std::strlen(draw->text->string.multi_byte);
			insert.assign(draw->text->string.multi_byte, length);
		}
	}
	self->applyPreeditEdit(draw->chg_first, draw->chg_length, insert);
	self->emitPreedit(draw->caret);
}

void X11Window::Impl::onPreeditCaret(XIM, XPointer clientData, XPointer callData)
{
	auto* self = reinterpret_cast<Impl*>(clientData);
	auto* caret = reinterpret_cast<XIMPreeditCaretCallbackStruct*>(callData);
	if (self == nullptr || caret == nullptr) {
		return;
	}
	self->emitPreedit(caret->position);
}

void X11Window::Impl::onPreeditDone(XIM, XPointer clientData, XPointer)
{
	auto* self = reinterpret_cast<Impl*>(clientData);
	if (self == nullptr) {
		return;
	}
	// The composition ended. Whatever it produced arrives as committed text on the key press
	// that ended it, so this only retracts the pre-edit a host is drawing.
	self->preedit.clear();
	self->emitPreedit(-1);
}

void X11Window::Impl::translateKey(const XEvent& xevent, WindowState& state)

{
	const bool pressed = xevent.type == KeyPress;
	// With detectable auto-repeat the server sends repeated presses and no releases, so a repeat
	// is simply "the previous key event was a press of this same keycode".
	const bool repeated = pressed && lastWasPress && lastKeycode == xevent.xkey.keycode;
	lastKeycode = xevent.xkey.keycode;
	lastWasPress = pressed;

	const KeyModifiers modifiers = x11::modifiersFromState(xevent.xkey.state);
	const int group = static_cast<int>((xevent.xkey.state >> 13) & 3u);
	const bool shiftHeld = (xevent.xkey.state & x11::shiftMask) != 0;
	const bool lockHeld = (xevent.xkey.state & x11::lockMask) != 0;
	const bool altGrHeld = (xevent.xkey.state & x11::mod5Mask) != 0;
	// `::KeyCode` is Xlib's `unsigned char`, which shadows `Sph::KeyCode` in this translation
	// unit - the exact reason `SphX11Window.hpp` includes no Xlib header.
	const auto lookupKeysym = [&](int targetGroup, int level) -> KeySym {
		return XkbKeycodeToKeysym(display, static_cast<::KeyCode>(xevent.xkey.keycode),
					  targetGroup, level);
	};
	KeySym unshifted = lookupKeysym(group, 0);
	if (unshifted == NoSymbol && group != 0) {
		unshifted = lookupKeysym(0, 0);
	}
	bool isAlpha = false;
#if defined(MH_SEPHA_HAS_XKBCOMMON)
	isAlpha = unshifted != NoSymbol
		&& xkb_keysym_to_upper(static_cast<xkb_keysym_t>(unshifted))
			!= xkb_keysym_to_lower(static_cast<xkb_keysym_t>(unshifted));
#else
	isAlpha = (unshifted >= 'a' && unshifted <= 'z') || (unshifted >= 'A' && unshifted <= 'Z');
#endif
	// Caps Lock only inverts the shift level on alphabetic keys.
	const bool shifted = isAlpha ? (shiftHeld != lockHeld) : shiftHeld;
	KeySym keysym = NoSymbol;
	if (altGrHeld) {
		keysym = lookupKeysym(group, 2 + (shifted ? 1 : 0));
	}
	if (keysym == NoSymbol) {
		keysym = lookupKeysym(group, shifted ? 1 : 0);
	}
	if (keysym == NoSymbol && shifted) {
		keysym = lookupKeysym(group, 0);
	}
	if (keysym == NoSymbol) {
		keysym = unshifted;
	}
	x11::X11KeyTranslation key = x11::translateKeysym(static_cast<std::uint32_t>(keysym));
#if defined(MH_SEPHA_HAS_XKBCOMMON)
	// Handle non-Latin-1 keysyms (e.g. Hungarian Latin-2 ő/ű) through xkbcommon.
	if (key.text == 0 && key.code == KeyCode::Unknown && keysym != NoSymbol) {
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
	keyEvent.key.scancode = x11::scancodeFromX11Keycode(xevent.xkey.keycode,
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
	if (ic != nullptr) {
		// An input method is authoritative for text when it returns characters. When it returns
		// only a keysym or zero bytes (common under the "C" locale), fall through to the local
		// compose / keysym translation so ordinary typing is not silently dropped.
		char composed[maxTextBytes + 1] = {};
		KeySym composedSym = 0;
		Status status = 0;
		const int written = Xutf8LookupString(ic, const_cast<XKeyEvent*>(&xevent.xkey),
						      composed, static_cast<int>(maxTextBytes),
						      &composedSym, &status);
		if ((status == XLookupChars || status == XLookupBoth) && written > 0) {
			const bool controlOnly = written == 1
				&& (static_cast<unsigned char>(composed[0]) < 0x20u
				    || static_cast<unsigned char>(composed[0]) == 0x7fu);
			if (!controlOnly) {
				Event textEvent;
				textEvent.kind = EventKind::Text;
				std::memcpy(textEvent.text.text, composed,
					    static_cast<std::size_t>(written));
				textEvent.text.length = static_cast<std::uint8_t>(written);
				ready.push_back(textEvent);
			}
			return;
		}
	}
	if (compose.available()) {
		const ComposeStatus status = compose.feed(static_cast<std::uint32_t>(keysym));
		if (status == ComposeStatus::Composing) {
			emitPreeditString(compose.preedit(), static_cast<std::int32_t>(compose.preedit().size()));
			return;
		}
		if (status == ComposeStatus::Composed) {
			emitPreeditString({}, -1);
			TextEvent composed;
			const std::string_view result = compose.committed();
			composed.length = static_cast<std::uint8_t>(
				std::min<std::size_t>(result.size(), maxTextBytes));
			std::memcpy(composed.text, result.data(), composed.length);
			if (composed.length > 0) {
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

void X11Window::Impl::translateButton(const XEvent& xevent, WindowState&)
{
	const bool pressed = xevent.type == ButtonPress;
	const unsigned button = xevent.xbutton.button;
	const KeyModifiers modifiers = x11::modifiersFromState(xevent.xbutton.state);

	// Buttons 4-7 are the wheel: 4/5 vertical, 6/7 horizontal. X reports a press and a release per
	// notch, and the release carries no information the press did not.
	if (button >= 4 && button <= 7) {
		if (!pressed) {
			return;
		}
		Event wheel;
		wheel.kind = EventKind::MouseWheel;
		wheel.mouseWheel.x = xevent.xbutton.x;
		wheel.mouseWheel.y = xevent.xbutton.y;
		// Positive is away from the user, so button 4 (wheel up) is +1.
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
		const bool nearEnough = std::abs(xevent.xbutton.x - lastClickX) <= kMultiClickSlop
			&& std::abs(xevent.xbutton.y - lastClickY) <= kMultiClickSlop;
		const Time elapsed = xevent.xbutton.time - lastClickTime;
		const bool inTime = xevent.xbutton.time >= lastClickTime
			&& elapsed <= static_cast<Time>(kMultiClickMilliseconds);
		if (sameButton && nearEnough && inTime && clickCount > 0) {
			clickCount = static_cast<std::uint8_t>(clickCount < 3 ? clickCount + 1 : 1);
		} else {
			clickCount = 1;
		}
		lastClickTime = xevent.xbutton.time;
		lastClickX = xevent.xbutton.x;
		lastClickY = xevent.xbutton.y;
		lastClickButton = button;
	}

	Event click;
	click.kind = EventKind::MouseButton;
	click.mouseButton.x = xevent.xbutton.x;
	click.mouseButton.y = xevent.xbutton.y;
	click.mouseButton.button = x11::mouseButtonFromNumber(button);
	click.mouseButton.pressed = pressed;
	click.mouseButton.clicks = clickCount == 0 ? 1 : clickCount;
	click.mouseButton.modifiers = modifiers;
	ready.push_back(click);
}

void X11Window::Impl::translate(const XEvent& xevent, WindowState& state)
{
#if defined(MH_SEPHA_HAS_XI2)
	if (xiOpcode >= 0 && xevent.type == GenericEvent
	    && xevent.xcookie.extension == xiOpcode) {
		XEvent copy = xevent;
		if (XGetEventData(display, &copy.xcookie)) {
			const auto* cookie = static_cast<const XGenericEventCookie*>(&copy.xcookie);
			if (cookie->data != nullptr
			    && (cookie->evtype == XI_TouchBegin || cookie->evtype == XI_TouchUpdate
				|| cookie->evtype == XI_TouchEnd)) {
				const auto* device = static_cast<const XIDeviceEvent*>(cookie->data);
				Event event;
				event.kind = EventKind::Touch;
				event.touch.id = static_cast<std::uint32_t>(device->detail);
				event.touch.x = static_cast<int>(device->event_x);
				event.touch.y = static_cast<int>(device->event_y);
				event.touch.phase = cookie->evtype == XI_TouchBegin
					? TouchPhase::Began
					: (cookie->evtype == XI_TouchEnd ? TouchPhase::Ended
									 : TouchPhase::Moved);
				event.touch.modifiers = x11::modifiersFromState(
					static_cast<unsigned>(device->mods.effective));
				ready.push_back(event);
			} else if (cookie->data != nullptr && cookie->evtype == XI_RawMotion
				   && relativePointer_ && (focused || pointerGrabbed)) {
				const auto* rawEv = static_cast<const XIRawEvent*>(cookie->data);
				double rawDx = 0.0;
				double rawDy = 0.0;
				const double* values = rawEv->raw_values != nullptr
					? rawEv->raw_values : rawEv->valuators.values;
				if (values != nullptr && rawEv->valuators.mask != nullptr) {
					int valIndex = 0;
					const int maxAxes = rawEv->valuators.mask_len * 8;
					for (int axis = 0; axis < maxAxes; ++axis) {
						if (!XIMaskIsSet(rawEv->valuators.mask, axis)) {
							continue;
						}
						if (axis == 0) {
							rawDx = values[valIndex];
						} else if (axis == 1) {
							rawDy = values[valIndex];
						}
						++valIndex;
					}
				}
				const RelativePointerAccumulator::Delta delta = rawAccumulator.push(rawDx, rawDy);
				if (delta.rawDx != 0.0f || delta.rawDy != 0.0f || delta.dx != 0 || delta.dy != 0) {
					Event event;
					event.kind = EventKind::MouseMove;
					event.mouseMove.x = relativeX_;
					event.mouseMove.y = relativeY_;
					event.mouseMove.dx = delta.dx;
					event.mouseMove.dy = delta.dy;
					event.mouseMove.rawDx = delta.rawDx;
					event.mouseMove.rawDy = delta.rawDy;
					event.mouseMove.raw = true;
					pushRelativeMouseMove(event);
				}
			}
			XFreeEventData(display, &copy.xcookie);
		}
		return;
	}
#endif
	if (xkbEventBase >= 0 && xevent.type == xkbEventBase) {
		const auto* xkbEv = reinterpret_cast<const XkbEvent*>(&xevent);
		if (xkbEv->any.xkb_type == XkbStateNotify) {
			if ((xkbEv->state.changed & XkbGroupStateMask) != 0
			    && static_cast<int>(xkbEv->state.group) != lastXkbGroup) {
				refreshInputLanguage(state, true);
			}
		} else if (xkbEv->any.xkb_type == XkbNamesNotify) {
			refreshInputLanguage(state, true);
		}
		return;
	}
#if defined(MH_SEPHA_HAS_XRANDR)
	if (randrAvailable && xevent.type == randrEventBase + RRScreenChangeNotify) {
		XEvent updated = xevent;
		XRRUpdateConfiguration(&updated);
		refreshMonitorScale(state);
		return;
	}
#endif
	// An input method gets first refusal on all events (using `None` so XIM protocol replies
	// addressed to internal windows are filtered too): a consumed event never reaches the rest of
	// the translator.
	if (ic != nullptr && state.textInputEnabled) {
		XEvent filtered = xevent;
		if (XFilterEvent(&filtered, None) != 0) {
			return;
		}
	}

	switch (xevent.type) {
		case ClientMessage:
			// The window manager's close button: it asks, it does not destroy, so this is a Quit
			// event and not a DestroyNotify.
			if (xevent.xclient.message_type == wmProtocols
			    && static_cast<Atom>(xevent.xclient.data.l[0]) == wmDelete) {
				state.quitRequested = true;
				Event event;
				event.kind = EventKind::Quit;
				ready.push_back(event);
			} else if (xevent.xclient.message_type == xdndEnter) {
				dragSource = static_cast<::Window>(xevent.xclient.data.l[0]);
				Event event;
				event.kind = EventKind::DragEnter;
				event.drag.allowed = static_cast<DragDropEffects>(DragDropEffect::Copy);
				ready.push_back(event);
			} else if (xevent.xclient.message_type == xdndPosition) {
				dragSource = static_cast<::Window>(xevent.xclient.data.l[0]);
				const int rootX = static_cast<short>((xevent.xclient.data.l[2] >> 16) & 0xffff);
				const int rootY = static_cast<short>(xevent.xclient.data.l[2] & 0xffff);
				int localX = rootX, localY = rootY;
				::Window child = 0;
				XTranslateCoordinates(display, DefaultRootWindow(display), window, rootX, rootY,
					&localX, &localY, &child);
				lastDragX = localX;
				lastDragY = localY;
				Event event;
				event.kind = EventKind::DragOver;
				event.drag.x = localX;
				event.drag.y = localY;
				event.drag.allowed = static_cast<DragDropEffects>(DragDropEffect::Copy);
				event.drag.proposed = event.drag.allowed;
				ready.push_back(event);
				XEvent status {};
				status.xclient.type = ClientMessage;
				status.xclient.window = static_cast<::Window>(xevent.xclient.data.l[0]);
				status.xclient.message_type = xdndStatus;
				status.xclient.format = 32;
				status.xclient.data.l[0] = static_cast<long>(window);
				status.xclient.data.l[1] = 1;
				status.xclient.data.l[4] = static_cast<long>(xdndActionCopy);
				XSendEvent(display, static_cast<::Window>(xevent.xclient.data.l[0]), False, NoEventMask, &status);
				XFlush(display);
			} else if (xevent.xclient.message_type == xdndLeave) {
				Event event;
				event.kind = EventKind::DragLeave;
				ready.push_back(event);
			} else if (xevent.xclient.message_type == xdndDrop) {
				Event event;
				event.kind = EventKind::Drop;
				event.drag.x = lastDragX;
				event.drag.y = lastDragY;
				event.drag.allowed = static_cast<DragDropEffects>(DragDropEffect::Copy);
				event.drag.proposed = event.drag.allowed;
				ready.push_back(event);
				XEvent finished {};
				finished.xclient.type = ClientMessage;
				finished.xclient.window = dragSource;
				finished.xclient.message_type = xdndFinished;
				finished.xclient.format = 32;
				finished.xclient.data.l[0] = static_cast<long>(window);
				finished.xclient.data.l[4] = static_cast<long>(xdndActionCopy);
				if (dragSource != 0)
					XSendEvent(display, dragSource, False, NoEventMask, &finished);
				XFlush(display);
			}
			break;
		case ConfigureNotify: {
			const Extent nextSize { xevent.xconfigure.width, xevent.xconfigure.height };
			const Position nextPos { xevent.xconfigure.x, xevent.xconfigure.y };
			const bool sizeChanged = (nextSize.width != state.size.width || nextSize.height != state.size.height);
			const bool posChanged = (nextPos.x != state.position.x || nextPos.y != state.position.y);
			state.size = nextSize;
			state.position = nextPos;
			if (state.size.width > 0 && state.size.height > 0) {
				relativeX_ = state.size.width / 2;
				relativeY_ = state.size.height / 2;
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
		case PropertyNotify: {
			if (xevent.xproperty.atom == netWmState && netWmState != 0) {
				bool nextHidden = false;
				bool nextMaxHorz = false;
				bool nextMaxVert = false;
				Atom actualType = 0;
				int actualFormat = 0;
				unsigned long count = 0;
				unsigned long remaining = 0;
				unsigned char* data = nullptr;
				if (XGetWindowProperty(display, window, netWmState, 0, 64, False,
						XA_ATOM, &actualType, &actualFormat, &count, &remaining, &data) == Success) {
					const Atom* atoms = reinterpret_cast<const Atom*>(data);
					for (unsigned long i = 0; atoms != nullptr && i < count; ++i) {
						if (atoms[i] == netWmStateHidden) nextHidden = true;
						if (atoms[i] == netWmStateMaxHorz) nextMaxHorz = true;
						if (atoms[i] == netWmStateMaxVert) nextMaxVert = true;
					}
					if (data != nullptr) XFree(data);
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
		case VisibilityNotify: {
			const bool nextOccluded = (xevent.xvisibility.state == VisibilityFullyObscured);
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
		case Expose:
			// One Expose per damaged rectangle; only the last one means "the whole drawable".
			if (xevent.xexpose.count != 0) {
				break;
			}
			{
				Event event;
				event.kind = EventKind::Window;
				event.window.kind = WindowEventKind::Exposed;
				event.window.size = state.size;
				ready.push_back(event);
			}
			break;
		case FocusIn: {
			if (xevent.xfocus.mode == NotifyGrab || xevent.xfocus.mode == NotifyUngrab
			    || xevent.xfocus.detail == NotifyPointer) {
				break;
			}
			focused = true;
			state.focused = true;
			if (relativePointer_) {
				acquirePointerCapture();
			}
			// The input context only composes for the focused window; telling it so is what makes
			// an IM show its candidate list at the right moment.
			if (ic != nullptr) {
				XSetICFocus(ic);
			}
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::FocusGained;
			ready.push_back(event);
			break;
		}
		case FocusOut: {
			if (xevent.xfocus.mode == NotifyGrab || xevent.xfocus.mode == NotifyUngrab
			    || xevent.xfocus.detail == NotifyPointer) {
				break;
			}
			focused = false;
			state.focused = false;
			if (relativePointer_) {
				releasePointerCapture();
			}
			if (ic != nullptr) {
				XUnsetICFocus(ic);
			}
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::FocusLost;
			ready.push_back(event);
			break;
		}
		case MapNotify:
			state.visible = true;
			break;
		case UnmapNotify:
			state.visible = false;
			break;
		case DestroyNotify:
			// The server destroyed the window underneath us: nothing is left to drive.
			state.quitRequested = true;
			{
				Event event;
				event.kind = EventKind::Quit;
				ready.push_back(event);
			}
			break;
		case MotionNotify: {
			int x = xevent.xmotion.x;
			int y = xevent.xmotion.y;
			const int reportedX = x;
			const int reportedY = y;
			if (relativePointer_) {
				const bool echo = std::abs(reportedX - relativeX_) <= 1 && std::abs(reportedY - relativeY_) <= 1;
				if (echo) {
					lastPointerX = reportedX;
					lastPointerY = reportedY;
					hasPointer = true;
					break;
				}
				if (xiRawMotionSelected && pointerGrabbed) {
					const int marginX = std::max(32, state.size.width / 4);
					const int marginY = std::max(32, state.size.height / 4);
					if (std::abs(reportedX - relativeX_) > marginX
					    || std::abs(reportedY - relativeY_) > marginY) {
						pendingPointerWarp = true;
					}
					lastPointerX = reportedX;
					lastPointerY = reportedY;
					hasPointer = true;
					break;
				}
				Event event;
				event.kind = EventKind::MouseMove;
				event.mouseMove.x = relativeX_;
				event.mouseMove.y = relativeY_;
				event.mouseMove.dx = hasPointer ? reportedX - lastPointerX : 0;
				event.mouseMove.dy = hasPointer ? reportedY - lastPointerY : 0;
				event.mouseMove.modifiers = x11::modifiersFromState(xevent.xmotion.state);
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
			event.mouseMove.modifiers = x11::modifiersFromState(xevent.xmotion.state);
			lastPointerX = x;
			lastPointerY = y;
			hasPointer = true;
			ready.push_back(event);
			break;
		}
		case ButtonPress:
		case ButtonRelease:
			translateButton(xevent, state);
			break;
		case KeyPress:
		case KeyRelease:
			translateKey(xevent, state);
			break;
		default:
			break;
	}
}

X11Window::X11Window(const WindowDescriptor& descriptor)
	: impl_(std::make_unique<Impl>()), state_(windowStateFrom(descriptor))
{
	impl_->display = XOpenDisplay(nullptr);
	if (impl_->display == nullptr) {
		throw std::runtime_error(
			"Sph::X11Window: cannot open the X display (is DISPLAY set, and the server running?)");
	}
	impl_->screen = DefaultScreen(impl_->display);
	const ::Window root = RootWindow(impl_->display, impl_->screen);
	// `Xft.dpi` from the session's resource manager is the one display-scale hint X11 offers
	// without RandR; a desktop sets it to `96 * scale`. Missing or malformed leaves the default.
	if (const char* resources = XResourceManagerString(impl_->display); resources != nullptr) {
		if (const std::optional<float> dpi = xftDpiFromResourceString(resources)) {
			state_.scale = windowScaleFromXftDpi(*dpi);
		}
	}

	// A held key then repeats as presses with no releases in between, which is what makes
	// `KeyEvent::repeat` a fact instead of a guess.
	Bool detectableRepeat = False;
	XkbSetDetectableAutoRepeat(impl_->display, True, &detectableRepeat);

	XSetWindowAttributes attributes {};
	attributes.event_mask = kEventMask;
	attributes.background_pixel = BlackPixel(impl_->display, impl_->screen);
	// `CopyFromParent` for the visual and the colormap: the drawable then uses the screen's
	// default visual, which is the one a GLX backend probes with XGetWindowAttributes.
	const int originX = state_.position.x >= 0 ? state_.position.x : 0;
	const int originY = state_.position.y >= 0 ? state_.position.y : 0;
	impl_->window = XCreateWindow(impl_->display, root, originX, originY,
				      static_cast<unsigned>(state_.size.width > 0 ? state_.size.width : 1),
				      static_cast<unsigned>(state_.size.height > 0 ? state_.size.height : 1),
				      0, CopyFromParent, InputOutput, CopyFromParent,
				      CWEventMask | CWBackPixel, &attributes);
	if (impl_->window == 0) {
		throw std::runtime_error("Sph::X11Window: XCreateWindow failed");
	}

	impl_->wmProtocols = XInternAtom(impl_->display, "WM_PROTOCOLS", False);
	impl_->wmDelete = XInternAtom(impl_->display, "WM_DELETE_WINDOW", False);
	impl_->netWmState = XInternAtom(impl_->display, "_NET_WM_STATE", False);
	impl_->netWmStateFullscreen = XInternAtom(impl_->display, "_NET_WM_STATE_FULLSCREEN", False);
	impl_->netWmStateHidden = XInternAtom(impl_->display, "_NET_WM_STATE_HIDDEN", False);
	impl_->netWmStateMaxHorz = XInternAtom(impl_->display, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
	impl_->netWmStateMaxVert = XInternAtom(impl_->display, "_NET_WM_STATE_MAXIMIZED_VERT", False);
	impl_->netWmBypassCompositor = XInternAtom(impl_->display, "_NET_WM_BYPASS_COMPOSITOR", False);
	{
		int xkbMajor = XkbMajorVersion;
		int xkbMinor = XkbMinorVersion;
		int xkbOp = 0;
		int xkbErr = 0;
		if (XkbQueryExtension(impl_->display, &xkbOp, &impl_->xkbEventBase, &xkbErr,
				      &xkbMajor, &xkbMinor) != 0) {
			XkbSelectEventDetails(impl_->display, XkbUseCoreKbd, XkbStateNotify,
				XkbGroupStateMask, XkbGroupStateMask);
			XkbSelectEventDetails(impl_->display, XkbUseCoreKbd, XkbNamesNotify,
				XkbGroupNamesMask, XkbGroupNamesMask);
			impl_->refreshInputLanguage(state_, false);
		} else {
			impl_->xkbEventBase = -1;
		}
	}
	impl_->wmTransientFor = XInternAtom(impl_->display, "WM_TRANSIENT_FOR", False);
	impl_->netWmStateModal = XInternAtom(impl_->display, "_NET_WM_STATE_MODAL", False);
	impl_->netWmName = XInternAtom(impl_->display, "_NET_WM_NAME", False);
	impl_->utf8String = XInternAtom(impl_->display, "UTF8_STRING", False);
	impl_->xdndAware = XInternAtom(impl_->display, "XdndAware", False);
	impl_->xdndEnter = XInternAtom(impl_->display, "XdndEnter", False);
	impl_->xdndPosition = XInternAtom(impl_->display, "XdndPosition", False);
	impl_->xdndStatus = XInternAtom(impl_->display, "XdndStatus", False);
	impl_->xdndLeave = XInternAtom(impl_->display, "XdndLeave", False);
	impl_->xdndDrop = XInternAtom(impl_->display, "XdndDrop", False);
	impl_->xdndFinished = XInternAtom(impl_->display, "XdndFinished", False);
	impl_->xdndActionCopy = XInternAtom(impl_->display, "XdndActionCopy", False);
	// Without this the window manager disconnects us instead of asking, and an application never
	// gets the chance to save anything.
	XSetWMProtocols(impl_->display, impl_->window, &impl_->wmDelete, 1);
	if (impl_->xdndAware != 0) {
		unsigned long xdndVersion = 5;
		XChangeProperty(impl_->display, impl_->window, impl_->xdndAware, XA_ATOM, 32,
			PropModeReplace, reinterpret_cast<const unsigned char*>(&xdndVersion), 1);
	}

	// A negative position means "the system places it": ICCCM says a window that does *not* claim
	// USPosition is placed by the window manager's own policy, which is exactly that request.
	XSizeHints hints {};
	hints.flags = PSize;
	hints.width = state_.size.width;
	hints.height = state_.size.height;
	if (state_.position.x >= 0 && state_.position.y >= 0) {
		hints.flags |= USPosition;
		hints.x = state_.position.x;
		hints.y = state_.position.y;
	}
	XSetWMNormalHints(impl_->display, impl_->window, &hints);

	// The IM callbacks need the window state (a pre-edit is only reported while text input is
	// wanted), and the context needs the window id, so this runs once both exist.
	impl_->state = &state_;
	impl_->openInputMethod();

#if defined(MH_SEPHA_HAS_XRANDR)
	int randrErrorBase = 0;
	if (XRRQueryExtension(impl_->display, &impl_->randrEventBase, &randrErrorBase) != 0) {
		impl_->randrAvailable = true;
		// ScreenChangeNotify covers output/CRTC changes; window moves are picked up from
		// ConfigureNotify, where the monitor under the new origin can be queried directly.
		XRRSelectInput(impl_->display, root, RRScreenChangeNotifyMask);
	}
#endif
#if defined(MH_SEPHA_HAS_XI2)
	int xiEventBase = 0;
	int xiErrorBase = 0;
	if (XQueryExtension(impl_->display, "XInputExtension", &impl_->xiOpcode, &xiEventBase,
			    &xiErrorBase) != 0) {
		int major = 2;
		int minor = 2;
		if (XIQueryVersion(impl_->display, &major, &minor) != Success
		    || major < 2 || (major == 2 && minor < 2)) {
			impl_->xiOpcode = -1;
		} else {
			unsigned char mask[XIMaskLen(XI_LASTEVENT)] = {};
			XISetMask(mask, XI_TouchBegin);
			XISetMask(mask, XI_TouchUpdate);
			XISetMask(mask, XI_TouchEnd);
			XIEventMask eventMask { XIAllDevices, static_cast<int>(sizeof(mask)), mask };
			XISelectEvents(impl_->display, impl_->window, &eventMask, 1);
		}
	}
#endif

	setTitle(descriptor.title);
	// Map first, then ask the window manager for fullscreen. EWMH requests sent while the
	// window is still unmapped are ignored by several window managers, which made
	// `bFullscreen=1` open a windowed application on startup.
	if (state_.visible) {
		show();
	}
	if (state_.fullscreen) {
		setFullscreen(true);
	}
	impl_->refreshMonitorScale(state_);
	XFlush(impl_->display);
}

X11Window::~X11Window()
{
	if (impl_ == nullptr || impl_->display == nullptr) {
		return;
	}
	impl_->state = nullptr; // the callbacks below must not touch a dying window state
	impl_->releasePointerCapture();
	impl_->closeInputMethod();
	if (impl_->activeCursor != 0) {
		XFreeCursor(impl_->display, impl_->activeCursor);
	}
	if (impl_->blankCursor != 0) {
		XFreeCursor(impl_->display, impl_->blankCursor);
	}
	if (impl_->window != 0) {
		XDestroyWindow(impl_->display, impl_->window);
	}
	XCloseDisplay(impl_->display);
}

const char* X11Window::backendName() const noexcept
{
	return "x11";
}

Kld::WindowSystem X11Window::system() const noexcept
{
	return Kld::WindowSystem::X11;
}

bool X11Window::isValid() const noexcept
{
	return impl_ != nullptr && impl_->display != nullptr && impl_->window != 0;
}

Kld::SystemWindowInfo X11Window::nativeWindowInfo() const
{
	Kld::SystemWindowInfo info;
	if (!isValid()) {
		info.unsupportedReason = "the X11 window was not created";
		return info;
	}
	info.system = Kld::WindowSystem::X11;
	info.display = impl_->display;
	info.window = reinterpret_cast<void*>(static_cast<uintptr_t>(impl_->window));
	return info;
}

Extent X11Window::clientSize() const
{
	XWindowAttributes attributes {};
	if (!isValid() || XGetWindowAttributes(impl_->display, impl_->window, &attributes) == 0) {
		return state_.size;
	}
	return Extent { attributes.width, attributes.height };
}

WindowScale X11Window::scale() const
{
	return state_.scale;
}

void X11Window::resize(const Extent& size)
{
	if (!isValid()) {
		return;
	}
	state_.size = size;
	XResizeWindow(impl_->display, impl_->window,
		      static_cast<unsigned>(size.width > 0 ? size.width : 1),
		      static_cast<unsigned>(size.height > 0 ? size.height : 1));
	XFlush(impl_->display);
}

Position X11Window::position() const
{
	if (!isValid()) {
		return state_.position;
	}
	::Window child = 0;
	int x = 0;
	int y = 0;
	const ::Window root = RootWindow(impl_->display, impl_->screen);
	// X11 has no "where is my window": the answer is a coordinate translation against the root.
	if (XTranslateCoordinates(impl_->display, impl_->window, root, 0, 0, &x, &y, &child) == 0) {
		return state_.position;
	}
	return Position { x, y };
}

void X11Window::move(const Position& position)
{
	if (!isValid()) {
		return;
	}
	state_.position = position;
	XMoveWindow(impl_->display, impl_->window, position.x, position.y);
	// A move the application asked for has to be claimed, or the window manager re-places the
	// window on its next layout pass.
	XSizeHints hints {};
	hints.flags = USPosition;
	hints.x = position.x;
	hints.y = position.y;
	XSetWMNormalHints(impl_->display, impl_->window, &hints);
	XFlush(impl_->display);
}

void X11Window::setTitle(std::string_view title)
{
	if (!isValid()) {
		return;
	}
	state_.title.assign(title);
	// ICCCM for old clients, EWMH's UTF-8 property for everything written this century.
	XStoreName(impl_->display, impl_->window, state_.title.c_str());
	XChangeProperty(impl_->display, impl_->window, impl_->netWmName, impl_->utf8String, 8,
			PropModeReplace, reinterpret_cast<const unsigned char*>(state_.title.c_str()),
			static_cast<int>(state_.title.size()));
	XFlush(impl_->display);
}

void X11Window::show()
{
	if (!isValid()) {
		return;
	}
	state_.visible = true;
	XMapWindow(impl_->display, impl_->window);
	XFlush(impl_->display);
}

void X11Window::hide()
{
	if (!isValid()) {
		return;
	}
	state_.visible = false;
	XUnmapWindow(impl_->display, impl_->window);
	XFlush(impl_->display);
}

bool X11Window::isVisible() const
{
	return state_.visible;
}

void X11Window::Impl::refreshInputLanguage(WindowState& state, bool emitEvent)
{
	if (display == nullptr) {
		return;
	}
	XkbStateRec xkbState {};
	if (XkbGetState(display, XkbUseCoreKbd, &xkbState) != Success) {
		return;
	}
	lastXkbGroup = static_cast<int>(xkbState.group);
	XkbDescPtr desc = XkbGetKeyboard(display, XkbGroupNamesMask, XkbUseCoreKbd);
	if (desc == nullptr || desc->names == nullptr) {
		if (desc != nullptr) XkbFreeKeyboard(desc, 0, True);
		return;
	}
	const Atom groupAtom = (xkbState.group < XkbNumKbdGroups) ? desc->names->groups[xkbState.group] : 0;
	std::string nextTag;
	if (groupAtom != 0) {
		char* name = XGetAtomName(display, groupAtom);
		if (name != nullptr) {
			nextTag = bcp47FromXkbGroupName(name);
			XFree(name);
		}
	}
	XkbFreeKeyboard(desc, 0, True);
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
}

void X11Window::setFullscreen(bool fullscreen)
{
	setFullscreenMode(fullscreen ? FullscreenMode::BorderlessFullscreen : FullscreenMode::Windowed);
}

void X11Window::setFullscreenMode(FullscreenMode mode)
{
	state_.fullscreenMode = mode;
	const bool fullscreen = (mode != FullscreenMode::Windowed);
	state_.fullscreen = fullscreen;
	if (!isValid()) {
		return;
	}
	if (impl_->netWmBypassCompositor != 0) {
		const unsigned long bypass = (mode == FullscreenMode::ExclusiveFullscreen) ? 1ul : 0ul;
		XChangeProperty(impl_->display, impl_->window, impl_->netWmBypassCompositor,
			XA_CARDINAL, 32, PropModeReplace,
			reinterpret_cast<const unsigned char*>(&bypass), 1);
	}
	// EWMH: a client message to the root, asking the window manager to add or remove the state.
	XEvent request {};
	request.type = ClientMessage;
	request.xclient.window = impl_->window;
	request.xclient.message_type = impl_->netWmState;
	request.xclient.format = 32;
	request.xclient.data.l[0] = fullscreen ? 1 : 0; // _NET_WM_STATE_ADD / _NET_WM_STATE_REMOVE
	request.xclient.data.l[1] = static_cast<long>(impl_->netWmStateFullscreen);
	request.xclient.data.l[2] = 0;
	request.xclient.data.l[3] = 1; // source indication: a normal application
	XSendEvent(impl_->display, RootWindow(impl_->display, impl_->screen), False,
		   SubstructureRedirectMask | SubstructureNotifyMask, &request);
	XFlush(impl_->display);
}

bool X11Window::isFullscreen() const
{
	return state_.fullscreen;
}

FullscreenMode X11Window::fullscreenMode() const
{
	return state_.fullscreenMode;
}

Clipboard* X11Window::clipboard()
{
	if (!clipboard_)
		clipboard_ = std::make_unique<X11Clipboard>();
	return clipboard_.get();
}

bool X11Window::beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects)
{
	if (!clipboard_)
		clipboard_ = std::make_unique<X11Clipboard>();
	return clipboard_->beginDrag(payload, static_cast<std::uint8_t>(allowedEffects));
}


void X11Window::setOwner(Window* owner)
{
	state_.owner = owner;
	if (!isValid()) {
		return;
	}
	::Window transient = 0;
	if (owner != nullptr) {
		const Kld::SystemWindowInfo info = owner->nativeWindowInfo();
		if (info.window != nullptr) {
			transient = static_cast<::Window>(reinterpret_cast<std::uintptr_t>(info.window));
		}
	}
	if (transient != 0) {
		XSetTransientForHint(impl_->display, impl_->window, transient);
	} else if (impl_->wmTransientFor != 0) {
		XDeleteProperty(impl_->display, impl_->window, impl_->wmTransientFor);
	}
	XFlush(impl_->display);
}

Window* X11Window::owner() const
{
	return state_.owner;
}

void X11Window::setModal(bool modal)
{
	state_.modal = modal;
	if (!isValid() || impl_->netWmState == 0 || impl_->netWmStateModal == 0) {
		return;
	}
	std::vector<Atom> states;
	Atom actualType = 0;
	int actualFormat = 0;
	unsigned long count = 0;
	unsigned long remaining = 0;
	unsigned char* data = nullptr;
	if (XGetWindowProperty(impl_->display, impl_->window, impl_->netWmState, 0, 64, False,
			XA_ATOM, &actualType, &actualFormat, &count, &remaining, &data) == Success) {
		const Atom* atoms = reinterpret_cast<const Atom*>(data);
		for (unsigned long index = 0; atoms != nullptr && index < count; ++index) {
			if (atoms[index] != impl_->netWmStateModal) {
				states.push_back(atoms[index]);
			}
		}
		if (data != nullptr) {
			XFree(data);
		}
	}
	if (modal) {
		states.push_back(impl_->netWmStateModal);
	}
	XChangeProperty(impl_->display, impl_->window, impl_->netWmState, XA_ATOM, 32, PropModeReplace,
			states.empty() ? nullptr : reinterpret_cast<const unsigned char*>(states.data()),
			static_cast<int>(states.size()));
	XFlush(impl_->display);
}

bool X11Window::isModal() const
{
	return state_.modal;
}

Cursor X11Window::Impl::ensureBlankCursor()
{
	if (blankCursor == 0) {
		static const char kTransparent = 0;
		const Pixmap pixmap =
			XCreateBitmapFromData(display, window, &kTransparent, 1, 1);
		XColor background {};
		blankCursor = XCreatePixmapCursor(display, pixmap, pixmap, &background,
						  &background, 0, 0);
		XFreePixmap(display, pixmap);
	}
	return blankCursor;
}

void X11Window::Impl::selectRawMotion(bool enabled)
{
#if defined(MH_SEPHA_HAS_XI2)
	if (display == nullptr || xiOpcode < 0 || xiRawMotionSelected == enabled) {
		return;
	}
	unsigned char mask[XIMaskLen(XI_LASTEVENT)] = {};
	if (enabled) {
		XISetMask(mask, XI_RawMotion);
	}
	XIEventMask eventMask { XIAllMasterDevices, static_cast<int>(sizeof(mask)), mask };
	XISelectEvents(display, RootWindow(display, screen), &eventMask, 1);
	xiRawMotionSelected = enabled;
	XFlush(display);
#else
	(void)enabled;
#endif
}

void X11Window::Impl::acquirePointerCapture()
{
	if (display == nullptr || window == 0) {
		return;
	}
	XWindowAttributes attributes {};
	if (XGetWindowAttributes(display, window, &attributes) != 0) {
		relativeX_ = attributes.width / 2;
		relativeY_ = attributes.height / 2;
	}
	pendingPointerWarp = false;
	hasPointer = false;
	rawAccumulator.reset();
	if (!pointerGrabbed) {
		const int status = XGrabPointer(
			display, window, True,
			ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
			GrabModeAsync, GrabModeAsync, window, ensureBlankCursor(), CurrentTime);
		pointerGrabbed = (status == GrabSuccess);
	}
	selectRawMotion(true);
	XWarpPointer(display, None, window, 0, 0, 0, 0, relativeX_, relativeY_);
	XFlush(display);
}

void X11Window::Impl::releasePointerCapture()
{
	pendingPointerWarp = false;
	if (display == nullptr) {
		return;
	}
	selectRawMotion(false);
	if (pointerGrabbed) {
		XUngrabPointer(display, CurrentTime);
		pointerGrabbed = false;
	}
	XFlush(display);
}

void X11Window::Impl::replaceActiveCursor(Cursor cursor)
{
	if (display != nullptr && activeCursor != 0) {
		XFreeCursor(display, activeCursor);
	}
	activeCursor = cursor;
}

void X11Window::Impl::applyWindowCursor(const WindowState& state)
{
	if (display == nullptr || window == 0) {
		return;
	}
	if (!state.cursorVisible) {
		XDefineCursor(display, window, ensureBlankCursor());
	} else if (activeCursor != 0) {
		XDefineCursor(display, window, activeCursor);
	} else {
		XUndefineCursor(display, window);
	}
	XFlush(display);
}

void X11Window::setCursorVisible(bool visible)
{
	if (!isValid()) {
		return;
	}
	state_.cursorVisible = visible;
	impl_->applyWindowCursor(state_);
}

void X11Window::setCursorShape(PointerCursorShape shape)
{
	state_.cursorShape = shape;
	state_.customCursor = false;
	state_.customCursorSize = Extent {};
	state_.customCursorHotspot = Position {};
	if (!isValid()) {
		return;
	}
	Cursor cursor = 0;
#if defined(MH_SEPHA_HAS_XCURSOR)
	cursor = XcursorLibraryLoadCursor(impl_->display, x11CursorThemeName(shape));
#endif
	if (cursor == 0) {
		cursor = XCreateFontCursor(impl_->display, x11CursorFontGlyph(shape));
	}
	impl_->replaceActiveCursor(cursor);
	impl_->applyWindowCursor(state_);
}

PointerCursorShape X11Window::cursorShape() const
{
	return state_.cursorShape;
}

bool X11Window::setCustomCursor(const CursorBitmap& bitmap)
{
	if (!bitmap.valid() || !isValid()) {
		return false;
	}
#if defined(MH_SEPHA_HAS_XCURSOR)
	const std::vector<std::uint32_t> argb = premultiplyCursorArgb32(bitmap);
	if (argb.empty()) {
		return false;
	}
	XcursorImage* image = XcursorImageCreate(bitmap.width, bitmap.height);
	if (image == nullptr) {
		return false;
	}
	const Position hotspot = clampedCursorHotspot(bitmap);
	image->xhot = static_cast<XcursorDim>(hotspot.x);
	image->yhot = static_cast<XcursorDim>(hotspot.y);
	std::memcpy(image->pixels, argb.data(), argb.size() * sizeof(std::uint32_t));
	const Cursor cursor = XcursorImageLoadCursor(impl_->display, image);
	XcursorImageDestroy(image);
	if (cursor == 0) {
		return false;
	}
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

void X11Window::clearCustomCursor()
{
	if (!state_.customCursor) {
		return;
	}
	setCursorShape(state_.cursorShape);
}

bool X11Window::hasCustomCursor() const
{
	return state_.customCursor;
}

void X11Window::setRelativePointerMode(bool enabled)
{
	state_.relativePointerMode = enabled;
	if (!isValid()) {
		return;
	}
	impl_->relativePointer_ = enabled;
	if (!enabled) {
		impl_->pendingPointerWarp = false;
		impl_->rawAccumulator.reset();
		impl_->releasePointerCapture();
		impl_->applyWindowCursor(state_);
		return;
	}
	impl_->acquirePointerCapture();
}

bool X11Window::isRelativePointerMode() const
{
	return state_.relativePointerMode;
}

void X11Window::setTextInputEnabled(bool enabled)
{
	state_.textInputEnabled = enabled;
	if (impl_ != nullptr && !enabled) {
		impl_->compose.reset();
	}
	if (impl_ == nullptr || impl_->ic == nullptr) {
		return;
	}
	// With composition off the IM must stop filtering keys, and the pre-edit it was drawing has
	// to be retracted - otherwise a half-typed word would stay on screen after a field blurred.
	if (enabled) {
		XSetICFocus(impl_->ic);
	} else {
		XUnsetICFocus(impl_->ic);
		impl_->preedit.clear();
	}
}

bool X11Window::supportsTextComposition() const
{
	return impl_ != nullptr && (impl_->ic != nullptr || impl_->compose.available());
}

void X11Window::setTextInputCursor(const TextInputCursor& cursor)
{
	state_.textInputCursor = cursor;
	if (impl_ == nullptr || impl_->ic == nullptr) {
		return;
	}
	XPoint spot {
		static_cast<short>(cursor.x),
		static_cast<short>(cursor.y + cursor.height)
	};
	XVaNestedList preeditAttrs = XVaCreateNestedList(0, XNSpotLocation, &spot, nullptr);
	if (preeditAttrs != nullptr) {
		XSetICValues(impl_->ic, XNPreeditAttributes, preeditAttrs, nullptr);
		XFree(preeditAttrs);
	}
}

std::string_view X11Window::inputLanguage() const
{
	return state_.inputLanguage;
}

void X11Window::injectEvent(const Event& event)
{
	if (impl_ == nullptr) {
		return;
	}
	impl_->ready.push_back(event);
}

bool X11Window::pollEvent(Event& event)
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

void X11Window::waitForEvents(int timeoutMilliseconds)
{
	if (clipboard_)
		clipboard_->pump();
	if (!isValid()) {
		return;
	}
	if (!impl_->ready.empty() || XPending(impl_->display) > 0) {
		impl_->pump(state_);
		return;
	}
	if (timeoutMilliseconds < 0) {
		// Blocking: XNextEvent is the only call that sleeps for us, so take one event and let
		// pump() collect whatever came with it.
		XEvent xevent {};
		XNextEvent(impl_->display, &xevent);
		impl_->translate(xevent, state_);
		impl_->pump(state_);
		return;
	}
	pollfd descriptor {};
	descriptor.fd = ConnectionNumber(impl_->display);
	descriptor.events = POLLIN;
	if (poll(&descriptor, 1, timeoutMilliseconds) > 0) {
		impl_->pump(state_);
	}
}

void X11Window::requestClose()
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
