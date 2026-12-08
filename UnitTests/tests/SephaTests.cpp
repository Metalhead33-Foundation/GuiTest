/**
 * @file SephaTests.cpp
 * @brief Pins the window contract, the null window and the factory's fallback.
 *
 * No windowing system is touched: this suite runs on a build machine with no display, which is
 * exactly the case the null window exists for. A native backend would add its own cases behind
 * the same `MH_SEPHA_HAS_*` macro its `.pro` block defines.
 */
#include <catch2/catch_test_macros.hpp>
#include <Sepha/Platform/SphNullWindow.hpp>
#include <Sepha/SphWindowFactory.hpp>
#include <cstring>
#include <type_traits>

TEST_CASE("A window descriptor has usable defaults", "[sepha][window]")
{
	const Sph::WindowDescriptor descriptor;
	CHECK(descriptor.size.width > 0);
	CHECK(descriptor.size.height > 0);
	// A negative component is "let the system place it", which is the only portable request.
	CHECK(descriptor.position.x < 0);
	CHECK(descriptor.position.y < 0);
	CHECK(descriptor.resizable);
	CHECK_FALSE(descriptor.fullscreen);
	CHECK_FALSE(descriptor.hidden);
	CHECK_FALSE(descriptor.title.empty());
}

TEST_CASE("The factory never returns an empty window", "[sepha][window]")
{
	// Whether this build has a native backend or not, `createWindow()` has to answer with
	// something a host can drive - otherwise every caller would need a null check.
	const std::unique_ptr<Sph::Window> window = Sph::createWindow(Sph::WindowDescriptor {});
	REQUIRE(window != nullptr);
	CHECK(window->clientSize().width > 0);
	CHECK(window->backendName() != nullptr);

	// `isValid()` and the descriptor must always agree; that invariant is what lets a host ask
	// once instead of guessing from `system()`.
	CHECK(window->isValid() == window->nativeWindowInfo().usable());
}

TEST_CASE("createNativeWindow reports a missing backend and a missing server differently",
	  "[sepha][window]")
{
	// Two distinct failures, and a host can tell them apart: `nullptr` means this build has no
	// backend at all, an exception means the backend exists but this session cannot provide it.
	bool threw = false;
	std::unique_ptr<Sph::Window> native;
	try {
		native = Sph::createNativeWindow(Sph::WindowDescriptor {});
	} catch (const std::exception&) {
		threw = true;
	}

	if (!Sph::nativeBackendAvailable()) {
		CHECK(native == nullptr);
		CHECK_FALSE(threw);
		CHECK(Sph::nativeBackendName().empty());
		return;
	}
	CHECK_FALSE(Sph::nativeBackendName().empty());
	// With a backend compiled in: either a window, or the reason it could not be made.
	CHECK((native != nullptr) != threw);
	if (native != nullptr) {
		CHECK(native->isValid());
	}
}

TEST_CASE("The null window records what it is told and has no drawable", "[sepha][window]")
{
	Sph::WindowDescriptor descriptor;
	descriptor.title = "headless";
	descriptor.size = Sph::Extent { 800, 600 };
	descriptor.position = Sph::Position { 10, 20 };
	descriptor.hidden = true;

	Sph::NullWindow window(descriptor);
	CHECK_FALSE(window.isValid());
	// The invariant from `Sph::Window`: no native window means no usable descriptor either, so a
	// Kaldi backend refuses to be created from it with its own message.
	CHECK_FALSE(window.nativeWindowInfo().usable());
	CHECK(window.nativeWindowInfo().window == nullptr);
	CHECK(window.system() == Kld::WindowSystem::Unknown);
	CHECK(std::strcmp(window.backendName(), "null") == 0);
	CHECK(window.clientSize().width == 800);
	CHECK(window.clientSize().height == 600);
	CHECK(window.position().x == 10);
	CHECK(window.isVisible() == false);
	CHECK(window.title() == "headless");

	window.show();
	CHECK(window.isVisible());
	window.resize(Sph::Extent { 1024, 768 });
	CHECK(window.clientSize().width == 1024);
	window.move(Sph::Position { 0, 0 });
	CHECK(window.position().x == 0);
	window.setTitle("renamed");
	CHECK(window.title() == "renamed");
	window.setFullscreen(true);
	CHECK(window.isFullscreen());

	// The bookkeeping a native backend gets from the system, so a host can assert on it.
	window.setCursorVisible(false);
	CHECK_FALSE(window.isCursorVisible());
	window.setTextInputEnabled(true);
	CHECK(window.isTextInputEnabled());
}

TEST_CASE("The null window produces one quit and then goes quiet", "[sepha][window]")
{
	Sph::NullWindow window((Sph::WindowDescriptor {}));
	Sph::Event event;

	// Nothing happens on its own: no window, no events.
	CHECK_FALSE(window.pollEvent(event));
	window.waitForEvents(0); // returns immediately, and must not block or throw
	CHECK_FALSE(window.pollEvent(event));

	window.requestClose();
	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Quit);
	// The flag is consumed, so a draining loop terminates instead of quitting forever.
	CHECK_FALSE(window.pollEvent(event));
}

#if defined(MH_SEPHA_HAS_X11) || defined(MH_SEPHA_HAS_XCB)
TEST_CASE("The native backend creates a real window on a real server", "[sepha][window][native]")
{
	if (Sph::nativeBackendName().empty()) {
		SKIP("this build has no native window backend");
	}
	std::unique_ptr<Sph::Window> window;
	try {
		window = Sph::createNativeWindow(Sph::WindowDescriptor {});
	} catch (const std::exception& error) {
		// No DISPLAY, no server, no permission: a build machine is allowed to have none of them.
		SKIP(std::string("no window server for ") + Sph::nativeBackendName().data() + ": "
		     + error.what());
	}
	REQUIRE(window != nullptr);
	CHECK(window->isValid());
	CHECK(window->isValid() == window->nativeWindowInfo().usable());
	CHECK(window->backendName() != nullptr);
	CHECK(window->system() != Kld::WindowSystem::Unknown);
	CHECK(window->clientSize().width > 0);
	CHECK(window->clientSize().height > 0);

	// A resize has to come back as a Resized event with the new extent: that round trip is what
	// proves the event loop is wired to this window and not to a stale queue.
	window->resize(Sph::Extent { 321, 234 });
	bool resized = false;
	for (int attempt = 0; attempt < 100 && !resized; ++attempt) {
		window->waitForEvents(20);
		Sph::Event event;
		while (window->pollEvent(event)) {
			if (event.kind == Sph::EventKind::Window
			    && event.window.kind == Sph::WindowEventKind::Resized
			    && event.window.size.width == 321) {
				resized = true;
			}
		}
	}
	CHECK(resized);
	CHECK(window->clientSize().width == 321);

	// And the application-side close path produces one Quit.
	window->requestClose();
	bool quit = false;
	for (int attempt = 0; attempt < 100 && !quit; ++attempt) {
		window->waitForEvents(20);
		Sph::Event event;
		while (window->pollEvent(event)) {
			if (event.kind == Sph::EventKind::Quit) {
				quit = true;
			}
		}
	}
	CHECK(quit);
}
#endif
