/**
 * @file FixedPointStringTests.cpp
 * @brief The exact decimal conversion of `Elv::Util::fixed_point`, and the vendored `r128`.
 *
 * `to_exact_string`/`from_exact_string` exist because a binary fraction has a *finite*
 * base-10 expansion, so a value can be written down and read back without going through a
 * `double` (which is what `to_double()` does, and why it is lossy). The spin box this tree is
 * about to grow needs exactly that property, so it is pinned here: the same bits in, the same
 * bits out, for every alias in the header.
 *
 * The `r128` half is a smoke test of the vendored 128-bit (64.64) library: the file is copied
 * verbatim from the editor it was written for, so what a test can usefully assert is that it
 * links, computes and stringifies - not how its assembly is written.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Util/Math/ElvFixedPoint.hpp>
#include <Elvavena/Util/Math/ElvFixedPointStr.hpp>
#include <Elvavena/Util/Serialization/r128.h>
#include <cstdint>
#include <sstream>
#include <string>

namespace {

using Elv::Util::fixed_point;

/// @brief An 8-bit fraction, the smallest width where the digit loop is interesting.
using q8 = fixed_point<std::int32_t, 8>;
/// @brief A 16-bit fraction with a signed 32-bit container (`ElvFixedPoint`'s default).
using q16 = fixed_point<std::int32_t, 16>;

/// @brief Compares two fixed-point values by their stored bits.
template <typename left_t, typename right_t>
bool sameBits(const left_t& left, const right_t& right)
{
	return left.to_raw() == right.to_raw();
}

} // namespace

TEST_CASE("An exact string is the stored value, digit for digit", "[elvavena][fixedpoint][string]")
{
	// 1.5 is 384 / 256, 0.125 is 32 / 256, -1.75 is -448 / 256.
	CHECK(q8::from_raw(384).to_exact_string() == "1.5");
	CHECK(q8::from_raw(32).to_exact_string() == "0.125");
	CHECK(q8::from_raw(-448).to_exact_string() == "-1.75");
	CHECK(q8::from_raw(0).to_exact_string() == "0");
	CHECK(q8::from_raw(768).to_exact_string() == "3");
	// Not the shortest round-trip: 1/10 has no finite binary expansion, so the *exact* text
	// spells out the bits the type actually holds.
	CHECK(q16::from_raw(6554).to_exact_string() == "0.100006103515625");
}

TEST_CASE("The exact string round-trips through the parser", "[elvavena][fixedpoint][string]")
{
	CHECK(sameBits(q8::from_exact_string(std::string_view("1.5")), q8::from_raw(384)));
	CHECK(sameBits(q8::from_exact_string(std::string_view("-1.75")), q8::from_raw(-448)));
	CHECK(sameBits(q8::from_exact_string(std::string_view("+0.125")), q8::from_raw(32)));
	CHECK(sameBits(q8::from_exact_string(std::string_view("3")), q8::from_raw(768)));
	CHECK(sameBits(q8::from_exact_string(std::string_view("0")), q8::from_raw(0)));

	// Every raw value of a small range survives text -> value -> text -> value.
	for (std::int32_t raw = -512; raw <= 512; ++raw) {
		const q8 original = q8::from_raw(raw);
		const std::string text = original.to_exact_string();
		CAPTURE(raw, text);
		CHECK(sameBits(q8::from_exact_string(text), original));
	}
}

TEST_CASE("The parser rounds to nearest and stops at junk", "[elvavena][fixedpoint][string]")
{
	// 0.1 * 256 = 25.6: the nearest 8-bit fraction is 26 / 256, not the truncated 25 / 256.
	CHECK(sameBits(q8::from_exact_string(std::string_view("0.1")), q8::from_raw(26)));
	// Trailing characters are not part of the number, the way `strtod` leaves its end pointer.
	CHECK(sameBits(q8::from_exact_string(std::string_view("12px")), q8::from_raw(12 * 256)));
	CHECK(sameBits(q8::from_exact_string(std::string_view("1.5.5")), q8::from_raw(384)));
	// No digits at all is zero, not undefined.
	CHECK(sameBits(q8::from_exact_string(std::string_view("")), q8::from_raw(0)));
	CHECK(sameBits(q8::from_exact_string(std::string_view("abc")), q8::from_raw(0)));
	CHECK(sameBits(q8::from_exact_string(std::string_view("-")), q8::from_raw(0)));
	// A fraction only ("`.5`") is half, which is 128 / 256.
	CHECK(sameBits(q8::from_exact_string(std::string_view(".5")), q8::from_raw(128)));
}

TEST_CASE("The wide-character and free-function spellings agree", "[elvavena][fixedpoint][string]")
{
	const q8 value = q8::from_raw(-448);
	CHECK(value.to_exact_string<wchar_t>() == std::wstring(L"-1.75"));
	CHECK(sameBits(q8::from_exact_string(std::wstring_view(L"-1.75")), value));

	// `ElvFixedPointStr.hpp`'s free functions forward to the members.
	CHECK(Elv::Util::to_exact_string(value) == "-1.75");
	CHECK(sameBits(Elv::Util::from_exact_string<std::int32_t, 8>(std::string("-1.75")), value));

	// The aliases in `ElvFixedPoint.hpp` are usable with the same conversion.
	// `fixed16` is `fixed_point<int16_t>`, so its fraction is `sizeof(int16_t) / 2` = 8 bits.
	const Elv::Util::fixed16 small = Elv::Util::fixed16::from_raw(3 * 256);
	CHECK(small.to_exact_string() == "3");
	const Elv::Util::fixed64 wide = Elv::Util::fixed64::from_raw(std::int64_t(1) << 32);
	CHECK(wide.to_exact_string() == "1");
}

TEST_CASE("The stream operators round-trip the exact expansion", "[elvavena][fixedpoint][string]")
{
	const q16 value = q16::from_raw(6554); // 0.100006103515625
	std::ostringstream out;
	out << value;
	CHECK(out.str() == "0.100006103515625");

	std::istringstream in(out.str());
	q16 parsed;
	in >> parsed;
	CHECK(sameBits(parsed, value));
}

TEST_CASE("r128 computes and prints 64.64 values", "[elvavena][r128]")
{
	R128 three;
	r128FromInt(&three, 3); // integers live in the high word
	CHECK(r128ToFloat(&three) == Catch::Approx(3.0));

	// 1.5 = (1 << 64) + (1 << 63)
	R128 half;
	r128FromFloat(&half, 1.5);
	CHECK(r128ToFloat(&half) == Catch::Approx(1.5));

	R128 sum;
	r128Add(&sum, &half, &three);
	CHECK(r128ToFloat(&sum) == Catch::Approx(4.5));
	R128 difference;
	r128Sub(&difference, &three, &half);
	CHECK(r128ToFloat(&difference) == Catch::Approx(1.5));
	R128 product;
	r128Mul(&product, &three, &half);
	CHECK(r128ToFloat(&product) == Catch::Approx(4.5));
	R128 quotient;
	r128Div(&quotient, &three, &half);
	CHECK(r128ToFloat(&quotient) == Catch::Approx(2.0));

	// Negative values keep their sign through the conversions.
	R128 negative;
	r128FromFloat(&negative, -2.25);
	CHECK(r128ToFloat(&negative) == Catch::Approx(-2.25));
	CHECK(r128ToInt(&negative) == -2); // truncation towards zero

	char text[64];
	r128ToString(text, sizeof(text), &half);
	CHECK(std::string(text) == "1.5");
	R128 parsed;
	r128FromString(&parsed, "1.5", nullptr);
	CHECK(r128ToFloat(&parsed) == Catch::Approx(1.5));
	r128FromString(&parsed, "0x10", nullptr);
	CHECK(r128ToFloat(&parsed) == Catch::Approx(16.0));
}

TEST_CASE("r128 has the C++ operators the header promises", "[elvavena][r128]")
{
	const R128 two(2);
	const R128 three(3);
	CHECK((two * three) == R128(6));
	CHECK((three - two) == R128(1));
	CHECK(two < three);
	CHECK(static_cast<double>(R128(1.5)) == Catch::Approx(1.5));
}
