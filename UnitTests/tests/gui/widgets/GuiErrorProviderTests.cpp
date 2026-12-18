/**
 * @file GuiErrorProviderTests.cpp
 * @brief `ErrorProvider`: registry, accessibility state, decoration pass and the error tooltip.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Access/LteAccessible.hpp>
#include <Lotte/Gui/Controls/LteErrorProvider.hpp>
#include <Lotte/Gui/Controls/LteGrid.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Controls/LteToolTip.hpp>
#include <Lotte/Gui/Core/LteLayoutPanel.hpp>
#include <Lotte/Gui/Core/LteThemeColorScheme.hpp>
#include <Lotte/Gui/Core/LteThemeContrast.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that records coloured quads. */
class QuadRecorder : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	void render(const ColouredQuad& quad) override { quads.push_back(quad); }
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

/** @brief Eight pixels per byte and sixteen per line. */
glm::fvec2 eightBySixteen(const std::string& text, const Lotte::Text::TextAttributes&)
{
	return glm::fvec2(float(text.size()) * 8.0f, 16.0f);
}

/** @brief A tooltip with short, deterministic delays. */
void configure(ToolTip& tip)
{
	ToolTipStyle style;
	style.initialDelay = 0.5f;
	style.autoPopDelay = 2.0f;
	style.reshowDelay = 0.1f;
	style.frameWidth = 1.0f;
	tip.setToolTipStyle(style);
	tip.setTextMeasurer(eightBySixteen);
	tip.setBounds(glm::fvec2(0.0f), glm::fvec2(800.0f, 600.0f));
}

/** @brief A tiny editable table for the grid refusal check. */
class TestTable : public AbstractTableModel {
public:
	TestTable() : AbstractTableModel(1) {}
	int rowCount(const ItemIndex& parent = {}) const override { return parent.isValid() ? 0 : 1; }
	ItemData data(const ItemIndex& index, ItemRole role) const override
	{
		if (role != ItemRole::Display && role != ItemRole::Edit) {
			return {};
		}
		return index.isValid() && index.column() == 0 ? ItemData("1") : ItemData();
	}
	ItemFlags flags(const ItemIndex& index) const override
	{
		return index.isValid() ? (ItemFlag::Selectable | ItemFlag::Enabled | ItemFlag::Editable) : 0u;
	}
};

} // namespace

TEST_CASE("The error provider records states and notifies once per change", "[gui][error]")
{
	TextInput first;
	TextInput second;
	TextInput third;
	ErrorProvider provider;
	std::vector<std::pair<Widget*, bool>> events;
	provider.errorChanged.connect([&events](Widget* widget, bool hasError) {
		events.emplace_back(widget, hasError);
	});

	CHECK_FALSE(provider.hasErrors());
	CHECK(provider.errorCount() == 0);
	CHECK(provider.errors().empty());

	provider.setError(first, "required");
	CHECK(provider.hasErrors());
	CHECK(provider.tracks(first));
	CHECK(provider.errorCount() == 1);
	CHECK(first.hasError());
	CHECK(first.errorText() == "required");
	CHECK(provider.errorText(first) == "required");
	REQUIRE(events.size() == 1);
	CHECK(events[0].first == &first);
	CHECK(events[0].second);

	// The same message again changes nothing and emits nothing.
	provider.setError(first, "required");
	CHECK(events.size() == 1);

	provider.setError(first, "too short");
	CHECK(first.errorText() == "too short");
	REQUIRE(events.size() == 2);
	CHECK(provider.errors().size() == 1);
	CHECK(provider.errors()[0].widget == &first);
	CHECK(provider.errors()[0].message == "too short");

	// An empty message clears instead of setting an empty error.
	provider.setError(second, "");
	CHECK_FALSE(second.hasError());
	CHECK_FALSE(provider.tracks(second));
	CHECK(events.size() == 2);

	provider.clearError(first);
	CHECK_FALSE(first.hasError());
	CHECK_FALSE(provider.hasErrors());
	REQUIRE(events.size() == 3);
	CHECK_FALSE(events[2].second);
	provider.clearError(first);
	CHECK(events.size() == 3);

	// A message the widget already carried is adopted by the first setError.
	third.setErrorText("own rule");
	provider.setError(third, "own rule");
	CHECK(provider.tracks(third));
	REQUIRE(events.size() == 4);
	CHECK(events[3].first == &third);
	CHECK(events[3].second);

	provider.setError(second, "second");
	CHECK(provider.errorCount() == 2);
	const std::size_t beforeClear = events.size();
	provider.clear();
	CHECK_FALSE(provider.hasErrors());
	CHECK_FALSE(second.hasError());
	CHECK_FALSE(third.hasError());
	CHECK(events.size() == beforeClear + 2);

	CHECK(std::string(errorIndicatorSideName(ErrorIndicatorSide::Left)) == "left");
	ErrorIndicatorSide side = ErrorIndicatorSide::Right;
	CHECK(parseErrorIndicatorSide("left", side));
	CHECK(side == ErrorIndicatorSide::Left);
	CHECK_FALSE(parseErrorIndicatorSide("sideways", side));
	CHECK(side == ErrorIndicatorSide::Right);
}

TEST_CASE("An invalid widget is marked in the accessibility tree with its message", "[gui][error]")
{
	auto panel = std::make_shared<LayoutPanel>();
	panel->setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	auto input = std::make_shared<TextInput>();
	input->setText("x");
	panel->addChild(input);

	ErrorProvider provider;
	provider.setError(*input, "must be a number");
	CHECK(std::string(accessibleStateName(AccessibleStateFlag::Invalid)) == "invalid");

	const AccessibleInfo info = input->accessibleInfo();
	CHECK(hasAccessibleState(info.states, AccessibleStateFlag::Invalid));
	CHECK(info.errorText == "must be a number");

	const AccessibleNode tree = buildAccessibleTree(*panel);
	const AccessibleNode* node = findAccessibleNode(tree, AccessibleNodeRef { input.get(), -1, -1 });
	REQUIRE(node != nullptr);
	CHECK(hasAccessibleState(node->states, AccessibleStateFlag::Invalid));
	CHECK(node->errorText == "must be a number");
	CHECK(node->role == AccessibleRole::TextInput);

	provider.clearError(*input);
	const AccessibleInfo cleared = input->accessibleInfo();
	CHECK_FALSE(hasAccessibleState(cleared.states, AccessibleStateFlag::Invalid));
	CHECK(cleared.errorText.empty());
}

TEST_CASE("A grid reports a refused commit as an invalid node", "[gui][error]")
{
	auto model = std::make_shared<TestTable>();
	Grid grid;
	grid.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 120.0f));
	grid.setModel(model);
	grid.setCellValidator([](const ItemIndex&, const std::string& value, std::string* error) {
		if (value == "7") {
			return true;
		}
		if (error != nullptr) {
			*error = "must be 7";
		}
		return false;
	});
	grid.setCurrentCell(0, 0);
	CHECK(grid.beginEdit());
	grid.insertText("x");
	CHECK_FALSE(grid.commitEdit());
	CHECK(grid.lastEditError() == "must be 7");

	const AccessibleInfo info = grid.accessibleInfo();
	CHECK(hasAccessibleState(info.states, AccessibleStateFlag::Invalid));
	CHECK(info.errorText == "must be 7");
	const AccessibleNode tree = buildAccessibleTree(grid);
	CHECK(hasAccessibleState(tree.states, AccessibleStateFlag::Invalid));
	CHECK(tree.errorText == "must be 7");

	grid.cancelEdit();
	CHECK_FALSE(hasAccessibleState(grid.accessibleInfo().states, AccessibleStateFlag::Invalid));
}

TEST_CASE("The decoration pass draws a badge and underline for visible invalid widgets", "[gui][error]")
{
	TextInput field;
	field.setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(110.0f, 50.0f));
	ErrorProvider provider;
	provider.setError(field, "bad");

	// Default style: 14 px badge, 3 px gap, 2 px underline, right side.
	CHECK(provider.badgeTopLeft(field) == glm::fvec2(113.0f, 28.0f));
	QuadRecorder recorder;
	provider.render(recorder);
	REQUIRE(recorder.quads.size() == 4);
	// Underline first: full width along the bottom inside edge.
	CHECK(recorder.quads[0].topLeft == glm::fvec2(10.0f, 48.0f));
	CHECK(recorder.quads[0].bottomRight == glm::fvec2(110.0f, 50.0f));
	// Then the badge square and its two mark strokes.
	CHECK(recorder.quads[1].topLeft == glm::fvec2(113.0f, 28.0f));
	CHECK(recorder.quads[1].bottomRight == glm::fvec2(127.0f, 42.0f));
	CHECK(recorder.quads[1].colour == provider.providerStyle().indicator);
	CHECK(recorder.quads[2].colour == provider.providerStyle().mark);
	CHECK(recorder.quads[3].colour == provider.providerStyle().mark);

	// The badge follows the side the style asks for.
	ErrorProviderStyle style = provider.providerStyle();
	style.side = ErrorIndicatorSide::Left;
	provider.setStyle(style);
	CHECK(provider.badgeTopLeft(field) == glm::fvec2(-7.0f, 28.0f));

	// A hidden widget draws nothing.
	field.setHidden(true);
	QuadRecorder hidden;
	provider.render(hidden);
	CHECK(hidden.quads.empty());
	field.setHidden(false);

	// Style switches remove strokes instead of drawing degenerate quads.
	style.side = ErrorIndicatorSide::Right;
	style.underline = false;
	provider.setStyle(style);
	QuadRecorder noUnderline;
	provider.render(noUnderline);
	CHECK(noUnderline.quads.size() == 3);
	style.badgeSize = 0.0f;
	style.underline = true;
	provider.setStyle(style);
	QuadRecorder underlineOnly;
	provider.render(underlineOnly);
	CHECK(underlineOnly.quads.size() == 1);

	// The token hook adopts the appearance's error colour.
	const ThemeColourTokens tokens = themeColourTokens(ThemeAppearance { ThemeColorMode::Dark, false });
	provider.applyColourTokens(tokens);
	CHECK(provider.providerStyle().indicator == tokens.error);
}

TEST_CASE("A tooltip shows the error message in place of the widget's hint", "[gui][error]")
{
	ToolTip tip;
	configure(tip);
	Label target("target");
	target.setPosition(glm::fvec2(100.0f, 100.0f), glm::fvec2(200.0f, 140.0f));
	target.setToolTip("hint");
	target.setErrorText("required");

	tip.hover(&target);
	tip.tick(0.3f);
	tip.tick(0.3f);
	REQUIRE(tip.isShown());
	CHECK(tip.text() == "required");

	// A widget with only an error message still has a hint.
	Label bare("bare");
	bare.setPosition(glm::fvec2(100.0f, 200.0f), glm::fvec2(200.0f, 240.0f));
	bare.setErrorText("broken");
	tip.hide();
	tip.hover(&bare);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK(tip.text() == "broken");

	// Once the error clears the regular hint returns.
	target.clearErrorText();
	tip.hide();
	tip.hover(&target);
	tip.tick(0.6f);
	REQUIRE(tip.isShown());
	CHECK(tip.text() == "hint");
}

TEST_CASE("Error colour tokens meet the contrast floor in every appearance", "[gui][error]")
{
	const std::vector<ThemeAppearance> appearances = {
		ThemeAppearance { ThemeColorMode::Classic, false },
		ThemeAppearance { ThemeColorMode::Dark, false },
		ThemeAppearance { ThemeColorMode::Classic, true },
		ThemeAppearance { ThemeColorMode::Dark, true },
	};
	for (const ThemeAppearance& appearance : appearances) {
		const ThemeColourTokens tokens = themeColourTokens(appearance);
		CHECK(contrastRatio(tokens.error, tokens.surface) >= 4.5f);
		CHECK(contrastRatio(tokens.error, tokens.background) >= 4.5f);
	}
}
