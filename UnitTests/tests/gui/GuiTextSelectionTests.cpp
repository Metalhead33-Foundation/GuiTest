/**
 * @file GuiTextSelectionTests.cpp
 * @brief Text selection: an anchor and a caret, the gestures that move them, and the report a painter gets.
 *
 * The field reports a selection as a byte range in the block it hands its painter, so the tests
 * check two halves separately: the model (`selectionStart`/`selectionLength`, the edits that
 * replace a range) and the seam (`TextBlock::selection` and its plate colour). The pointer half
 * uses a 10-pixel-per-character measurer, which makes every expected caret offset arithmetic a
 * reader can verify - and is the same seam a real host installs.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that accepts every primitive and records none. */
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

/** @brief Paints text by remembering the block. */
struct RecordingPainter {
	std::vector<TextBlock> blocks;
	TextPainter painter()
	{
		return [this](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); };
	}
};

/** @brief Builds a key press. */
KeyEvent key(KeyCode code, KeyModifiers modifiers = 0, char32_t character = 0)
{
	KeyEvent event;
	event.code = code;
	event.modifiers = modifiers;
	event.character = character;
	return event;
}

/** @brief A Shift+arrow, the gesture that extends a selection. */
KeyEvent shiftKey(KeyCode code)
{
	return key(code, static_cast<KeyModifiers>(KeyModifier::Shift));
}

/** @brief The chord a backend reports for Control+<letter>. */
KeyEvent controlKey(char letter)
{
	return key(KeyCode::Unknown,
			   static_cast<KeyModifiers>(KeyModifier::Control), char32_t(letter));
}

/** @brief Every code point is 10 pixels wide and one line is 20 tall. */
glm::fvec2 tenByTwenty(const std::string& text, const Lotte::Text::TextAttributes&)
{
	const std::size_t codePoints = Lotte::Text::decodeUtf8(text).size();
	return glm::fvec2(float(codePoints) * 10.0f, 20.0f);
}

/** @brief Places a field on a fixed rectangle, the way a scene would. */
void place(TextInput& field, float left, float top, float right, float bottom)
{
	field.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

} // namespace

TEST_CASE("A selection is an anchor and a caret", "[gui][textinput][selection]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("abcdef");
	REQUIRE_FALSE(field.hasSelection());
	REQUIRE(field.selection().empty());

	field.setSelection(1, 3);
	CHECK(field.selectionStart() == 1);
	CHECK(field.selectionLength() == 3);
	CHECK(field.selectedText() == "bcd");
	CHECK(field.caret() == 4);
	CHECK(field.hasSelection());

	// A plain caret move drops the range; the caret is the moving end.
	field.setCaret(2);
	CHECK(field.selectionStart() == 2);
	CHECK(field.selectionLength() == 0);
	CHECK(field.caret() == 2);

	// Shift+Left selects backwards from the caret, and Shift+Right shrinks the same range back to
	// nothing because the anchor stayed where the first Shift+Left left it.
	field.setCaret(4);
	field.keyPress(shiftKey(KeyCode::Left));
	CHECK(field.selection() == TextRange { 3, 4 });
	CHECK(field.caret() == 3);
	field.keyPress(shiftKey(KeyCode::Left));
	CHECK(field.selection() == TextRange { 2, 4 });
	field.keyPress(shiftKey(KeyCode::Right));
	CHECK(field.selection() == TextRange { 3, 4 });
	field.keyPress(shiftKey(KeyCode::Right));
	CHECK_FALSE(field.hasSelection());
	CHECK(field.caret() == 4);

	// A plain arrow collapses before it moves: Left to the start, Right to the end.
	field.setSelection(1, 4);
	field.keyPress(key(KeyCode::Left));
	CHECK(field.caret() == 1);
	CHECK_FALSE(field.hasSelection());
	field.setSelection(1, 4);
	field.keyPress(key(KeyCode::Right));
	CHECK(field.caret() == 5);
	CHECK_FALSE(field.hasSelection());

	// Clearing keeps the start as the caret, and selecting all puts it at the end.
	field.setSelection(1, 4);
	field.clearSelection();
	CHECK(field.caret() == 1);
	CHECK_FALSE(field.hasSelection());
	field.selectAll();
	CHECK(field.selection() == TextRange { 0, 6 });
	CHECK(field.caret() == 6);

	// Every end sits on a code-point boundary: selecting half of "é" selects the whole code point.
	field.setText("a\xC3\xA9z");
	field.setSelection(1, 1);
	CHECK(field.selectionStart() == 1);
	CHECK(field.selectionLength() == 2);
	CHECK(field.selectedText() == "\xC3\xA9");
	// An out-of-range request clamps instead of inventing a position.
	field.setSelection(99, 5);
	CHECK(field.selectionStart() == field.text().size());
	CHECK(field.selectionLength() == 0);

	// A wholesale text replacement cannot leave a range that refers to the old buffer.
	field.setText("abc");
	field.setSelection(0, 3);
	field.setText("x");
	CHECK(field.text() == "x");
	CHECK_FALSE(field.hasSelection());
}

TEST_CASE("Shift extends by line and Control+A selects the buffer", "[gui][textinput][selection]")
{
	TextInput field(true);
	field.setFocus(true);
	field.setText("one\ntwo");
	field.setCaret(6); // between 'w' and 'o' of the second line

	field.keyPress(shiftKey(KeyCode::Home));
	CHECK(field.selection() == TextRange { 4, 6 });
	CHECK(field.selectedText() == "tw");
	field.keyPress(shiftKey(KeyCode::End));
	CHECK(field.selection() == TextRange { 6, 7 });
	CHECK(field.selectedText() == "o");

	// Up/Down extend by a line as well; on the first line Up has nowhere to go and leaves the
	// range alone.
	field.setCaret(5);
	field.keyPress(shiftKey(KeyCode::Up));
	CHECK(field.selection() == TextRange { 1, 5 });
	// Down puts the caret back on the anchor, so the range shrinks to nothing - the same
	// reversibility the left/right pair has.
	field.keyPress(shiftKey(KeyCode::Down));
	CHECK_FALSE(field.hasSelection());
	CHECK(field.caret() == 5);

	// Control+A is a chord: the letter arrives in `character`, because no text event fires.
	CHECK(field.keyPress(controlKey('a')));
	CHECK(field.selection() == TextRange { 0, 7 });
	CHECK(field.selectedText() == "one\ntwo");

	// A release is not a gesture.
	KeyEvent release = shiftKey(KeyCode::Left);
	release.pressed = false;
	const TextRange before = field.selection();
	CHECK_FALSE(field.keyPress(release));
	CHECK(field.selection() == before);
}

TEST_CASE("An edit replaces the selection", "[gui][textinput][selection]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("hello world");

	field.setSelection(0, 5);
	field.insertText("bye");
	CHECK(field.text() == "bye world");
	CHECK(field.caret() == 3);
	CHECK_FALSE(field.hasSelection());

	// Backspace and Delete consume a range instead of one character beside it.
	field.setSelection(4, 1);
	field.keyPress(key(KeyCode::Backspace));
	CHECK(field.text() == "bye orld");
	CHECK(field.caret() == 4);
	field.setSelection(0, 4);
	field.keyPress(key(KeyCode::Delete));
	CHECK(field.text() == "orld");
	CHECK(field.caret() == 0);

	// The range is consumed even when the caret sits at the edge the key points away from:
	// Backspace with the caret at the end of a selection, Delete with it at the start.
	field.setText("abcdef");
	field.setCaret(0);
	field.keyPress(shiftKey(KeyCode::End));
	CHECK(field.selection() == TextRange { 0, 6 });
	field.keyPress(key(KeyCode::Backspace));
	CHECK(field.text().empty());
	field.setText("abcdef");
	field.setCaret(6);
	field.keyPress(shiftKey(KeyCode::Home));
	CHECK(field.selection() == TextRange { 0, 6 });
	field.keyPress(key(KeyCode::Delete));
	CHECK(field.text().empty());

	// Pasting over a range is the same edit as typing over it.
	field.setText("one two");
	field.setSelection(4, 3);
	field.insertText("three");
	CHECK(field.text() == "one three");
	CHECK(field.caret() == 9);

	// A multi-line field can replace a range that spans a newline.
	TextInput multi(true);
	multi.setFocus(true);
	multi.setText("a\nb");
	multi.setSelection(0, 3);
	multi.insertText("x");
	CHECK(multi.text() == "x");
	CHECK(multi.caret() == 1);

	// The length limit truncates a replacement and never leaves a selection pointing past the
	// buffer it was clamped to.
	TextInput limited;
	limited.setFocus(true);
	limited.setText("abcdef");
	limited.setSelection(4, 2);
	limited.setMaxLength(3);
	CHECK(limited.text() == "abc");
	CHECK_FALSE(limited.hasSelection());
}

TEST_CASE("Copy, cut and paste go through the host's clipboard", "[gui][textinput][selection]")
{
	std::string clipboard;
	TextInput field;
	field.setFocus(true);
	field.setClipboard([&clipboard]() { return clipboard; },
					   [&clipboard](std::string_view text) { clipboard = std::string(text); });
	field.setText("hello world");

	field.setSelection(0, 5);
	field.copySelection();
	CHECK(clipboard == "hello");
	CHECK(field.text() == "hello world");
	// Copied text stays selected, which is what makes a Copy followed by a Paste sensible.
	CHECK(field.selection() == TextRange { 0, 5 });

	field.cutSelection();
	CHECK(clipboard == "hello");
	CHECK(field.text() == " world");
	CHECK(field.caret() == 0);

	field.setCaret(field.text().size());
	field.pasteFromClipboard();
	CHECK(field.text() == " worldhello");

	// The chords are the keyboard's path to the same three operations.
	field.setSelection(0, 6);
	CHECK(field.keyPress(controlKey('c')));
	CHECK(clipboard == " world");
	CHECK(field.keyPress(controlKey('x')));
	CHECK(clipboard == " world");
	CHECK(field.text() == "hello");
	field.setCaret(0);
	CHECK(field.keyPress(controlKey('v')));
	CHECK(field.text() == " worldhello");

	// A read-only field still copies a selection; it only refuses to remove it (and cannot paste).
	std::string readOnlyClipboard;
	TextInput readOnly;
	readOnly.setFocus(true);
	readOnly.setReadOnly(true);
	readOnly.setText("abc");
	readOnly.setClipboard([&readOnlyClipboard]() { return readOnlyClipboard; },
						  [&readOnlyClipboard](std::string_view text) {
							  readOnlyClipboard = std::string(text);
						  });
	readOnly.setSelection(0, 2);
	readOnly.cutSelection();
	CHECK(readOnly.text() == "abc");
	CHECK(readOnlyClipboard == "ab");
	readOnly.pasteFromClipboard();
	CHECK(readOnly.text() == "abc");

	// A cut that cannot keep the bytes is refused: without a writer it would be a destructive
	// Delete wearing a Copy's name.
	TextInput noClipboard;
	noClipboard.setFocus(true);
	noClipboard.setText("abc");
	noClipboard.setSelection(0, 2);
	noClipboard.cutSelection();
	CHECK(noClipboard.text() == "abc");
}

TEST_CASE("The painter is told the selected bytes and the plate colour", "[gui][textinput][selection]")
{
	SilentRenderer renderer;
	RecordingPainter painter;
	TextInput field;
	place(field, 0.0f, 0.0f, 160.0f, 24.0f);
	field.setPainter(painter.painter());
	field.setText("hello");
	field.setFocus(true);

	field.setSelection(1, 3);
	painter.blocks.clear();
	field.render(renderer);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].selection == TextRange { 1, 4 });
	CHECK(painter.blocks[0].selectionColour == field.textInputStyle().selection);
	CHECK(painter.blocks[0].caret == 4);

	// Focus loss keeps the range but dims the plate, which is the difference between "what I
	// marked" and "what the keyboard is on".
	field.setFocus(false);
	painter.blocks.clear();
	field.render(renderer);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].selection == TextRange { 1, 4 });
	CHECK(painter.blocks[0].selectionColour == field.textInputStyle().selectionInactive);

	field.setSelection(2, 0);
	painter.blocks.clear();
	field.render(renderer);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].selection.empty());
}

TEST_CASE("A press maps to the nearest boundary and a drag scrubs the range",
		  "[gui][textinput][selection]")
{
	SilentRenderer renderer;
	RecordingPainter painter;
	TextInput field;
	place(field, 0.0f, 0.0f, 260.0f, 40.0f);
	field.setPainter(painter.painter());
	field.setTextMeasurer(tenByTwenty);
	field.setText("abcdef");
	field.setFocus(true);
	// The first paint establishes the content rectangle the press is measured against.
	field.render(renderer);

	// Without a measurer the field cannot map pixels, so the caret keeps the historical position.
	TextInput blind;
	blind.setFocus(true);
	blind.setText("abcdef");
	blind.onClick(glm::fvec2(2.0f, 2.0f), 0, 1, 1);
	CHECK(blind.caret() == blind.text().size());

	// Content starts at the style's 6-pixel padding; a click 24 pixels in is nearer the 2nd
	// boundary (20) than the 3rd (30).
	CHECK(field.onClick(glm::fvec2(6.0f + 24.0f, 10.0f), 0, 1, 1));
	CHECK(field.caret() == 2);
	CHECK_FALSE(field.hasSelection());
	CHECK(field.onClick(glm::fvec2(6.0f + 24.0f, 10.0f), 0, 0, 1));

	// Shift+press keeps the anchor, so the same click extends the selection.
	field.setPointerModifiers(static_cast<KeyModifiers>(KeyModifier::Shift));
	CHECK(field.onClick(glm::fvec2(6.0f + 55.0f, 10.0f), 0, 1, 1));
	CHECK(field.caret() == 5);
	CHECK(field.selection() == TextRange { 2, 5 });
	CHECK(field.onClick(glm::fvec2(6.0f + 55.0f, 10.0f), 0, 0, 1));
	field.setPointerModifiers(0);

	// A press followed by motion is one range: the anchor is the press, the caret follows the
	// pointer, and motion outside the rectangle still updates because the press bit is held.
	field.setCaret(0);
	CHECK(field.onClick(glm::fvec2(6.0f + 4.0f, 10.0f), 0, 1, 1));
	CHECK(field.caret() == 0);
	field.onPointerMove(glm::fvec2(6.0f + 34.0f, 10.0f));
	CHECK(field.selection() == TextRange { 0, 3 });
	CHECK(field.caret() == 3);
	field.onPointerMove(glm::fvec2(6.0f + 14.0f, 10.0f));
	CHECK(field.selection() == TextRange { 0, 1 });
	field.onPointerMove(glm::fvec2(-40.0f, 10.0f));
	CHECK(field.selection().empty());
	CHECK(field.caret() == 0);
	CHECK(field.onClick(glm::fvec2(-40.0f, 10.0f), 0, 0, 1));
	CHECK_FALSE(field.getFlag(WidgetStateFlag::Clicked));

	// A multi-byte code point is one caret step for the pointer too.
	field.setText("a\xC3\xA9z");
	field.render(renderer);
	field.onClick(glm::fvec2(6.0f + 25.0f, 10.0f), 0, 1, 1);
	CHECK(field.caret() == 3);
	field.onClick(glm::fvec2(6.0f + 25.0f, 10.0f), 0, 0, 1);
}

TEST_CASE("The selection signal reports a moved range once", "[gui][textinput][selection]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("abcdef");
	int changes = 0;
	field.selectionChanged.connect([&changes](TextInput*) { ++changes; });

	field.setSelection(1, 3);
	CHECK(changes == 1);
	// Setting the same range again is not a change.
	field.setSelection(1, 3);
	CHECK(changes == 1);
	field.setCaret(1);
	CHECK(changes == 2);
	field.keyPress(shiftKey(KeyCode::Right));
	CHECK(changes == 3);
	field.keyPress(shiftKey(KeyCode::Right));
	CHECK(changes == 4);
	field.keyPress(key(KeyCode::Left));
	CHECK(changes == 5);
	CHECK_FALSE(field.hasSelection());

	// A plain move with an empty range does not announce anything new.
	field.keyPress(key(KeyCode::Right));
	CHECK(changes == 5);
}

