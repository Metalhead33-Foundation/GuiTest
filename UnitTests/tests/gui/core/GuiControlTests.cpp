/**
 * @file GuiControlTests.cpp
 * @brief The primitive controls: label, button, check box, radio group, progress bar, group box.
 *
 * Every one of these is CPU-only by construction: `GuiRenderer` is an interface, so a recording
 * implementation captures exactly what the control submits, and the interaction is driven through
 * the same `onClick`/`onPointerMove` entry points a scene's hit test uses. That is the pattern
 * `GuiSliderTests` established and the one the rest of the control family follows.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Controls/LteGroupBox.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteProgressBar.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that remembers every primitive it was handed. */
class RecordingRenderer : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	std::vector<ColouredTexturedQuad> texturedQuads;

	void render(const ColouredQuad& target) override { quads.push_back(target); }
	void render(const GradientQuad& target) override { (void)target; }
	void render(const ColouredTriangle& target) override { (void)target; }
	void render(const GradientTriangle& target) override { (void)target; }
	void render(const ColouredLine& target) override { (void)target; }
	void render(const GradientLine& target) override { (void)target; }
	void render(const TexturedQuad& target) override { (void)target; }
	void render(const ColouredTexturedQuad& target) override { texturedQuads.push_back(target); }
	void render(const GradientTexturedQuad& target) override { (void)target; }
	void flush() override {}

	/** @brief Drops everything recorded so far. */
	void clear()
	{
		quads.clear();
		texturedQuads.clear();
	}
};

/** @brief Paints text by remembering the block; stands in for the application's text renderer. */
struct RecordingPainter {
	std::vector<TextBlock> blocks;
	TextPainter painter()
	{
		return [this](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); };
	}
};

/** @brief Theme that answers only for the progress bar, to check the skin path. */
class ProgressTheme : public Theme {
public:
	std::string_view name() const override { return "ProgressTheme"; }
	std::optional<ThemeSkin> skin(ThemeElement element, WidgetState state) const override
	{
		(void)state;
		if (element != ThemeElement::ProgressTrack && element != ThemeElement::ProgressFill) {
			return std::nullopt;
		}
		ThemeSkin skin;
		skin.binding.texture = element == ThemeElement::ProgressTrack ? 21u : 22u;
		skin.uv[1] = glm::fvec2(0.5f, 0.5f);
		return skin;
	}
	Lotte::Text::TextAttributes textStyle(ThemeTextRole role, WidgetState state) const override
	{
		(void)role;
		(void)state;
		return Lotte::Text::TextAttributes{};
	}
	ThemeMetrics metrics(ThemeElement element) const override
	{
		(void)element;
		return ThemeMetrics{};
	}
};

/** @brief Places a widget on a fixed rectangle. */
template <typename WidgetT>
void place(WidgetT& widget, float left, float top, float right, float bottom)
{
	widget.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

/** @brief A full press/release inside the widget's rectangle. */
bool click(Widget& widget)
{
	const glm::fvec2 offset = widget.size() * 0.5f;
	const bool pressed = widget.onClick(offset, 0, 1, 1);
	const bool released = widget.onClick(offset, 0, 0, 1);
	return pressed && released;
}

} // namespace

TEST_CASE("A label paints a colour, an atlas region or nothing", "[gui][label]")
{
	RecordingRenderer renderer;
	Label label;
	place(label, 10.0f, 20.0f, 50.0f, 40.0f);

	// No content: nothing at all, and a click is not consumed.
	label.render(renderer);
	CHECK(renderer.quads.empty());
	CHECK_FALSE(label.onClick(glm::fvec2(1.0f), 0, 1, 1));

	label.setContent(LabelContent::Colour);
	label.setColour(glm::fvec4(0.1f, 0.2f, 0.3f, 1.0f));
	label.render(renderer);
	REQUIRE(renderer.quads.size() == 1);
	CHECK(renderer.quads[0].topLeft == glm::fvec2(10.0f, 20.0f));
	CHECK(renderer.quads[0].bottomRight == glm::fvec2(50.0f, 40.0f));
	CHECK(renderer.quads[0].colour == glm::fvec4(0.1f, 0.2f, 0.3f, 1.0f));

	renderer.clear();
	label.setAtlasRect(TextureCoordDuo { glm::fvec2(0.25f, 0.5f), glm::fvec2(0.5f, 0.75f) });
	label.setBinding(GuiTextureBinding { 7u, 3u });
	label.render(renderer);
	REQUIRE(renderer.texturedQuads.size() == 1);
	CHECK(renderer.texturedQuads[0].binding.texture == 7u);
	CHECK(renderer.texturedQuads[0].uv[0] == glm::fvec2(0.25f, 0.5f));
	CHECK(renderer.texturedQuads[0].uv[1] == glm::fvec2(0.5f, 0.75f));
	CHECK(label.content() == LabelContent::Texture);
}

TEST_CASE("A text label hands the painter the block it would have drawn", "[gui][label]")
{
	RecordingRenderer renderer;
	RecordingPainter painter;
	Label label("Hello");
	place(label, 0.0f, 0.0f, 100.0f, 20.0f);
	label.setAlign(LabelAlign::Centre);
	label.setColour(glm::fvec4(1.0f, 0.5f, 0.25f, 1.0f));

	// Without a painter nothing is drawn, but the block is still recorded.
	label.render(renderer);
	CHECK(label.textBlock().text == "Hello");
	CHECK(label.textBlock().align == LabelAlign::Centre);
	CHECK(label.textBlock().caret == TextBlock::NoCaret);

	label.setPainter(painter.painter());
	label.render(renderer);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].text == "Hello");
	CHECK(painter.blocks[0].topLeft == glm::fvec2(0.0f, 0.0f));
	CHECK(painter.blocks[0].bottomRight == glm::fvec2(100.0f, 20.0f));
	CHECK_FALSE(painter.blocks[0].caretVisible);
}

TEST_CASE("A hidden label draws nothing", "[gui][label]")
{
	RecordingRenderer renderer;
	Label label("Hidden");
	place(label, 0.0f, 0.0f, 10.0f, 10.0f);
	label.setHidden(true);
	label.setContent(LabelContent::Colour);
	label.render(renderer);
	CHECK(renderer.quads.empty());
}

TEST_CASE("A button clicks on release inside and toggles when checkable", "[gui][button]")
{
	Button button;
	place(button, 0.0f, 0.0f, 80.0f, 24.0f);
	int clicks = 0;
	bool lastToggle = false;
	button.clicked.connect([&clicks](AbstractButton*) { ++clicks; });
	button.toggled.connect([&lastToggle](AbstractButton*, bool value) { lastToggle = value; });

	CHECK(button.isEnabled());
	CHECK_FALSE(button.isDown());
	CHECK(click(button));
	CHECK(clicks == 1);
	CHECK_FALSE(button.isChecked());

	button.setCheckable(true);
	CHECK(click(button));
	CHECK(clicks == 2);
	CHECK(button.isChecked());
	CHECK(lastToggle);
	CHECK(click(button));
	CHECK_FALSE(button.isChecked());
	CHECK_FALSE(lastToggle);
}

TEST_CASE("A release outside cancels the click", "[gui][button]")
{
	Button button;
	place(button, 0.0f, 0.0f, 80.0f, 24.0f);
	int clicks = 0;
	button.clicked.connect([&clicks](AbstractButton*) { ++clicks; });

	CHECK(button.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1));
	CHECK(button.isDown());
	CHECK(button.onClick(glm::fvec2(200.0f, 200.0f), 0, 0, 1));
	CHECK_FALSE(button.isDown());
	CHECK(clicks == 0);
}

TEST_CASE("A button can keep its idle face while hovered", "[gui][button]")
{
	Button button;
	place(button, 0.0f, 0.0f, 80.0f, 24.0f);
	RecordingRenderer renderer;
	const glm::fvec4 idle = button.buttonStyle().face;

	button.onPointerMove(glm::fvec2(10.0f, 10.0f));
	REQUIRE(button.isHovered());
	button.render(renderer);
	REQUIRE(renderer.quads.size() == 1);
	CHECK(renderer.quads[0].colour == button.buttonStyle().faceHover);

	button.setHoverHighlights(false);
	renderer.clear();
	button.render(renderer);
	REQUIRE(renderer.quads.size() == 1);
	CHECK(renderer.quads[0].colour == idle);
	// The notification still fires: only the paint opted out.
	CHECK(button.isHovered());
}

TEST_CASE("A disabled button ignores input and paints dimmed", "[gui][button]")
{
	Button button;
	place(button, 0.0f, 0.0f, 80.0f, 24.0f);
	int clicks = 0;
	button.clicked.connect([&clicks](AbstractButton*) { ++clicks; });
	button.setEnabled(false);
	CHECK_FALSE(button.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1));

	RecordingRenderer renderer;
	button.render(renderer);
	REQUIRE(renderer.quads.size() == 1);
	CHECK(renderer.quads[0].colour == button.buttonStyle().faceDisabled);
	CHECK(clicks == 0);
}

TEST_CASE("A check box draws a glyph and its caption starts after it", "[gui][check]")
{
	CheckBox box;
	place(box, 0.0f, 0.0f, 120.0f, 20.0f);
	box.setCaptionText("Option");
	RecordingRenderer renderer;
	RecordingPainter painter;
	box.setCaptionPainter(painter.painter());

	box.render(renderer);
	// `CheckBox` has no face of its own: the glyph is the only quad.
	REQUIRE(renderer.quads.size() == 1);
	CHECK(box.glyphSize().x > 0.0f);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].text == "Option");
	CHECK(painter.blocks[0].topLeft.x
		  == Catch::Approx(box.glyphSize().x + box.checkBoxStyle().glyphGap
						   + box.buttonStyle().contentPadding.x));

	// Checked: the box plus the mark.
	renderer.clear();
	box.setChecked(true);
	box.render(renderer);
	CHECK(renderer.quads.size() == 2);
	CHECK(renderer.quads[0].colour == box.checkBoxStyle().boxChecked);

	// Tri-state adds the partial state, and the cycle visits it.
	box.setTristate(true);
	box.setCheckState(ButtonCheckState::Checked);
	box.toggle();
	CHECK(box.checkState() == ButtonCheckState::PartiallyChecked);
	box.toggle();
	CHECK(box.checkState() == ButtonCheckState::Unchecked);
}

TEST_CASE("A radio group keeps exactly one member checked", "[gui][radio]")
{
	RadioButton first;
	RadioButton second;
	RadioButton third;
	RadioGroup group;
	group.add(first);
	group.add(second);
	group.add(third);
	REQUIRE(group.count() == 3);
	CHECK(group.checkedIndex() == -1);
	CHECK(first.isCheckable());
	CHECK(first.isAutoExclusive());

	click(second);
	CHECK(second.isChecked());
	CHECK(group.checkedIndex() == 1);
	// Clicking the checked member leaves it checked: a radio button is not a toggle.
	click(second);
	CHECK(second.isChecked());
	CHECK(group.checkedIndex() == 1);

	click(third);
	CHECK_FALSE(second.isChecked());
	CHECK(third.isChecked());
	CHECK(group.checkedButton() == &third);

	group.setCheckedIndex(0);
	CHECK(first.isChecked());
	CHECK_FALSE(third.isChecked());
	CHECK(group.checkedButton() == &first);

	// Out-of-range clears the selection.
	group.setCheckedIndex(99);
	CHECK(group.checkedIndex() == -1);

	CHECK(group.remove(first));
	CHECK(group.count() == 2);
	CHECK_FALSE(group.remove(first));
}

TEST_CASE("A progress bar fills a fraction of its track", "[gui][progress]")
{
	ProgressBar bar;
	place(bar, 100.0f, 0.0f, 200.0f, 10.0f);
	bar.setRange(0.0f, 50.0f);
	bar.setValue(25.0f);
	CHECK(bar.fraction() == Catch::Approx(0.5f));
	// Display-only: a click is not consumed.
	CHECK_FALSE(bar.onClick(glm::fvec2(1.0f), 0, 1, 1));

	RecordingRenderer renderer;
	bar.render(renderer);
	REQUIRE(renderer.quads.size() == 2);
	// Track first, then the fill: left half of the bar.
	CHECK(renderer.quads[0].topLeft == glm::fvec2(100.0f, 0.0f));
	CHECK(renderer.quads[1].topLeft == glm::fvec2(100.0f, 0.0f));
	CHECK(renderer.quads[1].bottomRight.x == Catch::Approx(150.0f));

	// Vertical bars fill bottom-up, so the fill starts at the bottom edge.
	bar.setOrientation(ProgressOrientation::Vertical);
	renderer.clear();
	bar.render(renderer);
	REQUIRE(renderer.quads.size() == 2);
	CHECK(renderer.quads[1].topLeft.y == Catch::Approx(5.0f));
	CHECK(renderer.quads[1].bottomRight.y == Catch::Approx(10.0f));

	// A degenerate range does not divide by zero.
	bar.setRange(7.0f, 7.0f);
	CHECK(bar.fraction() == 0.0f);

	// A theme that answers draws skins instead of the fallback quads.
	ProgressTheme theme;
	bar.setTheme(&theme);
	renderer.clear();
	bar.setValue(7.0f);
	bar.render(renderer);
	CHECK(renderer.texturedQuads.size() == 1);
	CHECK(renderer.texturedQuads[0].binding.texture == 21u);
}

TEST_CASE("A progress bar marquee moves its band", "[gui][progress][marquee]")
{
	ProgressBar bar;
	place(bar, 100.0f, 0.0f, 200.0f, 10.0f);
	bar.setMarquee(true);
	CHECK(bar.marquee());
	bar.setMarqueeSpeed(0.5f);
	CHECK(bar.marqueeSpeed() == 0.5f);
	bar.advance(0.5f);
	CHECK(bar.marqueePhase() == Catch::Approx(0.25f));
	RecordingRenderer renderer;
	bar.render(renderer);
	REQUIRE(renderer.quads.size() == 2);
	CHECK(renderer.quads[1].topLeft.x == Catch::Approx(117.5f));
	CHECK(renderer.quads[1].bottomRight.x == Catch::Approx(147.5f));

	bar.advance(2.0f);
	CHECK(bar.marqueePhase() == Catch::Approx(0.25f)); // 1.25 wraps to 0.25
}


TEST_CASE("A group box owns children and draws its frame and title", "[gui][groupbox]")
{
	GroupBox group("Settings");
	place(group, 0.0f, 0.0f, 200.0f, 100.0f);
	auto other = std::make_shared<Label>("inside");
	group.addChild(other);
	group.addChild(other); // a duplicate is ignored
	group.addChild(nullptr);
	CHECK(group.childCount() == 1);
	CHECK(group.title() == "Settings");

	int visited = 0;
	group.iterateOverChildren([&visited](Renderable&) { ++visited; });
	CHECK(visited == 1);

	RecordingRenderer renderer;
	RecordingPainter painter;
	group.titleLabel().setPainter(painter.painter());
	group.render(renderer);
	// Background plus four frame lines.
	CHECK(renderer.quads.size() == 5);
	REQUIRE(painter.blocks.size() == 1);
	CHECK(painter.blocks[0].text == "Settings");

	CHECK(group.removeChild(other.get()));
	CHECK(group.childCount() == 0);
	CHECK_FALSE(group.removeChild(other.get()));
	// The frame is decoration; a click belongs to the children.
	CHECK_FALSE(group.onClick(glm::fvec2(1.0f), 0, 1, 1));
}
