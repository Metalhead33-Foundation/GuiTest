/**
 * @file SphAndroidWindow.cpp
 * @brief The Android backend: a borrowed `ANativeWindow` and forwarded `AInputEvent`s.
 *
 * @warning Not compiled on this repository's host; building it needs the NDK. `Sepha.pro` adds it
 *          inside an `android` scope only, so it is verified by review.
 */
#include "SphAndroidWindow.hpp"
#include "SphAndroidClipboard.hpp"
#include <android/input.h>
#include <android/keycodes.h>
#include <android/native_window.h>
#include <cstdint>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <thread>
#include <chrono>

namespace Sph {
namespace {

/** @brief Maps an Android key code to Sepha's named keys. */
KeyCode keyCodeFromAndroid(int32_t key) noexcept
{
	switch (key) {
		case AKEYCODE_ESCAPE: return KeyCode::Escape;
		case AKEYCODE_ENTER: return KeyCode::Enter;
		case AKEYCODE_NUMPAD_ENTER: return KeyCode::Enter;
		case AKEYCODE_TAB: return KeyCode::Tab;
		case AKEYCODE_DEL: return KeyCode::Backspace;
		case AKEYCODE_FORWARD_DEL: return KeyCode::Delete;
		case AKEYCODE_INSERT: return KeyCode::Insert;
		case AKEYCODE_MOVE_HOME: return KeyCode::Home;
		case AKEYCODE_MOVE_END: return KeyCode::End;
		case AKEYCODE_PAGE_UP: return KeyCode::PageUp;
		case AKEYCODE_PAGE_DOWN: return KeyCode::PageDown;
		case AKEYCODE_STAR: return KeyCode::Unknown;
		case AKEYCODE_DPAD_LEFT: return KeyCode::Left;
		case AKEYCODE_DPAD_RIGHT: return KeyCode::Right;
		case AKEYCODE_DPAD_UP: return KeyCode::Up;
		case AKEYCODE_DPAD_DOWN: return KeyCode::Down;
		case AKEYCODE_SPACE: return KeyCode::Space;
		case AKEYCODE_SHIFT_LEFT: return KeyCode::LeftShift;
		case AKEYCODE_SHIFT_RIGHT: return KeyCode::RightShift;
		case AKEYCODE_CTRL_LEFT: return KeyCode::LeftControl;
		case AKEYCODE_CTRL_RIGHT: return KeyCode::RightControl;
		case AKEYCODE_ALT_LEFT: return KeyCode::LeftAlt;
		case AKEYCODE_ALT_RIGHT: return KeyCode::RightAlt;
		case AKEYCODE_META_LEFT: return KeyCode::LeftSuper;
		case AKEYCODE_META_RIGHT: return KeyCode::RightSuper;
		case AKEYCODE_CAPS_LOCK: return KeyCode::CapsLock;
		case AKEYCODE_NUM_LOCK: return KeyCode::NumLock;
		case AKEYCODE_SCROLL_LOCK: return KeyCode::ScrollLock;
		case AKEYCODE_SYSRQ: return KeyCode::PrintScreen;
		case AKEYCODE_BREAK: return KeyCode::Pause;
		case AKEYCODE_MENU: return KeyCode::Menu;
		case AKEYCODE_F1: case AKEYCODE_F2: case AKEYCODE_F3: case AKEYCODE_F4: case AKEYCODE_F5:
		case AKEYCODE_F6: case AKEYCODE_F7: case AKEYCODE_F8: case AKEYCODE_F9: case AKEYCODE_F10:
		case AKEYCODE_F11: case AKEYCODE_F12:
			return static_cast<KeyCode>(static_cast<std::uint16_t>(KeyCode::F1)
						    + static_cast<std::uint16_t>(key - AKEYCODE_F1));
		default: return KeyCode::Unknown;
	}
}

/** @brief The modifiers an `AInputEvent` reports, as Sepha bits. */
KeyModifiers modifiersFromMetaState(int32_t metaState) noexcept
{
	KeyModifiers modifiers = 0;
	if ((metaState & AMETA_SHIFT_ON) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Shift);
	}
	if ((metaState & AMETA_CTRL_ON) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Control);
	}
	if ((metaState & AMETA_ALT_ON) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Alt);
	}
	if ((metaState & AMETA_META_ON) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Super);
	}
	return modifiers;
}

/** @brief Appends one code point as UTF-8 to a @ref TextEvent. */
void appendCodePoint(TextEvent& text, char32_t codepoint) noexcept
{
	char bytes[4] = {};
	std::uint8_t length = 0;
	if (codepoint < 0x80) {
		bytes[0] = static_cast<char>(codepoint);
		length = 1;
	} else if (codepoint < 0x800) {
		bytes[0] = static_cast<char>(0xc0 | (codepoint >> 6));
		bytes[1] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 2;
	} else if (codepoint < 0x10000) {
		bytes[0] = static_cast<char>(0xe0 | (codepoint >> 12));
		bytes[1] = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
		bytes[2] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 3;
	} else {
		bytes[0] = static_cast<char>(0xf0 | (codepoint >> 18));
		bytes[1] = static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f));
		bytes[2] = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
		bytes[3] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 4;
	}
	for (std::uint8_t index = 0; index < length; ++index) {
		if (text.length < maxTextBytes) {
			text.text[text.length++] = bytes[index];
		}
	}
}

}

}
namespace Sph {

/** @brief The surface reference and the queued events. */
struct AndroidWindow::Impl {
	/** @brief The activity's surface; this backend holds its own reference. */
	ANativeWindow* surface = nullptr;
	/** @brief Owning object's state. */
	WindowState* state = nullptr;
	/** @brief Translated events waiting for the host. */
	std::deque<Event> ready;
	/** @brief Where the pointer was, so a move can report a delta. */
	int lastPointerX = 0;
	/** @brief See @ref lastPointerX. */
	int lastPointerY = 0;
	/** @brief True once a motion event has been seen. */
	bool hasPointer = false;

	/** @brief Translates an `AKeyEvent`. */
	void translateKeyEvent(const AInputEvent* event);
	/** @brief Translates an `AMotionEvent`. */
	void translateMotionEvent(const AInputEvent* event);
};

void AndroidWindow::Impl::translateKeyEvent(const AInputEvent* event)
{
	const int32_t action = AKeyEvent_getAction(event);
	const bool pressed = action == AKEY_EVENT_ACTION_DOWN;
	if (!pressed && action != AKEY_EVENT_ACTION_UP) {
		return;
	}
	const KeyModifiers modifiers = modifiersFromMetaState(AKeyEvent_getMetaState(event));

	Event keyEvent;
	keyEvent.kind = EventKind::Key;
	keyEvent.key.code = keyCodeFromAndroid(AKeyEvent_getKeyCode(event));
	keyEvent.key.modifiers = modifiers;
	keyEvent.key.pressed = pressed;
	// Android reports a repeat count rather than a flag.
	keyEvent.key.repeat = pressed && AKeyEvent_getRepeatCount(event) > 0;
	ready.push_back(keyEvent);

	if (!pressed || !state->textInputEnabled) {
		return;
	}
	const int32_t character = AKeyEvent_getUnicodeChar(event);
	// A negative or combined result carries flags in the high bits ("combining accent"); a flat
	// TextEvent cannot express a combining mark, so it is dropped rather than inserted as garbage.
	if (character <= 0 || (character & 0x80000000) != 0) {
		return;
	}
	// Control turns a keystroke into a chord, and a chord is not typing.
	if ((modifiers & static_cast<KeyModifiers>(KeyModifier::Control)) != 0) {
		return;
	}
	TextEvent text;
	appendCodePoint(text, static_cast<char32_t>(character));
	if (text.length == 0) {
		return;
	}
	Event textEvent;
	textEvent.kind = EventKind::Text;
	textEvent.text = text;
	ready.push_back(textEvent);
}

void AndroidWindow::Impl::translateMotionEvent(const AInputEvent* event)
{
	const int32_t masked = AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK;
	// The surface's pixels are the client coordinates. Multi-touch is a documented gap, so only
	// the primary pointer is read.
	const int x = static_cast<int>(AMotionEvent_getX(event, 0));
	const int y = static_cast<int>(AMotionEvent_getY(event, 0));
	const KeyModifiers modifiers = modifiersFromMetaState(AMotionEvent_getMetaState(event));

	if (masked == AMOTION_EVENT_ACTION_MOVE || masked == AMOTION_EVENT_ACTION_HOVER_MOVE) {
		Event move;
		move.kind = EventKind::MouseMove;
		move.mouseMove.x = x;
		move.mouseMove.y = y;
		move.mouseMove.dx = hasPointer ? x - lastPointerX : 0;
		move.mouseMove.dy = hasPointer ? y - lastPointerY : 0;
		move.mouseMove.modifiers = modifiers;
		lastPointerX = x;
		lastPointerY = y;
		hasPointer = true;
		ready.push_back(move);
		return;
	}
	if (masked == AMOTION_EVENT_ACTION_SCROLL) {
		Event wheel;
		wheel.kind = EventKind::MouseWheel;
		wheel.mouseWheel.x = x;
		wheel.mouseWheel.y = y;
		wheel.mouseWheel.deltaY =
			AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_VSCROLL, 0);
		wheel.mouseWheel.deltaX =
			AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HSCROLL, 0);
		wheel.mouseWheel.modifiers = modifiers;
		ready.push_back(wheel);
		return;
	}
	if (masked != AMOTION_EVENT_ACTION_DOWN && masked != AMOTION_EVENT_ACTION_UP) {
		return;
	}
	// A touch has no button: the platform's own convention is that the primary pointer is left.
	Event click;
	click.kind = EventKind::MouseButton;
	click.mouseButton.x = x;
	click.mouseButton.y = y;
	click.mouseButton.button = MouseButton::Left;
	click.mouseButton.pressed = masked == AMOTION_EVENT_ACTION_DOWN;
	click.mouseButton.clicks = 1;
	click.mouseButton.modifiers = modifiers;
	ready.push_back(click);
}

}

namespace Sph {

AndroidWindow::AndroidWindow(void* nativeWindow, const WindowDescriptor& descriptor)
	: impl_(std::make_unique<Impl>()), state_(windowStateFrom(descriptor))
{
	if (nativeWindow == nullptr) {
		throw std::runtime_error("Sph::AndroidWindow: the activity gave no surface");
	}
	impl_->state = &state_;
	impl_->surface = static_cast<ANativeWindow*>(nativeWindow);
	// The activity may release its own reference at any time once `surfaceCreated` returns, so this
	// backend takes one of its own.
	ANativeWindow_acquire(impl_->surface);
	// The surface, not the descriptor, is authoritative for the size.
	const int32_t width = ANativeWindow_getWidth(impl_->surface);
	const int32_t height = ANativeWindow_getHeight(impl_->surface);
	if (width > 0 && height > 0) {
		state_.size = Extent { width, height };
	}
	// The surface exists from the moment it is handed over, so the window starts visible.
	state_.visible = true;
}

AndroidWindow::~AndroidWindow()
{
	if (impl_ != nullptr && impl_->surface != nullptr) {
		ANativeWindow_release(impl_->surface);
		impl_->surface = nullptr;
	}
}

void AndroidWindow::handleInputEvent(const void* inputEvent)
{
	if (impl_ == nullptr || impl_->surface == nullptr || inputEvent == nullptr) {
		return;
	}
	const AInputEvent* event = static_cast<const AInputEvent*>(inputEvent);
	switch (AInputEvent_getType(event)) {
		case AINPUT_EVENT_TYPE_KEY:
			impl_->translateKeyEvent(event);
			break;
		case AINPUT_EVENT_TYPE_MOTION:
			impl_->translateMotionEvent(event);
			break;
		default:
			break;
	}
}

void AndroidWindow::invalidate() noexcept
{
	if (impl_ == nullptr || impl_->surface == nullptr) {
		return;
	}
	ANativeWindow_release(impl_->surface);
	impl_->surface = nullptr;
	state_.visible = false;
}

const char* AndroidWindow::backendName() const noexcept
{
	return "android";
}

Kld::WindowSystem AndroidWindow::system() const noexcept
{
	return Kld::WindowSystem::Android;
}

bool AndroidWindow::isValid() const noexcept
{
	return impl_ != nullptr && impl_->surface != nullptr;
}

Kld::SystemWindowInfo AndroidWindow::nativeWindowInfo() const
{
	Kld::SystemWindowInfo info;
	if (!isValid()) {
		info.unsupportedReason = "the activity's surface is gone";
		return info;
	}
	// `Kld::WindowSystem::Android` names the drawable in the window slot and has no display: an
	// `ANativeWindow` *is* the connection.
	info.system = Kld::WindowSystem::Android;
	info.window = impl_->surface;
	return info;
}

Extent AndroidWindow::clientSize() const
{
	if (!isValid()) {
		return state_.size;
	}
	const int32_t width = ANativeWindow_getWidth(impl_->surface);
	const int32_t height = ANativeWindow_getHeight(impl_->surface);
	if (width <= 0 || height <= 0) {
		return state_.size;
	}
	return Extent { width, height };
}

WindowScale AndroidWindow::scale() const
{
	return state_.scale;
}

void AndroidWindow::setScale(WindowScale scale)
{
	const WindowScale next = normaliseScale(scale);
	if (next.device == state_.scale.device && next.text == state_.scale.text) {
		return;
	}
	state_.scale = next;
	if (impl_ == nullptr) {
		return;
	}
	Event event;
	event.kind = EventKind::Window;
	event.window.kind = WindowEventKind::ScaleChanged;
	event.window.scale = next;
	impl_->ready.push_back(event);
}

void AndroidWindow::resize(const Extent& size)
{
	// Recorded, not applied: the activity's layout owns the surface geometry. A caller that wants a
	// different surface size sets it on the activity and constructs a new window from the new
	// `ANativeWindow`.
	state_.size = size;
}

Position AndroidWindow::position() const
{
	// A surface is the whole activity, so it has no meaningful position.
	return Position { 0, 0 };
}

void AndroidWindow::move(const Position& position)
{
	state_.position = position;
}

void AndroidWindow::setTitle(std::string_view title)
{
	// The activity's label is the title, and it is a manifest entry, not a window property.
	state_.title.assign(title);
}

void AndroidWindow::show()
{
	state_.visible = true;
}

void AndroidWindow::hide()
{
	state_.visible = false;
}

bool AndroidWindow::isVisible() const
{
	return state_.visible && isValid();
}

void AndroidWindow::setFullscreen(bool fullscreen)
{
	// An activity is fullscreen by manifest or by system UI flags, not by a window request.
	state_.fullscreen = fullscreen;
}

bool AndroidWindow::isFullscreen() const
{
	return state_.fullscreen;
}

void AndroidWindow::setCursorVisible(bool visible)
{
	// There is no system pointer to hide on a touch screen.
	state_.cursorVisible = visible;
}

void AndroidWindow::setNativeDragFunction(std::function<bool(const ClipboardPayload&, DragDropEffects)> function)
{
	dragFunction_ = std::move(function);
}

bool AndroidWindow::beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects)
{
	return dragFunction_ ? dragFunction_(payload, allowedEffects) : false;
}

Clipboard* AndroidWindow::clipboard()
{
	if (!clipboard_)
		clipboard_ = std::make_unique<AndroidClipboard>();
	return clipboard_.get();
}

void AndroidWindow::setOwner(Window* owner)
{
	state_.owner = owner;
}

Window* AndroidWindow::owner() const
{
	return state_.owner;
}

void AndroidWindow::setModal(bool modal)
{
	state_.modal = modal;
}

bool AndroidWindow::isModal() const
{
	return state_.modal;
}

void AndroidWindow::setTextInputEnabled(bool enabled)
{
	state_.textInputEnabled = enabled;
}

bool AndroidWindow::supportsTextComposition() const
{
	// Composition needs the Java `InputConnection` bridge, which this backend does not
	// have yet.
	return false;
}

void AndroidWindow::injectEvent(const Event& event)
{
	impl_->ready.push_back(event);
}

bool AndroidWindow::pollEvent(Event& event)
{
	if (impl_ == nullptr || impl_->ready.empty()) {
		return false;
	}
	event = impl_->ready.front();
	impl_->ready.pop_front();
	return true;
}

void AndroidWindow::waitForEvents(int timeoutMilliseconds)
{
	// There is no queue to wait on: input is pushed by the host, so the only useful wait is a
	// frame-paced sleep, which is exactly what a host with no events wants.
	if (impl_ != nullptr && !impl_->ready.empty()) {
		return;
	}
	if (timeoutMilliseconds > 0) {
		std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMilliseconds));
	}
}

void AndroidWindow::requestClose()
{
	if (impl_ == nullptr) {
		return;
	}
	// The activity's back gesture can call this; the host decides what "close" means here.
	state_.quitRequested = true;
	Event event;
	event.kind = EventKind::Quit;
	impl_->ready.push_back(event);
}

}

