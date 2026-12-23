#ifndef LTEFORMVALIDATOR_HPP
#define LTEFORMVALIDATOR_HPP
/**
 * @file LteFormValidator.hpp
 * @brief The form policy: which fields have rules, when focus may leave them, and where the error goes.
 *
 * `LteValidation.hpp` owns the answer (a result and a rule); this class owns the *when* and the
 * *who*. A form registers each of its entry controls with a rule, keeps an optional
 * @ref Lotte::Gui::ErrorProvider where the messages should land, and optionally hands itself a
 * @ref Lotte::Gui::FocusRouter so the policy runs on focus changes:
 *
 * - `PreventFocusChange` validates the field being left and refuses the move while it is invalid,
 *   which is what holds the keyboard on a required field;
 * - `AllowFocusChange` validates it and lets the user move on - the wizard-page case where every
 *   problem is reported together later;
 * - `Disabled` never validates on focus change;
 * - `Inherit` asks the enclosing validator, and at the root resolves to `AllowFocusChange`.
 *
 * @section lte_form_validator_live Live clearing
 *
 * A field that currently holds an error re-validates when its value changes (a text field's
 * `textChanged`, a combo's `currentChanged`), so a user who fixes the value sees the error clear
 * immediately instead of having to leave the field first. Fields added through the generic
 * overload have no value signal to watch; the rule's owner calls `validateField()` itself.
 *
 * @section lte_form_validator_nested Nested forms
 *
 * A nested validator (a page inside a tab) links with `setParent()`; the root's guard consults
 * whichever validator owns the field being left, so each page can carry its own mode while only
 * the root installs the router guard. One validator drives a router's guard at a time, matching
 * the router's single-guard design.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteErrorProvider.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteValidation.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <functional>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief A rule over a whole widget.
 *
 * The generic form of `ValidationRule`: the callback reads whatever value the
 * widget holds (a check state, a date, a cross-field comparison) and answers with a result.
 */
using FieldRule = std::function<ValidationResult(const Widget&)>;

/**
 * @brief A form's validation policy: rules per field, focus-leave validation and error placement.
 */
class MH_LOTTE_API FormValidator {
public:
	/**
	 * @brief Creates a validator, installing the focus guard when a router is given.
	 * @param router Router whose focus guard this validator drives; null validates on request only.
	 */
	explicit FormValidator(FocusRouter* router = nullptr);
	~FormValidator();
	FormValidator(const FormValidator&) = delete;
	FormValidator& operator=(const FormValidator&) = delete;

	///@name Fields
	///@{
	/**
	 * @brief Registers a widget with a generic rule.
	 * @param field Widget to validate; borrowed, not owned.
	 * @param rule Rule answered for that widget; an empty rule accepts every value.
	 * @param name Optional diagnostic name (carried for a host that lists problems).
	 */
	void addField(Widget& field, FieldRule rule, std::string name = {});
	/** @brief Registers a text field with a rule over its @ref TextInput::text. */
	void addField(TextInput& field, ValidationRule rule, std::string name = {});
	/** @brief Registers a combo box with a rule over its @ref ComboBox::currentText. */
	void addField(ComboBox& field, ValidationRule rule, std::string name = {});
	/** @brief Removes a field registered on this validator; false when it was not registered. */
	bool removeField(const Widget& field);
	/** @brief Removes every field registered directly on this validator. */
	void clearFields();
	/** @brief True when @p field is registered here or in a nested validator. */
	bool hasField(const Widget& field) const noexcept;
	///@}

	///@name Policy
	///@{
	/** @brief Sets the focus-leave policy; see @ref ValidationMode. */
	void setMode(ValidationMode value) noexcept { mode_ = value; }
	/** @brief The requested policy, possibly @ref ValidationMode::Inherit. */
	ValidationMode mode() const noexcept { return mode_; }
	/** @brief Links this validator under @p parent for mode inheritance and aggregation. */
	void setParent(FormValidator* parent) noexcept;
	/** @brief The enclosing validator, or null at the root. */
	FormValidator* parent() const noexcept { return parentForm; }
	/**
	 * @brief The policy in force after resolving `Inherit`.
	 * @return The requested mode, or the parent's resolved mode; `AllowFocusChange` when an
	 *         `Inherit` chain reaches the root.
	 */
	ValidationMode effectiveMode() const noexcept;
	///@}

	///@name Validation
	///@{
	/**
	 * @brief Runs @p field's rule, applies the outcome and emits @ref fieldValidated.
	 * @return True when the field is valid.
	 *
	 * A field owned by a nested validator is delegated to that validator. A field this validator
	 * has never heard of counts as valid, so a caller can probe without crashing.
	 */
	bool validateField(Widget& field);
	/**
	 * @brief Validates every registered field (own fields in registration order, then nested
	 *        validators) and returns whether all of them passed.
	 */
	bool validateAll();
	/** @brief True when no registered field currently holds an error. */
	bool isValid() const noexcept;
	/** @brief The first registered field that holds an error, in @ref validateAll order, or null. */
	const Widget* firstInvalid() const noexcept;
	///@}

	///@name Errors
	///@{
	/**
	 * @brief Routes error messages through @p provider; null writes @ref Widget::setErrorText
	 *        directly.
	 *
	 * The provider must outlive this validator or be replaced before it dies.
	 */
	void setErrorProvider(ErrorProvider* provider) noexcept { errorProvider = provider; }
	/** @brief The provider in force, or null. */
	ErrorProvider* provider() const noexcept { return errorProvider; }
	///@}

	/** @brief Emitted after one field was validated: the field and whether it passed. */
	Elv::Util::Signal<Widget*, bool> fieldValidated;

private:
	/** @brief One registered field with its rule and the connections that re-validate it. */
	struct Field {
		Widget* widget = nullptr;
		FieldRule rule;
		std::string name;
		Elv::Util::ScopedConnection<TextInput*, const std::string&> textLink;
		Elv::Util::ScopedConnection<ComboBox*, int> comboLink;
	};

	/** @brief Inserts or replaces one field's registration. */
	void addFieldInternal(Field&& entry);
	/** @brief Writes @p message to @p field through the provider, or directly when none is set. */
	void applyError(Widget& field, const std::string& message);
	/** @brief Re-validates @p field only when it currently holds an error. */
	void revalidateIfError(Widget& field);
	/** @brief The validator that owns @p field, or null. */
	FormValidator* ownerOf(const Widget& field) noexcept;
	/** @brief The focus guard body: validates the leaving field and applies the owning mode. */
	bool allowFocusChange(Widget* leaving, Widget* entering);

	/** @brief Fields registered directly on this validator. */
	std::vector<Field> fields;
	/** @brief Nested validators linked through @ref setParent. */
	std::vector<FormValidator*> children;
	/** @brief The enclosing validator, or null. */
	FormValidator* parentForm = nullptr;
	/** @brief The router this validator installed its guard on, or null. */
	FocusRouter* focusRouter = nullptr;
	/** @brief Where error messages are written, or null for direct widget state. */
	ErrorProvider* errorProvider = nullptr;
	/** @brief Requested policy; `Inherit` resolves through @ref parentForm. */
	ValidationMode mode_ = ValidationMode::Inherit;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEFORMVALIDATOR_HPP
