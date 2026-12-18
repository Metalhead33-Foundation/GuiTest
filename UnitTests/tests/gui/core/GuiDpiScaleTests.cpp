/**
 * @file GuiDpiScaleTests.cpp
 * @brief CPU tests for the GUI's display and text scale.
 *
 * Three things are pinned: the scale arithmetic (`normaliseDpiScale`, the rounding helpers and
 * the text factor), the viewport's logical-pixel view of a window that does not move the
 * canvas, and the agreement between Lotte's `DpiScale` and Sepha's `WindowScale` - one
 * arithmetic in two vocabularies, because neither module may include the other.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteDpiScale.hpp>
#include <Lotte/Gui/Core/LteGuiViewport.hpp>
#include <Sepha/SphWindow.hpp>
#include <glm/glm.hpp>
#include <limits>

namespace {

using namespace Lotte::Gui;

/** @brief An 800x600 design fitted into the window, as the viewport tests use. */
ViewportSettings designSettings()
{
	ViewportSettings settings;
	settings.canvas = glm::fvec2(800.0f, 600.0f);
	settings.mode = ScaleMode::Fit;
	return settings;
}

} // namespace

TEST_CASE("A DPI scale is normalised before it reaches the viewport", "[gui][dpi]")
{
	const DpiScale fallback = normaliseDpiScale(DpiScale {});
	CHECK(fallback.device == 1.0f);
	CHECK(fallback.text == 1.0f);

	// Non-positive and NaN fields fall back to 1.0 instead of dividing by zero or spreading a
	// NaN through a layout.
	CHECK(normaliseDpiScale(DpiScale { 0.0f, 1.0f }).device == 1.0f);
	CHECK(normaliseDpiScale(DpiScale { -1.0f, 1.0f }).device == 1.0f);
	CHECK(normaliseDpiScale(DpiScale { std::numeric_limits<float>::quiet_NaN(), 1.0f }).device
		  == 1.0f);
	CHECK(normaliseDpiScale(DpiScale { 1.0f, std::numeric_limits<float>::quiet_NaN() }).text
		  == 1.0f);

	// Both ranges hold at their ends, and text never shrinks below 100%.
	CHECK(normaliseDpiScale(DpiScale { 100.0f, 1.0f }).device == maxDpiDeviceScale);
	CHECK(normaliseDpiScale(DpiScale { 0.01f, 1.0f }).device == minDpiDeviceScale);
	CHECK(normaliseDpiScale(DpiScale { 1.0f, 0.5f }).text == 1.0f);
	CHECK(normaliseDpiScale(DpiScale { 1.0f, 9.0f }).text == maxDpiTextScale);
	CHECK(normaliseDpiScale(DpiScale { 1.5f, 1.25f }).device == Catch::Approx(1.5f));
}

TEST_CASE("Logical lengths round up to at least one physical pixel", "[gui][dpi]")
{
	// Halves round up: 10 logical units at 125% is 12.5, which becomes 13.
	CHECK(dpiLogicalToPixels(10.0f, 1.25f) == 13);
	CHECK(dpiLogicalToPixels(10.0f, 1.5f) == 15);
	CHECK(dpiLogicalToPixels(10.0f, 1.75f) == 18);
	CHECK(dpiLogicalToPixels(10.0f, 2.0f) == 20);
	// A positive length never vanishes into zero, even below one physical pixel.
	CHECK(dpiLogicalToPixels(0.2f, 1.0f) == 1);
	CHECK(dpiLogicalToPixels(1.0f, 0.25f) == 1);
	// Zero and negative lengths are zero, not a minimum.
	CHECK(dpiLogicalToPixels(0.0f, 2.0f) == 0);
	CHECK(dpiLogicalToPixels(-4.0f, 2.0f) == 0);
	// Dividing back keeps the fraction, so the two directions round-trip.
	CHECK(dpiPixelsToLogical(15, 1.5f) == Catch::Approx(10.0f));
	CHECK(dpiPixelsToLogical(13, 1.25f) == Catch::Approx(10.4f));
	// A zero device factor is clamped to 1.0, not divided by.
	CHECK(dpiLogicalToPixels(8.0f, 0.0f) == 8);
	CHECK(dpiPixelsToLogical(8, 0.0f) == Catch::Approx(8.0f));
}

TEST_CASE("The text factor scales font sizes and leaves the rest of the style alone", "[gui][dpi]")
{
	Lotte::Text::TextAttributes style;
	style.size = 16.0f;
	style.familyName = "serif";
	style.colour = Lotte::Text::Colour(0.25f, 0.5f, 0.75f, 1.0f);
	style.bold = true;

	const Lotte::Text::TextAttributes scaled = dpiScaledAttributes(style, DpiScale { 1.5f, 1.25f });
	CHECK(scaled.size == Catch::Approx(20.0f));
	CHECK(scaled.familyName == style.familyName);
	CHECK(scaled.colour == style.colour);
	CHECK(scaled.bold == style.bold);

	// The device factor is not applied here: the viewport already maps canvas units to pixels.
	CHECK(dpiScaledAttributes(style, DpiScale { 2.0f, 1.0f }).size == Catch::Approx(16.0f));
	CHECK(dpiScaledTextSize(-1.0f, DpiScale {}) == 0.0f);
	// A non-positive text factor is 100%, never invisible text.
	CHECK(dpiScaledTextSize(16.0f, DpiScale { 1.0f, 0.0f }) == Catch::Approx(16.0f));
}

TEST_CASE("The viewport reports logical pixels without moving the canvas", "[gui][dpi]")
{
	// 1920x1080 at 100% and 3840x2160 at 200% are the same desktop in logical pixels.
	GuiViewport at100(designSettings(), glm::fvec2(1920.0f, 1080.0f));
	GuiViewport at200(designSettings(), glm::fvec2(3840.0f, 2160.0f));
	at200.setDisplayScale(DpiScale { 2.0f, 1.0f });

	CHECK(at100.displayScale().device == 1.0f);
	CHECK(at200.displayScale().device == 2.0f);
	// The fitted mapping is homogeneous: the same visible canvas units and origin, twice the
	// physical pixels per unit, and the same logical pixels per unit.
	CHECK(at200.visibleSize().x == Catch::Approx(at100.visibleSize().x));
	CHECK(at200.visibleSize().y == Catch::Approx(at100.visibleSize().y));
	CHECK(at200.canvasOrigin().x == Catch::Approx(at100.canvasOrigin().x));
	CHECK(at200.canvasOrigin().y == Catch::Approx(at100.canvasOrigin().y));
	CHECK(at200.scale() == Catch::Approx(2.0f * at100.scale()));
	CHECK(at200.logicalScale() == Catch::Approx(at100.logicalScale()));
	CHECK(at200.logicalResolution().x == Catch::Approx(1920.0f));
	CHECK(at200.logicalResolution().y == Catch::Approx(1080.0f));
	CHECK(at100.logicalResolution().x == Catch::Approx(1920.0f));
	CHECK(at100.logicalResolution().y == Catch::Approx(1080.0f));

	// A canvas point lands on twice the physical pixel, which is the same logical point.
	const glm::fvec2 point(160.0f, 240.0f);
	CHECK(at200.toPixels(point).x == Catch::Approx(2.0f * at100.toPixels(point).x));
	CHECK(at200.toCanvas(at200.toPixels(point)).x == Catch::Approx(point.x));

	// A bad scale is clamped the same way the helpers clamp it, and the viewport stays finite.
	at100.setDisplayScale(DpiScale { 0.0f, 9.0f });
	CHECK(at100.displayScale().device == 1.0f);
	CHECK(at100.displayScale().text == maxDpiTextScale);
	CHECK(at100.logicalResolution().x == Catch::Approx(1920.0f));
	CHECK(at100.logicalScale() == Catch::Approx(at100.scale()));
}

TEST_CASE("Sepha's window scale and Lotte's DPI scale agree", "[gui][dpi]")
{
	const float devices[] = { 0.0f, -1.0f, 0.1f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 100.0f };
	const float texts[] = { 0.0f, 0.5f, 1.0f, 1.25f, 1.5f, 2.25f, 9.0f };
	for (const float device : devices) {
		for (const float text : texts) {
			const Sph::WindowScale window = Sph::normaliseScale(Sph::WindowScale { device, text });
			const DpiScale gui = normaliseDpiScale(DpiScale { device, text });
			CHECK(window.device == Catch::Approx(gui.device));
			CHECK(window.text == Catch::Approx(gui.text));
			CHECK(Sph::logicalToPixels(10.0f, device) == dpiLogicalToPixels(10.0f, device));
			CHECK(Sph::scaledTextSize(16.0f, Sph::WindowScale { device, text })
				  == Catch::Approx(dpiScaledTextSize(16.0f, DpiScale { device, text })));
		}
	}
}
