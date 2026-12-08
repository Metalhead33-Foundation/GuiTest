/**
 * @file SphNullWindow.cpp
 * @brief The bookkeeping half of the platform-independent window.
 */
#include "SphNullWindow.hpp"

namespace Sph {

NullWindow::NullWindow(const WindowDescriptor& descriptor)
	: size_(descriptor.size)
	, position_(descriptor.position)
	, title_(descriptor.title)
	, visible_(!descriptor.hidden)
	, fullscreen_(descriptor.fullscreen)
	, cursorVisible_(true)
	, textInputEnabled_(false)
	, quitRequested_(false)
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
	return size_;
}

void NullWindow::resize(const Extent& size)
{
	size_ = size;
}

Position NullWindow::position() const
{
	return position_;
}

void NullWindow::move(const Position& position)
{
	position_ = position;
}

void NullWindow::setTitle(std::string_view title)
{
	title_.assign(title);
}

void NullWindow::show()
{
	visible_ = true;
}

void NullWindow::hide()
{
	visible_ = false;
}

bool NullWindow::isVisible() const
{
	return visible_;
}

void NullWindow::setFullscreen(bool fullscreen)
{
	fullscreen_ = fullscreen;
}

bool NullWindow::isFullscreen() const
{
	return fullscreen_;
}

void NullWindow::setCursorVisible(bool visible)
{
	cursorVisible_ = visible;
}

void NullWindow::setTextInputEnabled(bool enabled)
{
	textInputEnabled_ = enabled;
}

bool NullWindow::pollEvent(Event& event)
{
	// One close request, one event: the flag is cleared so a host that keeps polling does not
	// see the same Quit forever and cannot tell it apart from a second request.
	if (!quitRequested_) {
		return false;
	}
	quitRequested_ = false;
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
	quitRequested_ = true;
}

}
