/**
 * @file GuiTextEditorTests.cpp
 * @brief The editor half of `TextInput`: undo/redo, word-wise keys and double-click selection.
 *
 * The selection model is covered by `GuiTextSelectionTests`; these cases exercise the operations
 * that sit on top of it. The word rules are ASCII-word plus non-ASCII-letter, which is what the
 * field can decide without a Unicode break table - and every expectation below is a byte offset a
 * reader can count.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <Lotte/Text/LteWordBreak.hpp>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Every code point is 10 pixels wide and one line is 20 tall. */
glm::fvec2 tenByTwenty(const std::string& text, const Lotte::Text::TextAttributes&)
{
	const std::size_t codePoints = Lotte::Text::decodeUtf8(text).size();
	return glm::fvec2(float(codePoints) * 10.0f, 20.0f);
}

/** @brief Builds a key press. */
KeyEvent key(KeyCode code, KeyModifiers modifiers = 0, char32_t character = 0)
{
	KeyEvent event;
	event.code = code;
	event.modifiers = modifiers;
	event.character = character;
	return event;
}

/** @brief The chord a backend reports for Control+<letter>. */
KeyEvent controlKey(char32_t letter, bool shift = false)
{
	KeyModifiers modifiers = static_cast<KeyModifiers>(KeyModifier::Control);
	if (shift) {
		modifiers = static_cast<KeyModifiers>(modifiers
			| static_cast<KeyModifiers>(KeyModifier::Shift));
	}
	return key(KeyCode::Unknown, modifiers, letter);
}

/** @brief Places a field on a fixed rectangle. */
void place(TextInput& field, float left, float top, float right, float bottom)
{
	field.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

} // namespace

TEST_CASE("An edit can be undone and redone, and the selection comes back with it",
		  "[gui][textinput][editor]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("");
	CHECK_FALSE(field.canUndo());

	field.insertText("abc");
	REQUIRE(field.text() == "abc");
	CHECK(field.canUndo());
	CHECK(field.undoDepth() == 1);
	CHECK(field.undo());
	CHECK(field.text().empty());
	CHECK(field.caret() == 0);
	CHECK(field.canRedo());
	CHECK(field.redo());
	CHECK(field.text() == "abc");
	CHECK(field.caret() == 3);

	// A new edit after an undo drops the redo branch.
	CHECK(field.undo());
	field.insertText("d");
	CHECK(field.text() == "d");
	CHECK_FALSE(field.canRedo());

	// Replacing a selection restores the selection, not just the bytes: undo puts the range back
	// exactly where the user had it.
	field.setText("abcdef");
	field.setSelection(2, 3); // "cde"
	field.insertText("X");
	CHECK(field.text() == "abXf");
	CHECK(field.undo());
	CHECK(field.text() == "abcdef");
	CHECK(field.selectionStart() == 2);
	CHECK(field.selectionLength() == 3);
	CHECK(field.selectedText() == "cde");

	// setText is a new baseline, not an edit to undo through.
	field.setText("new");
	CHECK_FALSE(field.canUndo());
	CHECK(field.undo() == false);

	// A read-only field does not undo text either.
	field.insertText("!");
	CHECK(field.canUndo());
	field.setReadOnly(true);
	CHECK_FALSE(field.canUndo());
	CHECK_FALSE(field.undo());
}

TEST_CASE("Deletes and clipboard edits are undoable", "[gui][textinput][editor]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("abc");
	CHECK(field.keyPress(key(KeyCode::Backspace)));
	CHECK(field.text() == "ab");
	CHECK(field.undo());
	CHECK(field.text() == "abc");
	CHECK(field.redo());
	CHECK(field.text() == "ab");

	std::string clipboard;
	field.setClipboard([&clipboard] { return clipboard; },
		[&clipboard](std::string_view text) { clipboard = std::string(text); });
	field.setText("abcd");
	field.setSelection(1, 2); // "bc"
	field.cutSelection();
	CHECK(field.text() == "ad");
	CHECK(clipboard == "bc");
	CHECK(field.undo());
	CHECK(field.text() == "abcd");

	clipboard = "Z";
	field.setSelection(1, 2); // "bc"
	field.pasteFromClipboard();
	CHECK(field.text() == "aZd");
	CHECK(field.undo());
	CHECK(field.text() == "abcd");
}

TEST_CASE("Control+Z and Control+Y are the undo chords", "[gui][textinput][editor]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("");
	field.insertText("abc");
	CHECK(field.keyPress(controlKey(U'z')));
	CHECK(field.text().empty());
	CHECK(field.keyPress(controlKey(U'y')));
	CHECK(field.text() == "abc");
	// Control+Shift+Z is the second redo spelling; after an undo it restores the edit.
	CHECK(field.keyPress(controlKey(U'z')));
	CHECK(field.text().empty());
	CHECK(field.keyPress(controlKey(U'z', true)));
	CHECK(field.text() == "abc");
}

TEST_CASE("Control movement steps by words and Control+Shift extends", "[gui][textinput][editor]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("one two three");
	CHECK(field.caret() == 13);
	const KeyModifiers control = static_cast<KeyModifiers>(KeyModifier::Control);
	const KeyModifiers shift = static_cast<KeyModifiers>(KeyModifier::Shift);

	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 8);
	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 4);
	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 0);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 3);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 7);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 13);

	// Control+Shift grows from the anchor by whole words.
	field.setCaret(0);
	CHECK(field.keyPress(key(KeyCode::Right,
		static_cast<KeyModifiers>(control | shift))));
	CHECK(field.selectedText() == "one");
	CHECK(field.keyPress(key(KeyCode::Right,
		static_cast<KeyModifiers>(control | shift))));
	CHECK(field.selectedText() == "one two");
	CHECK(field.keyPress(key(KeyCode::Left,
		static_cast<KeyModifiers>(control | shift))));
	CHECK(field.selectedText() == "one ");

	// Control+Home/End are the buffer edges, not the line edges.
	field.setCaret(5);
	CHECK(field.keyPress(key(KeyCode::Home, control)));
	CHECK(field.caret() == 0);
	CHECK(field.keyPress(key(KeyCode::End, control)));
	CHECK(field.caret() == 13);
}

TEST_CASE("Control+Backspace and Control+Delete remove a word and undo restores it",
		  "[gui][textinput][editor]")
{
	TextInput field;
	field.setFocus(true);
	const KeyModifiers control = static_cast<KeyModifiers>(KeyModifier::Control);
	field.setText("one two three");
	CHECK(field.keyPress(key(KeyCode::Backspace, control)));
	CHECK(field.text() == "one two ");
	CHECK(field.undo());
	CHECK(field.text() == "one two three");

	field.setCaret(0);
	CHECK(field.keyPress(key(KeyCode::Delete, control)));
	CHECK(field.text() == " two three");
	CHECK(field.undo());
	CHECK(field.text() == "one two three");
}

TEST_CASE("A field away from the origin maps a click to the caret it is over",
		  "[gui][textinput][caret]")
{
	TextInput field;
	field.setText("abcd");
	field.setTextMeasurer(tenByTwenty);
	place(field, 60.0f, 80.0f, 260.0f, 110.0f);
	field.setFocus(true);

	// Local (45, 10) is screen (105, 90); with padding (6, 3) it is past the four 10 px glyphs,
	// so it has to mean "end", not "start". The old code compared the local x to the screen box
	// and put the caret at the beginning, which is why typing prepended.
	CHECK(field.onClick(glm::fvec2(45.0f, 10.0f), 0, 1, 1));
	CHECK(field.caret() == 4);
	CHECK(field.onClick(glm::fvec2(45.0f, 10.0f), 0, 0, 1));
	field.insertText("e");
	CHECK(field.text() == "abcde");

	// The middle of the field is between the second and third glyph; Backspace and Delete then
	// operate at that caret rather than at a caret stuck on the left edge.
	CHECK(field.onClick(glm::fvec2(31.0f, 10.0f), 0, 1, 1));
	CHECK(field.caret() == 2);
	CHECK(field.onClick(glm::fvec2(31.0f, 10.0f), 0, 0, 1));
	CHECK(field.keyPress(key(KeyCode::Backspace)));
	CHECK(field.text() == "acde");
	CHECK(field.keyPress(key(KeyCode::Delete)));
	CHECK(field.text() == "ade");
}

TEST_CASE("A double click selects the word under the pointer", "[gui][textinput][editor]")
{
	TextInput field;
	field.setText("one two");
	field.setTextMeasurer(tenByTwenty);
	place(field, 0.0f, 0.0f, 200.0f, 30.0f);
	field.setFocus(true);

	// The padding is (6, 3), so the text starts at x=6 and each character is 10 wide. x=45 is just
	// before the boundary at 46, inside "two".
	CHECK(field.onClick(glm::fvec2(45.0f, 10.0f), 0, 1, 2));
	CHECK(field.selectedText() == "two");
	CHECK(field.selectionStart() == 4);
	CHECK(field.selectionLength() == 3);
	CHECK(field.onClick(glm::fvec2(45.0f, 10.0f), 0, 0, 2));
}

TEST_CASE("A long field scrolls horizontally and keeps the caret visible",
		  "[gui][textinput][scroll]")
{
	class ClipRenderer : public GuiRenderer {
	public:
		int pushes = 0;
		int pops = 0;
		Lotte::Gfx::PixelRect clip;
		bool supportsClipping() const noexcept override { return true; }
		void pushClip(const Lotte::Gfx::PixelRect& rect) override { ++pushes; clip = rect; }
		void popClip() override { ++pops; }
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

	TextInput field;
	field.setText("abcdefghijklmnopqrst");
	field.setTextMeasurer(tenByTwenty);
	place(field, 0.0f, 0.0f, 100.0f, 30.0f);
	field.setFocus(true);
	std::vector<TextBlock> painted;
	field.setPainter([&painted](const TextBlock& block, GuiRenderer&) {
		painted.push_back(block);
	});
	ClipRenderer renderer;

	// The caret starts at the end, so the first paint reveals it: 20 characters are 200 px and the
	// content box is 100 - 2 * 6 = 88.
	REQUIRE(painted.empty());
	field.render(renderer);
	REQUIRE(painted.size() == 1);
	CHECK(field.horizontalScroll() == 112.0f);
	CHECK(painted[0].topLeft.x == 6.0f - 112.0f);
	CHECK(field.paintedBlock().topLeft.x == 6.0f);
	CHECK(renderer.pushes == 1);
	CHECK(renderer.pops == 1);
	CHECK(renderer.clip.x == 6.0f);
	CHECK(renderer.clip.width == 88.0f);

	// Moving the caret to the start scrolls back; moving it to the right edge only scrolls as far
	// as the caret, not to the end of the buffer.
	field.setCaret(0);
	painted.clear();
	field.render(renderer);
	REQUIRE(painted.size() == 1);
	CHECK(field.horizontalScroll() == 0.0f);
	field.setCaret(9);
	painted.clear();
	field.render(renderer);
	CHECK(field.horizontalScroll() == 2.0f); // 90 px caret - 88 px viewport

	// A host-driven offset clamps to the widest line, and a click maps through the same offset.
	field.setCaret(5);
	field.setHorizontalScroll(1000.0f);
	CHECK(field.horizontalScroll() == 112.0f);
	field.setHorizontalScroll(50.0f);
	painted.clear();
	field.render(renderer);
	CHECK(field.horizontalScroll() == 50.0f);
	CHECK(field.onClick(glm::fvec2(6.0f, 10.0f), 0, 1, 1));
	CHECK(field.caret() == 5);
	CHECK(field.onClick(glm::fvec2(6.0f, 10.0f), 0, 0, 1));
}

TEST_CASE("Word movement understands Unicode letters and CJK ideographs",
		  "[gui][textinput][wordbreak]")
{
	CHECK(Lotte::Text::isWordCodePoint(U'п'));
	CHECK(Lotte::Text::isWordCodePoint(U'9'));
	CHECK(Lotte::Text::isWordCodePoint(U'\''));
	CHECK_FALSE(Lotte::Text::isWordCodePoint(U'—'));
	CHECK(Lotte::Text::isIdeographic(U'\u4E00'));
	CHECK_FALSE(Lotte::Text::isIdeographic(U'\u3042'));

	TextInput field;
	field.setFocus(true);
	const KeyModifiers control = static_cast<KeyModifiers>(KeyModifier::Control);

	// Cyrillic letters are one word each; the byte offsets are two per letter.
	field.setText("привет мир");
	CHECK(field.caret() == 19);
	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 13);
	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 0);

	// A Han ideograph is a word by itself, while the kana run beside it is not split.
	field.setText("一 二");
	CHECK(field.caret() == 7);
	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 4);
	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 0);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 3);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 7);

	// The apostrophe is part of the run it sits in.
	field.setText("don't stop");
	field.setCaret(0);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 5);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 10);

	// A double click selects exactly one ideograph.
	field.setText("一 二");
	field.setTextMeasurer(tenByTwenty);
	place(field, 0.0f, 0.0f, 100.0f, 30.0f);
	CHECK(field.onClick(glm::fvec2(46.0f, 10.0f), 0, 1, 2));
	CHECK(field.selectedText() == "二");
	CHECK(field.onClick(glm::fvec2(46.0f, 10.0f), 0, 0, 2));
}

TEST_CASE("A dictionary segmenter finds the longest host word", "[gui][textinput][wordbreak]")
{
	Lotte::Text::DictionarySegmenter dictionary;
	dictionary.addWord("ภาษา");
	dictionary.addWord("ไทย");
	CHECK_FALSE(dictionary.empty());
	CHECK(dictionary.words().size() == 2);
	CHECK(dictionary.next("ภาษาไทย", 0) == 12);
	CHECK(dictionary.next("ภาษาไทย", 12) == 21);
	CHECK(dictionary.previous("ภาษาไทย", 21) == 12);
	CHECK(dictionary.previous("ภาษาไทย", 12) == 0);
	CHECK(dictionary.next("x", 0) == 1); // no word: one code point

	TextInput field;
	field.setFocus(true);
	field.setText("ภาษาไทย");
	field.setWordSegmenter(dictionary.callback());
	const KeyModifiers control = static_cast<KeyModifiers>(KeyModifier::Control);
	field.setCaret(0);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 12);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 21);
	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 12);

	dictionary.clear();
	CHECK(dictionary.empty());
}

TEST_CASE("A host dictionary segmenter overrides the range table", "[gui][textinput][wordbreak]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("abcdef");
	field.setWordSegmenter([](std::string_view text, std::size_t index, int direction) {
		constexpr std::size_t block = 2;
		if (direction > 0) {
			return std::min(text.size(), (index / block + 1) * block);
		}
		if (index >= text.size()) {
			return text.empty() ? std::size_t(0) : (text.size() - 1) / block * block;
		}
		return index / block * block;
	});
	CHECK(field.segmenter());
	const KeyModifiers control = static_cast<KeyModifiers>(KeyModifier::Control);

	field.setCaret(0);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 2);
	CHECK(field.keyPress(key(KeyCode::Right, control)));
	CHECK(field.caret() == 4);
	field.setCaret(6);
	CHECK(field.keyPress(key(KeyCode::Left, control)));
	CHECK(field.caret() == 4);

	// The same callback bounds a double click.
	field.setTextMeasurer(tenByTwenty);
	place(field, 0.0f, 0.0f, 100.0f, 30.0f);
	CHECK(field.onClick(glm::fvec2(45.0f, 10.0f), 0, 1, 2));
	CHECK(field.selectedText() == "ef");
	CHECK(field.onClick(glm::fvec2(45.0f, 10.0f), 0, 0, 2));
}

TEST_CASE("A right click opens the field's clipboard menu", "[gui][textinput][context]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	TextInput field;
	field.setPopupHost(&host);
	field.setPosition(glm::fvec2(20.0f, 20.0f), glm::fvec2(120.0f, 50.0f));
	field.setText("abcd");
	field.setSelection(0, 2);
	CHECK(field.pointerCursor() == PointerCursor::Text);
	std::string clipboard;
	field.setClipboard([&clipboard] { return clipboard; },
		[&clipboard](std::string_view text) { clipboard = std::string(text); });

	CHECK(field.onClick(glm::fvec2(10.0f, 10.0f), 1, 1, 1));
	REQUIRE(host.isOpen());
	auto* menu = dynamic_cast<Menu*>(host.content());
	REQUIRE(menu != nullptr);
	REQUIRE(menu->itemCount() == 3);
	CHECK(menu->item(0)->text == "&Cut");
	CHECK(menu->item(1)->text == "&Copy");
	CHECK(menu->item(2)->text == "&Paste");
	CHECK(menu->item(0)->enabled);
	CHECK(menu->item(1)->enabled);
	CHECK(menu->item(2)->enabled);

	// The secondary press focused the field but left the caret alone.
	CHECK(field.caret() == 2);
	menu->setCurrentIndex(1);
	CHECK(menu->keyPress(key(KeyCode::Enter)));
	CHECK(clipboard == "ab");
	CHECK(field.text() == "abcd");

	// Without a host the request is refused, not silently crashed.
	TextInput detached;
	CHECK_FALSE(detached.showContextMenu(glm::fvec2(0.0f)));
}

TEST_CASE("TextInput rejects DEL (0x7f) control characters", "[gui][textinput][editor]")
{
	TextInput field;
	field.setFocus(true);
	field.setText("ab");
	field.insertText(std::string_view("\x7f", 1));
	CHECK(field.text() == "ab");
	field.insertText(std::string_view("c\x7f" "d", 3));
	CHECK(field.text() == "abcd");
}
