/**
 * @file GuiAutoSizeTests.cpp
 * @brief `AutoSize`: a label or a button that asks the host how big its text is, then wears that size.
 *
 * Measure-then-size is the whole rule, and the interesting half is what happens without a measurer:
 * a control that cannot compute a size must keep the one it was given rather than guess. The tests use
 * a 7-pixel-per-character measurer so every expected number is arithmetic a reader can check.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Controls/LteGroupBox.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <memory>
#include <string>

namespace {

using namespace Lotte::Gui;

/// @brief Every code point is 7 pixels wide and 10 tall; the attributes do not matter.
glm::fvec2 sevenByTen(const std::string& text, const Lotte::Text::TextAttributes&)
{
	const std::size_t codePoints = Lotte::Text::decodeUtf8(text).size();
	return glm::fvec2(float(codePoints) * 7.0f, 10.0f);
}

/// @brief Places a widget at a corner with a size, the way a script would.
template <typename WidgetType>
void place(WidgetType& widget, float x, float y, float width, float height)
{
	widget.setPosition(glm::fvec2(x, y), glm::fvec2(x + width, y + height));
}

} // namespace

TEST_CASE("A label sizes itself to its text once it can measure", "[gui][autosize]")
{
	Label label("Hello");
	place(label, 10.0f, 20.0f, 100.0f, 30.0f);

	// Without a measurer the honest answer is the size it already has, and turning auto sizing on
	// must not shrink it to nothing.
	CHECK(label.preferredSize() == glm::fvec2(100.0f, 30.0f));
	label.setAutoSize(true);
	CHECK(label.size() == glm::fvec2(100.0f, 30.0f));

	label.setTextMeasurer(sevenByTen);
	CHECK(label.preferredSize() == glm::fvec2(35.0f, 10.0f));
	// Turning it on sizes it immediately, keeping the corner it was placed at.
	label.setAutoSize(true);
	CHECK(label.topLeft() == glm::fvec2(10.0f, 20.0f));
	CHECK(label.size() == glm::fvec2(35.0f, 10.0f));

	// A later text change re-sizes it, because an auto-sized label that stopped following its text
	// would be a label that is only sometimes auto-sized.
	label.setText("Hello, world");
	CHECK(label.size() == glm::fvec2(84.0f, 10.0f));

	// Off again: the box stays where it is and text changes leave it alone.
	label.setAutoSize(false);
	label.setText("Hi");
	CHECK(label.size() == glm::fvec2(84.0f, 10.0f));
	CHECK(label.preferredSize() == glm::fvec2(14.0f, 10.0f));
}

TEST_CASE("A button sizes itself to its caption plus its insets", "[gui][autosize]")
{
	Button button;
	button.setCaptionText("Save");
	place(button, 0.0f, 0.0f, 200.0f, 40.0f);
	button.setCaptionMeasurer(sevenByTen);

	// 4 characters of 7 px, plus the style's 6 px padding on each side.
	const glm::fvec2 padding = button.buttonStyle().contentPadding;
	CHECK(button.preferredSize() == glm::fvec2(28.0f + 2.0f * padding.x, 10.0f + 2.0f * padding.y));

	button.setAutoSize(true);
	CHECK(button.size() == button.preferredSize());
	button.setCaptionText("Save as");
	CHECK(button.size() == button.preferredSize());

	// A check box carries a glyph, so the same caption wants a wider box: the glyph is part of the
	// caption's inset rather than a special case of its rectangle.
	CheckBox box;
	box.setCaptionText("Save");
	place(box, 0.0f, 0.0f, 200.0f, 24.0f);
	box.setCaptionMeasurer(sevenByTen);
	Button plain;
	plain.setCaptionText("Save");
	place(plain, 0.0f, 0.0f, 200.0f, 24.0f);
	plain.setCaptionMeasurer(sevenByTen);

	CHECK(box.preferredSize().x > plain.preferredSize().x);
	CHECK(box.preferredSize().y == Catch::Approx(plain.preferredSize().y));
}

TEST_CASE("An arbitrary composite asks each child what it wants", "[gui][autosize][composite]")
{
	// GroupBox has no content-specific preferred size of its own; the base union is what makes an
	// arbitrary composite grow. The child label is *not* adjusted first, so this only passes when
	// the parent asks the child's preferred size instead of reading its old bottom-right corner.
	GroupBox group("Settings");
	place(group, 0.0f, 0.0f, 80.0f, 40.0f);
	auto title = std::make_shared<Label>("Hello");
	title->setTextMeasurer(sevenByTen);
	place(*title, 10.0f, 8.0f, 12.0f, 10.0f);
	group.addChild(title);

	CHECK(group.preferredSize().x >= 45.0f);
	CHECK(group.preferredSize().y >= 18.0f);
	group.setAutoSize(true);
	CHECK(group.size() == group.preferredSize());
	CHECK(group.size().x >= 45.0f);
}
