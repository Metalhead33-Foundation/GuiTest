#ifndef ELVFIXEDPOINTSTR_HPP
#define ELVFIXEDPOINTSTR_HPP
/**
 * @file ElvFixedPointStr.hpp
 * @brief Free-function spellings of the exact decimal conversion for fixed-point values.
 *
 * This is the port of the old editor's `FixedPointStr.hpp`: that header wrapped a `QString`
 * member pair in `to_exact_string`/`from_exact_string` free functions and added stream
 * operators for `QTextStream`. There is no Qt here, so:
 *
 * - the conversion itself lives in @ref Elv::Util::fixed_point (`to_exact_string`,
 *   `from_exact_string`), which is where the bits are and therefore where the algorithm
 *   belongs;
 * - the stream operators for `std::basic_ostream`/`std::basic_istream` live in
 *   `ElvFixedPoint.hpp` next to those members, so a value that is printed and read back
 *   round-trips through its *exact* expansion rather than through a `double`;
 * - this header keeps the *spellings* the old code used, so a caller that wrote
 *   `to_exact_string(value)` does not have to learn a new name.
 *
 * @section elv_fixed_point_str_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the exact conversion | `Elv::Util::fixed_point::to_exact_string` / `from_exact_string` | a second decimal algorithm |
 * | the text type | `std::basic_string<CharT>` / `std::basic_string_view<CharT>` | a string class of its own |
 * | the stream round trip | the operators in `ElvFixedPoint.hpp` | `operator<<` over `QTextStream` |
 *
 * Extend `ElvFixedPoint.hpp` when the conversion changes; this header is a spelling, not an
 * encoder - the same rule `ElvMathUtil.hpp`'s `toUnorm8` follows for `ElvNormDenorm.hpp`
 * (`docs/REUSE.md` §5.3).
 */
#include <Elvavena/Util/Math/ElvFixedPoint.hpp>
#include <string>
#include <string_view>

namespace Elv {
namespace Util {

/**
 * @brief Converts a fixed-point value to its exact base-10 expansion.
 * @tparam CharT Character type of the result.
 * @param value Value to convert.
 * @return The exact decimal string; see @ref fixed_point::to_exact_string.
 */
template <typename container_t, container_t fraction_bits, class CharT = char>
[[nodiscard]] std::basic_string<CharT> to_exact_string(
		const fixed_point<container_t, fraction_bits>& value) {
	return value.template to_exact_string<CharT>();
}

/**
 * @brief Parses an exact base-10 decimal string into the nearest representable value.
 * @tparam container_t Storage type of the target.
 * @tparam fraction_bits Fraction width of the target.
 * @tparam CharT,Traits Character type and traits of @p text.
 * @param text String to parse.
 * @return The parsed value; see @ref fixed_point::from_exact_string.
 */
template <typename container_t, container_t fraction_bits, class CharT, class Traits>
[[nodiscard]] fixed_point<container_t, fraction_bits> from_exact_string(
		std::basic_string_view<CharT, Traits> text) {
	return fixed_point<container_t, fraction_bits>::template from_exact_string<CharT, Traits>(text);
}

/**
 * @brief Parses an exact base-10 decimal string held in a `std::basic_string`.
 * @param text String to parse.
 */
template <typename container_t, container_t fraction_bits, class CharT, class Traits, class Allocator>
[[nodiscard]] fixed_point<container_t, fraction_bits> from_exact_string(
		const std::basic_string<CharT, Traits, Allocator>& text) {
	return fixed_point<container_t, fraction_bits>::template from_exact_string<CharT, Traits>(
			std::basic_string_view<CharT, Traits>(text));
}

} // namespace Util
} // namespace Elv

#endif // ELVFIXEDPOINTSTR_HPP
