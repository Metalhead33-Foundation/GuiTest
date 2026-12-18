/**
 * @file GuiTextCompositionTests.cpp
 * @brief `TextInput` composition: pre-edit display, commit, cancel and the painted block.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteFormValidator.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteValidation.hpp>
#include <glm/glm.hpp>
#include <string>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that draws nothing; render still builds the painted block. */
class SilentRenderer : public GuiRenderer {
public:
	void render(const ColouredQuad&) override {}
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad&) override {}
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

/** @brief Places @p field on a fixed rectangle and a measurer that does not matter here. */
void place(TextInput& field)
{
	field.setPosition(glm::fvec2(0.0f), glm::fvec2(240.0f, 30.0f));
}

} // namespace

TEST_CASE("A composition shows a pre-edit without touching the buffer or selection",
	"[gui][ime]")
{
	TextInput field;
	place(field);
	field.setText("hello");
	field.setSelection(1, 2);
	field.setFocus(true);

	int compositionEvents = 0;
	int textEvents = 0;
	field.compositionChanged.connect([&compositionEvents](TextInput*) { ++compositionEvents; });
	field.textChanged.connect([&textEvents](TextInput*, const std::string&) { ++textEvents; });

	field.setCompositionText("pre", 2);
	CHECK(field.isComposing());
	CHECK(field.compositionText() == "pre");
	CHECK(field.compositionCursor() == 2);
	CHECK(field.compositionOffset() == 1);
	// The buffer, selection and caret are what they were before the pre-edit.
	CHECK(field.text() == "hello");
	CHECK(field.selectionStart() == 1);
	CHECK(field.selectionLength() == 2);
	CHECK(field.caret() == 3);
	CHECK(textEvents == 0);
	CHECK(compositionEvents == 1);

	// An update replaces the pre-edit wholesale and keeps the anchor.
	field.setCompositionText("preedit", 4);
	CHECK(field.compositionText() == "preedit");
	CHECK(field.compositionCursor() == 4);
	CHECK(field.compositionOffset() == 1);
	CHECK(field.text() == "hello");
	CHECK(compositionEvents == 2);

	SilentRenderer renderer;
	field.render(renderer);
	const TextBlock& composingBlock = field.paintedBlock();
	CHECK(composingBlock.text == "hello");
	CHECK(composingBlock.composition == "preedit");
	CHECK(composingBlock.compositionOffset == 1);
	CHECK(composingBlock.compositionCursor == 4);
	// While composing the pre-edit replaces the selection plate and the block caret.
	CHECK(composingBlock.selection.empty());
	CHECK_FALSE(composingBlock.caretVisible);

	field.cancelComposition();
	CHECK_FALSE(field.isComposing());
	CHECK(field.compositionText().empty());
	CHECK(field.compositionCursor() == -1);
	CHECK(compositionEvents == 3);
	CHECK(textEvents == 0);
	// Cancel left the buffer, selection and caret untouched.
	CHECK(field.text() == "hello");
	CHECK(field.selectionStart() == 1);
	CHECK(field.selectionLength() == 2);
	CHECK(field.caret() == 3);

	field.render(renderer);
	const TextBlock& idleBlock = field.paintedBlock();
	CHECK(idleBlock.composition.empty());
	CHECK(idleBlock.compositionOffset == TextBlock::NoCaret);
	CHECK(idleBlock.compositionCursor == TextBlock::NoCaret);
	CHECK(idleBlock.selection.begin == 1);
	CHECK(idleBlock.selection.end == 3);
	CHECK(idleBlock.caretVisible);
}

TEST_CASE("A commit replaces the anchored selection as one undo step", "[gui][ime]")
{
	TextInput field;
	place(field);
	field.setText("hello world");
	field.setSelection(6, 5);

	int textEvents = 0;
	int selectionEvents = 0;
	field.textChanged.connect([&textEvents](TextInput*, const std::string&) { ++textEvents; });
	field.selectionChanged.connect([&selectionEvents](TextInput*) { ++selectionEvents; });

	field.setCompositionText("x", 1);
	CHECK(field.selectionStart() == 6);
	CHECK(field.selectionLength() == 5);
	field.commitComposition("世界");

	CHECK_FALSE(field.isComposing());
	CHECK(field.text() == "hello 世界");
	CHECK(field.caret() == field.text().size());
	CHECK_FALSE(field.hasSelection());
	CHECK(textEvents == 1);
	CHECK(selectionEvents == 1);

	// One undo puts the replaced selection back.
	CHECK(field.undo());
	CHECK(field.text() == "hello world");
	CHECK(field.selectionStart() == 6);
	CHECK(field.selectionLength() == 5);
	// Redo applies the commit again.
	CHECK(field.redo());
	CHECK(field.text() == "hello 世界");
	CHECK(field.caret() == field.text().size());
}

TEST_CASE("A commit inserts at the caret when nothing was selected", "[gui][ime]")
{
	TextInput field;
	place(field);
	field.setText("hello");
	field.setCaret(2);
	field.setCompositionText("にほん", 3);
	CHECK(field.compositionCursor() == 3);
	CHECK(field.compositionOffset() == 2);
	field.commitComposition("日本");
	CHECK(field.text() == "he日本llo");
	CHECK(field.caret() == 2 + 6);
	CHECK_FALSE(field.hasSelection());

	// An empty commit cancels: no buffer change, no insertion.
	field.setText("abc");
	field.setCompositionText("zz");
	int textEvents = 0;
	field.textChanged.connect([&textEvents](TextInput*, const std::string&) { ++textEvents; });
	field.commitComposition("");
	CHECK_FALSE(field.isComposing());
	CHECK(field.text() == "abc");
	CHECK(textEvents == 0);

	// An empty pre-edit is the cancellation signal for setCompositionText too.
	field.setCompositionText("q");
	CHECK(field.isComposing());
	field.setCompositionText("");
	CHECK_FALSE(field.isComposing());
	CHECK(field.text() == "abc");

	// With no active composition, commit behaves like insertText.
	field.setCaret(field.text().size());
	field.commitComposition("!");
	CHECK(field.text() == "abc!");
}

TEST_CASE("A rejected commit leaves the field unchanged and typing cancels a pre-edit",
	"[gui][ime]")
{
	// Read-only: the commit is refused and the composition ends cleanly.
	TextInput locked;
	locked.setText("keep");
	locked.setSelection(1, 2);
	locked.setReadOnly(true);
	int lockedEvents = 0;
	locked.textChanged.connect([&lockedEvents](TextInput*, const std::string&) { ++lockedEvents; });
	locked.setCompositionText("pre");
	locked.commitComposition("replacement");
	CHECK_FALSE(locked.isComposing());
	CHECK(locked.text() == "keep");
	CHECK(locked.selectionStart() == 1);
	CHECK(locked.selectionLength() == 2);
	CHECK(lockedEvents == 0);

	// The input filter refuses the resulting buffer: nothing changes.
	TextInput filtered;
	filtered.setInputFilter([](std::string_view) { return false; });
	filtered.setText("12");
	filtered.setCaret(2);
	int filteredEvents = 0;
	filtered.textChanged.connect([&filteredEvents](TextInput*, const std::string&) { ++filteredEvents; });
	filtered.setCompositionText("pre");
	filtered.commitComposition("abc");
	CHECK_FALSE(filtered.isComposing());
	CHECK(filtered.text() == "12");
	CHECK(filtered.caret() == 2);
	CHECK(filteredEvents == 0);

	// insertText while composing drops the pre-edit and inserts normally.
	TextInput typed;
	typed.setText("a");
	typed.setCompositionText("pre");
	CHECK(typed.isComposing());
	typed.insertText("b");
	CHECK_FALSE(typed.isComposing());
	CHECK(typed.compositionText().empty());
	CHECK(typed.text() == "ab");

	// A programmatic setText or clear cancels a pre-edit over the old buffer.
	TextInput replaced;
	replaced.setText("old");
	replaced.setCompositionText("pre");
	replaced.setText("new");
	CHECK_FALSE(replaced.isComposing());
	CHECK(replaced.text() == "new");
	replaced.setCompositionText("pre");
	replaced.clear();
	CHECK_FALSE(replaced.isComposing());
	CHECK(replaced.text().empty());
}

TEST_CASE("A form validator sees the committed composition text", "[gui][ime]")
{
	TextInput field;
	FormValidator validator;
	validator.setMode(ValidationMode::AllowFocusChange);
	validator.addField(field, requiredTextRule("required"));

	field.setText("");
	validator.validateField(field);
	CHECK(field.hasError());

	// Committing over an empty field clears the error through the live re-validation on
	// textChanged, exactly like typing would.
	field.setCompositionText("pre");
	CHECK(field.hasError());
	field.commitComposition("value");
	CHECK(field.text() == "value");
	CHECK_FALSE(field.hasError());
}
