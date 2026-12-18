/**
 * @file GuiFocusTests.cpp
 * @brief `FocusRouter`: who has the keyboard, in what order Tab visits people, and what Enter does.
 *
 * Focus is the one piece of a GUI that cannot be tested by looking at a widget: every rule is about
 * the *set* of widgets - one of them is focused, some of them are skippable, the last one wraps to
 * the first or does not - so the tests build small trees and ask the router, which is a pure
 * function of them.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteControlPaint.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief A widget that records what the router asked of it and can pretend to be anything. */
class Probe : public Widget {
public:
	explicit Probe(bool canSelect = true, int index = 0)
	{
		// The base says "not selectable" and starts enabled-neutral, like every widget here, so a probe
		// has to say both explicitly.
		setFlag<WidgetStateFlag::Enabled>(true);
		isSelectable = canSelect;
		setTabIndex(index);
	}
	bool selectable() const noexcept override { return isSelectable; }
	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override { return true; }
	void render(GuiRenderer&) override {}
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator& iterator) const override { (void)iterator; }
	bool activate() override
	{
		++activations;
		return takesActivation;
	}
	bool keyPress(const KeyEvent& event) override
	{
		if (takesKeys && event.code == KeyCode::Down) {
			++keys;
			return true;
		}
		return false;
	}
	void timedUpdate(float) override {}

	bool isSelectable = true;
	bool takesActivation = true;
	bool takesKeys = false;
	int activations = 0;
	int keys = 0;
};

/** @brief A container that yields children in the order it was given. */
class Group : public Widget {
public:
	Group() { setFlag<WidgetStateFlag::Enabled>(true); }
	bool selectable() const noexcept override { return canFocus; }
	void setChildren(std::vector<Widget*> value) { children = std::move(value); }
	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override { return false; }
	void render(GuiRenderer&) override {}
	void iterateOverChildren(const ChildIterator& iterator) override
	{
		for (Widget* child : children) {
			iterator(*child);
		}
	}
	void iterateOverChildren(const ConstChildIterator& iterator) const override
	{
		for (Widget* child : children) {
			iterator(*child);
		}
	}
	void timedUpdate(float) override {}

	std::vector<Widget*> children;
	bool canFocus = true;
};

/** @brief Renderer that records quads, so the focus ring can be measured. */
class QuadCounter : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	void render(const ColouredQuad& target) override { quads.push_back(target); }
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

/// @brief Places a widget where the ring has something to work with.
void place(Widget& widget, float x, float y, float width, float height)
{
	widget.setPosition(glm::fvec2(x, y), glm::fvec2(x + width, y + height));
}

TEST_CASE("Tab visits the widgets in tab order and skips the ones that opt out", "[gui][focus]")
{
	Probe first;
	Probe skipped;
	// A widget can stay selectable and still be stepped over, which is how a control that only wants
	// programmatic focus is expressed.
	skipped.setTabStop(false);
	Probe hidden;
	hidden.setHidden(true);
	Probe off(false);

	FocusRouter router;
	router.setRoots({ &first, &skipped, &hidden, &off });

	// Nothing focused: the first Tab lands on the first widget of the chain.
	REQUIRE(router.focused() == nullptr);
	CHECK(router.focusNext(true));
	CHECK(router.focused() == &first);
	// The chain has one widget: Tab has nowhere to go, and still counts as *used* - a widget must
	// never receive the key that is supposed to leave it.
	CHECK(router.focusNext(true));
	CHECK(router.focused() == &first);

	// Enabled and visible are the instance's half of the answer: a disabled button is still a button,
	// it is just not a Tab stop right now.
	first.setFlag(false, WidgetStateFlag::Enabled);
	CHECK_FALSE(router.focusNext(true));
	CHECK(router.chain().empty());
}

TEST_CASE("An explicit tab index wins, and ties keep the order the container yielded", "[gui][focus]")
{
	Probe late(true, 5);
	Probe early(true, -5);
	Probe tieA;
	Probe tieB;

	FocusRouter router;
	router.setRoots({ &late, &early, &tieA, &tieB });
	const FocusRouter::Roots chain = router.chain();
	REQUIRE(chain.size() == 4);
	CHECK(chain[0] == &early);
	CHECK(chain[1] == &tieA);
	CHECK(chain[2] == &tieB);
	CHECK(chain[3] == &late);
}

TEST_CASE("A container hands the chain its children after itself", "[gui][focus]")
{
	Probe page;
	Probe inside;
	Probe after;

	Group group;
	place(group, 0.0f, 0.0f, 100.0f, 100.0f);
	group.setChildren({ &inside });

	FocusRouter router;
	router.setRoots({ &page, &group, &after });
	const FocusRouter::Roots chain = router.chain();
	REQUIRE(chain.size() == 4);
	CHECK(chain[0] == &page);
	CHECK(chain[1] == &group);
	CHECK(chain[2] == &inside);
	CHECK(chain[3] == &after);

	// A hidden container takes its subtree with it: a field on a page that is not shown is not a Tab
	// stop, whatever the field itself believes.
	group.setHidden(true);
	const FocusRouter::Roots visible = router.chain();
	REQUIRE(visible.size() == 2);
	CHECK(visible[0] == &page);
	CHECK(visible[1] == &after);
}


TEST_CASE("Only one widget is focused, and the router says which", "[gui][focus]")
{
	Probe first;
	Probe second;
	FocusRouter router;
	router.setRoots({ &first, &second });

	int moves = 0;
	router.focusChanged.connect([&moves](Widget*, Widget*) { ++moves; });

	REQUIRE(router.setFocus(&second));
	CHECK(second.hasFocus());
	CHECK_FALSE(first.hasFocus());
	CHECK(router.hasFocus(&second));
	CHECK(second.state() != 0u);

	// Moving the focus takes the bit away from the previous widget: two widgets believing they are
	// focused is the bug this whole object exists to prevent.
	REQUIRE(router.setFocus(&first));
	CHECK(first.hasFocus());
	CHECK_FALSE(second.hasFocus());

	router.clearFocus();
	CHECK_FALSE(first.hasFocus());
	CHECK_FALSE(second.hasFocus());
	CHECK(router.focused() == nullptr);
	CHECK(moves == 3);

	// A widget that is not on the chain cannot take the focus, and asking must not *lose* the one
	// that is there.
	Probe stranger;
	REQUIRE(router.setFocus(&second));
	CHECK_FALSE(router.setFocus(&stranger));
	CHECK(router.focused() == &second);

	// Taking the widget out of the scene must not leave the router pointing at it.
	router.setRoots({ &first });
	CHECK(router.focused() == nullptr);
	CHECK_FALSE(second.hasFocus());
}

TEST_CASE("Tab wraps only when it is allowed to", "[gui][focus]")
{
	Probe first;
	Probe second;
	FocusRouter router;
	router.setRoots({ &first, &second });

	REQUIRE(router.focusNext(true));
	CHECK(router.focused() == &first);
	REQUIRE(router.focusNext(true));
	CHECK(router.focused() == &second);
	// Last widget: no wrap, so nothing happens - the caller decides whether the page is a loop.
	CHECK_FALSE(router.focusNext(true, false));
	CHECK(router.focused() == &second);
	REQUIRE(router.focusNext(true, true));
	CHECK(router.focused() == &first);
	// Backwards the same way.
	REQUIRE(router.focusNext(false));
	CHECK(router.focused() == &second);
	REQUIRE(router.focusNext(false));
	CHECK(router.focused() == &first);
}

TEST_CASE("Tab is a dialog key; Enter and Space are the widget's first refusal", "[gui][focus]")
{
	Probe widget;
	FocusRouter router;
	router.setRoots({ &widget });
	REQUIRE(router.focusNext(true));

	KeyEvent tab;
	tab.code = KeyCode::Tab;
	CHECK(router.keyPress(tab));
	CHECK(router.focused() == &widget);
	// Shift+Tab goes the other way, and on a chain of one it wraps onto the same widget.
	tab.modifiers = static_cast<KeyModifiers>(KeyModifier::Shift);
	CHECK(router.keyPress(tab));

	KeyEvent space;
	space.code = KeyCode::Space;
	CHECK(router.keyPress(space));
	CHECK(widget.activations == 1);

	KeyEvent enter;
	enter.code = KeyCode::Enter;
	CHECK(router.keyPress(enter));
	CHECK(widget.activations == 2);

	// A widget that answers a key itself keeps it, and the activation fallback never runs.
	widget.takesKeys = true;
	KeyEvent down;
	down.code = KeyCode::Down;
	CHECK(router.keyPress(down));
	CHECK(widget.keys == 1);
	CHECK(widget.activations == 2);

	// Nobody wanted it and nobody activated: the key is nobody's, so the scene may still have it.
	widget.takesKeys = false;
	widget.takesActivation = false;
	KeyEvent left;
	left.code = KeyCode::Left;
	CHECK_FALSE(router.keyPress(left));

	// A release is not a press, so it activates nothing.
	KeyEvent release = space;
	release.pressed = false;
	CHECK_FALSE(router.keyPress(release));
	CHECK(widget.activations == 2);
}

TEST_CASE("The focus ring is a dotted frame inside the widget", "[gui][controlpaint]")
{
	// 60 wide, 40 tall, inset 4, dashes of 4: the ring is 52 by 32 with a mark every 8 pixels.
	QuadCounter renderer;
	drawFocusRing(renderer, glm::fvec2(0.0f, 0.0f), glm::fvec2(60.0f, 40.0f),
				  glm::fvec4(1.0f), 4.0f, 4.0f);
	REQUIRE_FALSE(renderer.quads.empty());

	std::size_t horizontal = 0;
	std::size_t vertical = 0;
	for (const ColouredQuad& quad : renderer.quads) {
		// Every dash is inside the ring's rectangle: a ring that pokes out of the widget is a border.
		CHECK(quad.topLeft.x >= 4.0f - 0.01f);
		CHECK(quad.topLeft.y >= 4.0f - 0.01f);
		CHECK(quad.bottomRight.x <= 56.0f + 0.01f);
		CHECK(quad.bottomRight.y <= 36.0f + 0.01f);
		const float width = quad.bottomRight.x - quad.topLeft.x;
		const float height = quad.bottomRight.y - quad.topLeft.y;
		if (width > height) {
			++horizontal;
			CHECK(height == Catch::Approx(1.0f));
		} else {
			++vertical;
			CHECK(width == Catch::Approx(1.0f));
		}
	}
	// Two edges of 52 with a mark every 8: 7 each, the last one clipped short. Two of 32: 5 and 4 -
	// one edge starts with a mark, the other with a gap, which is what keeps the corners from
	// doubling up.
	CHECK(horizontal == 14);
	CHECK(vertical == 9);

	// A widget smaller than the inset draws nothing rather than drawing outside itself.
	QuadCounter tiny;
	drawFocusRing(tiny, glm::fvec2(0.0f, 0.0f), glm::fvec2(5.0f, 5.0f), glm::fvec4(1.0f), 4.0f, 4.0f);
	CHECK(tiny.quads.empty());
}

namespace {

/** @brief A probe that shows no ring: a field with a caret reads focus from the caret instead. */
class NoRing : public Probe {
public:
	bool wantsFocusRing() const noexcept override { return false; }
};

} // namespace

TEST_CASE("The focus ring is off unless a run asks for it", "[gui][focus]")
{
// The ring is a debugging aid drawn over any art, so a default render must not have it: a game
// whose buttons are wrapped in a dotted frame looks like an inspector, not a game.
CHECK_FALSE(focusRingEnabled());

class Scope
{
public:
explicit Scope(bool enabled) { setFocusRingEnabled(enabled); }
~Scope() { setFocusRingEnabled(false); }
};

Probe ringed;
place(ringed, 10.0f, 10.0f, 60.0f, 40.0f);
FocusRouter router;
router.setRoots({ &ringed });
REQUIRE(router.focusNext(true));

// Focused, and nothing is drawn while the switch is off.
QuadCounter off;
router.renderFocusRing(off);
CHECK(off.quads.empty());

Scope enabled(true);
CHECK(focusRingEnabled());
QuadCounter on;
router.renderFocusRing(on);
CHECK_FALSE(on.quads.empty());

// The widget's own answer still gates it: a field with a caret shows focus already.
	NoRing quiet;
	place(quiet, 0.0f, 0.0f, 60.0f, 40.0f);
	FocusRouter second;
	second.setRoots({ &quiet });
	REQUIRE(second.focusNext(true));
	QuadCounter quietRenderer;
	second.renderFocusRing(quietRenderer);
	CHECK(quietRenderer.quads.empty());
}

} // namespace
