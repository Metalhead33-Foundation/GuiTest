/**
 * @file GuiSlicedControlTests.cpp
 * @brief Controls that used to bypass `drawSkin`: their themed parts still expand as nine-slices.
 *
 * The low-level skin tests prove the slicer, and these prove that the controls actually call it for
 * the skins they own. Each theme below returns a sliced skin only for the element under test, so the
 * textured quad count is unambiguous.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Controls/LteDial.hpp>
#include <Lotte/Gui/Controls/LteProgressBar.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

namespace {

using namespace Lotte::Gui;

class CountRenderer : public GuiRenderer {
public:
	int textured = 0;
	void render(const ColouredQuad&) override {}
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad&) override { ++textured; }
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

class OnePartTheme : public Theme {
public:
	explicit OnePartTheme(ThemeElement wanted) : element(wanted) {}
	std::string_view name() const override { return "OnePartTheme"; }
	std::optional<ThemeSkin> skin(ThemeElement requested, WidgetState) const override
	{
		if (requested != element) {
			return std::nullopt;
		}
		ThemeSkin skin;
		skin.binding.texture = 41u;
		skin.sourceSize = glm::fvec2(64.0f, 64.0f);
		skin.slice = ThemeSlice { 3.0f, 3.0f, 3.0f, 3.0f };
		return skin;
	}
	Lotte::Text::TextAttributes textStyle(ThemeTextRole, WidgetState) const override { return {}; }
	ThemeMetrics metrics(ThemeElement) const override { return {}; }

private:
	ThemeElement element;
};

} // namespace

TEST_CASE("A sliced dial face is drawn through the shared nine-slicer", "[gui][skin][dial]")
{
	OnePartTheme theme(ThemeElement::Dial);
	Dial dial;
	dial.setPosition(glm::fvec2(0.0f), glm::fvec2(100.0f, 100.0f));
	dial.setTheme(&theme);
	CountRenderer renderer;
	dial.render(renderer);
	CHECK(renderer.textured == 9);
}

TEST_CASE("A sliced progress fill is drawn through the shared nine-slicer", "[gui][skin][progress]")
{
	OnePartTheme theme(ThemeElement::ProgressFill);
	ProgressBar bar;
	bar.setPosition(glm::fvec2(0.0f), glm::fvec2(100.0f, 20.0f));
	bar.setValue(1.0f);
	bar.setTheme(&theme);
	CountRenderer renderer;
	bar.render(renderer);
	CHECK(renderer.textured == 9);
}

TEST_CASE("A sliced slider thumb is drawn through the shared nine-slicer", "[gui][skin][slider]")
{
	OnePartTheme theme(ThemeElement::SliderThumb);
	Slider slider;
	slider.setPosition(glm::fvec2(0.0f), glm::fvec2(100.0f, 20.0f));
	slider.setTheme(&theme);
	CountRenderer renderer;
	slider.render(renderer);
	CHECK(renderer.textured == 9);
}

TEST_CASE("A sliced radio glyph is drawn through the shared nine-slicer", "[gui][skin][radio]")
{
	OnePartTheme theme(ThemeElement::RadioButton);
	RadioButton radio;
	radio.setCaptionText("");
	radio.setPosition(glm::fvec2(0.0f), glm::fvec2(40.0f, 24.0f));
	radio.setTheme(&theme, ThemeElement::RadioButton);
	CountRenderer renderer;
	radio.render(renderer);
	CHECK(renderer.textured == 9);
}
