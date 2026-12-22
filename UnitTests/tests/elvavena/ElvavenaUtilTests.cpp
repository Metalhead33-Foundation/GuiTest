/**
 * @file ElvavenaUtilTests.cpp
 * @brief Checks the Elvavena utility types.
 *
 * Four types share the test: `Uuid`, `Rng`, `Snowflake` and `FixedStack`. Each of
 * them replaced a legacy version with a specific defect, and these checks pin the replacement
 * down: a UUID round-trips through its text form instead of mis-parsing it, an `Rng` reproduces
 * a stream from its seed (and models the standard engine vocabulary), a `Snowflake` decodes its
 * own fields, and a `FixedStack::push` hands out a reference that survives the next push.
 *
 * The interpolation checks live here too, because `bilerp`/`tlerp`/`bilinearSample` are the
 * primitives several modules now share and a drift between them is exactly what this file
 * exists to catch.
 *
 * `ElvSignal` is here for the same reason: every widget in the GUI hands its state changes to it,
 * which makes it the one header in the tree that has to be right about emission order, mutation
 * during emission and the lifetime of a cancelled subscription.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Util/Containers/ElvFixedStack.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvLuminance.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Elvavena/Util/Core/ElvRng.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <Elvavena/Util/Serialization/ElvSnowflake.hpp>
#include <Elvavena/Util/Serialization/ElvUuid.hpp>
#include <array>
#include <chrono>
#include <cmath>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

/// @brief A frame shaped like the matrix stack this class exists for.
struct MatrixFrame {
	float values[16] = {};
};

} // namespace

TEST_CASE("Elvavena Rng: a seed reproduces its stream", "[elvavena][rng]")
{
	Elv::Util::Rng first(1234u);
	Elv::Util::Rng second(1234u);
	Elv::Util::Rng other(4321u);
	for (int index = 0; index < 16; ++index) {
		REQUIRE(first.generate() == second.generate());
	}
	REQUIRE(first.generate() != other.generate());

	// Re-seeding restarts the stream; the legacy setter and the assignment operator agree.
	first.setSeed(1234u);
	Elv::Util::Rng third(0u);
	third = 1234u;
	REQUIRE(first.generate() == third.generate());
	REQUIRE(first.getSeed() != 0u);
}

TEST_CASE("Elvavena Rng: bounded draws keep their promises", "[elvavena][rng]")
{
	Elv::Util::Rng rng(7u);
	// A zero bound is a return value, not a division by zero (the legacy defect).
	REQUIRE(rng.generate(0u) == 0u);
	REQUIRE(rng.generate(10u, 10u) == 10u);
	REQUIRE(rng.generate(20u, 10u) == 20u);
	for (int index = 0; index < 64; ++index) {
		const std::uint32_t bounded = rng.generate(10u);
		REQUIRE(bounded < 10u);
		const std::uint32_t ranged = rng.generate(5u, 9u);
		REQUIRE(ranged >= 5u);
		REQUIRE(ranged < 9u);
		const float unit = rng.generateFloat();
		REQUIRE(unit >= 0.0f);
		REQUIRE(unit <= 1.0f);
		const float scaled = rng.generateFloat(-2.0f, 2.0f);
		REQUIRE(scaled >= -2.0f);
		REQUIRE(scaled <= 2.0f);
		const double doubleUnit = rng.generateDouble();
		REQUIRE(doubleUnit >= 0.0);
		REQUIRE(doubleUnit <= 1.0);
	}
	REQUIRE(rng.pickIndex(0u) == 0u);
	REQUIRE(rng.pickIndex(4u) < 4u);
}

TEST_CASE("Elvavena Rng models the standard engine vocabulary", "[elvavena][rng]")
{
	// The point of the adaptation: an `Rng` can drive anything that takes a standard engine.
	static_assert(Elv::Util::UniformRandomEngine<Elv::Util::Rng>);
	static_assert(Elv::Util::SeededRandomEngine<Elv::Util::Rng>);
	static_assert(Elv::Util::SeededRandomEngine<std::mt19937>);

	Elv::Util::Rng rng(99u);
	std::uniform_int_distribution<std::uint32_t> distribution(10u, 20u);
	for (int index = 0; index < 32; ++index) {
		const std::uint32_t value = distribution(rng);
		REQUIRE(value >= 10u);
		REQUIRE(value <= 20u);
	}

	std::vector<int> values(8);
	for (std::size_t index = 0; index < values.size(); ++index) {
		values[index] = static_cast<int>(index);
	}
	Elv::Util::Rng picking(5u);
	const int& chosen = picking.pick(values);
	REQUIRE(chosen >= 0);
	REQUIRE(chosen < 8);
}

TEST_CASE("Elvavena Uuid: text round trips and malformed text is refused", "[elvavena][uuid]")
{
	const Elv::Util::Uuid nil;
	REQUIRE(nil.isNil());
	REQUIRE(nil.toString() == "{00000000-0000-0000-0000-000000000000}");
	REQUIRE(nil.toString(false) == "00000000-0000-0000-0000-000000000000");

	const std::array<std::uint8_t, 16> raw { 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
											 0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10 };
	const Elv::Util::Uuid uuid { std::span<const std::uint8_t>(raw) };
	REQUIRE(uuid.toString(false) == "01234567-89ab-cdef-fedc-ba9876543210");

	// Both spellings parse, and the case does not matter.
	const auto bare = Elv::Util::Uuid::tryParse("01234567-89ab-cdef-fedc-ba9876543210");
	const auto braced = Elv::Util::Uuid::tryParse("{01234567-89AB-CDEF-FEDC-BA9876543210}");
	REQUIRE(bare.has_value());
	REQUIRE(braced.has_value());
	REQUIRE(*bare == uuid);
	REQUIRE(*braced == uuid);

	// Every shape the legacy parser silently accepted as nil is now refused.
	REQUIRE_FALSE(Elv::Util::Uuid::tryParse("").has_value());
	REQUIRE_FALSE(Elv::Util::Uuid::tryParse("zzzzzzzz-zzzz-zzzz-zzzz-zzzzzzzzzzzz").has_value());
	REQUIRE_FALSE(Elv::Util::Uuid::tryParse("01234567-89ab-cdef-fedc-ba987654321").has_value());
	REQUIRE_FALSE(Elv::Util::Uuid::tryParse("0123456789abcdefedcba9876543210").has_value());
	REQUIRE_FALSE(Elv::Util::Uuid::tryParse("{01234567-89ab-cdef-fedc-ba9876543210").has_value());
	REQUIRE_THROWS_AS(Elv::Util::Uuid::fromString("not-a-uuid"), std::invalid_argument);
}

TEST_CASE("Elvavena Uuid: the time-and-random layouts decode what they encoded", "[elvavena][uuid]")
{
	const auto time = std::chrono::milliseconds(1700000000123ll);
	const Elv::Util::Uuid pair(time, 0x11223344u, 0x55667788u);
	std::chrono::milliseconds decodedTime;
	std::uint32_t first = 0;
	std::uint32_t second = 0;
	pair.toTimeAndRandom(decodedTime, first, second);
	REQUIRE(decodedTime == time);
	REQUIRE(first == 0x11223344u);
	REQUIRE(second == 0x55667788u);

	const Elv::Util::Uuid wide(time, 0x0123456789abcdefull);
	std::uint64_t random = 0;
	wide.toTimeAndRandom(decodedTime, random);
	REQUIRE(decodedTime == time);
	REQUIRE(random == 0x0123456789abcdefull);

	// Same engine seed, same identifier; a different seed differs.
	Elv::Util::Rng firstEngine(3u);
	Elv::Util::Rng secondEngine(3u);
	Elv::Util::Rng otherEngine(4u);
	const Elv::Util::Uuid fromFirst(firstEngine, false);
	const Elv::Util::Uuid fromSecond(secondEngine, false);
	const Elv::Util::Uuid fromOther(otherEngine, false);
	REQUIRE(fromFirst == fromSecond);
	REQUIRE_FALSE(fromFirst == fromOther);
}

TEST_CASE("Elvavena Uuid: comparable, orderable and hashable", "[elvavena][uuid]")
{
	std::array<std::uint8_t, 16> low {};
	std::array<std::uint8_t, 16> high {};
	low[0] = 0x01;
	high[0] = 0x02;
	const Elv::Util::Uuid first { std::span<const std::uint8_t>(low) };
	const Elv::Util::Uuid second { std::span<const std::uint8_t>(high) };
	REQUIRE(first < second);
	REQUIRE_FALSE(second < first);

	std::unordered_set<Elv::Util::Uuid> set;
	set.insert(first);
	set.insert(second);
	set.insert(first);
	REQUIRE(set.size() == 2);
}

TEST_CASE("Elvavena Snowflake: identifiers increase and decode", "[elvavena][snowflake]")
{
	using Generator = Elv::Util::Snowflake<1288834974657ll, Elv::Util::SnowflakeNoLock>;
	Generator generator(3, 4);
	std::int64_t previous = 0;
	for (int index = 0; index < 64; ++index) {
		const Generator::id_type id = generator.nextId();
		REQUIRE(id > previous);
		REQUIRE(Generator::workerIdOf(id) == 3);
		REQUIRE(Generator::datacenterIdOf(id) == 4);
		REQUIRE(Generator::sequenceOf(id) >= 0);
		REQUIRE(Generator::sequenceOf(id) <= 4095);
		REQUIRE(Generator::epochMillisOf(id) > 1288834974657ll);
		previous = id;
	}

	// The default-constructed generator uses worker 0 and datacenter 0, as the legacy one did.
	Generator defaulted;
	const Generator::id_type id = defaulted.nextId();
	REQUIRE(Generator::workerIdOf(id) == 0);
	REQUIRE(Generator::datacenterIdOf(id) == 0);

	// The identifiers come out of 2025, not out of 1970: a wrong epoch is visible here.
	const auto stamp = std::chrono::milliseconds(Generator::epochMillisOf(id));
	const auto year = std::chrono::duration_cast<std::chrono::hours>(stamp).count() / 8760;
	REQUIRE(year >= 55);

	REQUIRE_THROWS_AS(Generator(32, 0), std::invalid_argument);
	REQUIRE_THROWS_AS(Generator(0, -1), std::invalid_argument);
}

TEST_CASE("Elvavena FixedStack: push returns a stable frame reference", "[elvavena][fixedstack]")
{
	Elv::Util::FixedStack<MatrixFrame, 4> stack;
	REQUIRE(stack.empty());
	REQUIRE_FALSE(stack.full());

	MatrixFrame& first = stack.push();
	first.values[0] = 7.0f;
	REQUIRE(stack.size() == 1);

	// The reference survives the next push: that is the reason this class exists.
	MatrixFrame& second = stack.push();
	REQUIRE(&first != &second);
	second.values[0] = 9.0f;
	REQUIRE(stack[0].values[0] == 7.0f);
	REQUIRE(stack.top().values[0] == 9.0f);

	{
		auto scope = stack.pushScope();
		scope->values[1] = 11.0f;
		REQUIRE(stack.size() == 3);
		REQUIRE(stack.top().values[1] == 11.0f);
	}
	REQUIRE(stack.size() == 2);

	const MatrixFrame& copy = stack.frames()[0];
	REQUIRE(copy.values[0] == 7.0f);

	stack.clear();
	REQUIRE(stack.empty());
	REQUIRE_THROWS_AS(stack.top(), std::out_of_range);
	REQUIRE_THROWS_AS(stack[0], std::out_of_range);

	for (int index = 0; index < 4; ++index) {
		stack.push();
	}
	REQUIRE(stack.full());
	REQUIRE_THROWS_AS(stack.push(), std::length_error);
}

TEST_CASE("Elvavena interpolation: bilinear and trilinear agree with their corners", "[elvavena][interpolation]")
{
	using Elv::Util::blerp;
	using Elv::Util::tlerp;

	// Corners of a unit cell, laid out as the weight struct documents them.
	REQUIRE(blerp(0.0f, 1.0f, 2.0f, 3.0f, 0.0f, 0.0f) == 0.0f);
	REQUIRE(blerp(0.0f, 1.0f, 2.0f, 3.0f, 1.0f, 0.0f) == 1.0f);
	REQUIRE(blerp(0.0f, 1.0f, 2.0f, 3.0f, 0.0f, 1.0f) == 2.0f);
	REQUIRE(blerp(0.0f, 1.0f, 2.0f, 3.0f, 1.0f, 1.0f) == 3.0f);
	REQUIRE(blerp(0.0f, 1.0f, 2.0f, 3.0f, 0.5f, 0.5f) == Catch::Approx(1.5f));

	const Elv::Util::BilinearWeights<float> weights =
		Elv::Util::BilinearWeights<float>::fromWeights(0.25f, 0.75f);
	REQUIRE(weights.topLeft + weights.topRight + weights.bottomLeft + weights.bottomRight ==
			Catch::Approx(1.0f));
	REQUIRE(weights.topLeft == Catch::Approx(0.75f * 0.25f));

	// tlerp is bilinear twice, so its corners and its centre are fixed points.
	REQUIRE(tlerp(0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 0.0f, 0.0f, 0.0f) == 0.0f);
	REQUIRE(tlerp(0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 1.0f, 1.0f, 1.0f) == 7.0f);
	REQUIRE(tlerp(0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 0.5f, 0.5f, 0.5f) ==
			Catch::Approx(3.5f));

	const Elv::Util::TrilinearWeights<float> cube =
		Elv::Util::TrilinearWeights<float>::fromWeights(0.5f, 0.5f, 0.5f);
	REQUIRE(cube.c000 + cube.c100 + cube.c010 + cube.c110 + cube.c001 + cube.c101 + cube.c011 +
				cube.c111 ==
			Catch::Approx(1.0f));
}

TEST_CASE("Elvavena interpolation: the grid samplers clamp at every edge", "[elvavena][interpolation]")
{
	const std::array<float, 4> corners { 0.0f, 1.0f, 2.0f, 3.0f };
	const std::span<const float> grid(corners);
	REQUIRE(Elv::Util::bilinearSample(grid, 2, 2, 0.0f, 0.0f) == 0.0f);
	REQUIRE(Elv::Util::bilinearSample(grid, 2, 2, 1.0f, 1.0f) == 3.0f);
	REQUIRE(Elv::Util::bilinearSample(grid, 2, 2, 0.5f, 0.5f) == Catch::Approx(1.5f));
	// Coordinates outside the grid clamp to the border instead of reading past it.
	REQUIRE(Elv::Util::bilinearSample(grid, 2, 2, -10.0f, -10.0f) == 0.0f);
	REQUIRE(Elv::Util::bilinearSample(grid, 2, 2, 99.0f, 99.0f) == 3.0f);
	// A span that cannot hold the declared extent is a zero, not an out-of-bounds read.
	REQUIRE(Elv::Util::bilinearSample(grid, 4, 4, 0.5f, 0.5f) == 0.0f);

	std::array<float, 8> volume {};
	for (std::size_t index = 0; index < volume.size(); ++index) {
		// Value = x + 2y + 4z, so the centre of the cell must be 3.5.
		volume[index] = float(index & 1u) + 2.0f * float((index >> 1) & 1u) +
						4.0f * float((index >> 2) & 1u);
	}
	REQUIRE(Elv::Util::trilinearSample(std::span<const float>(volume), 2, 2, 2, 0.5f, 0.5f, 0.5f) ==
			Catch::Approx(3.5f));
	REQUIRE(Elv::Util::trilinearSample(std::span<const float>(volume), 2, 2, 2, 1.0f, 0.0f, 0.0f) ==
			1.0f);
	REQUIRE(Elv::Util::trilinearSample(std::span<const float>(volume), 2, 2, 4, 0.5f, 0.5f, 0.5f) ==
			0.0f);
}

TEST_CASE("Elvavena math: the unit clamp, the byte quantizer and the easing", "[elvavena][math]")
{
	REQUIRE(Elv::Util::clamp01(-3.0f) == 0.0f);
	REQUIRE(Elv::Util::clamp01(4.0f) == 1.0f);
	REQUIRE(Elv::Util::clamp01(0.25f) == 0.25f);
	REQUIRE(Elv::Util::toUnorm8(0.0f) == 0u);
	REQUIRE(Elv::Util::toUnorm8(1.0f) == 255u);
	REQUIRE(Elv::Util::toUnorm8(0.5f) == 128u);
	REQUIRE(Elv::Util::toUnorm8(-1.0f) == 0u);
	REQUIRE(Elv::Util::toUnorm8(2.0f) == 255u);
	REQUIRE(Elv::Util::fromUnorm8(255u) == 1.0f);
	REQUIRE(Elv::Util::fromUnorm8(0u) == 0.0f);

	REQUIRE(Elv::Util::smoothStep(0.0f, 1.0f, -1.0f) == 0.0f);
	REQUIRE(Elv::Util::smoothStep(0.0f, 1.0f, 2.0f) == 1.0f);
	REQUIRE(Elv::Util::smoothStep(0.0f, 1.0f, 0.5f) == 0.5f);
	// A degenerate range is a step at the edge, never a NaN.
	REQUIRE(Elv::Util::smoothStep(2.0f, 2.0f, 1.0f) == 0.0f);
	REQUIRE(Elv::Util::smoothStep(2.0f, 2.0f, 3.0f) == 1.0f);
	REQUIRE(Elv::Util::div_ceil(11, 2) == 6);
}

TEST_CASE("Elvavena luminance: the Rec. 709 weights are the one luma dot product",
		  "[elvavena][math][luminance]")
{
	using Elv::Util::rec709Luminance;
	CHECK(rec709Luminance(1.0f, 1.0f, 1.0f) == Catch::Approx(1.0f));
	CHECK(rec709Luminance(0.0f, 0.0f, 0.0f) == 0.0f);
	CHECK(rec709Luminance(1.0f, 0.0f, 0.0f) == Catch::Approx(0.2126f));
	CHECK(rec709Luminance(0.0f, 1.0f, 0.0f) == Catch::Approx(0.7152f));
	CHECK(rec709Luminance(0.0f, 0.0f, 1.0f) == Catch::Approx(0.0722f));
	// The weights sum to one, so a neutral value keeps its luminance.
	CHECK(rec709Luminance(glm::fvec3(0.5f)) == Catch::Approx(0.5f));
	CHECK(rec709Luminance(glm::fvec3(4.0f, 2.0f, 0.0f))
		  == Catch::Approx(rec709Luminance(4.0f, 2.0f, 0.0f)));
	// HDR radiance stays above one: the helper does not clamp.
	CHECK(rec709Luminance(glm::fvec3(8.0f)) == Catch::Approx(8.0f));
}

TEST_CASE("Elvavena math: exponentialSmooth approaches its target with a time constant",
		  "[elvavena][math][exponential]")
{
	using Elv::Util::exponentialSmooth;
	CHECK(exponentialSmooth(1.0f, 5.0f, 0.0f, 1.0f) == 1.0f);
	CHECK(exponentialSmooth(1.0f, 5.0f, -1.0f, 1.0f) == 1.0f);
	// After one time constant ~63.2% of the gap is covered.
	CHECK(exponentialSmooth(0.0f, 1.0f, 1.0f, 1.0f) == Catch::Approx(1.0f - std::exp(-1.0f)));
	CHECK(exponentialSmooth(2.0f, 6.0f, 2.0f, 1.0f)
		  == Catch::Approx(2.0f + 4.0f * (1.0f - std::exp(-2.0f))));
	// Two half-steps converge like one whole step: the exact solution of dx/dt.
	const float half = exponentialSmooth(0.0f, 1.0f, 0.5f, 1.0f);
	const float twice = exponentialSmooth(half, 1.0f, 0.5f, 1.0f);
	CHECK(twice == Catch::Approx(1.0f - std::exp(-1.0f)));
	// A zero or negative time constant is clamped, so the step is immediate rather than NaN.
	CHECK(exponentialSmooth(0.0f, 1.0f, 1.0f, 0.0f) == Catch::Approx(1.0f).margin(1e-3f));
}

TEST_CASE("Elvavena math: the quantiser and the channel encoder are one implementation",
		  "[elvavena][math][normdenorm]")
{
	using Elv::Util::Rounding;
	// `toUnorm8` is `fdenormalize<std::uint8_t>(..., Nearest)`; the two must never disagree.
	for (const float value : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f }) {
		CHECK(Elv::Util::toUnorm8(value)
			  == Elv::Util::fdenormalize<std::uint8_t>(value, Rounding::Nearest));
	}
	// And `fromUnorm8` is `fnormalize`, which is the same reciprocal as the encoder's scale.
	for (const std::uint8_t byte : { std::uint8_t(0), std::uint8_t(1), std::uint8_t(127),
									 std::uint8_t(200), std::uint8_t(255) }) {
		CHECK(Elv::Util::fromUnorm8(byte) == Elv::Util::fnormalize(byte));
	}

	// The rounding policy is what separates the dithered pixel path from an undithered quantiser.
	CHECK(Elv::Util::fdenormalize<std::uint8_t>(0.5f, Rounding::Truncate) == 127u);
	CHECK(Elv::Util::fdenormalize<std::uint8_t>(0.5f, Rounding::Nearest) == 128u);
	CHECK(Elv::Util::fdenormalize<std::uint8_t>(0.25f, Rounding::Truncate) == 63u);
	CHECK(Elv::Util::fdenormalize<std::uint8_t>(0.25f, Rounding::Nearest) == 64u);

	// An integral target saturates instead of wrapping: this used to be undefined behaviour at
	// `1.5f * 255` and produced a byte near zero, i.e. white became black.
	CHECK(Elv::Util::fdenormalize<std::uint8_t>(2.0f) == 255u);
	CHECK(Elv::Util::fdenormalize<std::uint8_t>(-2.0f) == 0u);
	CHECK(Elv::Util::fdenormalize<std::int8_t>(-1.0f) == -128);
	CHECK(Elv::Util::fdenormalize<std::int8_t>(1.0f) == 127);
	CHECK(Elv::Util::fdenormalize<std::uint16_t>(1.0f) == 65535u);

	// A floating-point target is *not* clamped and *not* quantised: HDR radiance above one is
	// data, and rounding it to a grid would destroy it.
	CHECK(Elv::Util::fdenormalize<float>(2.5f) == 2.5f);
	CHECK(Elv::Util::fdenormalize<float>(-3.0f, Rounding::Nearest) == -3.0f);
	CHECK(Elv::Util::fdenormalize<double>(0.1f) == Catch::Approx(0.1).margin(1e-7));

	// The normalizing cast is the round trip, and the identity of two equal types must not incur
	// a quantisation it does not need.
	std::uint8_t byte = 0;
	Elv::Util::normalizing_cast(0.5f, byte);
	CHECK(byte == 127u); // truncation: the documented default
	float back = 0.0f;
	Elv::Util::normalizing_cast(byte, back);
	CHECK(back == Catch::Approx(127.0f / 255.0f));
}

namespace {

using namespace Elv::Util::literals;

/// @brief A compile-time identifier: the literal's real payoff.
constexpr Elv::Util::Uuid PanelId = "{6f9619ff-8b86-d011-b42d-00c04fc964ff}"_guid;

/// @brief A type keyed by an identifier, which only works while the value is `constexpr`.
template <Elv::Util::Uuid Id> struct Tagged {
static constexpr Elv::Util::Uuid id = Id;
};

using PanelTag = Tagged<PanelId>;

} // namespace

TEST_CASE("Elvavena Uuid: the literal parses at compile time", "[elvavena][uuid]")
{
// These two are the contract: the bytes are right at compile time, and the compile-time
// parser and the run-time one produce the same value.
static_assert(PanelId.bytes[0] == 0x6f, "the literal must decode its first byte");
static_assert(PanelId.bytes[15] == 0xff, "the literal must decode its last byte");
static_assert(*Elv::Util::Uuid::tryParse("6f9619ff-8b86-d011-b42d-00c04fc964ff") == PanelId,
  "the constexpr parser and the literal must agree");

REQUIRE(PanelId.toString() == "{6f9619ff-8b86-d011-b42d-00c04fc964ff}");
REQUIRE(PanelTag::id == PanelId);
// The run-time parser accepts the upper-case spelling of the same value.
REQUIRE(Elv::Util::Uuid::fromString("6F9619FF-8B86-D011-B42D-00C04FC964FF") == PanelId);

constexpr Elv::Util::Uuid Nil = "00000000-0000-0000-0000-000000000000"_guid;
REQUIRE(Nil.isNil());
}

TEST_CASE("Elvavena signals: slots run in order with their arguments", "[elvavena][signal]")
{
	Elv::Util::Signal<int, std::string> signal;
	std::vector<std::string> log;
	signal.connect([&log](int value, const std::string& text) {
		log.push_back("first " + std::to_string(value) + text);
	});
	const Elv::Util::Connection<int, std::string> second =
		signal.connect([&log](int value, const std::string& text) {
			log.push_back("second " + std::to_string(value) + text);
		});
	CHECK(signal.getConnectionCount() == 2);
	CHECK_FALSE(signal.empty());
	signal.emit(7, "!");
	REQUIRE(log.size() == 2);
	CHECK(log[0] == "first 7!");
	CHECK(log[1] == "second 7!");
	// An empty callable is not a subscription.
	CHECK_FALSE(signal.connect(Elv::Util::Signal<int, std::string>::Callback{}).isValid());
	CHECK(signal.getConnectionCount() == 2);
	CHECK(second.isConnected());
}
TEST_CASE("Elvavena signals: a cancelled slot stops firing, and cancellation is idempotent",
		  "[elvavena][signal]")
{
	Elv::Util::Signal<> signal;
	int hits = 0;
	Elv::Util::Connection<> handle = signal.connect([&hits] { ++hits; });
	signal.emit();
	CHECK(hits == 1);
	handle.disconnect();
	handle.disconnect();
	CHECK_FALSE(handle.isConnected());
	// The record still exists - a connection only holds a weak reference, so it cannot erase it -
	// but it is inert, and `prune()` is how the owner reclaims it.
	CHECK(handle.isValid());
	CHECK(signal.slotCount() == 1);
	CHECK(signal.getConnectionCount() == 0);
	signal.emit();
	CHECK(hits == 1);
	signal.prune();
	CHECK(signal.slotCount() == 0);
	CHECK_FALSE(handle.isValid());
}
TEST_CASE("Elvavena signals: a reconnecting listener does not grow the slot list",
		  "[elvavena][signal]")
{
	// The contract the GUI relies on: a widget may rewire a listener (a combo box handed a new host,
	// a page rebuilt in place) and the cost of an emission must not grow with the rewires.
	Elv::Util::Signal<int> signal;
	for (int round = 0; round < 50; ++round) {
		Elv::Util::Connection<int> handle = signal.connect([](int) {});
		handle.disconnect();
	}
	int hits = 0;
	signal.connect([&hits](int) { ++hits; });
	CHECK(signal.getConnectionCount() == 1);
	CHECK(signal.slotCount() == 1);
	signal.emit(1);
	CHECK(hits == 1);
}
TEST_CASE("Elvavena signals: mutating the subscription list during emission is safe",
		  "[elvavena][signal]")
{
	Elv::Util::Signal<> signal;
	int first = 0;
	int second = 0;
	int late = 0;
	Elv::Util::Connection<> secondHandle;
	// The first slot does both legal-but-awkward things: it cancels a slot that has not run yet, and
	// it subscribes a new one. The emitter walks a snapshot and re-checks `connected`, so the
	// cancelled one goes quiet and the new one waits for the next emission - which is what a widget
	// that rewires itself from inside its own handler depends on.
	signal.connect([&] {
		++first;
		secondHandle.disconnect();
		signal.connect([&late] { ++late; });
	});
	secondHandle = signal.connect([&second] { ++second; });
	signal.emit();
	CHECK(first == 1);
	CHECK(second == 0);
	CHECK(late == 0);
	signal.emit();
	CHECK(first == 2);
	CHECK(second == 0);
	// The slot subscribed during the first emission fires from the second one on.
	CHECK(late == 1);
}
TEST_CASE("Elvavena signals: a scoped connection is the listener's lifetime", "[elvavena][signal]")
{
	Elv::Util::Signal<> signal;
	int hits = 0;
	{
		Elv::Util::ScopedConnection<> scoped(signal.connect([&hits] { ++hits; }));
		CHECK(scoped.getConnection().isConnected());
		signal.emit();
		CHECK(hits == 1);
	}
	// Out of scope: cancelled, and the signal no longer has a live subscriber.
	signal.emit();
	CHECK(hits == 1);
	CHECK(signal.empty());
	// Moving one transfers the ownership: the moved-from handle must not still be holding on.
	Elv::Util::ScopedConnection<> one(signal.connect([&hits] { ++hits; }));
	Elv::Util::ScopedConnection<> two;
	two = std::move(one);
	signal.emit();
	CHECK(hits == 2);
	CHECK_FALSE(one.getConnection().isConnected());
	CHECK(two.getConnection().isConnected());
}
TEST_CASE("Elvavena signals: a member function connects like a lambda", "[elvavena][signal]")
{
	struct Receiver {
		int value = 0;
		int calls = 0;
		void onValue(int received)
		{
			value = received;
			++calls;
		}
	};
	Elv::Util::Signal<int> signal;
	Receiver receiver;
	const Elv::Util::Connection<int> handle = signal.connect(&receiver, &Receiver::onValue);
	signal.emit(42);
	CHECK(receiver.value == 42);
	CHECK(receiver.calls == 1);
	// A null receiver has nothing to call and gets an inert handle instead of a crash.
	CHECK_FALSE(signal.connect(static_cast<Receiver*>(nullptr), &Receiver::onValue).isValid());
	signal.disconnectAll();
	CHECK(signal.empty());
	CHECK(signal.slotCount() == 0);
	signal.emit(7);
	CHECK(receiver.calls == 1);
	CHECK_FALSE(handle.isValid());
}
