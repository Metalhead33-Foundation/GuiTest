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
#include <limits>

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
