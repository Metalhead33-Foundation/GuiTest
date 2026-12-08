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

TEST_CASE("A host with no native backend gets nullptr from createNativeWindow", "[sepha][window]")
{
	const std::unique_ptr<Sph::Window> native = Sph::createNativeWindow(Sph::WindowDescriptor {});
	if (Sph::nativeBackendAvailable()) {
		REQUIRE(native != nullptr);
		CHECK(native->isValid());
		CHECK_FALSE(Sph::nativeBackendName().empty());
	} else {
		CHECK(native == nullptr);
		CHECK(Sph::nativeBackendName().empty());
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
