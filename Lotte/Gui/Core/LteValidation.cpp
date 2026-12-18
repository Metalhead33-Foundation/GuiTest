#include <Lotte/Gui/Core/LteValidation.hpp>
#include <algorithm>
#include <regex>
#include <array>
#include <charconv>
#include <cmath>
#include <system_error>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Names in the same order as the @ref ValidationMode enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(ValidationMode::Count)> ModeNames = {
	"disabled", "prevent-focus-change", "allow-focus-change", "inherit"
};

/// @brief True for the ASCII whitespace a required check treats as blank.
bool isBlankCharacter(char character) noexcept
{
	return character == ' ' || character == '\t' || character == '\n' || character == '\r'
		|| character == '\f' || character == '\v';
}

/// @brief The bounds of @p text with leading and trailing ASCII whitespace removed.
std::string_view trimBlank(std::string_view text) noexcept
{
	std::size_t begin = 0;
	while (begin < text.size() && isBlankCharacter(text[begin])) {
		++begin;
	}
	std::size_t end = text.size();
	while (end > begin && isBlankCharacter(text[end - 1])) {
		--end;
	}
	return text.substr(begin, end - begin);
}

} // namespace

const char* validationModeName(ValidationMode mode) noexcept
{
	const auto index = static_cast<std::size_t>(mode);
	return index < ModeNames.size() ? ModeNames[index] : "";
}

bool parseValidationMode(std::string_view name, ValidationMode& mode) noexcept
{
	for (std::size_t index = 0; index < ModeNames.size(); ++index) {
		if (name == ModeNames[index]) {
			mode = static_cast<ValidationMode>(index);
			return true;
		}
	}
	mode = ValidationMode::Disabled;
	return false;
}

ValidationMode resolveValidationMode(ValidationMode requested, ValidationMode parent) noexcept
{
	if (requested != ValidationMode::Inherit) {
		if (requested == ValidationMode::Count) {
			return ValidationMode::Disabled;
		}
		return requested;
	}
	if (parent == ValidationMode::Inherit || parent == ValidationMode::Count) {
		return ValidationMode::AllowFocusChange;
	}
	return parent;
}

ValidationRule requiredTextRule(std::string message)
{
	return [message = std::move(message)](std::string_view text) {
		if (trimBlank(text).empty()) {
			return ValidationResult::failed(message);
		}
		return ValidationResult::ok();
	};
}

ValidationRule lengthRangeRule(std::size_t minimum, std::size_t maximum, std::string message)
{
	return [minimum, maximum, message = std::move(message)](std::string_view text) {
		if (text.size() < minimum || text.size() > maximum) {
			return ValidationResult::failed(message);
		}
		return ValidationResult::ok();
	};
}

ValidationRule numericRangeRule(double minimum, double maximum, std::string message)
{
	const std::string numberMessage = message.empty() ? "a number is required" : message;
	const std::string rangeMessage = message.empty() ? "the number is out of range" : message;
	return [minimum, maximum, numberMessage, rangeMessage](std::string_view text) {
		const std::string_view trimmed = trimBlank(text);
		double value = 0.0;
		const char* const begin = trimmed.data();
		const char* const end = trimmed.data() + trimmed.size();
		if (trimmed.empty()) {
			return ValidationResult::failed(numberMessage);
		}
		const std::from_chars_result parsed = std::from_chars(begin, end, value);
		if (parsed.ec != std::errc() || parsed.ptr != end || !std::isfinite(value)) {
			return ValidationResult::failed(numberMessage);
		}
		if (value < minimum || value > maximum) {
			return ValidationResult::failed(rangeMessage);
		}
		return ValidationResult::ok();
	};
}

ValidationRule allOfRules(std::vector<ValidationRule> rules)
{
	return [rules = std::move(rules)](std::string_view text) {
		for (const ValidationRule& rule : rules) {
			if (!rule) {
				continue;
			}
			ValidationResult result = rule(text);
			if (!result.valid) {
				return result;
			}
		}
		return ValidationResult::ok();
	};
}

bool ValidationRuleRegistry::registerRule(std::string id, ValidationRule rule)
{
	if (id.empty() || !rule || find(id) != nullptr)
		return false;
	entries.push_back(Entry { std::move(id), std::move(rule) });
	return true;
}

bool ValidationRuleRegistry::removeRule(std::string_view id)
{
	const auto found = std::find_if(entries.begin(), entries.end(),
		[id](const Entry& entry) { return entry.id == id; });
	if (found == entries.end())
		return false;
	entries.erase(found);
	return true;
}

const ValidationRule* ValidationRuleRegistry::find(std::string_view id) const noexcept
{
	for (const Entry& entry : entries)
		if (entry.id == id)
			return &entry.rule;
	return nullptr;
}

std::vector<std::string> ValidationRuleRegistry::ruleIds() const
{
	std::vector<std::string> ids;
	for (const Entry& entry : entries)
		ids.push_back(entry.id);
	std::sort(ids.begin(), ids.end());
	return ids;
}

std::optional<ValidationRule> regexRule(std::string_view pattern, std::string message,
		bool allowEmpty, std::string* error)
{
	try {
		const std::regex compiled(std::string(pattern), std::regex::ECMAScript);
		return ValidationRule([compiled, message = std::move(message), allowEmpty](
							std::string_view text) -> ValidationResult {
			if (allowEmpty && text.empty())
				return ValidationResult::ok();
			return std::regex_match(std::string(text), compiled) ? ValidationResult::ok()
				: ValidationResult::failed(message);
		});
	} catch (const std::regex_error& exception) {
		if (error != nullptr)
			*error = exception.what();
		return std::nullopt;
	}
}

ValidationRule scriptRule(std::string id, const ValidationRuleRegistry& registry, std::string message)
{
	return ValidationRule([id = std::move(id), &registry, message = std::move(message)](
							std::string_view text) -> ValidationResult {
		const ValidationRule* rule = registry.find(id);
		if (rule == nullptr)
			return ValidationResult::failed(message.empty() ? "unknown rule: " + id : message);
		ValidationResult result = (*rule)(text);
		if (!result.valid && result.message.empty())
			result.message = message;
		return result;
	});
}

} // namespace Gui
} // namespace Lotte
