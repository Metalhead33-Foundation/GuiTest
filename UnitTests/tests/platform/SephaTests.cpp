/**
 * @file SephaTests.cpp
 * @brief Pins the window contract, the null window and the factory's fallback.
 *
 * No windowing system is touched: this suite runs on a build machine with no display, which is
 * exactly the case the null window exists for. A native backend would add its own cases behind
 * the same `MH_SEPHA_HAS_*` macro its `.pro` block defines.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Sepha/Platform/SphDisplayScale.hpp>
#include <Sepha/Platform/SphNullWindow.hpp>
#include <Sepha/Platform/SphX11Keysyms.hpp>
#include <Sepha/SphInputScript.hpp>
#include <Sepha/SphWindowFactory.hpp>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <type_traits>

TEST_CASE("A window scale is normalised before anything uses it", "[sepha][scale]")
{
	// A default-constructed scale is the 96-dpi baseline, which is what a backend that cannot
	// ask its system answers.
	const Sph::WindowScale fallback = Sph::normaliseScale(Sph::WindowScale {});
	CHECK(fallback.device == 1.0f);
	CHECK(fallback.text == 1.0f);

	// Non-positive and NaN fields fall back to 1.0 instead of dividing by zero or spreading a
	// NaN through the layout.
	CHECK(Sph::normaliseScale(Sph::WindowScale { 0.0f, 1.0f }).device == 1.0f);
	CHECK(Sph::normaliseScale(Sph::WindowScale { -2.0f, 1.0f }).device == 1.0f);
	CHECK(Sph::normaliseScale(Sph::WindowScale { std::numeric_limits<float>::quiet_NaN(), 1.0f })
			  .device == 1.0f);
	CHECK(Sph::normaliseScale(Sph::WindowScale { 1.0f, std::numeric_limits<float>::quiet_NaN() })
			  .text == 1.0f);

	// Both ranges hold at their ends, and text never shrinks below 100%.
	CHECK(Sph::normaliseScale(Sph::WindowScale { 100.0f, 1.0f }).device == Sph::maxDeviceScale);
	CHECK(Sph::normaliseScale(Sph::WindowScale { 0.01f, 1.0f }).device == Sph::minDeviceScale);
	CHECK(Sph::normaliseScale(Sph::WindowScale { 1.0f, 0.5f }).text == 1.0f);
	CHECK(Sph::normaliseScale(Sph::WindowScale { 1.0f, 9.0f }).text == Sph::maxTextScale);
	CHECK(Sph::normaliseScale(Sph::WindowScale { 1.5f, 1.25f }).device == Catch::Approx(1.5f));
}

TEST_CASE("Logical lengths round up to at least one physical pixel", "[sepha][scale]")
{
	// Halves round up: 10 logical units at 125% is 12.5, which becomes 13.
	CHECK(Sph::logicalToPixels(10.0f, 1.25f) == 13);
	CHECK(Sph::logicalToPixels(10.0f, 1.5f) == 15);
	CHECK(Sph::logicalToPixels(10.0f, 2.0f) == 20);
	// A positive length never vanishes into zero, even below one physical pixel.
	CHECK(Sph::logicalToPixels(0.2f, 1.0f) == 1);
	CHECK(Sph::logicalToPixels(1.0f, 0.25f) == 1);
	// Zero and negative lengths are zero, not a minimum.
	CHECK(Sph::logicalToPixels(0.0f, 2.0f) == 0);
	CHECK(Sph::logicalToPixels(-4.0f, 2.0f) == 0);
	// Dividing back keeps the fraction, so the two directions round-trip.
	CHECK(Sph::pixelsToLogical(15, 1.5f) == Catch::Approx(10.0f));
	CHECK(Sph::pixelsToLogical(13, 1.25f) == Catch::Approx(10.4f));
}

TEST_CASE("The text factor scales font sizes and nothing else", "[sepha][scale]")
{
	const Sph::WindowScale scale { 1.5f, 1.25f };
	CHECK(Sph::scaledTextSize(16.0f, scale) == Catch::Approx(20.0f));
	// The text factor does not consume the device factor: 16 stays 20 at 125% text whatever the
	// display scale is, and the caller applies the device factor separately when it needs pixels.
	CHECK(Sph::scaledTextSize(16.0f, Sph::WindowScale { 2.0f, 1.25f }) == Catch::Approx(20.0f));
	CHECK(Sph::scaledTextSize(0.0f, scale) == 0.0f);
	CHECK(Sph::scaledTextSize(-3.0f, scale) == 0.0f);
	// A non-positive text factor is treated as 100%, never as invisible text.
	CHECK(Sph::scaledTextSize(16.0f, Sph::WindowScale { 1.0f, 0.0f }) == Catch::Approx(16.0f));
}

TEST_CASE("Xft.dpi is read from the resource manager and validated", "[sepha][scale]")
{
	// The common shape: a session resource string with unrelated lines around the one entry.
	const auto dpi = Sph::xftDpiFromResourceString(
		"Xcursor.size: 24\nXft.antialias: 1\n*Xft.dpi:\t144\n");
	REQUIRE(dpi.has_value());
	CHECK(*dpi == Catch::Approx(144.0f));
	CHECK(Sph::windowScaleFromXftDpi(*dpi).device == Catch::Approx(1.5f));

	// No binding, no indentation, a fractional value and a CRLF ending: accepted.
	const auto bare = Sph::xftDpiFromResourceString("Xft.dpi:120.5\r\n");
	REQUIRE(bare.has_value());
	CHECK(*bare == Catch::Approx(120.5f));

	// An application-specific resource is a different name and must not be mistaken for it.
	CHECK_FALSE(Sph::xftDpiFromResourceString("Xterm*Xft.dpi: 192\n").has_value());
	// No entry, or an entry that is not a plain number, is "no answer" rather than a guess.
	CHECK_FALSE(Sph::xftDpiFromResourceString("Xcursor.size: 24\n").has_value());
	CHECK_FALSE(Sph::xftDpiFromResourceString("Xft.dpi: 96px\n").has_value());
	CHECK_FALSE(Sph::xftDpiFromResourceString("Xft.dpi: \n").has_value());
	// Out-of-range readings resolve to the 1:1 default instead of an unusable scale.
	CHECK(Sph::windowScaleFromXftDpi(4.0f).device == 1.0f);
	CHECK(Sph::windowScaleFromXftDpi(5000.0f).device == 1.0f);
	CHECK(Sph::windowScaleFromXftDpi(96.0f).device == 1.0f);
	CHECK(Sph::windowScaleFromXftDpi(192.0f).device == Catch::Approx(2.0f));
}

TEST_CASE("A monitor measurement produces a per-output scale", "[sepha][scale]")
{
	// 3840 px over 600 mm is ~162.6 dpi, or 1.694x the 96-dpi baseline.
	const Sph::WindowScale hidpi = Sph::windowScaleFromMonitorSize(3840, 600,
								       Sph::WindowScale { 1.0f, 1.25f });
	CHECK(hidpi.device == Catch::Approx(1.694f).margin(0.01f));
	CHECK(hidpi.text == Catch::Approx(1.25f));

	// 1920 px over 508 mm is ~96 dpi: the baseline, with the text factor intact.
	const Sph::WindowScale baseline = Sph::windowScaleFromMonitorSize(1920, 508);
	CHECK(baseline.device == Catch::Approx(1.0f));
	CHECK(baseline.text == Catch::Approx(1.0f));

	// A monitor that reports no physical size (Xvfb and some projectors) keeps the fallback.
	const Sph::WindowScale fallback = Sph::windowScaleFromMonitorSize(
		1920, 0, Sph::WindowScale { 1.5f, 1.2f });
	CHECK(fallback.device == Catch::Approx(1.5f));
	CHECK(fallback.text == Catch::Approx(1.2f));
}

TEST_CASE("A null window reports a 1:1 scale and carries an injected change", "[sepha][window][scale]")
{
	Sph::WindowDescriptor descriptor;
	Sph::NullWindow window(descriptor);
	CHECK(window.scale().device == 1.0f);
	CHECK(window.scale().text == 1.0f);

	// The scripting hook delivers the event a host would react to: the null window has no system
	// to produce one.
	Sph::Event change;
	change.kind = Sph::EventKind::Window;
	change.window.kind = Sph::WindowEventKind::ScaleChanged;
	change.window.scale = Sph::WindowScale { 1.5f, 1.25f };
	window.injectEvent(change);

	Sph::Event drained;
	REQUIRE(window.pollEvent(drained));
	CHECK(drained.kind == Sph::EventKind::Window);
	CHECK(drained.window.kind == Sph::WindowEventKind::ScaleChanged);
	CHECK(drained.window.scale.device == Catch::Approx(1.5f));
	CHECK(drained.window.scale.text == Catch::Approx(1.25f));
}

TEST_CASE("Scancodes name positions and reject the gaps", "[sepha][input]")
{
	// The values are evdev's, which is also the physical order of the layout, so the digit row
	// that ends at D0 is the one discontinuity worth pinning.
	CHECK(static_cast<std::uint16_t>(Sph::Scancode::Escape) == 1);
	CHECK(static_cast<std::uint16_t>(Sph::Scancode::A) == 30);
	CHECK(static_cast<std::uint16_t>(Sph::Scancode::Z) == 44);
	CHECK(static_cast<std::uint16_t>(Sph::Scancode::D0) == 11);
	CHECK(static_cast<std::uint16_t>(Sph::Scancode::Space) == 57);
	CHECK(static_cast<std::uint16_t>(Sph::Scancode::F12) == 88);

	CHECK(Sph::isNamedScancode(Sph::Scancode::A));
	CHECK(Sph::isNamedScancode(Sph::Scancode::Menu));
	CHECK_FALSE(Sph::isNamedScancode(Sph::Scancode::Unknown));
	// 89..95 and 112..124 are the console and ACPI ranges a 104-key board does not have.
	CHECK_FALSE(Sph::isNamedScancode(static_cast<Sph::Scancode>(92)));
	CHECK_FALSE(Sph::isNamedScancode(static_cast<Sph::Scancode>(120)));
}

TEST_CASE("An X11 keycode becomes a position, with the keysym as the fallback", "[sepha][input]")
{
	// A Linux X server numbers keycodes as `evdev + 8`, so that subtraction is the whole mapping:
	// 38 is the physical A, whatever the layout prints on it.
	CHECK(Sph::x11::scancodeFromX11Keycode(38, 0) == Sph::Scancode::A);
	CHECK(Sph::x11::scancodeFromX11Keycode(9, 0) == Sph::Scancode::Escape);
	CHECK(Sph::x11::scancodeFromX11Keycode(65, 0) == Sph::Scancode::Space);
	// A keycode outside the evdev range - a server elsewhere - is answered from the unshifted
	// keysym instead, and an unknown code answers Unknown rather than a wrong key.
	CHECK(Sph::x11::scancodeFromX11Keycode(200, 'q') == Sph::Scancode::Q);
	CHECK(Sph::x11::scancodeFromX11Keycode(200, 0) == Sph::Scancode::Unknown);

	// The keysym path on its own, including the digit row's wrap at zero.
	CHECK(Sph::x11::scancodeFromKeysym('1') == Sph::Scancode::D1);
	CHECK(Sph::x11::scancodeFromKeysym('0') == Sph::Scancode::D0);
	CHECK(Sph::x11::scancodeFromKeysym('a') == Sph::Scancode::A);
	CHECK(Sph::x11::scancodeFromKeysym('A') == Sph::Scancode::A);
	CHECK(Sph::x11::scancodeFromKeysym(0xff0d) == Sph::Scancode::Enter);
	CHECK(Sph::x11::scancodeFromKeyCode(Sph::KeyCode::F11) == Sph::Scancode::F11);
	CHECK(Sph::x11::scancodeFromKeyCode(Sph::KeyCode::RightControl) == Sph::Scancode::RightControl);
	// Letters have no layout-independent name, which is the whole reason Scancode exists.
	CHECK(Sph::x11::scancodeFromKeyCode(Sph::KeyCode::Unknown) == Sph::Scancode::Unknown);
}

TEST_CASE("AltGr (Mod5) does not consume text as a shortcut chord", "[sepha][input]")
{
	const Sph::KeyModifiers altGr = Sph::x11::modifiersFromState(Sph::x11::mod5Mask);
	CHECK_FALSE(Sph::x11::chordConsumesText(altGr));

	const Sph::KeyModifiers shiftAltGr =
		Sph::x11::modifiersFromState(Sph::x11::shiftMask | Sph::x11::mod5Mask);
	CHECK_FALSE(Sph::x11::chordConsumesText(shiftAltGr));

	const Sph::KeyModifiers ctrlAltGr =
		Sph::x11::modifiersFromState(Sph::x11::controlMask | Sph::x11::mod5Mask);
	CHECK(Sph::x11::chordConsumesText(ctrlAltGr));
}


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

TEST_CASE("An input script parses into steps in order", "[sepha][input]")
{
	const Sph::InputScript script = Sph::InputScript::parse(
		"# a comment, and a blank line follows\n"
		"\n"
		"resize 640 480\n"
		"key w down\n"
		"key w up\n"
		"text \"hello, world\"\n"
		"move 100 120\n"
		"click right\n"
		"wheel 0 1\n"
		"wait 16\n"
		"close\n");
	const std::vector<Sph::InputStep>& steps = script.steps();
	REQUIRE(steps.size() == 9);

	CHECK(steps[0].kind == Sph::InputStep::Kind::Resize);
	CHECK(steps[0].size.width == 640);
	CHECK(steps[0].size.height == 480);

	// `key w` is a *position*: it carries the scancode and no named code, because `w` has no
	// layout-independent meaning.
	CHECK(steps[1].kind == Sph::InputStep::Kind::Event);
	CHECK(steps[1].event.kind == Sph::EventKind::Key);
	CHECK(steps[1].event.key.scancode == Sph::Scancode::W);
	CHECK(steps[1].event.key.code == Sph::KeyCode::Unknown);
	CHECK(steps[1].event.key.pressed);
	CHECK_FALSE(steps[2].event.key.pressed);

	CHECK(steps[3].event.kind == Sph::EventKind::Text);
	CHECK(steps[3].event.text.length == 12);
	CHECK(std::string_view(steps[3].event.text.text, steps[3].event.text.length)
	      == "hello, world");

	CHECK(steps[4].event.mouseMove.x == 100);
	CHECK(steps[4].event.mouseMove.y == 120);
	CHECK(steps[5].event.mouseButton.button == Sph::MouseButton::Right);
	CHECK(steps[6].event.mouseWheel.deltaY == 1.0f);
	CHECK(steps[7].kind == Sph::InputStep::Kind::Wait);
	CHECK(steps[7].milliseconds == 16);
	CHECK(steps[8].kind == Sph::InputStep::Kind::Close);
}

TEST_CASE("An input script refuses what it cannot understand", "[sepha][input]")
{
	// Naming the line is the point: a demo that silently skipped half its instructions would be
	// worse than one that refused to start.
	CHECK_THROWS_AS(Sph::InputScript::parse("jump 3\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("key notakey\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("key\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("text \"unterminated\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("wait -5\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("resize wide 480\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("click sideways\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("touch sideways 0 1 2\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("gamepad button turbo down\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("gamepad axis yaw 1.0\n"), std::invalid_argument);
	CHECK_THROWS_AS(Sph::InputScript::parse("gesture pinch 1 4\n"), std::invalid_argument);

	try {
		Sph::InputScript::parse("resize 10 10\nbogus\n");
		FAIL("the parser accepted an unknown command");
	} catch (const std::invalid_argument& error) {
		CHECK(std::string_view(error.what()).find("line 2") != std::string_view::npos);
	}
}

TEST_CASE("A replayed script drives the window through its own interface", "[sepha][input]")
{
	// The null window is the one backend where injection is the whole event stream, which makes
	// this the deterministic test of the replay loop - no display, no server, no human.
	Sph::WindowDescriptor descriptor;
	descriptor.size = Sph::Extent { 320, 240 };
	Sph::NullWindow window(descriptor);

	const Sph::InputScript script = Sph::InputScript::parse(
		"resize 800 600\n"
		"key a down\n"
		"key a up\n"
		"text \"hi\"\n"
		"textediting \"pre\"\n"
		"close\n");
	script.play(window);

	CHECK(window.clientSize().width == 800);

	Sph::Event event;
	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Key);
	CHECK(event.key.scancode == Sph::Scancode::A);
	CHECK(event.key.pressed);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Key);
	CHECK_FALSE(event.key.pressed);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Text);
	CHECK(std::string_view(event.text.text, event.text.length) == "hi");

	// A pre-edit reaches a host as its own event, so an overlay can draw it before it commits.
	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::TextEditing);
	CHECK(std::string_view(event.textEditing.text, event.textEditing.length) == "pre");
	CHECK(event.textEditing.cursor == -1);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Quit);
	CHECK_FALSE(window.pollEvent(event));
}

TEST_CASE("Touch, gamepad and gesture scripts replay through the window queue", "[sepha][input]")
{
	Sph::WindowDescriptor descriptor;
	descriptor.size = Sph::Extent { 320, 240 };
	Sph::NullWindow window(descriptor);
	const Sph::InputScript script = Sph::InputScript::parse(
		"touch down 7 10 20 0.5\n"
		"touch move 7 11 21\n"
		"touch up 7 11 21\n"
		"gamepad button a down 1\n"
		"gamepad axis lx -0.5 1\n"
		"gesture pinch 30 40 1.5\n"
		"gesture swipe 1 2 -3 -4\n");
	script.play(window);

	Sph::Event event;
	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Touch);
	CHECK(event.touch.phase == Sph::TouchPhase::Began);
	CHECK(event.touch.id == 7);
	CHECK(event.touch.x == 10);
	CHECK(event.touch.y == 20);
	CHECK(event.touch.pressure == Catch::Approx(0.5f));

	REQUIRE(window.pollEvent(event));
	CHECK(event.touch.phase == Sph::TouchPhase::Moved);
	CHECK(event.touch.x == 11);

	REQUIRE(window.pollEvent(event));
	CHECK(event.touch.phase == Sph::TouchPhase::Ended);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::GamepadButton);
	CHECK(event.gamepadButton.button == Sph::GamepadButton::A);
	CHECK(event.gamepadButton.pressed);
	CHECK(event.gamepadButton.pad == 1);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::GamepadAxis);
	CHECK(event.gamepadAxis.axis == Sph::GamepadAxis::LeftX);
	CHECK(event.gamepadAxis.value == Catch::Approx(-0.5f));
	CHECK(event.gamepadAxis.pad == 1);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Gesture);
	CHECK(event.gesture.kind == Sph::GestureKind::Pinch);
	CHECK(event.gesture.x == 30);
	CHECK(event.gesture.y == 40);
	CHECK(event.gesture.scale == Catch::Approx(1.5f));
	CHECK(event.gesture.fingers == 2);

	REQUIRE(window.pollEvent(event));
	CHECK(event.gesture.kind == Sph::GestureKind::Swipe);
	CHECK(event.gesture.deltaX == Catch::Approx(-3.0f));
	CHECK(event.gesture.deltaY == Catch::Approx(-4.0f));
	CHECK_FALSE(window.pollEvent(event));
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
