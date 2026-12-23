#include <Lotte/Gui/Controls/LteFormValidator.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

FormValidator::FormValidator(FocusRouter* router)
	: focusRouter(router)
{
	if (focusRouter != nullptr) {
		focusRouter->setFocusGuard([this](Widget* leaving, Widget* entering) {
			return allowFocusChange(leaving, entering);
		});
	}
}

FormValidator::~FormValidator()
{
	if (focusRouter != nullptr) {
		focusRouter->setFocusGuard({});
	}
	if (parentForm != nullptr) {
		auto& siblings = parentForm->children;
		siblings.erase(std::remove(siblings.begin(), siblings.end(), this), siblings.end());
	}
	for (FormValidator* child : children) {
		if (child != nullptr && child->parentForm == this) {
			child->parentForm = nullptr;
		}
	}
}

void FormValidator::addField(Widget& field, FieldRule rule, std::string name)
{
	Field entry;
	entry.widget = &field;
	entry.rule = std::move(rule);
	entry.name = std::move(name);
	addFieldInternal(std::move(entry));
}

void FormValidator::addField(TextInput& field, ValidationRule rule, std::string name)
{
	Field entry;
	entry.widget = &field;
	entry.name = std::move(name);
	entry.rule = [rule = std::move(rule)](const Widget& widget) {
		if (!rule) {
			return ValidationResult::ok();
		}
		return rule(static_cast<const TextInput&>(widget).text());
	};
	TextInput* input = &field;
	entry.textLink = Elv::Util::ScopedConnection<TextInput*, const std::string&>(
		input->textChanged.connect([this, input](TextInput*, const std::string&) {
			revalidateIfError(*input);
		}));
	addFieldInternal(std::move(entry));
}

void FormValidator::addField(ComboBox& field, ValidationRule rule, std::string name)
{
	Field entry;
	entry.widget = &field;
	entry.name = std::move(name);
	entry.rule = [rule = std::move(rule)](const Widget& widget) {
		if (!rule) {
			return ValidationResult::ok();
		}
		return rule(static_cast<const ComboBox&>(widget).currentText());
	};
	ComboBox* combo = &field;
	entry.comboLink = Elv::Util::ScopedConnection<ComboBox*, int>(
		combo->currentChanged.connect([this, combo](ComboBox*, int) {
			revalidateIfError(*combo);
		}));
	addFieldInternal(std::move(entry));
}

void FormValidator::addFieldInternal(Field&& entry)
{
	for (Field& existing : fields) {
		if (existing.widget == entry.widget) {
			// Re-registering a field replaces its rule and drops the old signal links, so the
			// field is never validated twice.
			existing = std::move(entry);
			return;
		}
	}
	fields.push_back(std::move(entry));
}

bool FormValidator::removeField(const Widget& field)
{
	const auto found = std::find_if(fields.begin(), fields.end(),
		[&field](const Field& entry) { return entry.widget == &field; });
	if (found == fields.end()) {
		return false;
	}
	fields.erase(found);
	return true;
}

void FormValidator::clearFields()
{
	fields.clear();
}

bool FormValidator::hasField(const Widget& field) const noexcept
{
	for (const Field& entry : fields) {
		if (entry.widget == &field) {
			return true;
		}
	}
	for (const FormValidator* child : children) {
		if (child != nullptr && child->hasField(field)) {
			return true;
		}
	}
	return false;
}

void FormValidator::setParent(FormValidator* parent) noexcept
{
	if (parentForm == parent) {
		return;
	}
	if (parentForm != nullptr) {
		auto& siblings = parentForm->children;
		siblings.erase(std::remove(siblings.begin(), siblings.end(), this), siblings.end());
	}
	parentForm = parent;
	if (parentForm != nullptr) {
		parentForm->children.push_back(this);
	}
}

ValidationMode FormValidator::effectiveMode() const noexcept
{
	if (mode_ != ValidationMode::Inherit) {
		return mode_ == ValidationMode::Count ? ValidationMode::Disabled : mode_;
	}
	return parentForm != nullptr ? parentForm->effectiveMode() : ValidationMode::AllowFocusChange;
}

FormValidator* FormValidator::ownerOf(const Widget& field) noexcept
{
	for (Field& entry : fields) {
		if (entry.widget == &field) {
			return this;
		}
	}
	for (FormValidator* child : children) {
		if (child != nullptr) {
			if (FormValidator* found = child->ownerOf(field)) {
				return found;
			}
		}
	}
	return nullptr;
}

bool FormValidator::validateField(Widget& field)
{
	FormValidator* owner = ownerOf(field);
	if (owner == nullptr) {
		return true;
	}
	if (owner != this) {
		return owner->validateField(field);
	}
	Field* target = nullptr;
	for (Field& entry : fields) {
		if (entry.widget == &field) {
			target = &entry;
			break;
		}
	}
	if (target == nullptr) {
		return true;
	}
	ValidationResult result = target->rule ? target->rule(field) : ValidationResult::ok();
	if (!result.valid && result.message.empty()) {
		// A widget that carries an error message must have one; a rule that forgot the text still
		// has to block and show something rather than silently looking valid.
		result.message = "the value is invalid";
	}
	applyError(field, result.valid ? std::string() : result.message);
	fieldValidated(&field, result.valid);
	return result.valid;
}

bool FormValidator::validateAll()
{
	bool allValid = true;
	// The rules never register or unregister fields, so the registration vector stays valid while
	// the loop runs and the order is exactly what a caller listed.
	for (Field& entry : fields) {
		if (entry.widget != nullptr && !validateField(*entry.widget)) {
			allValid = false;
		}
	}
	for (FormValidator* child : children) {
		if (child != nullptr && !child->validateAll()) {
			allValid = false;
		}
	}
	return allValid;
}

bool FormValidator::isValid() const noexcept
{
	for (const Field& entry : fields) {
		if (entry.widget != nullptr && entry.widget->hasError()) {
			return false;
		}
	}
	for (const FormValidator* child : children) {
		if (child != nullptr && !child->isValid()) {
			return false;
		}
	}
	return true;
}

const Widget* FormValidator::firstInvalid() const noexcept
{
	for (const Field& entry : fields) {
		if (entry.widget != nullptr && entry.widget->hasError()) {
			return entry.widget;
		}
	}
	for (const FormValidator* child : children) {
		if (child != nullptr) {
			if (const Widget* found = child->firstInvalid()) {
				return found;
			}
		}
	}
	return nullptr;
}

void FormValidator::applyError(Widget& field, const std::string& message)
{
	if (errorProvider != nullptr) {
		if (message.empty()) {
			errorProvider->clearError(field);
		} else {
			errorProvider->setError(field, message);
		}
		return;
	}
	if (message.empty()) {
		field.clearErrorText();
	} else {
		field.setErrorText(message);
	}
}

void FormValidator::revalidateIfError(Widget& field)
{
	if (field.hasError()) {
		validateField(field);
	}
}

bool FormValidator::allowFocusChange(Widget* leaving, Widget* entering)
{
	(void)entering;
	if (leaving == nullptr) {
		return true;
	}
	FormValidator* owner = ownerOf(*leaving);
	if (owner == nullptr) {
		return true;
	}
	const ValidationMode policy = owner->effectiveMode();
	if (policy == ValidationMode::Disabled) {
		return true;
	}
	const bool valid = owner->validateField(*leaving);
	if (valid) {
		return true;
	}
	return policy != ValidationMode::PreventFocusChange;
}

} // namespace Gui
} // namespace Lotte
