/**
 * @file GuiComboBoxTests.cpp
 * @brief `ComboBox`: the selection, the drop-down surface, its placement and its input.
 *
 * A combo box is two widgets and a surface, and every way it goes wrong lives on a boundary
 * between them: the header can drift from the selection, the list can open off-screen, a press on a
 * row can fail to commit, and a press *outside* the list can also press the control it covers. The
 * tests pin those four, because none of them is arithmetic.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LtePopupHost.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Delivers a press and a release the way the scene would: popup first. */
void click(ComboBox& combo, PopupHost& host, const glm::fvec2& point)
{
	if (host.isOpen()) {
		// An open popup is modal: the press goes to it, and so does the release that completes the
		// gesture. A press outside the content closes it and the release has nowhere to go.
		host.onClick(point, 0, 1, 1);
		host.onClick(point, 0, 0, 1);
		return;
	}
	const glm::fvec2 local = point - combo.topLeft();
	REQUIRE(combo.onClick(local, 0, 1, 1));
	REQUIRE(combo.onClick(local, 0, 0, 1));
}

/** @brief A combo with three items and a header at `(10, 20)`-`(210, 50)`. */
void configure(ComboBox& combo, PopupHost& host)
{
	combo.setItems({ "Alpha", "Beta", "Gamma" });
	combo.setCurrentIndex(0);
	combo.setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(210.0f, 50.0f));
	combo.setPopupHost(&host);
}

} // namespace

TEST_CASE("A combo box shows the selected item in its header", "[gui][combo]")
{
	ComboBox combo({ "Alpha", "Beta", "Gamma" }, 1);
	CHECK(combo.itemCount() == 3);
	CHECK(combo.itemText(0) == "Alpha");
	CHECK(combo.itemText(3).empty());
	CHECK(combo.currentIndex() == 1);
	CHECK(combo.currentText() == "Beta");
	CHECK(combo.captionText() == "Beta");

	std::vector<int> reported;
	combo.currentChanged.connect([&reported](ComboBox*, int index) { reported.push_back(index); });
	combo.setCurrentIndex(2);
	CHECK(combo.captionText() == "Gamma");
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == 2);
	combo.setCurrentIndex(2);
	CHECK(reported.size() == 1);

	// Out of range clears the selection, which is what a caller that emptied a list expects.
	combo.setCurrentIndex(9);
	CHECK(combo.currentIndex() == -1);
	CHECK(combo.captionText().empty());
}

TEST_CASE("A combo box opens below its header, or above when there is no room", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);

	// Below: the header ends at 50 and three rows of 26 start there, inside the list's own frame and
	// its content padding - the padding is part of the popup's height because it is part of the
	// geometry the rows are laid out in.
	const glm::fvec4 border = combo.list().frameBorders();
	const float contentPadding = combo.list().listBoxStyle().contentPadding.y * 2.0f;
	const float expectedHeight = 3.0f * 26.0f + border.y + border.w + contentPadding;
	const Lotte::Gfx::PixelRect below = combo.popupRect();
	CHECK(below.x == 10.0f);
	CHECK(below.y == 50.0f);
	CHECK(below.width == 200.0f);
	CHECK(below.height == Catch::Approx(expectedHeight));

	combo.open();
	REQUIRE(host.isOpen());
	CHECK(host.content() == &combo.list());
	CHECK(combo.list().topLeft().y == 50.0f);
	combo.close();
	CHECK_FALSE(host.isOpen());

	// A header near the bottom flips the list above itself instead of running off the window.
	combo.setPosition(glm::fvec2(10.0f, 540.0f), glm::fvec2(210.0f, 570.0f));
	const Lotte::Gfx::PixelRect above = combo.popupRect();
	CHECK(above.y == Catch::Approx(540.0f - expectedHeight));
	CHECK_FALSE(combo.isOpen());
}

TEST_CASE("A press on a row selects, commits and closes the list", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);
	std::vector<int> reported;
	combo.currentChanged.connect([&reported](ComboBox*, int index) { reported.push_back(index); });

	// The header toggles the list.
	click(combo, host, glm::fvec2(100.0f, 35.0f));
	REQUIRE(combo.isOpen());

	// Row 1 of the open list: the list starts at y=50 and is 26 pixels per row.
	click(combo, host, glm::fvec2(100.0f, 50.0f + 26.0f * 1.5f));

	CHECK(combo.currentIndex() == 1);
	CHECK(combo.captionText() == "Beta");
	CHECK_FALSE(combo.isOpen());
	CHECK_FALSE(host.isOpen());
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == 1);
}

TEST_CASE("A press outside the list dismisses it and reaches nothing else", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);
	combo.open();
	REQUIRE(host.isOpen());

	// The host consumes the press, so the scene never offers it to the combo or to the page.
	CHECK(host.onClick(glm::fvec2(350.0f, 500.0f), 0, 1, 1));
	CHECK_FALSE(host.isOpen());
	CHECK_FALSE(combo.isOpen());
	CHECK(combo.currentIndex() == 0);
}

TEST_CASE("The header's marker follows the list, however the list goes away", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);
	// A theme picks the marker from the state - down while closed, up while the list is down - so the
	// widget's job is to keep one bit honest through every way the list can close.
	CHECK_FALSE(combo.isOpen());
	CHECK_FALSE(combo.getFlag<WidgetStateFlag::Expanded>());

	combo.open();
	CHECK(combo.isOpen());
	CHECK(combo.getFlag<WidgetStateFlag::Expanded>());
	combo.close();
	CHECK_FALSE(combo.isOpen());
	CHECK_FALSE(combo.getFlag<WidgetStateFlag::Expanded>());

	// Committing a row is the normal path.
	combo.open();
	REQUIRE(host.isOpen());
	click(combo, host, glm::fvec2(20.0f, 60.0f));
	CHECK_FALSE(combo.isOpen());
	CHECK_FALSE(combo.getFlag<WidgetStateFlag::Expanded>());

	// A press outside, which is a dismissal rather than a selection.
	combo.open();
	REQUIRE(host.isOpen());
	CHECK(host.onClick(glm::fvec2(350.0f, 500.0f), 0, 1, 1));
	CHECK_FALSE(combo.isOpen());
	CHECK_FALSE(combo.getFlag<WidgetStateFlag::Expanded>());

	// And a host the *scene* closed, which knows nothing about this control: the combo must not go on
	// claiming it is open, or the marker points up over a list that is not there.
	combo.open();
	REQUIRE(host.isOpen());
	host.close();
	CHECK_FALSE(combo.isOpen());
}

TEST_CASE("Keys move the selection while closed, the list takes them while open", "[gui][combo]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 600.0f));
	ComboBox combo;
	configure(combo, host);

	KeyEvent down;
	down.code = KeyCode::Down;
	REQUIRE(combo.keyPress(down));
	CHECK(combo.currentIndex() == 1);
	KeyEvent end;
	end.code = KeyCode::End;
	REQUIRE(combo.keyPress(end));
	CHECK(combo.currentIndex() == 2);
	// Already at the last item: the key is still used, so it does not leak to a parent.
	CHECK(combo.keyPress(down));

	KeyEvent enter;
	enter.code = KeyCode::Enter;
	REQUIRE(combo.keyPress(enter));
	REQUIRE(combo.isOpen());
	// While open the list owns the keys: one step down moves the highlight, Enter commits it.
	CHECK(host.keyPress(down));
	CHECK(host.keyPress(enter));
	CHECK_FALSE(combo.isOpen());

}

namespace {

using namespace Lotte::Gui;

/** @brief Theme that dresses the header in a 14-pixel-band frame and nothing else. */
class HeaderTheme : public Theme {
public:
	std::string_view name() const override { return "HeaderTheme"; }
	std::optional<ThemeSkin> skin(ThemeElement element, WidgetState state) const override
	{
		(void)state;
		if (element != ThemeElement::ComboBox) {
			return std::nullopt;
		}
		ThemeSkin skin;
		skin.binding.texture = 12u;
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

/** @brief `HeaderTheme` plus a marker part, so the marker's own quad can be measured. */
class MarkerTheme : public HeaderTheme {
public:
	std::string_view name() const override { return "MarkerTheme"; }
	std::optional<ThemeSkin> skin(ThemeElement element, WidgetState state) const override
	{
		if (element != ThemeElement::ComboBoxArrow) {
			return HeaderTheme::skin(element, state);
		}
		ThemeSkin arrow;
		arrow.binding.texture = MarkerTexture;
		arrow.sourceSize = glm::fvec2(32.0f, 32.0f);
		return arrow;
	}
	/** @brief Texture the marker is bound to, so the test can pick its quad out of the frame's. */
	static constexpr std::uint32_t MarkerTexture = 13u;
};

/** @brief Renderer that records the textured quads. */
class RecordingRenderer : public GuiRenderer {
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

} // namespace

TEST_CASE("A themed combo keeps its caption inside the header frame", "[gui][combo]")
{
	// A 24-pixel header wearing 14-pixel bands leaves nothing for a 22-pixel caption, and a centred
	// layout put it straight on the border. The bands now yield to the line, and the caption is
	// placed with the same numbers the frame was drawn with.
	HeaderTheme theme;
	ComboBox combo;
	combo.setTheme(&theme);
	combo.setItems({ "640 x 480", "800 x 600" });
	combo.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(179.2f, 24.0f));

	std::vector<TextBlock> blocks;
	combo.setTextPainter([&blocks](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); });

	RecordingRenderer renderer;
	combo.render(renderer);

	REQUIRE(blocks.size() == 1);
	const TextBlock& block = blocks.front();
	const glm::fvec2 blockMin = glm::min(block.topLeft, block.bottomRight);
	const glm::fvec2 blockMax = glm::max(block.topLeft, block.bottomRight);

	// The header's quads: the last one is the central slice the caption has to live in. A 24-pixel
	// header cannot hold a 22-pixel line *and* two 14-pixel bands, so the bands collapse and only the
	// three columns (left, middle, right) are drawn.
	REQUIRE(renderer.texturedQuads.size() >= 3);
	const ColouredTexturedQuad& middle = renderer.texturedQuads.back();
	CHECK(blockMin.x >= middle.topLeft.x - 0.01f);
	CHECK(blockMin.y >= middle.topLeft.y - 0.01f);
	CHECK(blockMax.x <= middle.bottomRight.x + 0.01f);
	CHECK(blockMax.y <= middle.bottomRight.y + 0.01f);
	// One line tall, and the bands gave way to make that true.
	CHECK(blockMax.y - blockMin.y >= 22.0f);
	CHECK(middle.bottomRight.y - middle.topLeft.y >= 22.0f);
	CHECK(middle.topLeft.y < 14.0f);
}

TEST_CASE("The drop-down marker sits in the caption's strip, against the right band", "[gui][combo]")
{
	// Two separate mistakes put the marker where it had no business being. It was sized from the
	// whole rectangle instead of the strip the caption lives in, so it drew over the frame's rounded
	// corners; and it was placed with the caption's *text* inset, which is a much larger number, so
	// it floated in the middle of the field with a gap to the border it belongs to.
	MarkerTheme theme;
	ComboBox combo;
	combo.setTheme(&theme);
	combo.setItems({ "640 x 480" });
	combo.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(179.2f, 32.0f));

	std::vector<TextBlock> blocks;
	combo.setTextPainter([&blocks](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); });

	RecordingRenderer renderer;
	combo.render(renderer);

	REQUIRE(blocks.size() == 1);
	const TextBlock& block = blocks.front();
	const auto found = std::find_if(renderer.texturedQuads.begin(), renderer.texturedQuads.end(),
		[](const ColouredTexturedQuad& quad) {
			return quad.binding.texture == MarkerTheme::MarkerTexture;
		});
	REQUIRE(found != renderer.texturedQuads.end());
	const ColouredTexturedQuad& marker = *found;

	// One strip, measured once: the marker's top and bottom are the caption's top and bottom.
	CHECK(marker.topLeft.y == Catch::Approx(block.topLeft.y));
	CHECK(marker.bottomRight.y == Catch::Approx(block.bottomRight.y));
	// The marker's right edge is the band plus the style's air - and the caption stops exactly that
	// air to the *left* of the marker, so the two are placed from one number.
	CHECK(marker.bottomRight.x == Catch::Approx(179.2f - 14.0f - combo.comboBoxStyle().captionPadding));
	CHECK(marker.topLeft.x ==
		  Catch::Approx(block.bottomRight.x + combo.comboBoxStyle().captionPadding));
	// Square, because the tile is 32x32: the width is the height times the source's aspect ratio.
	CHECK(marker.bottomRight.x - marker.topLeft.x ==
		  Catch::Approx(marker.bottomRight.y - marker.topLeft.y));

	// Strictly inside the header, and anchored to its right end rather than floating in the middle.
	CHECK(marker.topLeft.y > 0.0f);
	CHECK(marker.bottomRight.y < 32.0f);
	CHECK(marker.bottomRight.x <= 179.2f);
	CHECK(marker.bottomRight.x > 179.2f * 0.75f);
}

TEST_CASE("A simple combo shows an inline list and selects from it", "[gui][combo][simple]")
{
	ComboBox combo({ "alpha", "beta" });
	ComboBoxStyle style = combo.comboBoxStyle();
	style.mode = ComboBoxMode::Simple;
	style.headerHeight = 30.0f;
	style.itemHeight = 20.0f;
	combo.setComboBoxStyle(style);
	combo.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 110.0f));
	CHECK(combo.mode() == ComboBoxMode::Simple);
	CHECK_FALSE(combo.isOpen());
	CHECK(combo.currentIndex() == -1);

	CHECK(combo.onClick(glm::fvec2(20.0f, 45.0f), 0, 1, 1));
	CHECK(combo.onClick(glm::fvec2(20.0f, 45.0f), 0, 0, 1));
	CHECK(combo.currentIndex() == 0);
	CHECK(combo.captionText() == "alpha");

	CHECK(combo.keyPress(KeyEvent { KeyCode::Down }));
	CHECK(combo.currentIndex() == 1);
	CHECK(combo.captionText() == "beta");
	CHECK_FALSE(combo.keyPress(KeyEvent { KeyCode::Enter })); // Simple does not open a pop-up.
}
