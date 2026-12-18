/**
 * @file GuiAutoCompleteTests.cpp
 * @brief `AutoComplete`: candidate sources, the suggestion list, inline append and combo type-ahead.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteAutoComplete.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteFormValidator.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LtePopupHost.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <string_view>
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

/** @brief Builds a printable-character press (the code is unknown; the character carries it). */
KeyEvent typeChar(char32_t character)
{
	return key(KeyCode::Unknown, 0, character);
}

/** @brief A focused field, a popup host and a completion controller over it. */
struct CompletionFixture {
	std::shared_ptr<TextInput> field;
	std::shared_ptr<PopupHost> host;
	std::unique_ptr<AutoComplete> completion;

	CompletionFixture()
	{
		field = std::make_shared<TextInput>();
		field->setPosition(glm::fvec2(20.0f, 20.0f), glm::fvec2(220.0f, 48.0f));
		host = std::make_shared<PopupHost>();
		host->setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(800.0f, 600.0f));
		completion = std::make_unique<AutoComplete>(*field);
		completion->setPopupHost(host.get());
	}
};

} // namespace

TEST_CASE("Completion names parse and matching folds ASCII case", "[gui][autocomplete]")
{
	CHECK(std::string(autoCompleteModeName(AutoCompleteMode::SuggestAppend)) == "suggest-append");
	CHECK(std::string(autoCompleteModeName(AutoCompleteMode::Count)).empty());
	AutoCompleteMode mode = AutoCompleteMode::None;
	CHECK(parseAutoCompleteMode("append", mode));
	CHECK(mode == AutoCompleteMode::Append);
	CHECK_FALSE(parseAutoCompleteMode("sometimes", mode));
	CHECK(mode == AutoCompleteMode::None);

	CHECK(std::string(autoCompleteSourceName(AutoCompleteSource::CustomSource)) == "custom-source");
	CHECK(std::string(autoCompleteSourceName(AutoCompleteSource::ListItems)) == "list-items");
	AutoCompleteSource source = AutoCompleteSource::None;
	CHECK(parseAutoCompleteSource("list-items", source));
	CHECK(source == AutoCompleteSource::ListItems);
	CHECK_FALSE(parseAutoCompleteSource("network", source));
	CHECK(source == AutoCompleteSource::None);

	CHECK(completionHasPrefix("Alpha", "al", false));
	CHECK(completionHasPrefix("Alpha", "Al", false));
	CHECK_FALSE(completionHasPrefix("Alpha", "al", true));
	CHECK(completionHasPrefix("Alpha", "Al", true));
	CHECK_FALSE(completionHasPrefix("Al", "Alpha", false));

	TextInput field;
	AutoComplete completion(field);
	completion.setItems({ "Alpha", "Alps", "Beta", "Alpha" });
	// None mode offers nothing even with candidates installed.
	CHECK(completion.candidates("al").empty());
	completion.setMode(AutoCompleteMode::Suggest);
	CHECK(completion.candidates("").empty());
	CHECK(completion.candidates("al") == std::vector<std::string> { "Alpha", "Alps" });
	CHECK(completion.candidates("Al") == std::vector<std::string> { "Alpha", "Alps" });
	completion.setCaseSensitive(true);
	CHECK(completion.candidates("al").empty());
	CHECK(completion.candidates("Al") == std::vector<std::string> { "Alpha", "Alps" });
	completion.setCaseSensitive(false);
	completion.setSource(AutoCompleteSource::None);
	CHECK(completion.candidates("al").empty());
	completion.setSource(AutoCompleteSource::ListItems);
	CHECK(completion.candidates("al").empty());
	completion.setSource(AutoCompleteSource::CustomSource);
	CHECK(completion.candidates("zz").empty());
}

TEST_CASE("Suggest opens a popup, navigates and accepts a candidate", "[gui][autocomplete]")
{
	CompletionFixture f;
	f.completion->setMode(AutoCompleteMode::Suggest);
	f.completion->setItems({ "Alpha", "Alps", "Beta" });
	CHECK(f.completion->suggestionList() == nullptr);
	f.field->setFocus(true);

	f.field->insertText("Al");
	CHECK(f.field->text() == "Al");
	CHECK(f.completion->isPopupOpen());
	REQUIRE(f.completion->suggestionList() != nullptr);
	CHECK(f.host->content() == f.completion->suggestionList());
	CHECK(f.completion->suggestionList()->itemCount() == 2);
	CHECK(f.completion->suggestionList()->itemText(0) == "Alpha");
	CHECK(f.completion->suggestionList()->currentIndex() == 0);
	const Lotte::Gfx::PixelRect rect = f.completion->popupRect();
	CHECK(rect.x == 20.0f);
	CHECK(rect.y == 48.0f);
	CHECK(rect.width == 200.0f);
	CHECK(rect.height > 0.0f);

	// Down and Up move the list selection without touching the buffer.
	CHECK(f.field->keyPress(key(KeyCode::Down)));
	CHECK(f.completion->suggestionList()->currentIndex() == 1);
	CHECK(f.field->text() == "Al");
	CHECK(f.field->keyPress(key(KeyCode::Up)));
	CHECK(f.completion->suggestionList()->currentIndex() == 0);

	// Enter accepts the selected candidate and closes the list.
	CHECK(f.field->keyPress(key(KeyCode::Enter)));
	CHECK(f.field->text() == "Alpha");
	CHECK_FALSE(f.completion->isPopupOpen());
	CHECK(f.field->caret() == 5);

	// Escape closes the list without touching the buffer or the focus.
	f.field->setText("Al");
	CHECK(f.completion->isPopupOpen());
	CHECK(f.field->keyPress(key(KeyCode::Escape)));
	CHECK_FALSE(f.completion->isPopupOpen());
	CHECK(f.field->text() == "Al");
	CHECK(f.field->hasFocus());

	// The selection can also be accepted programmatically, as a row click would.
	f.completion->refresh();
	CHECK(f.completion->isPopupOpen());
	f.completion->suggestionList()->setCurrentIndex(1);
	CHECK(f.completion->accept());
	CHECK(f.field->text() == "Alps");
	CHECK_FALSE(f.completion->isPopupOpen());

	// Without a popup host the candidates still compute; the list just never shows.
	TextInput bare;
	AutoComplete noHost(bare);
	noHost.setMode(AutoCompleteMode::Suggest);
	noHost.setItems({ "Alpha", "Alps" });
	bare.insertText("Al");
	CHECK_FALSE(noHost.isPopupOpen());
	CHECK(noHost.suggestionList() == nullptr);
	CHECK(noHost.candidates("al").size() == 2);
}

TEST_CASE("Append completes the buffer in place, accepts and cancels", "[gui][autocomplete]")
{
	CompletionFixture f;
	f.completion->setMode(AutoCompleteMode::Append);
	f.completion->setItems({ "Alpha", "Alps", "Beta" });
	f.field->setFocus(true);

	f.field->insertText("Al");
	CHECK(f.field->text() == "Alpha");
	CHECK(f.field->hasSelection());
	CHECK(f.field->selectionStart() == 2);
	CHECK(f.field->selectionLength() == 3);
	CHECK(f.completion->hasAppendedSuffix());
	CHECK(f.completion->appendedSuffixLength() == 3);
	CHECK(f.completion->prefix() == "Al");
	// Append mode never opens the suggestion list.
	CHECK_FALSE(f.completion->isPopupOpen());

	// Typing replaces the selected suffix and completes again from the new prefix.
	f.field->insertText("p");
	CHECK(f.field->text() == "Alpha");
	CHECK(f.field->selectionStart() == 3);
	CHECK(f.field->selectionLength() == 2);
	CHECK(f.completion->prefix() == "Alp");

	// Right keeps the completion and collapses the selection at its end, the caret stays in place.
	CHECK(f.field->keyPress(key(KeyCode::Right)));
	CHECK_FALSE(f.completion->hasAppendedSuffix());
	CHECK(f.field->text() == "Alpha");
	CHECK_FALSE(f.field->hasSelection());
	CHECK(f.field->caret() == 5);

	// Escape removes the appended suffix and leaves the typed prefix.
	f.field->setText("Al");
	CHECK(f.field->text() == "Alpha");
	CHECK(f.field->keyPress(key(KeyCode::Escape)));
	CHECK(f.field->text() == "Al");
	CHECK(f.field->caret() == 2);
	CHECK_FALSE(f.completion->hasAppendedSuffix());
	CHECK_FALSE(f.field->hasSelection());

	// Backspace consumes the suffix without the completion putting it straight back.
	f.field->insertText("p");
	CHECK(f.field->text() == "Alpha");
	CHECK(f.completion->appendedSuffixLength() == 2);
	CHECK(f.field->keyPress(key(KeyCode::Backspace)));
	CHECK(f.field->text() == "Alp");
	CHECK_FALSE(f.completion->hasAppendedSuffix());
	// The next edit completes again from the new prefix.
	f.field->insertText("h");
	CHECK(f.field->text() == "Alpha");
	CHECK(f.completion->appendedSuffixLength() == 1);

	// Undo takes the appended suffix back as its own step and does not re-append it.
	CHECK(f.field->keyPress(key(KeyCode::Unknown, static_cast<KeyModifiers>(KeyModifier::Control), U'z')));
	CHECK(f.field->text() == "Alph");
	CHECK_FALSE(f.completion->hasAppendedSuffix());
}

TEST_CASE("SuggestAppend combines the list and the suffix", "[gui][autocomplete]")
{
	CompletionFixture f;
	f.completion->setMode(AutoCompleteMode::SuggestAppend);
	f.completion->setItems({ "Alpha", "Alps", "Beta" });
	f.field->setFocus(true);

	int acceptedCount = 0;
	std::string acceptedText;
	f.completion->accepted.connect([&acceptedCount, &acceptedText](AutoComplete*, const std::string& text) {
		++acceptedCount;
		acceptedText = text;
	});

	f.field->insertText("Al");
	// The suffix is selected in place while the list shows every candidate.
	CHECK(f.field->text() == "Alpha");
	CHECK(f.completion->hasAppendedSuffix());
	CHECK(f.completion->isPopupOpen());
	REQUIRE(f.completion->suggestionList() != nullptr);
	CHECK(f.completion->suggestionList()->itemCount() == 2);

	// Moving the list selection does not rewrite the buffer until it is accepted.
	CHECK(f.field->keyPress(key(KeyCode::Down)));
	CHECK(f.completion->suggestionList()->currentIndex() == 1);
	CHECK(f.field->text() == "Alpha");
	CHECK(f.field->keyPress(key(KeyCode::Enter)));
	CHECK(f.field->text() == "Alps");
	CHECK_FALSE(f.completion->isPopupOpen());
	CHECK_FALSE(f.completion->hasAppendedSuffix());
	CHECK(acceptedCount == 1);
	CHECK(acceptedText == "Alps");

	// Tab accepts the candidate and still falls through so the router can move the focus.
	f.field->setText("Al");
	CHECK(f.completion->isPopupOpen());
	CHECK_FALSE(f.field->keyPress(key(KeyCode::Tab)));
	CHECK(f.field->text() == "Alpha");
	CHECK_FALSE(f.completion->isPopupOpen());
	CHECK(acceptedCount == 2);
	CHECK(acceptedText == "Alpha");
}

TEST_CASE("A model or a callback supplies the candidates", "[gui][autocomplete]")
{
	TextInput field;
	AutoComplete completion(field);
	completion.setMode(AutoCompleteMode::Suggest);
	auto model = std::make_shared<StringItemModel>(std::vector<std::string> { "Alpha", "Alps", "Beta" });
	completion.setModel(model, 0);
	CHECK(completion.model() == model);
	CHECK(completion.candidates("al") == std::vector<std::string> { "Alpha", "Alps" });
	CHECK(completion.candidates("be") == std::vector<std::string> { "Beta" });

	// The callback takes priority over the model and its duplicates are collapsed.
	completion.setProvider([](std::string_view prefix) {
		return std::vector<std::string> { std::string(prefix) + "bet", "Alps", "Alps" };
	});
	CHECK(completion.candidates("Al") == std::vector<std::string> { "Albet", "Alps" });
	completion.setProvider({});
	CHECK(completion.candidates("al") == std::vector<std::string> { "Alpha", "Alps" });
	completion.setModel(nullptr);
	completion.setItems({ "Alpha" });
	CHECK(completion.candidates("al") == std::vector<std::string> { "Alpha" });
}

TEST_CASE("A combo box selects by type-ahead over its items", "[gui][autocomplete]")
{
	ComboBox combo({ "Alpha", "Alps", "Beta", "Pine" }, 0);
	CHECK(combo.autoCompleteMode() == AutoCompleteMode::None);
	// With type-ahead off, a printable key is not consumed.
	CHECK_FALSE(combo.keyPress(typeChar(U'b')));
	CHECK(combo.currentIndex() == 0);

	combo.setAutoCompleteMode(AutoCompleteMode::Suggest);
	CHECK(combo.autoCompleteMode() == AutoCompleteMode::Suggest);
	CHECK(combo.keyPress(typeChar(U'b')));
	CHECK(combo.currentIndex() == 2);

	// Typing more characters narrows the search: "alp" still matches Alpha, "alps" is Alps.
	combo.clearTypeAhead();
	CHECK(combo.keyPress(typeChar(U'a')));
	CHECK(combo.currentIndex() == 0);
	CHECK(combo.keyPress(typeChar(U'l')));
	CHECK(combo.currentIndex() == 0);
	CHECK(combo.keyPress(typeChar(U'p')));
	CHECK(combo.currentIndex() == 0);
	CHECK(combo.keyPress(typeChar(U's')));
	CHECK(combo.currentIndex() == 1);

	// An unmatched second character restarts from the single typed character.
	combo.setCurrentIndex(0);
	combo.clearTypeAhead();
	CHECK(combo.keyPress(typeChar(U'b')));
	CHECK(combo.currentIndex() == 2);
	CHECK(combo.keyPress(typeChar(U'a')));
	CHECK(combo.currentIndex() == 0);

	// Repeating one character cycles through the matching items.
	combo.setCurrentIndex(0);
	combo.clearTypeAhead();
	CHECK(combo.keyPress(typeChar(U'a')));
	CHECK(combo.currentIndex() == 0);
	CHECK(combo.keyPress(typeChar(U'a')));
	CHECK(combo.currentIndex() == 1);

	// A Control chord belongs to the application, not to the type-ahead buffer.
	KeyEvent chord = typeChar(U'b');
	chord.modifiers = static_cast<KeyModifiers>(KeyModifier::Control);
	CHECK_FALSE(combo.keyPress(chord));
	CHECK(combo.currentIndex() == 1);

	// Losing focus drops the accumulated prefix: after "al", a lone "p" selects Pine, while the
	// stale "alp" prefix would have stayed on Alpha.
	combo.setCurrentIndex(0);
	combo.clearTypeAhead();
	CHECK(combo.keyPress(typeChar(U'a')));
	CHECK(combo.keyPress(typeChar(U'l')));
	CHECK(combo.currentIndex() == 0);
	combo.setFocused(true);
	combo.setFocused(false);
	CHECK(combo.keyPress(typeChar(U'p')));
	CHECK(combo.currentIndex() == 3);

	// Clearing the prefix explicitly behaves the same way.
	combo.setCurrentIndex(0);
	combo.clearTypeAhead();
	CHECK(combo.keyPress(typeChar(U'a')));
	CHECK(combo.keyPress(typeChar(U'l')));
	combo.clearTypeAhead();
	CHECK(combo.keyPress(typeChar(U'p')));
	CHECK(combo.currentIndex() == 3);
}

TEST_CASE("Completion composes with a form validator", "[gui][autocomplete]")
{
	CompletionFixture f;
	f.completion->setMode(AutoCompleteMode::Append);
	f.completion->setItems({ "Alpha", "Alps" });
	FormValidator validator;
	validator.setMode(ValidationMode::AllowFocusChange);
	validator.addField(*f.field, requiredTextRule("required"));
	f.field->setFocus(true);

	f.field->insertText("Al");
	CHECK(f.field->text() == "Alpha");
	CHECK(validator.validateField(*f.field));
	CHECK_FALSE(f.field->hasError());

	// An empty buffer shows the error; the next keystroke completes and clears it through the live
	// re-validation on textChanged.
	f.field->setText("");
	CHECK_FALSE(validator.validateField(*f.field));
	CHECK(f.field->hasError());
	f.field->insertText("A");
	CHECK(f.field->text() == "Alpha");
	CHECK_FALSE(f.field->hasError());
}
