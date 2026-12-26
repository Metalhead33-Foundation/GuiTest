/**
 * @file SphNullWindow.cpp
 * @brief The bookkeeping half of the platform-independent window.
 */
#include "SphNullWindow.hpp"
#include <Sepha/Platform/SphPlatformAdapters.hpp>

namespace Sph {

NullWindow::NullWindow(const WindowDescriptor& descriptor)
	: state_(windowStateFrom(descriptor))
{
}

const char* NullWindow::backendName() const noexcept
{
	return "null";
}

Kld::WindowSystem NullWindow::system() const noexcept
{
	return Kld::WindowSystem::Unknown;
}

bool NullWindow::isValid() const noexcept
{
	// No window exists, and saying so is what lets a host distinguish "headless on purpose"
	// from "the native backend failed to create one".
	return false;
}

Kld::SystemWindowInfo NullWindow::nativeWindowInfo() const
{
	// A default descriptor: system Unknown, no handles, no reason. `usable()` is false, so a
	// Kaldi backend refuses to be created from it with its own message instead of dereferencing
	// a null drawable.
	return Kld::SystemWindowInfo {};
}

Extent NullWindow::clientSize() const
{
	return state_.size;
}

void NullWindow::resize(const Extent& size)
{
	state_.size = size;
}

Position NullWindow::position() const
{
	return state_.position;
}

void NullWindow::move(const Position& position)
{
	state_.position = position;
}

void NullWindow::setTitle(std::string_view title)
{
	state_.title.assign(title);
}

void NullWindow::show()
{
	state_.visible = true;
}

void NullWindow::hide()
{
	state_.visible = false;
}

bool NullWindow::isVisible() const
{
	return state_.visible;
}

void NullWindow::setFullscreen(bool fullscreen)
{
	setFullscreenMode(fullscreen ? FullscreenMode::BorderlessFullscreen : FullscreenMode::Windowed);
}

bool NullWindow::isFullscreen() const
{
	return state_.fullscreen;
}

void NullWindow::setFullscreenMode(FullscreenMode mode)
{
	state_.fullscreenMode = mode;
	state_.fullscreen = (mode != FullscreenMode::Windowed);
}

FullscreenMode NullWindow::fullscreenMode() const
{
	return state_.fullscreenMode;
}

void NullWindow::setCursorVisible(bool visible)
{
	state_.cursorVisible = visible;
}

void NullWindow::setCursorShape(PointerCursorShape shape)
{
	state_.cursorShape = shape;
	state_.customCursor = false;
	state_.customCursorSize = Extent {};
	state_.customCursorHotspot = Position {};
}

PointerCursorShape NullWindow::cursorShape() const
{
	return state_.cursorShape;
}

bool NullWindow::setCustomCursor(const CursorBitmap& bitmap)
{
	if (!bitmap.valid()) {
		return false;
	}
	state_.customCursor = true;
	state_.customCursorSize = Extent { bitmap.width, bitmap.height };
	state_.customCursorHotspot = clampedCursorHotspot(bitmap);
	return true;
}

void NullWindow::clearCustomCursor()
{
	state_.customCursor = false;
	state_.customCursorSize = Extent {};
	state_.customCursorHotspot = Position {};
}

bool NullWindow::hasCustomCursor() const
{
	return state_.customCursor;
}

void NullWindow::setRelativePointerMode(bool enabled)
{
	state_.relativePointerMode = enabled;
}

bool NullWindow::isRelativePointerMode() const
{
	return state_.relativePointerMode;
}

void NullWindow::setTextInputEnabled(bool enabled)
{
	state_.textInputEnabled = enabled;
}

bool NullWindow::supportsTextComposition() const
{
	// There is no system to ask, so there is nothing to compose with.
	return false;
}

void NullWindow::setTextInputCursor(const TextInputCursor& cursor)
{
	state_.textInputCursor = cursor;
}

std::string_view NullWindow::inputLanguage() const
{
	return state_.inputLanguage;
}

void NullWindow::setInputLanguage(std::string_view language)
{
	state_.inputLanguage.assign(language);
}

void NullWindow::setOwner(Window* owner)
{
	state_.owner = owner;
}

Window* NullWindow::owner() const
{
	return state_.owner;
}

void NullWindow::setModal(bool modal)
{
	state_.modal = modal;
}

bool NullWindow::isModal() const
{
	return state_.modal;
}

void NullWindow::injectEvent(const Event& event)
{
	ready_.push_back(event);
}

bool NullWindow::pollEvent(Event& event)
{
	// Injected events first, in the order a host fed them: this window has no system to
	// produce any of its own.
	if (!ready_.empty()) {
		event = ready_.front();
		ready_.pop_front();
		return true;
	}
	// One close request, one event: the flag is cleared so a host that keeps polling does not
	// see the same Quit forever and cannot tell it apart from a second request.
	if (!state_.quitRequested) {
		return false;
	}
	state_.quitRequested = false;
	event = Event {};
	event.kind = EventKind::Quit;
	return true;
}

void NullWindow::waitForEvents(int timeoutMilliseconds)
{
	(void)timeoutMilliseconds;
}

void NullWindow::requestClose()
{
	state_.quitRequested = true;
}

bool NullWindow::beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects)
{
	dragPayload_ = payload;
	dragAllowed_ = allowedEffects;
	nativeDragActive_ = allowedEffects != 0 && !payload.empty();
	return nativeDragActive_;
}

}
