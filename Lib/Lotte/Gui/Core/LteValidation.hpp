#ifndef LTEVALIDATION_HPP
#define LTEVALIDATION_HPP
/**
 * @file LteValidation.hpp
 * @brief Validation results, rules and the focus-leave policy a form applies to its fields.
 *
 * A form has two separate questions to answer about an entry: *is this value acceptable* and
 * *when is that asked*. This header owns both halves as plain values and function objects, so the
 * policy can live in `FormValidator` (`Gui/Controls`) and the rules can be tested without a widget:
 *
 * - **the answer** is a @ref Lotte::Gui::ValidationResult - a flag and a message, never an
 *   exception and never a log line;
 * - **the rule** is a @ref Lotte::Gui::ValidationRule, a function from the field's text to that
 *   answer. A single-rule check, a range or a composed chain is one callable, so a caller can
 *   supply a domain rule without a new rule type per domain;
 * - **the policy** is a @ref Lotte::Gui::ValidationMode - whether focus may leave a field that fails
 *   validation, whether it simply reports, or whether nothing is checked automatically.
 *
 * @section lte_validation_mode The focus policy
 *
 * The mode vocabulary is the four-state policy a form inherits down its containers:
 * `PreventFocusChange` refuses the move (the keyboard stays on the field, which is what makes a
 * required field feel required), `AllowFocusChange` records the error and lets the user move on -
 * the usual choice for a multi-page wizard whose last page reports everything at once -
 * `Disabled` does nothing on focus change, and `Inherit` resolves from the enclosing validator.
 * At the root there is nothing to inherit from, so `Inherit` resolves to `AllowFocusChange`, the
 * non-trapping default.
 *
 * @section lte_validation_units Lengths are UTF-8 bytes
 *
 * `lengthRangeRule()` counts bytes, the unit the rest of the text pipeline uses (`TextInput`'s
 * buffer, caret and `maxLength` are byte counts). A caller that needs code-point lengths applies
 * its own rule; the shortcut here is deliberately the same number the field already enforces.
 */
#include <Lotte/LotteLib.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <optional>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The outcome of checking one field: valid, or invalid with a message to show. */
struct ValidationResult {
	/** @brief True when the value passed the rule. */
	bool valid = true;
	/** @brief Why the value was refused; ignored when @ref valid is true. */
	std::string message;

	/** @brief The passing answer. */
	static ValidationResult ok() { return ValidationResult {}; }
	/** @brief The refusing answer carrying @p message. */
	static ValidationResult failed(std::string message)
	{
		ValidationResult result;
		result.valid = false;
		result.message = std::move(message);
		return result;
	}
	/** @brief True when the value passed the rule. */
	explicit operator bool() const noexcept { return valid; }
};

/** @brief Whether and how focus leaving a field runs its validation rule. */
enum class ValidationMode : std::uint8_t {
	Disabled,           /**< Focus changes never validate. */
	PreventFocusChange, /**< Focus leaving a field validates it and is refused while it is invalid. */
	AllowFocusChange,   /**< Focus leaving a field validates it, and the focus still moves. */
	Inherit,            /**< Resolve from the enclosing validator; `AllowFocusChange` at the root. */
	Count               /**< Number of modes; not a valid mode. */
};

/// @brief Stable name of a mode (`"disabled"`, ...), or an empty string for an invalid value.
MH_LOTTE_API const char* validationModeName(ValidationMode mode) noexcept;
/// @brief Parses a mode name; false and @ref ValidationMode::Disabled when unknown.
MH_LOTTE_API bool parseValidationMode(std::string_view name, ValidationMode& mode) noexcept;
/**
 * @brief Resolves @p requested against the enclosing validator's @p parent mode.
 * @return @p requested when it is not @ref ValidationMode::Inherit; otherwise @p parent, except
 *         that an `Inherit` parent at the top of the chain resolves to
 *         @ref ValidationMode::AllowFocusChange.
 */
MH_LOTTE_API ValidationMode resolveValidationMode(ValidationMode requested,
	ValidationMode parent) noexcept;

/**
 * @brief A rule over one field's text.
 *
 * Returns a passing result when the value is acceptable; the message of the failing result is the
 * text a user sees (or an accessibility client reads). An empty rule accepts every value.
 */
using ValidationRule = std::function<ValidationResult(std::string_view)>;

/// @brief Refuses a blank value (empty or only ASCII whitespace).
MH_LOTTE_API ValidationRule requiredTextRule(std::string message = "a value is required");
/// @brief Refuses a byte length outside `[minimum, maximum]`.
MH_LOTTE_API ValidationRule lengthRangeRule(std::size_t minimum, std::size_t maximum,
	std::string message = "the text length is out of range");
/**
 * @brief Refuses text that is not a finite number, or is outside `[minimum, maximum]`.
 * @param minimum Inclusive lower bound.
 * @param maximum Inclusive upper bound.
 * @param message Failure text; empty picks "a number is required" or "the number is out of
 *        range" depending on which check failed.
 */
MH_LOTTE_API ValidationRule numericRangeRule(double minimum, double maximum,
	std::string message = {});
/**
 * @brief Runs @p rules in order and returns the first failure.
 * @param rules Rules to compose; an empty list accepts every value. Empty entries in the list
 *        are skipped.
 */
MH_LOTTE_API ValidationRule allOfRules(std::vector<ValidationRule> rules);

/** @brief Named callback rules a host script or plugin can register for @ref scriptRule. */
class MH_LOTTE_API ValidationRuleRegistry {
public:
	/// @brief Registers @p rule under @p id; false for an empty id, empty rule or duplicate id.
	bool registerRule(std::string id, ValidationRule rule);
	/// @brief Removes a rule; false when @p id is unknown.
	bool removeRule(std::string_view id);
	/// @brief Rule named @p id, or null.
	[[nodiscard]] const ValidationRule* find(std::string_view id) const noexcept;
	/// @brief Registered ids, sorted.
	[[nodiscard]] std::vector<std::string> ruleIds() const;
private:
	struct Entry { std::string id; ValidationRule rule; };
	std::vector<Entry> entries;
};

/**
 * @brief Builds a regular-expression rule (ECMAScript grammar).
 * @param pattern Pattern that must match the whole value.
 * @param message Failure text.
 * @param allowEmpty When true an empty value passes.
 * @param error Optional compile-error message when the pattern is invalid.
 * @return The rule, or null when @p pattern does not compile.
 */
[[nodiscard]] MH_LOTTE_API std::optional<ValidationRule> regexRule(std::string_view pattern,
		std::string message = "the value does not match the required pattern",
		bool allowEmpty = true, std::string* error = nullptr);
/// @brief Builds a rule that calls the registered rule @p id; unknown ids fail with @p message.
[[nodiscard]] MH_LOTTE_API ValidationRule scriptRule(std::string id,
		const ValidationRuleRegistry& registry, std::string message = "invalid value");

} // namespace Gui
} // namespace Lotte

#endif // LTEVALIDATION_HPP
