#include "AppSystem.hpp"
#include <SDL2/SDL_syswm.h>
#include <cstdint>

namespace {
/**
 * @brief Translates SDL's window-manager info into the descriptor Kaldi consumes.
 *
 * This mapping used to live in `Kaldi/KldNativeWindow.hpp`, which made the whole
 * library depend on a windowing library's header for one struct. It belongs here,
 * next to the windowing library that produces the struct: Kaldi now only *reads*
 * `Kld::SystemWindowInfo`, and a host on any other toolkit (GLFW, raw xcb, a platform
 * view) fills the same descriptor directly and skips this function.
 *
 * @param info Window-manager info SDL filled in for @ref AppSystem::window.
 * @return The native handles, or a descriptor carrying @c unsupportedReason when this
 *         build of SDL cannot report them.
 */
Kld::SystemWindowInfo sdlWindowInfo(const SDL_SysWMinfo& info)
{
	Kld::SystemWindowInfo window;
	switch (info.subsystem) {
#if defined(SDL_VIDEO_DRIVER_X11)
		case SDL_SYSWM_X11:
			window.system = Kld::WindowSystem::X11;
			window.display = info.info.x11.display;
			window.window = reinterpret_cast<void*>(static_cast<uintptr_t>(info.info.x11.window));
			break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
		case SDL_SYSWM_WAYLAND:
			window.system = Kld::WindowSystem::Wayland;
			window.display = info.info.wl.display;
			// Vulkan and Wayland's surface semantics want the surface itself; EGL
			// additionally needs SDL's wl_egl_window wrapper.
			window.window = info.info.wl.surface;
			window.eglWindow = info.info.wl.egl_window;
			break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
		case SDL_SYSWM_WINDOWS:
			window.system = Kld::WindowSystem::Windows;
			window.display = info.info.win.hinstance;
			window.window = info.info.win.window;
			break;
#endif
#if defined(SDL_VIDEO_DRIVER_ANDROID)
		case SDL_SYSWM_ANDROID:
			window.system = Kld::WindowSystem::Android;
			window.window = info.info.android.window;
			break;
#endif
#if defined(SDL_VIDEO_DRIVER_COCOA)
		case SDL_SYSWM_COCOA:
			window.system = Kld::WindowSystem::Cocoa;
			window.window = info.info.cocoa.window;
			window.unsupportedReason =
				"no OpenGL/Vulkan/Direct3D backend path is implemented for Cocoa yet";
			break;
#endif
		default:
			window.system = Kld::WindowSystem::Unknown;
			window.unsupportedReason = "unsupported SDL window subsystem";
			break;
	}
	return window;
}

/** @brief Queries SDL for @p window and translates the answer. */
Kld::SystemWindowInfo windowInfoOf(SDL_Window* window)
{
	SDL_SysWMinfo info {};
	// SDL decides which fields to fill from `info.version`, so it has to be set first.
	SDL_VERSION(&info.version);
	SDL_GetWindowWMInfo(window, &info);
	return sdlWindowInfo(info);
}
}

AppSystem::AppSystem(const char *title, int offsetX, int offsetY, int width, int height, Uint32 flags)
	: window(SDL_CreateWindow(title,offsetX,offsetY,width,height,flags),SDL_DestroyWindow), width(width), height(height), sizeReciprocal(2.0f/static_cast<float>(width),2.0f/static_cast<float>(height))
{
	windowInfo = windowInfoOf(window.get());
}

AppSystem::AppSystem(const std::string &title, int offsetX, int offsetY, int width, int height, Uint32 flags)
	: window(SDL_CreateWindow(title.c_str(),offsetX,offsetY,width,height,flags),SDL_DestroyWindow), width(width), height(height), sizeReciprocal(2.0f/static_cast<float>(width),2.0f/static_cast<float>(height))
{
	windowInfo = windowInfoOf(window.get());
}

void AppSystem::run()
{
	bool isInterrupted=false;
	initialize();
	do {
		SDL_Event ev;
		while(SDL_PollEvent(&ev)) {
			switch(ev.type) {
			case SDL_QUIT: { isInterrupted = true; break; }
			case SDL_AUDIODEVICEADDED: handleAudioDeviceEvent(ev.adevice); break;
			case SDL_AUDIODEVICEREMOVED: handleAudioDeviceEvent(ev.adevice); break;
			case SDL_CONTROLLERAXISMOTION: handleControllerAxisEvent(ev.caxis); break;
			case SDL_CONTROLLERBUTTONDOWN: handleControllerButtonEvent(ev.cbutton); break;
			case SDL_CONTROLLERBUTTONUP: handleControllerButtonEvent(ev.cbutton); break;
			case SDL_CONTROLLERDEVICEADDED: handleControllerDeviceEvent(ev.cdevice); break;
			case SDL_CONTROLLERDEVICEREMOVED: handleControllerDeviceEvent(ev.cdevice); break;
			case SDL_CONTROLLERDEVICEREMAPPED: handleControllerDeviceEvent(ev.cdevice); break;
			case SDL_DOLLARGESTURE: handleDollarGestureEvent(ev.dgesture); break;
			case SDL_DOLLARRECORD: handleDollarGestureEvent(ev.dgesture); break;
			case SDL_DROPFILE: handleDropEvent(ev.drop); break;
			case SDL_DROPTEXT: handleDropEvent(ev.drop); break;
			case SDL_DROPBEGIN: handleDropEvent(ev.drop); break;
			case SDL_DROPCOMPLETE: handleDropEvent(ev.drop); break;
			case SDL_FINGERMOTION: handleTouchFingerEvent(ev.tfinger); break;
			case SDL_FINGERDOWN:handleTouchFingerEvent(ev.tfinger);  break;
			case SDL_FINGERUP: handleTouchFingerEvent(ev.tfinger); break;
			case SDL_KEYDOWN: handleKeyboardEvent(ev.key); break;
			case SDL_KEYUP: handleKeyboardEvent(ev.key); break;
			case SDL_JOYAXISMOTION: handleJoyAxisEvent(ev.jaxis); break;
			case SDL_JOYBALLMOTION: handleJoyBallEvent(ev.jball); break;
			case SDL_JOYHATMOTION: handleJoyHatEvent(ev.jhat); break;
			case SDL_JOYBUTTONDOWN: handleJoyButtonEvent(ev.jbutton); break;
			case SDL_JOYBUTTONUP: handleJoyButtonEvent(ev.jbutton); break;
			case SDL_JOYDEVICEADDED: handleJoyDeviceEvent(ev.jdevice); break;
			case SDL_JOYDEVICEREMOVED: handleJoyDeviceEvent(ev.jdevice); break;
			case SDL_MOUSEMOTION: handleMouseMotionEvent(ev.motion); break;
			case SDL_MOUSEBUTTONDOWN: handleMouseButtonEvent(ev.button); break;
			case SDL_MOUSEBUTTONUP: handleMouseButtonEvent(ev.button); break;
			case SDL_MOUSEWHEEL: handleMouseWheelEvent(ev.wheel); break;
			case SDL_MULTIGESTURE: handleMultiGestureEvent(ev.mgesture); break;
			case SDL_TEXTEDITING: handleTextEditingEvent(ev.edit); break;
			case SDL_TEXTINPUT: handleTextInputEvent(ev.text); break;
			case SDL_USEREVENT: handleUserEvent(ev.user); break;
			case SDL_WINDOWEVENT: handleWindowEvent(ev.window); break;
			default: break;
			}
		}
		updateLogic();
		render();
	} while(!isInterrupted);
}