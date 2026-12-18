/**
 * @file GuiValidationTests.cpp
 * @brief Validation rules, the focus-leave policy and live clearing through a `FormValidator`.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteFormValidator.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteLayoutPanel.hpp>
#include <Lotte/Gui/Core/LteValidation.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Builds a key press. */
KeyEvent key(KeyCode code, KeyModifiers modifiers = 0, char32_t character = 0)
{
	KeyEvent event;
	event.code = code;
	event.modifiers = modifiers;
	event.character = character;
	return event;
}

/** @brief A panel holding two fields and a combo, rooted for a focus router. */
struct FormFixture {
	std::shared_ptr<LayoutPanel> panel;
	std::shared_ptr<TextInput> first;
	std::shared_ptr<TextInput> second;
	std::shared_ptr<ComboBox> combo;
	FocusRouter router;

	FormFixture()
	{
		panel = std::make_shared<LayoutPanel>();
		panel->setFlag(true, WidgetStateFlag::Enabled);
		panel->setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
		first = std::make_shared<TextInput>();
		second = std::make_shared<TextInput>();
		combo = std::make_shared<ComboBox>(std::vector<std::string> { "  ", "Alpha" }, 0);
		panel->addChild(first);
		panel->addChild(second);
		panel->addChild(combo);
		router.setRoots({ panel.get() });
	}
};

} // namespace

TEST_CASE("Validation rules accept, refuse and compose", "[gui][validation]")
{
	CHECK(ValidationResult::ok().valid);
	CHECK(ValidationResult::failed("no").valid == false);
	CHECK(ValidationResult::failed("no").message == "no");
	CHECK(static_cast<bool>(ValidationResult::ok()));

	const ValidationRule required = requiredTextRule("name required");
	CHECK(required("").message == "name required");
	CHECK(required("   \t").message == "name required");
	CHECK(required("Ada").valid);

	const ValidationRule length = lengthRangeRule(2, 4, "2 to 4");
	CHECK_FALSE(length("a").valid);
	CHECK(length("ab").valid);
	CHECK(length("abcd").valid);
	CHECK_FALSE(length("abcde").valid);

	const ValidationRule range = numericRangeRule(-1.5, 2.0);
	CHECK(range("1.25").valid);
	CHECK(range(" -1.5 ").valid);
	CHECK(range("hello").message == "a number is required");
	CHECK(range("").message == "a number is required");
	CHECK(range("9").message == "the number is out of range");
	const ValidationRule customRange = numericRangeRule(0.0, 1.0, "between zero and one");
	CHECK(customRange("5").message == "between zero and one");
	CHECK(customRange("x").message == "between zero and one");

	const ValidationRule chain = allOfRules({ requiredTextRule("required"), lengthRangeRule(3, 5, "3 to 5") });
	CHECK(chain("").message == "required");
	CHECK(chain("ab").message == "3 to 5");
	CHECK(chain("abc").valid);
	CHECK(allOfRules({})("anything").valid);

	CHECK(std::string(validationModeName(ValidationMode::PreventFocusChange)) == "prevent-focus-change");
	CHECK(std::string(validationModeName(ValidationMode::Count)).empty());
	ValidationMode parsed = ValidationMode::Disabled;
	CHECK(parseValidationMode("allow-focus-change", parsed));
	CHECK(parsed == ValidationMode::AllowFocusChange);
	CHECK_FALSE(parseValidationMode("nonsense", parsed));
	CHECK(parsed == ValidationMode::Disabled);

	CHECK(resolveValidationMode(ValidationMode::Disabled, ValidationMode::PreventFocusChange)
		== ValidationMode::Disabled);
	CHECK(resolveValidationMode(ValidationMode::Inherit, ValidationMode::PreventFocusChange)
		== ValidationMode::PreventFocusChange);
	CHECK(resolveValidationMode(ValidationMode::Inherit, ValidationMode::Inherit)
		== ValidationMode::AllowFocusChange);
	CHECK(resolveValidationMode(ValidationMode::Inherit, ValidationMode::Count)
		== ValidationMode::AllowFocusChange);
	CHECK(resolveValidationMode(ValidationMode::Count, ValidationMode::Disabled)
		== ValidationMode::Disabled);
}

TEST_CASE("PreventFocusChange holds the keyboard on an invalid field", "[gui][validation]")
{
	FormFixture form;
	FormValidator validator(&form.router);
	validator.setMode(ValidationMode::PreventFocusChange);

	int validationEvents = 0;
	bool lastValid = false;
	validator.fieldValidated.connect([&validationEvents, &lastValid](Widget*, bool valid) {
		++validationEvents;
		lastValid = valid;
	});

	validator.addField(*form.first, requiredTextRule("name required"), "name");
	validator.addField(*form.second, requiredTextRule("second required"), "second");
	validator.addField(*form.combo, requiredTextRule("pick one"), "choice");
	CHECK(validator.hasField(*form.first));
	CHECK(validator.hasField(*form.combo));

	CHECK(form.router.setFocus(form.first.get()));
	CHECK(form.router.focused() == form.first.get());

	// Tab away from an empty required field is consumed and the focus stays put.
	CHECK(form.router.keyPress(key(KeyCode::Tab)));
	CHECK(form.router.focused() == form.first.get());
	CHECK(form.first->hasError());
	CHECK(form.first->errorText() == "name required");
	CHECK(validationEvents == 1);
	CHECK_FALSE(lastValid);
	CHECK_FALSE(validator.isValid());
	CHECK(validator.firstInvalid() == form.first.get());

	// Typing a value clears the error on the spot.
	form.first->insertText("Ada");
	CHECK_FALSE(form.first->hasError());
	CHECK(form.first->errorText().empty());
	CHECK(validationEvents == 2);
	CHECK(lastValid);

	// Give the second field its own valid value, then the Tab goes through to it.
	form.second->insertText("Grace");
	CHECK(form.router.keyPress(key(KeyCode::Tab)));
	CHECK(form.router.focused() == form.second.get());

	// Coming back is allowed because the first field is valid now.
	CHECK(form.router.keyPress(key(KeyCode::Tab, static_cast<KeyModifiers>(KeyModifier::Shift))));
	CHECK(form.router.focused() == form.first.get());
	CHECK_FALSE(form.first->hasError());

	// Removing the registration stops the policy from involving the field again.
	CHECK(validator.removeField(*form.first));
	CHECK_FALSE(validator.hasField(*form.first));
	CHECK_FALSE(validator.removeField(*form.first));
	form.first->setText("");
	CHECK(form.router.keyPress(key(KeyCode::Tab)));
	CHECK(form.router.focused() == form.second.get());
	CHECK_FALSE(form.first->hasError());
}

TEST_CASE("AllowFocusChange and Disabled leave the focus free", "[gui][validation]")
{
	FormFixture form;
	FormValidator validator(&form.router);
	validator.setMode(ValidationMode::AllowFocusChange);
	validator.addField(*form.first, requiredTextRule("name required"));
	validator.addField(*form.second, requiredTextRule("second required"));
	validator.addField(*form.combo, requiredTextRule("pick one"));

	CHECK(form.router.setFocus(form.first.get()));
	CHECK(form.router.keyPress(key(KeyCode::Tab)));
	// The focus moved even though the field is invalid - and the error was recorded.
	CHECK(form.router.focused() == form.second.get());
	CHECK(form.first->hasError());
	CHECK(form.first->errorText() == "name required");

	// Validate-all walks the registered fields in order and reports the first one that failed.
	CHECK_FALSE(validator.validateAll());
	CHECK(validator.firstInvalid() == form.first.get());
	form.first->setText("Ada");
	CHECK_FALSE(form.first->hasError());
	// The second field also came out of that pass invalid; fix it the same way.
	form.second->setText("Grace");
	CHECK_FALSE(form.second->hasError());

	// The combo validates its current text and re-validates live once it holds an error.
	CHECK_FALSE(validator.validateAll());
	CHECK(validator.firstInvalid() == form.combo.get());
	CHECK(form.combo->hasError());
	form.combo->setCurrentIndex(1);
	CHECK_FALSE(form.combo->hasError());
	CHECK(validator.validateAll());
	CHECK(validator.isValid());
	CHECK(validator.firstInvalid() == nullptr);

	// Disabled never validates on a focus change.
	form.first->setText("");
	validator.setMode(ValidationMode::Disabled);
	CHECK(form.router.setFocus(form.first.get()));
	CHECK(form.router.keyPress(key(KeyCode::Tab)));
	CHECK(form.router.focused() == form.second.get());
	CHECK_FALSE(form.first->hasError());
	// An explicit check still runs, because the mode only governs focus changes.
	CHECK_FALSE(validator.validateField(*form.first));
	CHECK(form.first->hasError());
}

TEST_CASE("Inherit resolves through a parent validator", "[gui][validation]")
{
	FormValidator root;
	FormValidator child;
	CHECK(root.mode() == ValidationMode::Inherit);
	CHECK(root.effectiveMode() == ValidationMode::AllowFocusChange);
	CHECK(child.effectiveMode() == ValidationMode::AllowFocusChange);

	child.setParent(&root);
	root.setMode(ValidationMode::PreventFocusChange);
	CHECK(child.mode() == ValidationMode::Inherit);
	CHECK(child.effectiveMode() == ValidationMode::PreventFocusChange);

	child.setMode(ValidationMode::Disabled);
	CHECK(child.effectiveMode() == ValidationMode::Disabled);
	child.setMode(ValidationMode::Inherit);
	CHECK(child.parent() == &root);

	// A nested validator's fields are aggregated and delegated.
	TextInput nestedField;
	child.addField(nestedField, requiredTextRule("nested required"));
	CHECK(root.hasField(nestedField));
	CHECK_FALSE(root.validateAll());
	CHECK(nestedField.hasError());
	CHECK(root.firstInvalid() == &nestedField);
	nestedField.setText("ok");
	CHECK(root.validateField(nestedField));
	CHECK_FALSE(nestedField.hasError());
	child.setParent(nullptr);
	CHECK(child.parent() == nullptr);
	CHECK_FALSE(root.hasField(nestedField));
}

TEST_CASE("Undo and redo re-validate a field that is showing an error", "[gui][validation]")
{
	FormFixture form;
	FormValidator validator(&form.router);
	validator.setMode(ValidationMode::AllowFocusChange);
	validator.addField(*form.first, requiredTextRule("required"));

	form.first->setFocus(true);
	form.first->insertText("a");
	CHECK(validator.validateField(*form.first));
	CHECK_FALSE(form.first->hasError());

	// Delete the text: the field becomes invalid.
	form.first->selectAll();
	form.first->keyPress(key(KeyCode::Backspace));
	CHECK(form.first->text().empty());
	CHECK_FALSE(validator.validateField(*form.first));
	CHECK(form.first->hasError());

	// Undo brings the text back, and because the field holds an error it re-validates at once.
	form.first->keyPress(key(KeyCode::Unknown, static_cast<KeyModifiers>(KeyModifier::Control), U'z'));
	CHECK(form.first->text() == "a");
	CHECK_FALSE(form.first->hasError());

	// Redo returns to the empty buffer; the field is valid at that instant (the undo cleared the
	// error), so the next explicit check is what catches the invalid value again.
	form.first->keyPress(key(KeyCode::Unknown, static_cast<KeyModifiers>(KeyModifier::Control), U'y'));
	CHECK(form.first->text().empty());
	CHECK_FALSE(form.first->hasError());
	CHECK_FALSE(validator.validateField(*form.first));
	CHECK(form.first->hasError());
	CHECK(form.first->errorText() == "required");
}
