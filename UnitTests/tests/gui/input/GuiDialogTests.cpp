/**
 * @file GuiDialogTests.cpp
 * @brief `Dialog`: the result row, the close-on-result contract and the frame.
 *
 * A dialog has no arithmetic; what it has is a contract between a button and its integer result,
 * and a rule about what happens after the click. The tests pin that contract and the geometry the
 * buttons land on, because a row that overlaps the message or runs off the panel is the failure
 * mode a screenshot would show.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteDialog.hpp>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that only records quads, so the frame's panels are visible. */
class QuadRenderer : public GuiRenderer {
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

/** @brief Presses and releases a dialog at a window-space point. */
void click(Dialog& dialog, const glm::fvec2& point)
{
	const glm::fvec2 local = point - dialog.topLeft();
	REQUIRE(dialog.onClick(local, 0, 1, 1));
	REQUIRE(dialog.onClick(local, 0, 0, 1));
}

} // namespace

TEST_CASE("A dialog is closed until it is opened", "[gui][dialog]")
{
	Dialog dialog("Title", "Message");
	dialog.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 120.0f));
	CHECK(dialog.title() == "Title");
	CHECK(dialog.message() == "Message");
	CHECK_FALSE(dialog.isOpen());

	// A closed dialog neither draws nor reports a result.
	QuadRenderer renderer;
	dialog.render(renderer);
	CHECK(renderer.quads.empty());
	CHECK(dialog.lastResult() == Dialog::Rejected);

	dialog.open();
	CHECK(dialog.isOpen());
	dialog.render(renderer);
	CHECK_FALSE(renderer.quads.empty());
	dialog.close();
	CHECK_FALSE(dialog.isOpen());

	// The conventional results are 0 and 1; a confirm reports `Accepted` until told otherwise.
	CHECK(Dialog::Rejected == 0);
	CHECK(Dialog::Accepted == 1);
	CHECK(dialog.defaultResult() == Dialog::Accepted);
	dialog.setDefaultResult(Dialog::Rejected);
	CHECK(dialog.defaultResult() == Dialog::Rejected);
}

TEST_CASE("A dialog lays its buttons out in a centred row", "[gui][dialog]")
{
	Dialog dialog;
	dialog.setPosition(glm::fvec2(100.0f, 50.0f), glm::fvec2(400.0f, 250.0f));
	dialog.setMessage("Are you sure?");
	CHECK(dialog.addButton("OK", Dialog::Accepted) == 0);
	CHECK(dialog.addButton("Cancel", Dialog::Rejected) == 1);
	dialog.open();

	const DialogStyle& style = dialog.dialogStyle();
	Button* ok = dialog.button(0);
	Button* cancel = dialog.button(1);
	REQUIRE(ok != nullptr);
	REQUIRE(cancel != nullptr);
	CHECK(dialog.button(2) == nullptr);

	// Same row, same height, one gap apart, and the pair sits centred in the panel.
	CHECK(ok->topLeft().y == Catch::Approx(cancel->topLeft().y));
	CHECK(ok->size().y == Catch::Approx(style.buttonHeight));
	CHECK(cancel->topLeft().x == Catch::Approx(ok->bottomRight().x + style.buttonGap));
	CHECK(ok->topLeft().x - 100.0f == Catch::Approx(400.0f - cancel->bottomRight().x));
	// The row is inside the panel, above the bottom edge by the padding.
	CHECK(cancel->bottomRight().y == Catch::Approx(250.0f - style.padding));
	// The message ends above the row it must not overlap.
	CHECK(dialog.messageLabel().bottomRight().y <= ok->topLeft().y);
	CHECK(dialog.messageLabel().topLeft().x == Catch::Approx(100.0f + style.padding));
}

TEST_CASE("A dialog reports its button's result and closes", "[gui][dialog]")
{
	Dialog dialog;
	dialog.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	dialog.addButton("OK", Dialog::Accepted);
	dialog.addButton("Cancel", Dialog::Rejected);
	dialog.open();
	std::vector<int> reported;
	dialog.finished.connect([&reported](Dialog*, int result) { reported.push_back(result); });

	// A click on the cancel button reports 0 and closes the dialog by default.
	Button* cancel = dialog.button(1);
	click(dialog, (cancel->topLeft() + cancel->bottomRight()) * 0.5f);
	CHECK(dialog.lastResult() == Dialog::Rejected);
	REQUIRE(reported.size() == 1);
	CHECK(reported[0] == Dialog::Rejected);
	CHECK_FALSE(dialog.isOpen());

	// With `closesOnResult` off the dialog stays up, which is what a validation failure needs.
	dialog.setClosesOnResult(false);
	dialog.open();
	Button* ok = dialog.button(0);
	click(dialog, (ok->topLeft() + ok->bottomRight()) * 0.5f);
	CHECK(dialog.lastResult() == Dialog::Accepted);
	CHECK(reported.size() == 2);
	CHECK(dialog.isOpen());

	// A click on the frame itself is consumed, not reported and not closing anything.
	click(dialog, glm::fvec2(150.0f, 100.0f));
	CHECK(reported.size() == 2);
	CHECK(dialog.isOpen());
}
TEST_CASE("A dialog only routes clicks to its visible buttons", "[gui][dialog]")
{
	Dialog dialog;
	dialog.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 120.0f));
	dialog.addButton("Yes", Dialog::Accepted);
	dialog.open();
	Button* yes = dialog.button(0);
	REQUIRE(yes != nullptr);
	const glm::fvec2 centre = (yes->topLeft() + yes->bottomRight()) * 0.5f;

	// A closed dialog swallows the click instead of forwarding it.
	dialog.close();
	CHECK(dialog.onClick(centre, 0, 1, 1));
	CHECK_FALSE(yes->isDown());

	// An open but disabled dialog does the same.
	dialog.open();
	dialog.setFlag(false, WidgetStateFlag::Enabled);
	CHECK(dialog.onClick(centre, 0, 1, 1));
	CHECK_FALSE(yes->isDown());

	// Hover reaches the button only while the dialog is shown.
	dialog.setFlag(true, WidgetStateFlag::Enabled);
	dialog.close();
	dialog.onPointerMove(centre);
	CHECK_FALSE(yes->isHovered());
	dialog.open();
	dialog.onPointerMove(centre);
	CHECK(yes->isHovered());

	// Clearing the row removes the buttons.
	dialog.clearButtons();
	CHECK(dialog.buttonCount() == 0);
	CHECK(dialog.button(0) == nullptr);
}


