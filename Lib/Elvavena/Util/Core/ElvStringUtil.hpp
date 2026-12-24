#ifndef ELVSTRINGUTIL_HPP
#define ELVSTRINGUTIL_HPP
/**
 * @file ElvStringUtil.hpp
 * @brief ASCII string trimming, case folding and case-insensitive comparison.
 *
 * The shared owner for the trim/lower/equals loops that used to live in `ElvHttp`,
 * `ElvSettings`, `ElvLaunchOptions`, `EuphConfiguration` and several renderer parsers.
 * The helpers operate on `std::string_view` and return views where no allocation is needed;
 * whitespace is the C-locale ASCII set and case folding is explicit ASCII arithmetic rather
 * than a locale-dependent `std::tolower` call.
 *
 * @section elv_string_util_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | a non-owning view over text | `std::string_view` | a custom string range |
 * | an owned trimmed copy | `std::string` | a second string container |
 * | ASCII case folding | explicit `A-Z`/`a-z` arithmetic | per-module `std::tolower` loops |
 */
#include <cstddef>
#include <string>
#include <string_view>

namespace Elv {
namespace Util {

/// @brief Whitespace set trimmed by default: space, tab, newline, carriage return, form feed, vertical tab.
inline constexpr std::string_view asciiWhitespace = " \t\n\r\f\v";

/// @brief Removes leading characters from @p characters; returns the remaining view.
/// @param text View to trim.
/// @param characters Characters to remove; defaults to @ref asciiWhitespace.
[[nodiscard]] inline std::string_view trimLeft(std::string_view text,
std::string_view characters = asciiWhitespace) noexcept
{
	while (!text.empty() && characters.find(text.front()) != std::string_view::npos)
		text.remove_prefix(1);
	return text;
}

/// @brief Removes trailing characters from @p characters; returns the remaining view.
/// @param text View to trim.
/// @param characters Characters to remove; defaults to @ref asciiWhitespace.
[[nodiscard]] inline std::string_view trimRight(std::string_view text,
std::string_view characters = asciiWhitespace) noexcept
{
	while (!text.empty() && characters.find(text.back()) != std::string_view::npos)
		text.remove_suffix(1);
	return text;
}

/// @brief Removes leading and trailing characters; returns the remaining view.
/// @param text View to trim.
/// @param characters Characters to remove; defaults to @ref asciiWhitespace.
[[nodiscard]] inline std::string_view trim(std::string_view text,
std::string_view characters = asciiWhitespace) noexcept
{
	return trimRight(trimLeft(text, characters), characters);
}

/// @brief Owned copy of @ref trim.
/// @param text View to trim.
/// @param characters Characters to remove; defaults to @ref asciiWhitespace.
[[nodiscard]] inline std::string trimCopy(std::string_view text,
std::string_view characters = asciiWhitespace)
{
	return std::string(trim(text, characters));
}

/// @brief Lower-cases one ASCII letter; other bytes are unchanged.
[[nodiscard]] constexpr char asciiLowerChar(char value) noexcept
{
	return value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a') : value;
}

/// @brief Upper-cases one ASCII letter; other bytes are unchanged.
[[nodiscard]] constexpr char asciiUpperChar(char value) noexcept
{
	return value >= 'a' && value <= 'z' ? static_cast<char>(value - 'a' + 'A') : value;
}

/// @brief Returns an ASCII-lowercased copy of @p text.
[[nodiscard]] inline std::string asciiLower(std::string_view text)
{
	std::string result(text);
	for (char& character : result)
		character = asciiLowerChar(character);
	return result;
}

/// @brief Returns an ASCII-uppercased copy of @p text.
[[nodiscard]] inline std::string asciiUpper(std::string_view text)
{
	std::string result(text);
	for (char& character : result)
		character = asciiUpperChar(character);
	return result;
}

/// @brief Compares two views ASCII-case-insensitively; byte lengths must match.
[[nodiscard]] inline bool equalsIgnoreCaseAscii(std::string_view left,
std::string_view right) noexcept
{
	if (left.size() != right.size())
		return false;
	for (std::size_t index = 0; index < left.size(); ++index) {
		if (asciiLowerChar(left[index]) != asciiLowerChar(right[index]))
			return false;
	}
	return true;
}

} // namespace Util
} // namespace Elv
#endif // ELVSTRINGUTIL_HPP
