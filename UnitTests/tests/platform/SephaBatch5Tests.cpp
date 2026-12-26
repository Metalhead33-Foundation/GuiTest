/**
 * @file SephaBatch5Tests.cpp
 * @brief Headless unit tests for Batch 5 `Sepha` additions: raw pointer accumulation,
 *        hardware/custom cursors, Linux evdev gamepad translation, display modes,
 *        fullscreen policy, idle inhibition, and XKB language mapping.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Sepha/Platform/SphNullWindow.hpp>
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <Sepha/SphInputScript.hpp>
#include <array>
#include <limits>
#include <string_view>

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
