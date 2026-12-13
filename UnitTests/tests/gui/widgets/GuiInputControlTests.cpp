/**
 * @file GuiInputControlTests.cpp
 * @brief The two controls that take text: `TextInput` and the `SpinBox` built on it.
 *
 * The keyboard is driven through the seam the widgets document (`KeyEvent`), not through a
 * backend, which is the whole point of that header: a test can type into a field with no window,
 * and the application's SDL/Win32 mapping stays the only backend-specific code.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteSpinBox.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Elvavena/Util/Math/ElvFixedPoint.hpp>
#include <cstddef>
#include <memory>
#include <string>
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
KeyEvent key(KeyCode code, KeyModifiers modifiers = 0)
{
	KeyEvent event;
	event.code = code;
	event.modifiers = modifiers;
	return event;
}

/** @brief Types @p text into a focused field. */
void type(TextInput& field, std::string_view text)
{
	field.insertText(text);
}

/** @brief Places a widget on a fixed rectangle. */
template <typename WidgetT>
void place(WidgetT& widget, float left, float top, float right, float bottom)
{
	widget.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

} // namespace

TEST_CASE("A text field inserts, deletes and moves by code point", "[gui][textinput]")
{
	TextInput field;
	field.setFocus(true);
	type(field, "hello");
	CHECK(field.text() == "hello");
	CHECK(field.caret() == 5);

	field.keyPress(key(KeyCode::Backspace));
	CHECK(field.text() == "hell");
	CHECK(field.caret() == 4);

	field.keyPress(key(KeyCode::Home));
	CHECK(field.caret() == 0);
	field.keyPress(key(KeyCode::Delete));
	CHECK(field.text() == "ell");
	CHECK(field.caret() == 0);

	field.keyPress(key(KeyCode::End));
	CHECK(field.caret() == 3);
	field.keyPress(key(KeyCode::Left));
	CHECK(field.caret() == 2);
	field.keyPress(key(KeyCode::Right));
	CHECK(field.caret() == 3);

	// A multi-byte code point is one caret step and never split by Backspace.
	field.setText("a\xC3\xA9"); // "a" + U+00E9
	CHECK(field.text().size() == 3);
	CHECK(field.caret() == 3);
	field.keyPress(key(KeyCode::Left));
	CHECK(field.caret() == 1);
	field.keyPress(key(KeyCode::Backspace));
	CHECK(field.text() == "\xC3\xA9");
	CHECK(field.caret() == 0);
}

TEST_CASE("Enter commits a single line and inserts a newline in a multi-line field",
		  "[gui][textinput]")
{
	TextInput single;
	single.setFocus(true);
	int returns = 0;
	int finished = 0;
	single.returnPressed.connect([&returns](TextInput*) { ++returns; });
	single.editingFinished.connect([&finished](TextInput*) { ++finished; });
	type(single, "one");
	// A pasted newline cannot enter a single-line buffer.
	type(single, "two\nthree");
	CHECK(single.text() == "onetwothree");
	single.keyPress(key(KeyCode::Enter));
	CHECK(single.text() == "onetwothree");
	CHECK(returns == 1);
	CHECK(finished == 1);

	TextInput multi(true);
	multi.setFocus(true);
	multi.setText("a");
	multi.keyPress(key(KeyCode::Enter));
	CHECK(multi.text() == "a\n");
	CHECK(multi.caret() == 2);
	// Home/End stay inside the second line.
	multi.keyPress(key(KeyCode::Home));
	CHECK(multi.caret() == 2);
	// Up returns to the first line at the same column, clamped to its end.
	// Column 0 of the second line is column 0 of the first line.
	multi.keyPress(key(KeyCode::Up));
	CHECK(multi.caret() == 0);
	multi.keyPress(key(KeyCode::Down));
	CHECK(multi.caret() == 2);
}

TEST_CASE("A text field clamps the buffer, limits length and ignores keys when not editable",
		  "[gui][textinput]")
{
	TextInput field;
	field.setFocus(true);
	field.setMaxLength(4);
	type(field, "abcdef");
	CHECK(field.text() == "abcd");
	CHECK(field.caret() == 4);

	field.setReadOnly(true);
	type(field, "x");
	CHECK(field.text() == "abcd");
	field.keyPress(key(KeyCode::Backspace));
	CHECK(field.text() == "abcd");
	// Navigation still works in a read-only field, which is how a value can be inspected.
	field.keyPress(key(KeyCode::Home));
	CHECK(field.caret() == 0);

	// An unfocused field consumes nothing, and Tab is never consumed.
	TextInput idle;
	CHECK_FALSE(idle.keyPress(key(KeyCode::Left)));
	idle.setFocus(true);
	CHECK_FALSE(idle.keyPress(key(KeyCode::Tab)));
	// A release is not an edit.
	KeyEvent release = key(KeyCode::Backspace);
	release.pressed = false;
	CHECK_FALSE(idle.keyPress(release));
}

TEST_CASE("A text field reports its buffer and caret to the painter", "[gui][textinput]")
{
	SilentRenderer renderer;
	RecordingPainter painter;
	TextInput field;
	place(field, 0.0f, 0.0f, 120.0f, 24.0f);
	field.setPainter(painter.painter());
	field.setPlaceholder("type here");
	field.setFocus(true);

	field.render(renderer);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].text == "type here");
	CHECK(painter.blocks[0].attributes.colour == field.textInputStyle().placeholder);
	CHECK(painter.blocks[0].caret == TextBlock::NoCaret);

	type(field, "abc");
	painter.blocks.clear();
	field.render(renderer);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].text == "abc");
	CHECK(painter.blocks[0].caret == 3);
	CHECK(painter.blocks[0].caretVisible);

	// The blink toggles after half a second, and every edit resets it.
	field.tick(0.6f);
	CHECK_FALSE(field.caretVisible());
	type(field, "d");
	CHECK(field.caretVisible());

	// A click focuses the field and puts the caret at the end.
	field.setFocus(false);
	CHECK_FALSE(field.hasFocus());
	CHECK(field.onClick(glm::fvec2(4.0f, 4.0f), 0, 1, 1));
	CHECK(field.hasFocus());
	CHECK(field.caret() == 4);

}

TEST_CASE("A spin box steps, clamps and snaps with the default integer model", "[gui][spinbox]")
{
	SpinBox box;
	place(box, 0.0f, 0.0f, 100.0f, 24.0f);
	CHECK(box.value() == Catch::Approx(0.0));
	CHECK(box.editor().text() == "0");

	int changes = 0;
	box.valueChanged.connect([&changes](SpinBox*, double) { ++changes; });

	box.stepUp();
	CHECK(box.value() == Catch::Approx(1.0));
	CHECK(changes == 1);
	box.stepDown();
	CHECK(box.value() == Catch::Approx(0.0));

	// The range clamps, and a step snaps to the grid that starts at the minimum.
	box.setRange(0.0, 200.0);
	box.setStep(10.0);
	box.setValue(37.0);
	CHECK(box.value() == Catch::Approx(40.0));
	box.setValue(1e6);
	CHECK(box.value() == Catch::Approx(200.0));
	box.setValue(-5.0);
	CHECK(box.value() == Catch::Approx(0.0));

	// The buttons are live children of the composite.
	int clicks = 0;
	box.upButton().clicked.connect([&clicks](AbstractButton*) { ++clicks; });
	box.layoutParts();
	const glm::fvec2 upCentre =
		(box.upButton().topLeft() + box.upButton().bottomRight()) * 0.5f;
	CHECK(box.onClick(upCentre - box.topLeft(), 0, 1, 1));
	CHECK(box.onClick(upCentre - box.topLeft(), 0, 0, 1));
	CHECK(clicks == 1);
	CHECK(box.value() == Catch::Approx(10.0));
}

TEST_CASE("A spin box formats in any radix and takes typed input", "[gui][spinbox]")
{
	SpinBox box;
	box.setRange(0.0, 4096.0);
	box.setStep(1.0);
	box.setValue(255.0);
	CHECK(box.editor().text() == "255");

	box.setRadix(16);
	CHECK(box.editor().text() == "0xff");
	CHECK(box.radix() == 16);

	// Typing goes through the field, which is a real composed `TextInput`.
	box.editor().setFocus(true);
	box.editor().setText("10");
	CHECK(box.value() == Catch::Approx(16.0));
	box.editor().setText("0x10");
	CHECK(box.value() == Catch::Approx(16.0));

	// A radix outside the supported range is clamped rather than refused.
	box.setRadix(99);
	CHECK(box.radix() == 36);

	// Buttons-only mode leaves the step buttons working.
	box.setEditable(false);
	CHECK(box.editor().isReadOnly());
	box.stepUp();
	CHECK(box.value() > 16.0);
}

TEST_CASE("A spin box rejects text that is not a number in its radix", "[gui][spinbox][filter]")
{
	SpinBox decimal;
	decimal.setValue(0.0);
	decimal.editor().setFocus(true);
	decimal.editor().setText("");
	decimal.editor().insertText("12");
	CHECK(decimal.editor().text() == "12");
	CHECK(decimal.value() == Catch::Approx(12.0));

	// A decimal integer model has no `.` and no letters; `-` is allowed as a transient prefix.
	decimal.editor().insertText("a");
	CHECK(decimal.editor().text() == "12");
	decimal.editor().insertText(".");
	CHECK(decimal.editor().text() == "12");
	decimal.editor().setText("");
	decimal.editor().insertText("-");
	CHECK(decimal.editor().text() == "-");
	decimal.editor().insertText("7");
	CHECK(decimal.editor().text() == "-7");

	// Hexadecimal is opt-in, prefixed in its formatted text and accepts an optional 0x on input.
	SpinBox hexadecimal;
	hexadecimal.setRange(0.0, 4096.0);
	hexadecimal.setRadix(16);
	hexadecimal.setValue(255.0);
	CHECK(hexadecimal.editor().text() == "0xff");
	hexadecimal.editor().setFocus(true);
	hexadecimal.editor().setText("");
	hexadecimal.editor().insertText("0x1f");
	CHECK(hexadecimal.editor().text() == "0x1f");
	CHECK(hexadecimal.value() == Catch::Approx(31.0));
	hexadecimal.editor().insertText("g");
	CHECK(hexadecimal.editor().text() == "0x1f");

	// A floating-point model accepts the decimal point and keeps the parse exact enough for the
	// commit; the radix request cannot turn it into a hex field.
	SpinBox fractional;
	fractional.setValueModel(makeSpinBoxValue(0.0));
	fractional.setStep(0.25);
	fractional.setRadix(16);
	fractional.editor().setFocus(true);
	fractional.editor().setText("");
	fractional.editor().insertText("1.5");
	CHECK(fractional.editor().text() == "1.5");
	CHECK(fractional.value() == Catch::Approx(1.5));
}

TEST_CASE("A spin box can edit a fixed-point value exactly", "[gui][spinbox]")
{
	// `fixed32` is `fixed_point<int32_t, 16>`, so build the initial value from an exact decimal
	// string rather than guessing the raw bits.
	const auto model = makeSpinBoxValue(Elv::Util::fixed32::from_exact_string(std::string("1.5")));
	SpinBox box(model);
	box.setStep(0.25);
	box.setRange(0.0, 10.0);
	// The editor shows the *exact* decimal expansion - which is what the fixed-point port was for.
	CHECK(box.editor().text() == "1.5");
	CHECK(box.value() == Catch::Approx(1.5));

	box.stepUp();
	CHECK(box.value() == Catch::Approx(1.75));
	CHECK(box.editor().text() == "1.75");

	// Typing an exact fraction keeps its bits: no `double` in the round trip.
	box.editor().setFocus(true);
	box.editor().setText("0.25");
	CHECK(box.value() == Catch::Approx(0.25));
	CHECK(box.editor().text() == "0.25");
}

TEST_CASE("A spin box lays its parts out and yields them as children", "[gui][spinbox]")
{
	SpinBox box;
	place(box, 10.0f, 20.0f, 110.0f, 44.0f);
	box.layoutParts();

	const auto inside = [](const Widget& part) {
		return part.topLeft().x >= 10.0f && part.topLeft().y >= 20.0f
			   && part.bottomRight().x <= 110.0f && part.bottomRight().y <= 44.0f;
	};
	CHECK(inside(box.editor()));
	CHECK(inside(box.upButton()));
	CHECK(inside(box.downButton()));
	// The editor and the button column do not overlap.
	CHECK(box.editor().bottomRight().x <= box.upButton().topLeft().x);

	std::vector<Widget*> parts;
	box.iterateOverChildren([&parts](Renderable& child) {
		parts.push_back(dynamic_cast<Widget*>(&child));
	});
	REQUIRE(parts.size() == 3);
	CHECK(parts[0] == &box.editor());
	CHECK(parts[1] == &box.upButton());
	CHECK(parts[2] == &box.downButton());

	// Every orientation keeps the parts inside the box.
	for (const SpinButtonOrientation orientation : { SpinButtonOrientation::Left,
													  SpinButtonOrientation::Top,
													  SpinButtonOrientation::Bottom }) {
		box.setButtonOrientation(orientation);
		box.layoutParts();
		CAPTURE(static_cast<int>(orientation));
		CHECK(inside(box.editor()));
		CHECK(inside(box.upButton()));
		CHECK(inside(box.downButton()));
	}
}

namespace {

/** @brief Theme that answers with a framed field: 128x64 part, 14 pixels of band on every side. */
class FrameTheme : public Theme {
public:
	std::string_view name() const override { return "FrameTheme"; }
	std::optional<ThemeSkin> skin(ThemeElement element, WidgetState state) const override
	{
		(void)state;
		if (element != ThemeElement::TextBox) {
			return std::nullopt;
		}
		ThemeSkin skin;
		skin.binding.texture = 41u;
		skin.sourceSize = glm::fvec2(128.0f, 64.0f);
		skin.slice.left = 14.0f;
		skin.slice.top = 14.0f;
		skin.slice.right = 14.0f;
		skin.slice.bottom = 14.0f;
		return skin;
	}
	Lotte::Text::TextAttributes textStyle(ThemeTextRole role, WidgetState state) const override
	{
		(void)role;
		(void)state;
		Lotte::Text::TextAttributes attributes;
		attributes.size = 22.0f;
		return attributes;
	}
	ThemeMetrics metrics(ThemeElement element) const override
	{
		(void)element;
		return ThemeMetrics{};
	}
};

/** @brief Renderer that records the textured quads, so the nine-slice can be inspected. */
class QuadRenderer : public GuiRenderer {
public:
	std::vector<ColouredTexturedQuad> texturedQuads;
	void render(const ColouredQuad&) override {}
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad& target) override { texturedQuads.push_back(target); }
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

TEST_CASE("A themed field keeps its caption inside the frame it draws", "[gui][textinput]")
{
	// The bug this pins: a 35-pixel field wearing a 14-pixel-band frame has a 7-pixel middle, and a
	// painter centres a 22-pixel line in it - so the glyphs hung over both bands and the text looked
	// like it was *on* the border. The bands yield to the line now, and the block the painter gets is
	// the frame's own central slice.
	FrameTheme theme;
	TextInput field;
	field.setTheme(&theme);
	field.setAttributes(theme.textStyle(ThemeTextRole::Label, 0));
	field.setPlaceholder("Type a name");
	place(field, 100.0f, 100.0f, 375.2f, 135.2f);

	QuadRenderer renderer;
	field.render(renderer);
	const TextBlock& block = field.paintedBlock();
	const glm::fvec2 blockMin = glm::min(block.topLeft, block.bottomRight);
	const glm::fvec2 blockMax = glm::max(block.topLeft, block.bottomRight);

	// The middle quad is the frame's central slice, and the caption lies inside it - the invariant a
	// nine-slice promises: everything but the art lives in the middle.
	REQUIRE(renderer.texturedQuads.size() == 9);
	const ColouredTexturedQuad& middle = renderer.texturedQuads.back();
	CHECK(blockMin.x >= middle.topLeft.x - 0.01f);
	CHECK(blockMin.y >= middle.topLeft.y - 0.01f);
	CHECK(blockMax.x <= middle.bottomRight.x + 0.01f);
	CHECK(blockMax.y <= middle.bottomRight.y + 0.01f);

	// And the middle is one line tall, so a centred layout has nothing to spill out of.
	CHECK(blockMax.y - blockMin.y >= 22.0f);
	CHECK(blockMax.x > blockMin.x);
	// The bands did yield: 14 would leave 7 pixels, the fitted bands leave a line plus the padding.
	CHECK(middle.topLeft.y - 100.0f < 14.0f);
	CHECK(middle.topLeft.y - 100.0f > 0.0f);
}

TEST_CASE("A field tall enough keeps its authored bands", "[gui][textinput]")
{
	// The rule only fires when it has to: a field with room for the frame *and* the line is drawn
	// exactly as the theme sliced it.
	FrameTheme theme;
	TextInput field;
	field.setTheme(&theme);
	field.setAttributes(theme.textStyle(ThemeTextRole::Label, 0));
	field.setPlaceholder("Type a name");
	place(field, 0.0f, 0.0f, 200.0f, 60.0f);

	QuadRenderer renderer;
	field.render(renderer);

	REQUIRE(renderer.texturedQuads.size() == 9);
	const ColouredTexturedQuad& middle = renderer.texturedQuads.back();
	CHECK(middle.topLeft == glm::fvec2(14.0f, 14.0f));
	CHECK(middle.bottomRight == glm::fvec2(186.0f, 46.0f));

	const TextBlock& block = field.paintedBlock();
	CHECK(glm::min(block.topLeft, block.bottomRight).y >= 14.0f - 0.01f);
}

} // namespace
