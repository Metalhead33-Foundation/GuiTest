/**
 * @file SephaBatch5Tests.cpp
 * @brief Headless unit tests for Batch 5 `Sepha` additions: raw pointer accumulation,
 *        hardware/custom cursors, Linux evdev gamepad translation, display modes,
 *        fullscreen policy, idle inhibition, and XKB language mapping.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Sepha/Platform/SphGamepad.hpp>
#if defined(__unix__) && !defined(__APPLE__) && !defined(__ANDROID__)
#include <Sepha/Platform/SphLinuxPlatformServices.hpp>
#endif
#include <Sepha/Platform/SphNullWindow.hpp>
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <Sepha/Platform/SphPlatformServices.hpp>
#include <Sepha/SphInputScript.hpp>
#include <array>
#include <filesystem>
#include <limits>
#include <string_view>
#include <vector>

TEST_CASE("RelativePointerAccumulator preserves sub-pixel motion and sanitizes non-finite input",
	"[sepha][input][relative]")
{
	Sph::RelativePointerAccumulator acc;

	auto d1 = acc.push(0.4, -0.6);
	CHECK(d1.dx == 0);
	CHECK(d1.dy == 0);
	CHECK(d1.rawDx == Catch::Approx(0.4f));
	CHECK(d1.rawDy == Catch::Approx(-0.6f));

	auto d2 = acc.push(0.7, -0.6);
	CHECK(d2.dx == 1);
	CHECK(d2.dy == -1);

	auto d3 = acc.push(0.9, -0.8);
	CHECK(d3.dx == 1);
	CHECK(d3.dy == -1);

	auto dNan = acc.push(std::numeric_limits<double>::quiet_NaN(),
		std::numeric_limits<double>::infinity());
	CHECK(dNan.rawDx == 0.0f);
	CHECK(dNan.rawDy == 0.0f);
	CHECK(dNan.dx == 0);
	CHECK(dNan.dy == 0);

	acc.reset();
	auto dReset = acc.push(0.5, 0.5);
	CHECK(dReset.dx == 0);
	CHECK(dReset.dy == 0);
}

TEST_CASE("NullWindow tracks relative pointer mode and InputScript replays rawmove",
	"[sepha][input][relative]")
{
	Sph::WindowDescriptor descriptor;
	descriptor.size = Sph::Extent { 640, 480 };
	Sph::NullWindow window(descriptor);

	CHECK_FALSE(window.isRelativePointerMode());
	window.setRelativePointerMode(true);
	CHECK(window.isRelativePointerMode());
	window.setRelativePointerMode(false);
	CHECK_FALSE(window.isRelativePointerMode());

	const Sph::InputScript script = Sph::InputScript::parse("rawmove 12.5 -3.25\n");
	script.play(window);

	Sph::Event event;
	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::MouseMove);
	CHECK(event.mouseMove.raw);
	CHECK(event.mouseMove.rawDx == Catch::Approx(12.5f));
	CHECK(event.mouseMove.rawDy == Catch::Approx(-3.25f));
	CHECK(event.mouseMove.dx == 13);
	CHECK(event.mouseMove.dy == -3);
}

TEST_CASE("Cursor shape mappings, premultiplied ARGB32 conversion, and NullWindow cursors",
	"[sepha][cursor]")
{
	CHECK(std::string_view(Sph::x11CursorThemeName(Sph::PointerCursorShape::Arrow)) == "left_ptr");
	CHECK(std::string_view(Sph::x11CursorThemeName(Sph::PointerCursorShape::Text)) == "xterm");
	CHECK(std::string_view(Sph::x11CursorThemeName(Sph::PointerCursorShape::Hand)) == "pointer");
	CHECK(std::string_view(Sph::x11CursorThemeName(Sph::PointerCursorShape::ResizeHorizontal)) == "ew-resize");
	CHECK(std::string_view(Sph::x11CursorThemeName(Sph::PointerCursorShape::ResizeVertical)) == "ns-resize");
	CHECK(std::string_view(Sph::x11CursorThemeName(Sph::PointerCursorShape::NotAllowed)) == "not-allowed");
	CHECK(Sph::x11CursorFontGlyph(Sph::PointerCursorShape::Arrow) == 68u);
	CHECK(Sph::x11CursorFontGlyph(Sph::PointerCursorShape::Crosshair) == 34u);

	using Euph::Media::Image::PixelRGBA_U8;
	const std::array<PixelRGBA_U8, 4> pixels { {
		PixelRGBA_U8 { 255, 0, 128, 255 },   // opaque
		PixelRGBA_U8 { 200, 100, 50, 128 },  // semi-transparent
		PixelRGBA_U8 { 255, 255, 255, 0 },   // transparent
		PixelRGBA_U8 { 0, 0, 255, 255 }      // opaque blue
	} };
	Sph::CursorBitmap bitmap;
	bitmap.width = 2;
	bitmap.height = 2;
	bitmap.hotspotX = 99;
	bitmap.hotspotY = -5;
	bitmap.pixels = pixels;
	REQUIRE(bitmap.valid());

	const Sph::Position hotspot = Sph::clampedCursorHotspot(bitmap);
	CHECK(hotspot.x == 1);
	CHECK(hotspot.y == 0);

	const std::vector<std::uint32_t> argb = Sph::premultiplyCursorArgb32(bitmap);
	REQUIRE(argb.size() == 4);
	CHECK(argb[0] == 0xFFFF0080u);
	CHECK(((argb[1] >> 24) & 0xFFu) == 128u);
	CHECK(((argb[1] >> 16) & 0xFFu) == 100u);
	CHECK(argb[2] == 0x00000000u);
	CHECK(argb[3] == 0xFF0000FFu);

	Sph::CursorBitmap bad;
	bad.width = 2;
	bad.height = 2;
	CHECK_FALSE(bad.valid());
	CHECK(Sph::premultiplyCursorArgb32(bad).empty());

	Sph::WindowDescriptor descriptor;
	Sph::NullWindow window(descriptor);
	CHECK(window.cursorShape() == Sph::PointerCursorShape::Arrow);
	CHECK_FALSE(window.hasCustomCursor());
	window.setCursorShape(Sph::PointerCursorShape::Hand);
	CHECK(window.cursorShape() == Sph::PointerCursorShape::Hand);
	CHECK_FALSE(window.setCustomCursor(bad));
	CHECK(window.setCustomCursor(bitmap));
	CHECK(window.hasCustomCursor());
	CHECK(window.customCursorSize().width == 2);
	CHECK(window.customCursorHotspot().x == 1);
	window.clearCustomCursor();
	CHECK_FALSE(window.hasCustomCursor());
	CHECK(window.cursorShape() == Sph::PointerCursorShape::Hand);
}

TEST_CASE("Gamepad deadzones, axis normalization, and evdev layout mapping",
	"[sepha][gamepad]")
{
	// Radial deadzone zeroes inside radius, rescales remainder, and clamps unit circle.
	const Sph::GamepadStick inside = Sph::applyRadialDeadzone(0.08f, 0.08f, 0.2f);
	CHECK(inside.x == 0.0f);
	CHECK(inside.y == 0.0f);

	const Sph::GamepadStick mid = Sph::applyRadialDeadzone(0.6f, 0.0f, 0.2f);
	CHECK(mid.x == Catch::Approx(0.5f).epsilon(0.001));
	CHECK(mid.y == Catch::Approx(0.0f));

	const Sph::GamepadStick diag = Sph::applyRadialDeadzone(1.0f, 1.0f, 0.2f);
	CHECK(diag.x * diag.x + diag.y * diag.y == Catch::Approx(1.0f).epsilon(0.001));

	const Sph::GamepadStick nanStick = Sph::applyRadialDeadzone(
		std::numeric_limits<float>::quiet_NaN(), 0.5f, 0.2f);
	CHECK(nanStick.x == 0.0f);

	CHECK(Sph::applyTriggerDeadzone(0.04f, 0.1f) == 0.0f);
	CHECK(Sph::applyTriggerDeadzone(0.55f, 0.1f) == Catch::Approx(0.5f).epsilon(0.001));
	CHECK(Sph::applyTriggerDeadzone(2.0f, 0.1f) == Catch::Approx(1.0f));

	const Sph::GamepadAbsRange stickRange { -32768, 32767, 0, 0 };
	CHECK(Sph::normalizeEvdevAxis(-32768, stickRange, false) == Catch::Approx(-1.0f));
	CHECK(Sph::normalizeEvdevAxis(32767, stickRange, false) == Catch::Approx(1.0f));
	const Sph::GamepadAbsRange trigRange { 0, 255, 0, 0 };
	CHECK(Sph::normalizeEvdevAxis(0, trigRange, true) == Catch::Approx(0.0f));
	CHECK(Sph::normalizeEvdevAxis(255, trigRange, true) == Catch::Approx(1.0f));
	CHECK(Sph::normalizeEvdevAxis(10, Sph::GamepadAbsRange { 5, 5, 0, 0 }, false) == 0.0f);

	CHECK(Sph::mapEvdevButton(0x130) == Sph::GamepadButton::A);
	CHECK(Sph::mapEvdevButton(0x131) == Sph::GamepadButton::B);
	CHECK(Sph::mapEvdevButton(0x134) == Sph::GamepadButton::X);
	CHECK(Sph::mapEvdevButton(0x133) == Sph::GamepadButton::Y);
	CHECK(Sph::mapEvdevButton(0x136) == Sph::GamepadButton::LeftShoulder);
	CHECK(Sph::mapEvdevButton(0x137) == Sph::GamepadButton::RightShoulder);
	CHECK(Sph::mapEvdevButton(0x13a) == Sph::GamepadButton::Back);
	CHECK(Sph::mapEvdevButton(0x13b) == Sph::GamepadButton::Start);
	CHECK(Sph::mapEvdevButton(0x13c) == Sph::GamepadButton::Guide);
	CHECK(Sph::mapEvdevButton(0x220) == Sph::GamepadButton::DpadUp);
	CHECK(Sph::mapEvdevButton(0x223) == Sph::GamepadButton::DpadRight);
	CHECK_FALSE(Sph::mapEvdevButton(0x001).has_value());

	CHECK(Sph::mapEvdevAxis(0x00) == Sph::GamepadAxis::LeftX);
	CHECK(Sph::mapEvdevAxis(0x01) == Sph::GamepadAxis::LeftY);
	CHECK(Sph::mapEvdevAxis(0x02) == Sph::GamepadAxis::LeftTrigger);
	CHECK(Sph::mapEvdevAxis(0x03) == Sph::GamepadAxis::RightX);
	CHECK(Sph::mapEvdevAxis(0x04) == Sph::GamepadAxis::RightY);
	CHECK(Sph::mapEvdevAxis(0x05) == Sph::GamepadAxis::RightTrigger);
	CHECK_FALSE(Sph::mapEvdevAxis(0x10).has_value());
}

TEST_CASE("GamepadTranslator handles sticks, triggers, hat transitions, and GamepadManager handles empty dir",
	"[sepha][gamepad]")
{
	Sph::GamepadTranslator translator;
	translator.setDeadzone(Sph::GamepadDeadzoneConfig { 0.2f, 0.2f, 0.1f });
	translator.setAxisRange(Sph::GamepadAxis::LeftX, Sph::GamepadAbsRange { -100, 100, 0, 0 });
	translator.setAxisRange(Sph::GamepadAxis::LeftY, Sph::GamepadAbsRange { -100, 100, 0, 0 });
	translator.setAxisRange(Sph::GamepadAxis::LeftTrigger, Sph::GamepadAbsRange { 0, 100, 0, 0 });

	std::vector<Sph::Event> events;
	translator.translate(1, Sph::EvdevRawEvent { 0x01, 0x130, 1 }, events);
	translator.translate(1, Sph::EvdevRawEvent { 0x01, 0x130, 2 }, events); // repeat ignored
	translator.translate(1, Sph::EvdevRawEvent { 0x01, 0x130, 0 }, events);
	REQUIRE(events.size() == 2);
	CHECK(events[0].kind == Sph::EventKind::GamepadButton);
	CHECK(events[0].gamepadButton.pad == 1);
	CHECK(events[0].gamepadButton.button == Sph::GamepadButton::A);
	CHECK(events[0].gamepadButton.pressed);
	CHECK_FALSE(events[1].gamepadButton.pressed);

	events.clear();
	translator.translate(0, Sph::EvdevRawEvent { 0x03, 0x10, -1 }, events); // hat left press
	translator.translate(0, Sph::EvdevRawEvent { 0x03, 0x10, 1 }, events);  // left release + right press
	translator.translate(0, Sph::EvdevRawEvent { 0x03, 0x10, 0 }, events);  // right release
	REQUIRE(events.size() == 4);
	CHECK(events[0].gamepadButton.button == Sph::GamepadButton::DpadLeft);
	CHECK(events[0].gamepadButton.pressed);
	CHECK(events[1].gamepadButton.button == Sph::GamepadButton::DpadLeft);
	CHECK_FALSE(events[1].gamepadButton.pressed);
	CHECK(events[2].gamepadButton.button == Sph::GamepadButton::DpadRight);
	CHECK(events[2].gamepadButton.pressed);
	CHECK(events[3].gamepadButton.button == Sph::GamepadButton::DpadRight);
	CHECK_FALSE(events[3].gamepadButton.pressed);

	events.clear();
	translator.translate(0, Sph::EvdevRawEvent { 0x03, 0x00, 60 }, events); // 0.6 -> 0.5
	REQUIRE(events.size() == 1);
	CHECK(events[0].kind == Sph::EventKind::GamepadAxis);
	CHECK(events[0].gamepadAxis.axis == Sph::GamepadAxis::LeftX);
	CHECK(events[0].gamepadAxis.value == Catch::Approx(0.5f).epsilon(0.001));

	// Manager pointed at an empty temp directory must not touch /dev/input or fail.
	const std::filesystem::path emptyDir =
		std::filesystem::temp_directory_path() / "mhlib_sepha_empty_input_test";
	std::error_code ec;
	std::filesystem::create_directories(emptyDir, ec);
	{
		Sph::GamepadManager manager(emptyDir.string());
		events.clear();
		manager.scanDevices(events);
		manager.poll(events);
		CHECK(events.empty());
		CHECK(manager.connectedPads().empty());
		CHECK_FALSE(manager.setRumble(0, Sph::GamepadRumble { 0.5f, 0.5f, 100 }));
	}
	std::filesystem::remove_all(emptyDir, ec);

	// InputScript connect / disconnect replay.
	Sph::WindowDescriptor descriptor;
	Sph::NullWindow window(descriptor);
	Sph::InputScript::parse("gamepad connect 2\ngamepad disconnect 2\n").play(window);
	Sph::Event ev;
	REQUIRE(window.pollEvent(ev));
	CHECK(ev.kind == Sph::EventKind::GamepadDevice);
	CHECK(ev.gamepadDevice.pad == 2);
	CHECK(ev.gamepadDevice.connected);
	REQUIRE(window.pollEvent(ev));
	CHECK(ev.kind == Sph::EventKind::GamepadDevice);
	CHECK(ev.gamepadDevice.pad == 2);
	CHECK_FALSE(ev.gamepadDevice.connected);
}

TEST_CASE("Refresh-rate calculation and XKB group name BCP-47 mapping",
	"[sepha][display][language]")
{
	// Standard 1920x1080@60 Hz CVT timing: 148.5 MHz / (2200 * 1125) = 60.0 Hz.
	CHECK(Sph::computeRefreshMillihertz(148500000ull, 2200u, 1125u) == 60000u);
	// Interlaced doubles, double-scan halves.
	CHECK(Sph::computeRefreshMillihertz(148500000ull, 2200u, 1125u, true, false) == 120000u);
	CHECK(Sph::computeRefreshMillihertz(148500000ull, 2200u, 1125u, false, true) == 30000u);
	// Zero guards.
	CHECK(Sph::computeRefreshMillihertz(0ull, 2200u, 1125u) == 0u);
	CHECK(Sph::computeRefreshMillihertz(148500000ull, 0u, 1125u) == 0u);
	CHECK(Sph::computeRefreshMillihertz(148500000ull, 2200u, 0u) == 0u);

	CHECK(Sph::bcp47FromXkbGroupName("English (US)") == "en-US");
	CHECK(Sph::bcp47FromXkbGroupName("English (UK)") == "en-GB");
	CHECK(Sph::bcp47FromXkbGroupName("Hungarian") == "hu-HU");
	CHECK(Sph::bcp47FromXkbGroupName("German") == "de-DE");
	CHECK(Sph::bcp47FromXkbGroupName("French") == "fr-FR");
	CHECK(Sph::bcp47FromXkbGroupName("Japanese") == "ja-JP");
	CHECK(Sph::bcp47FromXkbGroupName("pl") == "pl-PL");
	CHECK(Sph::bcp47FromXkbGroupName("ro") == "ro");
	CHECK(Sph::bcp47FromXkbGroupName("") == "en-US");
	CHECK(Sph::bcp47FromXkbGroupName("Some Exotic Layout") == "en-US");
}

TEST_CASE("Display modes, fullscreen policy, lifecycle events, and idle inhibition",
	"[sepha][display][lifecycle]")
{
	Sph::NullPlatformServices services;
	const auto defaultModes = services.displayModes("");
	REQUIRE(defaultModes.size() == 1);
	CHECK(defaultModes[0].width == 1920);
	CHECK(defaultModes[0].refreshHz() == Catch::Approx(60.0));

	services.setDisplayModes("DP-1", {
		Sph::DisplayMode { 2560, 1440, 144000, 32, true },
		Sph::DisplayMode { 1920, 1080, 60000, 32, false }
	});
	const auto dp1 = services.displayModes("DP-1");
	REQUIRE(dp1.size() == 2);
	CHECK(dp1[0].refreshHz() == Catch::Approx(144.0));
	CHECK(dp1[0].current);

	CHECK_FALSE(services.isIdleInhibited());
	const std::uint64_t t1 = services.acquireIdleInhibit("cutscene");
	const std::uint64_t t2 = services.acquireIdleInhibit("gamepad");
	CHECK(t1 != 0);
	CHECK(t2 != t1);
	CHECK(services.isIdleInhibited());
	CHECK(services.idleInhibitCount() == 2);
	CHECK(services.releaseIdleInhibit(t1));
	CHECK_FALSE(services.releaseIdleInhibit(t1));
	CHECK(services.isIdleInhibited());
	CHECK(services.releaseIdleInhibit(t2));
	CHECK_FALSE(services.isIdleInhibited());

#if defined(__unix__) && !defined(__APPLE__) && !defined(__ANDROID__)
	// LinuxPlatformServices smoke test (no crash without D-Bus or DISPLAY).
	Sph::LinuxPlatformServices linuxServices;
	const auto linuxModes = linuxServices.displayModes("");
	CHECK_FALSE(linuxModes.empty());
	const std::uint64_t lt = linuxServices.acquireIdleInhibit("test");
	CHECK(linuxServices.isIdleInhibited());
	CHECK(linuxServices.releaseIdleInhibit(lt));
	CHECK_FALSE(linuxServices.isIdleInhibited());
#endif

	// FullscreenMode synced with isFullscreen() and new lifecycle event kinds.
	Sph::WindowDescriptor descriptor;
	Sph::NullWindow window(descriptor);
	CHECK(window.fullscreenMode() == Sph::FullscreenMode::Windowed);
	CHECK_FALSE(window.isFullscreen());
	window.setFullscreenMode(Sph::FullscreenMode::ExclusiveFullscreen);
	CHECK(window.fullscreenMode() == Sph::FullscreenMode::ExclusiveFullscreen);
	CHECK(window.isFullscreen());
	window.setFullscreen(false);
	CHECK(window.fullscreenMode() == Sph::FullscreenMode::Windowed);
	CHECK_FALSE(window.isFullscreen());

	Sph::Event maxEv;
	maxEv.kind = Sph::EventKind::Window;
	maxEv.window.kind = Sph::WindowEventKind::Maximized;
	window.injectEvent(maxEv);

	Sph::Event occEv;
	occEv.kind = Sph::EventKind::Window;
	occEv.window.kind = Sph::WindowEventKind::Occluded;
	occEv.window.occluded = true;
	window.injectEvent(occEv);

	Sph::Event out;
	REQUIRE(window.pollEvent(out));
	CHECK(out.window.kind == Sph::WindowEventKind::Maximized);
	REQUIRE(window.pollEvent(out));
	CHECK(out.window.kind == Sph::WindowEventKind::Occluded);
	CHECK(out.window.occluded);
}

TEST_CASE("RelativePointerAccumulator coalesces high-rate sub-pixel deltas without drift",
	"[sepha][input][relative]")
{
	Sph::RelativePointerAccumulator acc;
	int totalDx = 0;
	int totalDy = 0;
	double totalRawDx = 0.0;
	double totalRawDy = 0.0;
	for (int i = 0; i < 2000; ++i) {
		const auto delta = acc.push(0.25, -0.5);
		totalDx += delta.dx;
		totalDy += delta.dy;
		totalRawDx += delta.rawDx;
		totalRawDy += delta.rawDy;
	}
	CHECK(totalDx == 500);
	CHECK(totalDy == -1000);
	CHECK(totalRawDx == Catch::Approx(500.0).epsilon(0.0001));
	CHECK(totalRawDy == Catch::Approx(-1000.0).epsilon(0.0001));
}
