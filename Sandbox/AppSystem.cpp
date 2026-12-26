#include "AppSystem.hpp"
#include "Log.hpp"
#include <Sepha/SphWindowFactory.hpp>
#include <algorithm>
#include <chrono>
#include <string>

namespace {

/**
 * @brief One line describing the drawable this run got, for the start-up log.
 * @param window Window to describe.
 * @return Backend and size, or the reason there is no drawable.
 *
 * Worth printing because the two interesting failures look identical from outside: a build with
 * no Sepha backend at all, and a session whose display could not be reached. The window tells the
 * two apart through `isValid()` and `nativeWindowInfo().unsupportedReason`, and this is where
 * that answer reaches a human.
 */
std::string describeWindow(const Sph::Window& window)
{
	if (!window.isValid()) {
		return std::string("no native drawable (") + window.backendName() + " backend)";
	}
	const Kld::SystemWindowInfo info = window.nativeWindowInfo();
	const Sph::Extent size = window.clientSize();
	return std::string(window.backendName()) + " backend on "
		+ std::string(Kld::windowSystemName(info.system)) + ", "
		+ std::to_string(size.width) + "x" + std::to_string(size.height);
}

} // namespace

AppSystem::AppSystem(const std::string &title, int offsetX, int offsetY, int width, int height,
					 bool fullscreen)
	: width(width), height(height)
{
	Sph::WindowDescriptor descriptor;
	descriptor.title = title;
	descriptor.size = Sph::Extent{ width, height };
	// A negative component is Sepha's "let the system place it", which is what a caller that
	// passes `-1` means by it here as well.
	descriptor.position = Sph::Position{ offsetX, offsetY };
	descriptor.resizable = true;
	descriptor.fullscreen = fullscreen;
	// Never returns null: a build without a backend, or a session without a display, gets a
	// window object whose `isValid()` is false. Everything below therefore needs no null check.
	window = Sph::createWindow(descriptor);
	// Read once, while the window is alive: the descriptor is borrowed from it and the renderer
	// keeps the copy for as long as this object exists.
	windowInfo = window->nativeWindowInfo();
	Sandbox::log("Window: %s", describeWindow(*window).c_str());
	if (!window->isValid()) {
		Sandbox::log("Window: %s", windowInfo.hasUnsupportedReason()
			? windowInfo.unsupportedReason
			: "this build has no window backend for the host; the application runs unseen");
	}
}

void AppSystem::dispatchEvent(const Sph::Event& event)
{
	switch (event.kind) {
	case Sph::EventKind::Window: handleWindowEvent(event.window); break;
	case Sph::EventKind::Key: handleKeyboardEvent(event.key); break;
	case Sph::EventKind::Text: handleTextInputEvent(event.text); break;
	case Sph::EventKind::TextEditing: handleTextEditingEvent(event.textEditing); break;
	case Sph::EventKind::MouseMove: handleMouseMotionEvent(event.mouseMove); break;
	case Sph::EventKind::MouseButton: handleMouseButtonEvent(event.mouseButton); break;
	case Sph::EventKind::MouseWheel: handleMouseWheelEvent(event.mouseWheel); break;
	case Sph::EventKind::Touch: handleTouchEvent(event.touch); break;
	case Sph::EventKind::GamepadButton: handleGamepadButtonEvent(event.gamepadButton); break;
	case Sph::EventKind::GamepadAxis: handleGamepadAxisEvent(event.gamepadAxis); break;
	case Sph::EventKind::GamepadDevice: break;
	case Sph::EventKind::Gesture: handleGestureEvent(event.gesture); break;
	case Sph::EventKind::DragEnter:
	case Sph::EventKind::DragOver:
	case Sph::EventKind::DragLeave:
	case Sph::EventKind::Drop:
		break;
	case Sph::EventKind::None: break;
	// `Quit` is not dispatched: it has no payload and the answer is the loop's, not a
	// handler's. `drainEvents()` reports it instead.
	case Sph::EventKind::Quit: break;
	}
}

bool AppSystem::drainEvents()
{
	bool running = true;
	Sph::Event event;
	while (window->pollEvent(event)) {
		if (event.kind == Sph::EventKind::Quit) {
			running = false;
			handleQuitEvent();
			continue;
		}
		dispatchEvent(event);
	}
	return running;
}

void AppSystem::run()
{
	// The loop is *variable* rate on purpose: there is no frame limiter here, so the only honest
	// clock is the one the wall provides. `previous` is stamped after `initialize()` because
	// start-up (shader uploads, a font parse) is not a frame, and counting it would make the
	// first tick a spurious half-second long.
	initialize();
	auto previous = std::chrono::steady_clock::now();
	bool isInterrupted = false;
	do {
		if (!drainEvents()) {
			isInterrupted = true;
		}
		// Measured *after* the event drain: input handling is part of the frame it serves, so the
		// time it took is time this frame owes the next one.
		const auto now = std::chrono::steady_clock::now();
		const float elapsed = std::chrono::duration<float>(now - previous).count();
		previous = now;
		deltaTime = std::min(elapsed, maxDeltaSeconds);
		updateLogic(deltaTime);
		render(deltaTime);
	} while (!isInterrupted);
}
