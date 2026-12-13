/**
 * @file NativeWindowTests.cpp
 * @brief Verifies the window descriptor every Kaldi backend is created from.
 *
 * `Kld::SystemWindowInfo` (`Kaldi/KldNativeWindow.hpp`) is what a host hands a
 * backend: a system tag plus borrowed display/window handles. No context is created
 * here - that needs a live display - and no windowing library is involved either:
 * the descriptor is filled in by hand, which means every system is exercised on every
 * host instead of only the ones a windowing library happened to be built with.
 */
#include <catch2/catch_test_macros.hpp>
#include <Kaldi/KldNativeWindow.hpp>
#include <KaldiGLCommon/GlContext.hpp>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace {
/** @brief A predictable non-null handle, so a test can tell two apart. */
void* fakeHandle(std::uintptr_t value) noexcept
{
	return reinterpret_cast<void*>(value);
}
}

static_assert(std::is_trivially_copyable<Kld::SystemWindowInfo>::value,
	      "the backend C ABI carries this struct across dlopen by pointer");

TEST_CASE("A descriptor with no drawable is unusable and carries no reason", "[nativewindow]")
{
	// The default is what a host that could not obtain a window hands over: nothing
	// to draw into, and no platform gap to report - the distinction matters, because
	// a backend reports "no drawable" differently from "this system has no path".
	const Kld::SystemWindowInfo window;
	CHECK_FALSE(window.usable());
	CHECK_FALSE(window.hasUnsupportedReason());
	CHECK(window.system == Kld::WindowSystem::Unknown);
	CHECK(window.eglDrawable() == nullptr);
}

TEST_CASE("A host can record why a window cannot be used", "[nativewindow]")
{
	Kld::SystemWindowInfo window;
	window.system = Kld::WindowSystem::Cocoa;
	window.window = fakeHandle(0x4242);
	window.unsupportedReason = "no backend path for Cocoa yet";

	// A drawable alone does not make the window usable: the host said why it is not.
	CHECK_FALSE(window.usable());
	CHECK(window.hasUnsupportedReason());
	CHECK(std::string_view(window.unsupportedReason) == "no backend path for Cocoa yet");
}

TEST_CASE("X11 windows expose the display, window and no EGL override", "[nativewindow]")
{
	Kld::SystemWindowInfo window;
	window.system = Kld::WindowSystem::X11;
	window.display = fakeHandle(0x1234);
	window.window = fakeHandle(0x5678);

	CHECK(window.usable());
	CHECK(window.system == Kld::WindowSystem::X11);
	CHECK(window.display == fakeHandle(0x1234));
	CHECK(window.window == fakeHandle(0x5678));
	CHECK(window.eglWindow == nullptr);
	CHECK(window.eglDrawable() == window.window);
	CHECK_FALSE(window.hasUnsupportedReason());
}

TEST_CASE("Wayland windows expose the surface and the wl_egl_window separately", "[nativewindow]")
{
	Kld::SystemWindowInfo window;
	window.system = Kld::WindowSystem::Wayland;
	window.window = fakeHandle(0x1111);
	window.eglWindow = fakeHandle(0x2222);

	CHECK(window.usable());
	CHECK(window.system == Kld::WindowSystem::Wayland);
	CHECK(window.window == fakeHandle(0x1111));
	CHECK(window.eglWindow == fakeHandle(0x2222));
	// EGL must consume the wrapper, Vulkan the raw surface.
	CHECK(window.eglDrawable() == window.eglWindow);

	// Without a wrapper EGL falls back to the surface itself, which is what a host
	// that only knows the wl_surface can offer.
	window.eglWindow = nullptr;
	CHECK(window.eglDrawable() == window.window);
}

TEST_CASE("Win32 and Android windows carry exactly one handle each", "[nativewindow]")
{
	Kld::SystemWindowInfo win32;
	win32.system = Kld::WindowSystem::Windows;
	win32.window = fakeHandle(0x3333);
	win32.display = fakeHandle(0x4444); // HINSTANCE, which Direct3D wants
	CHECK(win32.usable());
	CHECK(win32.display == fakeHandle(0x4444));
	CHECK(win32.eglDrawable() == win32.window);

	Kld::SystemWindowInfo android;
	android.system = Kld::WindowSystem::Android;
	android.window = fakeHandle(0x5555);
	CHECK(android.usable());
	CHECK(android.display == nullptr);
	CHECK(android.eglDrawable() == android.window);
}

TEST_CASE("Window system names are stable identifiers", "[nativewindow]")
{
	CHECK(Kld::windowSystemName(Kld::WindowSystem::X11) == std::string_view("X11"));
	CHECK(Kld::windowSystemName(Kld::WindowSystem::Wayland) == std::string_view("Wayland"));
	CHECK(Kld::windowSystemName(Kld::WindowSystem::Windows) == std::string_view("Win32"));
	CHECK(Kld::windowSystemName(Kld::WindowSystem::Android) == std::string_view("Android"));
	CHECK(Kld::windowSystemName(Kld::WindowSystem::Cocoa) == std::string_view("Cocoa"));
	CHECK(Kld::windowSystemName(Kld::WindowSystem::Unknown) == std::string_view("unknown"));
}

TEST_CASE("The default GL context config matches the desktop profile", "[glcontext]")
{
	const GL::ContextConfig config = GL::defaultContextConfig();
	CHECK(config.api == GL::ContextApi::Auto);
	CHECK(config.versionMajor == 4);
	CHECK(config.versionMinor == 3);
	CHECK(config.coreProfile);
	CHECK(config.forwardCompatible);
	CHECK(config.doubleBuffered);
	CHECK(config.depthBits == 24);
	CHECK(config.stencilBits == 8);
	CHECK(config.screen == -1);
	CHECK_FALSE(GL::wantsMultisampling(config));

	GL::ContextConfig multisampled = config;
	multisampled.sampleCount = 4;
	CHECK(GL::wantsMultisampling(multisampled));
}

TEST_CASE("Context API names are stable identifiers", "[glcontext]")
{
	CHECK(GL::contextApiName(GL::ContextApi::Auto) == std::string_view("auto"));
	CHECK(GL::contextApiName(GL::ContextApi::EGL) == std::string_view("EGL"));
	CHECK(GL::contextApiName(GL::ContextApi::GLX) == std::string_view("GLX"));
	CHECK(GL::contextApiName(GL::ContextApi::WGL) == std::string_view("WGL"));
}
