#include <Elvavena/Util/Runtime/ElvLaunchOptions.hpp>
#include <algorithm>
#include <cctype>

namespace Elv {
namespace Util {

namespace {

std::string lowerKey(std::string_view key)
{
	std::string result;
	result.reserve(key.size());
	for (const char character : key) {
		if (character == ' ' || character == '\t' || character == '\r' || character == '\n')
			break;
		result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
	}
	return result;
}

std::string trimmed(std::string_view text)
{
	std::size_t begin = 0;
	std::size_t end = text.size();
	while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0)
		++begin;
	while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0)
		--end;
	return std::string(text.substr(begin, end - begin));
}

bool equalsIgnoreCase(std::string_view left, std::string_view right)
{
	return left.size() == right.size()
		&& std::equal(left.begin(), left.end(), right.begin(), [](char a, char b) {
			return std::tolower(static_cast<unsigned char>(a))
				== std::tolower(static_cast<unsigned char>(b));
		});
}

SettingValue parseOptionValue(std::string_view text)
{
	if (equalsIgnoreCase(text, "true") || equalsIgnoreCase(text, "yes") || text == "on")
		return SettingValue { true };
	if (equalsIgnoreCase(text, "false") || equalsIgnoreCase(text, "no") || text == "off")
		return SettingValue { false };
	if (const auto integer = parseSettingValue(SettingType::Int, text))
		return *integer;
	if (const auto floating = parseSettingValue(SettingType::Float, text))
		return *floating;
	return SettingValue { std::string(text) };
}

void addParsedPair(LaunchOptions& options, std::string_view token)
{
	const std::size_t equals = token.find('=');
	if (equals == std::string_view::npos) {
		const std::string key = lowerKey(token);
		if (!key.empty())
			options.entries.emplace_back(key, SettingValue { true });
		return;
	}
	const std::string key = lowerKey(token.substr(0, equals));
	if (key.empty())
		return;
	const std::string value = urlDecode(token.substr(equals + 1));
	options.entries.emplace_back(key, parseOptionValue(value));
}

int hexValue(char character) noexcept
{
	if (character >= '0' && character <= '9')
		return character - '0';
	if (character >= 'a' && character <= 'f')
		return character - 'a' + 10;
	if (character >= 'A' && character <= 'F')
		return character - 'A' + 10;
	return -1;
}

} // namespace

std::string urlDecode(std::string_view text)
{
	std::string result;
	result.reserve(text.size());
	for (std::size_t index = 0; index < text.size(); ++index) {
		const char character = text[index];
		if (character == '+') {
			result.push_back(' ');
			continue;
		}
		if (character == '%' && index + 2 < text.size()) {
			const int high = hexValue(text[index + 1]);
			const int low = hexValue(text[index + 2]);
			if (high >= 0 && low >= 0) {
				result.push_back(static_cast<char>((high << 4) | low));
				index += 2;
				continue;
			}
		}
		result.push_back(character);
	}
	return result;
}

std::string urlEncode(std::string_view text)
{
	static constexpr char kHex[] = "0123456789ABCDEF";
	std::string result;
	for (const char character : text) {
		const unsigned char value = static_cast<unsigned char>(character);
		const bool unreserved = std::isalnum(value) != 0 || character == '-' || character == '_'
			|| character == '.' || character == '~';
		if (unreserved) {
			result.push_back(character);
		} else {
			result.push_back('%');
			result.push_back(kHex[(value >> 4) & 0x0F]);
			result.push_back(kHex[value & 0x0F]);
		}
	}
	return result;
}

bool LaunchOptions::has(std::string_view key) const noexcept { return get(key).has_value(); }

std::optional<SettingValue> LaunchOptions::get(std::string_view key) const
{
	const std::string lowered = lowerKey(key);
	for (auto iterator = entries.rbegin(); iterator != entries.rend(); ++iterator)
		if (iterator->first == lowered)
			return iterator->second;
	return std::nullopt;
}

bool LaunchOptions::getBool(std::string_view key, bool fallback) const noexcept
{
	const auto value = get(key);
	const auto* typed = value ? std::get_if<bool>(&*value) : nullptr;
	return typed != nullptr ? *typed : fallback;
}

std::int64_t LaunchOptions::getInt(std::string_view key, std::int64_t fallback) const noexcept
{
	const auto value = get(key);
	const auto* typed = value ? std::get_if<std::int64_t>(&*value) : nullptr;
	return typed != nullptr ? *typed : fallback;
}

double LaunchOptions::getFloat(std::string_view key, double fallback) const noexcept
{
	const auto value = get(key);
	const auto* typed = value ? std::get_if<double>(&*value) : nullptr;
	return typed != nullptr ? *typed : fallback;
}

std::string LaunchOptions::getString(std::string_view key, std::string fallback) const
{
	const auto value = get(key);
	const auto* typed = value ? std::get_if<std::string>(&*value) : nullptr;
	return typed != nullptr ? *typed : fallback;
}

std::vector<std::string> LaunchOptions::keys() const
{
	std::vector<std::string> result;
	for (const auto& entry : entries)
		if (std::find(result.begin(), result.end(), entry.first) == result.end())
			result.push_back(entry.first);
	std::sort(result.begin(), result.end());
	return result;
}

void LaunchOptions::set(std::string key, SettingValue value)
{
	const std::string lowered = lowerKey(key);
entries.emplace_back(lowered, std::move(value));
}

LaunchOptions parseUrlOptions(std::string_view url)
{
	LaunchOptions options;
	const std::size_t question = url.find('?');
	options.path = trimmed(url.substr(0, question == std::string_view::npos ? url.size() : question));
	if (question == std::string_view::npos)
		return options;
	std::string_view query = url.substr(question + 1);
	while (!query.empty()) {
		const std::size_t separator = query.find('&');
		const std::string_view token = separator == std::string_view::npos
			? query : query.substr(0, separator);
		query = separator == std::string_view::npos ? std::string_view()
			: query.substr(separator + 1);
		if (!token.empty())
			addParsedPair(options, token);
	}
	return options;
}

LaunchOptions parseLaunchOptions(std::span<const std::string_view> arguments)
{
	LaunchOptions options;
	for (std::string_view argument : arguments) {
		if (argument.size() > 1 && (argument.front() == '-' || argument.front() == '+')) {
			argument.remove_prefix(1);
			if (!argument.empty() && argument.front() == '-')
				argument.remove_prefix(1);
			addParsedPair(options, argument);
		} else if (options.path.empty() && !argument.empty()) {
			options.path = trimmed(argument);
		}
	}
	return options;
}

std::string formatLaunchOptions(const LaunchOptions& options)
{
	std::string text = options.path;
	bool first = true;
	for (const std::string& key : options.keys()) {
		const std::optional<SettingValue> value = options.get(key);
		if (!value)
			continue;
		text.push_back(first ? '?' : '&');
		first = false;
		text += urlEncode(key);
		text.push_back('=');
		text += urlEncode(settingValueToString(*value));
	}
	return text;
}

std::size_t applyLaunchOptions(const LaunchOptions& options, RuntimeSettings& settings)
{
	std::size_t applied = 0;
	for (const auto& entry : options.entries) {
		if (!settings.has(entry.first))
			continue;
		const SetResult result = settings.setFromString(entry.first,
settingValueToString(entry.second));
		if (result == SetResult::Ok || result == SetResult::LatchedPending)
			++applied;
	}
	return applied;
}

} // namespace Util
} // namespace Elv
