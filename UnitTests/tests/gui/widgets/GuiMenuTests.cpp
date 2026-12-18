/**
 * @file GuiMenuTests.cpp
 * @brief Menus, submenus and the pop-up stack they live on.
 *
 * A menu breaks the single-popup assumption, so the first tests are about the host: two levels,
 * Escape closing one at a time, and an outside press that dismisses the whole stack while telling
 * the bar where it landed. Then the menu's own arithmetic (rows, separators, submenu markers),
 * its keyboard and pointer behaviour, and finally the bar that opens it.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Lotte/Gui/Controls/LteMenuMergeCoordinator.hpp>
#include <Lotte/Gui/Controls/LteMenuCommandRouter.hpp>
#include <Lotte/Gui/Controls/LtePopupHost.hpp>
#include <Lotte/Text/LteUtf.hpp>
#include <glm/glm.hpp>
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

/** @brief Every code point is eight pixels wide and one line is sixteen tall. */
glm::fvec2 eightBySixteen(const std::string& text, const Lotte::Text::TextAttributes&)
{
	return glm::fvec2(float(Lotte::Text::decodeUtf8(text).size()) * 8.0f, 16.0f);
}

/** @brief Places a widget on a fixed rectangle. */
void place(Widget& widget, float left, float top, float right, float bottom)
{
	widget.setPosition(glm::fvec2(left, top), glm::fvec2(right, bottom));
}

/** @brief A key press with no modifiers. */
KeyEvent key(KeyCode code)
{
	KeyEvent event;
	event.code = code;
	return event;
}

/** @brief Alt+<letter>, the chord a backend reports for a mnemonic. */
KeyEvent altKey(char32_t letter)
{
	KeyEvent event;
	event.code = KeyCode::Unknown;
	event.character = letter;
	event.modifiers = static_cast<KeyModifiers>(KeyModifier::Alt);
	return event;
}

} // namespace

TEST_CASE("A pop-up host keeps a stack, and Escape peels one level at a time",
		  "[gui][menu][popup]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	auto base = std::make_shared<Label>();
	place(*base, 10.0f, 10.0f, 110.0f, 50.0f);
	auto child = std::make_shared<Label>();
	place(*child, 110.0f, 18.0f, 210.0f, 58.0f);

	std::vector<Widget*> closed;
	int dismissals = 0;
	glm::fvec2 dismissPoint(-1.0f);
	host.levelClosed.connect([&closed](Widget* widget) { closed.push_back(widget); });
	host.dismissed.connect([&dismissals] { ++dismissals; });
	host.dismissedAt.connect([&dismissPoint](glm::fvec2 point) { dismissPoint = point; });

	host.open(base);
	host.push(child);
	CHECK(host.depth() == 2);
	CHECK(host.content() == child.get());
	CHECK(host.widgetAt(glm::fvec2(20.0f, 20.0f)) == base.get());
	// The submenu overlaps its parent's edge; the topmost level owns the press.
	CHECK(host.widgetAt(glm::fvec2(115.0f, 30.0f)) == child.get());

	// A release outside does not dismiss: the press is the decision, and the release belongs to the
	// level the press reached even when the pointer has left it.
	(void)host.onClick(glm::fvec2(120.0f, 30.0f), 0, 1, 1);
	(void)host.onClick(glm::fvec2(300.0f, 200.0f), 0, 0, 1);
	CHECK(host.depth() == 2);
	CHECK(dismissals == 0);

	// Escape closes the child and leaves the parent; the last Escape dismisses the stack.
	CHECK(host.keyPress(key(KeyCode::Escape)));
	CHECK(host.depth() == 1);
	CHECK(host.content() == base.get());
	CHECK(dismissals == 0);
	REQUIRE(closed.size() == 1);
	CHECK(closed[0] == child.get());
	CHECK(host.keyPress(key(KeyCode::Escape)));
	CHECK_FALSE(host.isOpen());
	CHECK(dismissals == 1);
	REQUIRE(closed.size() == 2);
	CHECK(closed[1] == base.get());

	// Tab leaves every level at once and hands the key back.
	closed.clear();
	dismissals = 0;
	host.open(base);
	host.push(child);
	CHECK_FALSE(host.keyPress(key(KeyCode::Tab)));
	CHECK_FALSE(host.isOpen());
	CHECK(dismissals == 1);
	CHECK(closed.size() == 2);

	// A press outside *every* level reports where it landed and then dismisses the stack.
	closed.clear();
	dismissals = 0;
	host.open(base);
	host.push(child);
	CHECK(host.onClick(glm::fvec2(300.0f, 200.0f), 0, 1, 1));
	CHECK_FALSE(host.isOpen());
	CHECK(dismissals == 1);
	CHECK(dismissPoint == glm::fvec2(300.0f, 200.0f));
	CHECK(closed.size() == 2);

	// Replacing the stack reports the removed levels but is not a dismissal: the caller took the
	// surface over.
	closed.clear();
	dismissals = 0;
	host.open(base);
	host.push(child);
	host.open(child);
	CHECK(host.depth() == 1);
	CHECK(closed.size() == 2);
	CHECK(dismissals == 0);
	CHECK(host.closeContent(base.get()) == false);
	CHECK(host.closeContent(child.get()) == true);
	CHECK_FALSE(host.isOpen());
}

TEST_CASE("A menu sizes itself from its items and lays its rows out inside the frame",
		  "[gui][menu]")
{
	Menu menu;
	menu.setTextMeasurer(eightBySixteen);
	auto submenu = std::make_shared<Menu>();
	submenu->addItem("Nested");
	menu.addSubmenu("Alpha", submenu);
	menu.addSeparator();
	menu.addItem("Beta");
	menu.addItem("Disabled");
	menu.setItemEnabled(3, false);

	// 3 rows of 26 + a 9-pixel separator + two 1-pixel bands + 4 pixels of padding above and below.
	CHECK(menu.preferredSize() == glm::fvec2(160.0f, 97.0f));
	place(menu, 100.0f, 100.0f, 260.0f, 197.0f);

	const Lotte::Gfx::PixelRect first = menu.itemRect(0);
	CHECK(first.x == 105.0f);
	CHECK(first.y == 105.0f);
	CHECK(first.width == 150.0f);
	CHECK(first.height == 26.0f);
	const Lotte::Gfx::PixelRect separator = menu.itemRect(1);
	CHECK(separator.y == 131.0f);
	CHECK(separator.height == 9.0f);
	const Lotte::Gfx::PixelRect third = menu.itemRect(2);
	CHECK(third.y == 140.0f);
	CHECK(third.height == 26.0f);
	const Lotte::Gfx::PixelRect fourth = menu.itemRect(3);
	CHECK(fourth.y == 166.0f);

	// A pointer maps to the row it is in, separator included; the current row starts at the first
	// selectable one and skips the separator and the disabled row.
	CHECK(menu.itemAt(glm::fvec2(10.0f, 10.0f)) == 0);
	CHECK(menu.itemAt(glm::fvec2(10.0f, 35.0f)) == 1);
	CHECK(menu.itemAt(glm::fvec2(10.0f, 70.0f)) == 3);
	CHECK(menu.itemAt(glm::fvec2(10.0f, 200.0f)) == -1);
	CHECK(menu.currentIndex() == 0);
	CHECK(menu.firstSelectableIndex() == 0);

	menu.keyPress(key(KeyCode::Down));
	CHECK(menu.currentIndex() == 2);
	// The next step skips the disabled row and wraps to the first selectable one; there is no row 4.
	menu.keyPress(key(KeyCode::Down));
	CHECK(menu.currentIndex() == 0);
	CHECK(menu.keyPress(key(KeyCode::End)));
	CHECK(menu.currentIndex() == 2);
	CHECK(menu.keyPress(key(KeyCode::Home)));
	CHECK(menu.currentIndex() == 0);
}


TEST_CASE("Right opens a submenu, Left and Escape peel it off, Enter commits",
		  "[gui][menu][popup]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f), glm::fvec2(800.0f, 600.0f));
	auto submenu = std::make_shared<Menu>();
	submenu->addItem("A");
	submenu->addItem("B");
	auto root = std::make_shared<Menu>();
	root->setTextMeasurer(eightBySixteen);
	root->addItem("One");
	root->addSubmenu("Sub", submenu);
	root->addItem("Three");
	place(*root, 100.0f, 100.0f, 300.0f, 184.0f);
	root->setPopupHost(&host);

	int committed = -1;
	submenu->triggered.connect([&committed](Menu*, int index) { committed = index; });

	host.open(root);
	REQUIRE(host.depth() == 1);
	root->setCurrentIndex(1);
	CHECK(root->keyPress(key(KeyCode::Right)));
	CHECK(host.depth() == 2);
	CHECK(host.content() == submenu.get());
	CHECK(submenu->isOpen());
	CHECK(submenu->currentIndex() == 0);
	// The child sits beside its parent, and its first row lines up with the row that opened it.
	CHECK(submenu->topLeft().x >= root->bottomRight().x - 1.0f);
	CHECK(submenu->topLeft().y <= root->itemRect(1).y);

	// Escape closes the child only; the parent is still there and can reopen it.
	CHECK(host.keyPress(key(KeyCode::Escape)));
	CHECK(host.depth() == 1);
	CHECK(host.content() == root.get());
	CHECK(root->isOpen());
	CHECK_FALSE(submenu->isOpen());

	CHECK(root->keyPress(key(KeyCode::Right)));
	REQUIRE(host.depth() == 2);
	// Left on the child backs out to the parent.
	CHECK(host.keyPress(key(KeyCode::Left)));
	CHECK(host.depth() == 1);
	// Left on the base menu has nowhere to go.
	CHECK_FALSE(root->keyPress(key(KeyCode::Left)));

	// Enter on a submenu row opens it; Enter on a leaf closes the whole stack and commits the row.
	root->setCurrentIndex(1);
	REQUIRE(root->keyPress(key(KeyCode::Enter)));
	REQUIRE(host.depth() == 2);
	CHECK(host.keyPress(key(KeyCode::Enter)));
	CHECK(host.depth() == 0);
	CHECK(committed == 0);

	// A numeric row commits through the same signal when no popup surface is involved at all.
	Menu plain;
	plain.addItem("Only");
	int plainCommitted = -1;
	plain.triggered.connect([&plainCommitted](Menu*, int index) { plainCommitted = index; });
	CHECK(plain.keyPress(key(KeyCode::Enter)));
	CHECK(plainCommitted == 0);
}

TEST_CASE("A submenu flips to the parent's left when the surface has no room on the right",
		  "[gui][menu][popup]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f), glm::fvec2(800.0f, 600.0f));
	auto submenu = std::make_shared<Menu>();
	submenu->addItem("Nested");
	auto root = std::make_shared<Menu>();
	root->setTextMeasurer(eightBySixteen);
	root->addSubmenu("Open", submenu);
	// A parent whose right edge is close to the window's right edge.
	place(*root, 560.0f, 200.0f, 780.0f, 240.0f);
	root->setPopupHost(&host);
	host.open(root);
	root->setCurrentIndex(0);
	REQUIRE(root->keyPress(key(KeyCode::Right)));
	REQUIRE(host.depth() == 2);
	CHECK(submenu->topLeft().x < root->topLeft().x);
	CHECK(submenu->bottomRight().x <= 800.0f);
	// Vertically it stays on the surface.
	CHECK(submenu->topLeft().y >= 0.0f);
	CHECK(submenu->bottomRight().y <= 600.0f);
}


TEST_CASE("The pointer highlights, opens a submenu on hover and commits on release",
		  "[gui][menu][popup]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f), glm::fvec2(800.0f, 600.0f));
	auto submenu = std::make_shared<Menu>();
	submenu->addItem("A");
	auto root = std::make_shared<Menu>();
	root->setTextMeasurer(eightBySixteen);
	root->addItem("One");
	root->addSubmenu("Sub", submenu);
	root->addItem("Three");
	place(*root, 100.0f, 100.0f, 300.0f, 188.0f);
	root->setPopupHost(&host);
	std::vector<int> commits;
	root->triggered.connect([&commits](Menu*, int index) { commits.push_back(index); });
	host.open(root);

	// Row 0 is at y=105..131, row 1 at 131..157 and row 2 at 157..183 in window pixels.
	host.onPointerMove(glm::fvec2(110.0f, 110.0f));
	CHECK(root->currentIndex() == 0);
	host.onPointerMove(glm::fvec2(110.0f, 140.0f));
	CHECK(root->currentIndex() == 1);
	CHECK(host.depth() == 2);

	// The frame/padding strip between the row and the child keeps the child open: that is the path a
	// pointer takes to reach it, not a move onto another row.
	host.onPointerMove(glm::fvec2(260.0f, 140.0f));
	CHECK(host.depth() == 2);

	// Moving back to a row without a submenu closes the child; the parent stays.
	host.onPointerMove(glm::fvec2(110.0f, 110.0f));
	CHECK(host.depth() == 1);
	CHECK(root->currentIndex() == 0);

	// A press on the parent reaches it even with a child open. Pressing the submenu row toggles the
	// child rather than leaving the press to the stack's top.
	host.onPointerMove(glm::fvec2(110.0f, 140.0f));
	REQUIRE(host.depth() == 2);
	CHECK(host.onClick(glm::fvec2(110.0f, 140.0f), 0, 1, 1));
	CHECK(host.depth() == 1);
	CHECK(host.onClick(glm::fvec2(110.0f, 140.0f), 0, 0, 1));

	// A press and release on a leaf commits it and dismisses the whole stack.
	CHECK(host.onClick(glm::fvec2(110.0f, 170.0f), 0, 1, 1));
	CHECK(host.onClick(glm::fvec2(110.0f, 170.0f), 0, 0, 1));
	REQUIRE(commits.size() == 1);
	CHECK(commits[0] == 2);
	CHECK(host.depth() == 0);

	// A release outside the row that was pressed does not commit.
	host.open(root);
	root->setCurrentIndex(0);
	CHECK(host.onClick(glm::fvec2(110.0f, 110.0f), 0, 1, 1));
	CHECK(host.onClick(glm::fvec2(110.0f, 170.0f), 0, 0, 1));
	CHECK(commits.size() == 1);
	CHECK(host.depth() == 1);
}


TEST_CASE("A menu paints a row per caption, dims a disabled one and marks a submenu",
		  "[gui][menu]")
{
	class CountingRenderer : public SilentRenderer {
	public:
		int quads = 0;
		int triangles = 0;
		void render(const ColouredQuad&) override { ++quads; }
		void render(const ColouredTriangle&) override { ++triangles; }
	};
	CountingRenderer renderer;
	RecordingPainter painter;
	Menu menu;
	menu.setTextMeasurer(eightBySixteen);
	menu.setTextPainter(painter.painter());
	menu.addItem("One");
	menu.addSeparator();
	menu.addSubmenu("Sub", std::make_shared<Menu>());
	menu.addItem("Off");
	menu.setItemEnabled(3, false);
	place(menu, 100.0f, 100.0f, 260.0f, 200.0f);
	menu.render(renderer);

	// One caption per non-separator row; the separator itself has none.
	REQUIRE(painter.blocks.size() == 3);
	CHECK(painter.blocks[0].text == "One");
	CHECK(painter.blocks[1].text == "Sub");
	CHECK(painter.blocks[2].text == "Off");
	CHECK(painter.blocks[2].attributes.colour == menu.menuStyle().itemTextDisabled);
	// Background + four border bands + separator + current-row highlight at least.
	CHECK(renderer.quads >= 7);
	CHECK(renderer.triangles == 1);
}

TEST_CASE("A menu bar opens below its title, switches on a press elsewhere and closes on a repeat",
		  "[gui][menu][bar]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	auto first = std::make_shared<Menu>();
	first->addItem("First item");
	auto second = std::make_shared<Menu>();
	second->addItem("Second item");

	MenuBar bar;
	bar.setMenuBarStyle([&] {
		MenuBarStyle style;
		style.titleWidth = 100.0f;
		style.barHeight = 30.0f;
		return style;
	}());
	bar.setTextMeasurer(eightBySixteen);
	bar.addMenu("File", first);
	bar.addMenu("View", second);
	place(bar, 0.0f, 0.0f, 400.0f, 30.0f);
	bar.setPopupHost(&host);

	CHECK(bar.menuCount() == 2);
	CHECK(bar.menuAt(0) == first.get());
	const Lotte::Gfx::PixelRect firstTitle = bar.titleRect(0);
	CHECK(firstTitle.x == 0.0f);
	CHECK(firstTitle.y == 0.0f);
	CHECK(firstTitle.width == 100.0f);
	CHECK(firstTitle.height == 30.0f);
	CHECK(bar.titleRect(1).x == 100.0f);
	CHECK(bar.titleAt(glm::fvec2(10.0f, 10.0f)) == 0);
	CHECK(bar.titleAt(glm::fvec2(150.0f, 10.0f)) == 1);
	CHECK(bar.titleAt(glm::fvec2(350.0f, 10.0f)) == -1);

	// A title press with nothing open opens its menu below the bar.
	CHECK(bar.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1));
	CHECK(host.depth() == 1);
	CHECK(host.content() == first.get());
	CHECK(bar.openIndex() == 0);
	CHECK(first->topLeft() == glm::fvec2(0.0f, 30.0f));
	// The click's release lands outside the just-opened menu; it must not close it.
	CHECK(host.onClick(glm::fvec2(10.0f, 10.0f), 0, 0, 1));
	CHECK(host.depth() == 1);
	CHECK(bar.openIndex() == 0);

	// A press on another title is consumed by the open popup, but the host reports where it landed;
	// the bar switches instead of merely closing.
	CHECK(host.onClick(glm::fvec2(150.0f, 10.0f), 0, 1, 1));
	CHECK(host.depth() == 1);
	CHECK(host.content() == second.get());
	CHECK(bar.openIndex() == 1);
	CHECK(second->topLeft().x == 100.0f);

	// The same title again is a toggle: the stack closes and stays closed.
	CHECK(host.onClick(glm::fvec2(150.0f, 10.0f), 0, 1, 1));
	CHECK_FALSE(host.isOpen());
	CHECK(bar.openIndex() == -1);

	// Moving along the bar with a menu down switches menus without a press.
	bar.openMenu(0);
	bar.onPointerMove(glm::fvec2(150.0f, 10.0f));
	CHECK(host.content() == second.get());
	CHECK(bar.openIndex() == 1);

	// Rendering the bar captions does not render the menus: the host owns those quads.
	RecordingPainter painter;
	bar.setTextPainter(painter.painter());
	SilentRenderer renderer;
	bar.render(renderer);
	CHECK(painter.blocks.size() == 2);
	CHECK(painter.blocks[0].text == "File");
	CHECK(painter.blocks[1].text == "View");

	// Destroying the bar takes its own pop-up with it, never anybody else's.
	bar.closeMenu();
	CHECK_FALSE(host.isOpen());
}

TEST_CASE("Mnemonics parse, open a title and activate a row", "[gui][menu][mnemonic]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	auto file = std::make_shared<Menu>();
	file->addItem("&Open");
	file->addItem("&Quit");
	file->addSeparator();
	file->addItem("&Disabled");
	file->setItemEnabled(3, false);
	file->setTextMeasurer(eightBySixteen);
	auto edit = std::make_shared<Menu>();
	edit->addItem("&Undo");
	edit->setTextMeasurer(eightBySixteen);

	MenuBar bar;
	MenuBarStyle barStyle;
	barStyle.titleWidth = 0.0f;
	barStyle.barHeight = 30.0f;
	barStyle.titlePadding = 4.0f;
	bar.setMenuBarStyle(barStyle);
	bar.setTextMeasurer(eightBySixteen);
	bar.addMenu("&File", file);
	bar.addMenu("&Edit", edit);
	place(bar, 0.0f, 0.0f, 400.0f, 30.0f);
	bar.setPopupHost(&host);

	// The ampersand is a mnemonic, not part of the caption: "File" is four characters wide.
	CHECK(bar.titleRect(0).width == 4.0f * 8.0f + 2.0f * barStyle.titlePadding);
	CHECK(bar.mnemonicIndex(U'f') == 0);
	CHECK(bar.mnemonicIndex(U'F') == 0);
	CHECK(bar.mnemonicIndex(U'e') == 1);
	CHECK(bar.mnemonicIndex(U'z') == -1);
	CHECK(file->mnemonicIndex(U'o') == 0);
	CHECK(file->mnemonicIndex(U'q') == 1);
	// A disabled row does not answer its mnemonic.
	CHECK(file->mnemonicIndex(U'd') == -1);

	int fileTrigger = -1;
	file->triggered.connect([&fileTrigger](Menu*, int index) { fileTrigger = index; });
	CHECK(file->activateMnemonic(U'q'));
	CHECK(fileTrigger == 1);

	// Alt+letter opens the matching title; while Edit is open, its own rows get the first refusal.
	int editTrigger = -1;
	edit->triggered.connect([&editTrigger](Menu*, int index) { editTrigger = index; });
	CHECK(bar.keyPress(altKey(U'e')));
	CHECK(host.content() == edit.get());
	CHECK(bar.openIndex() == 1);
	CHECK(bar.keyPress(altKey(U'u')));
	CHECK(editTrigger == 0);
	CHECK_FALSE(host.isOpen());
	CHECK_FALSE(bar.keyPress(altKey(U'z')));

	// F10 is the keyboard's way in and out of the bar; Left/Right move between titles while a menu
	// is down.
	CHECK(bar.keyPress(key(KeyCode::F10)));
	CHECK(host.content() == file.get());
	CHECK(bar.keyPress(key(KeyCode::Right)));
	CHECK(host.content() == edit.get());
	CHECK(bar.openIndex() == 1);
	CHECK(bar.keyPress(key(KeyCode::Left)));
	CHECK(host.content() == file.get());
	CHECK(bar.openIndex() == 0);
	CHECK(bar.keyPress(key(KeyCode::F10)));
	CHECK_FALSE(host.isOpen());

	// Rendering strips the marker from the captions; the painter never sees an ampersand.
	RecordingPainter painter;
	bar.setTextPainter(painter.painter());
	SilentRenderer renderer;
	bar.render(renderer);
	REQUIRE(painter.blocks.size() == 2);
	CHECK(painter.blocks[0].text == "File");
	CHECK(painter.blocks[1].text == "Edit");

	painter.blocks.clear();
	file->setTextPainter(painter.painter());
	place(*file, 0.0f, 30.0f, 160.0f, 150.0f);
	file->render(renderer);
	REQUIRE(painter.blocks.size() == 3);
	CHECK(painter.blocks[0].text == "Open");
	CHECK(painter.blocks[1].text == "Quit");
	CHECK(painter.blocks[2].text == "Disabled");
}

TEST_CASE("Titles that do not fit move into the bar's overflow menu", "[gui][menu][overflow]")
{
	PopupHost host;
	host.setBounds(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	auto first = std::make_shared<Menu>();
	auto second = std::make_shared<Menu>();
	auto third = std::make_shared<Menu>();
	MenuBar bar;
	MenuBarStyle style;
	style.titleWidth = 40.0f;
	style.overflowWidth = 20.0f;
	style.barHeight = 30.0f;
	bar.setMenuBarStyle(style);
	bar.setTextMeasurer(eightBySixteen);
	bar.addMenu("&One", first);
	bar.addMenu("&Two", second);
	bar.addMenu("&Three", third);
	place(bar, 0.0f, 0.0f, 110.0f, 30.0f);
	bar.setPopupHost(&host);

	// 110 wide, 20 reserved: two 40-pixel titles fit and the third is behind the chevron.
	CHECK(bar.visibleTitleCount() == 2);
	CHECK(bar.hasOverflow());
	const Lotte::Gfx::PixelRect chevron = bar.overflowRect();
	CHECK(chevron.x == 80.0f);
	CHECK(chevron.width == 20.0f);
	CHECK(bar.titleAt(glm::fvec2(90.0f, 10.0f)) == -1);

	RecordingPainter painter;
	bar.setTextPainter(painter.painter());
	SilentRenderer renderer;
	bar.render(renderer);
	REQUIRE(painter.blocks.size() == 3);
	CHECK(painter.blocks[0].text == "One");
	CHECK(painter.blocks[1].text == "Two");
	CHECK(painter.blocks[2].text == "\xC2\xBB");

	// The chevron opens the hidden titles as a normal menu; choosing one opens that title's menu.
	CHECK(bar.onClick(glm::fvec2(85.0f, 10.0f), 0, 1, 1));
	REQUIRE(bar.overflowMenu() != nullptr);
	CHECK(bar.isOverflowOpen());
	CHECK(host.content() == bar.overflowMenu());
	CHECK(bar.overflowMenu()->itemCount() == 1);
	CHECK(bar.overflowMenu()->item(0)->text == "&Three");
	CHECK(bar.overflowMenu()->activateMnemonic(U't'));
	CHECK(host.content() == third.get());
	CHECK(bar.openIndex() == 2);
	CHECK_FALSE(bar.isOverflowOpen());

	bar.closeMenu();
	place(bar, 0.0f, 0.0f, 200.0f, 30.0f);
	CHECK(bar.visibleTitleCount() == 3);
	CHECK_FALSE(bar.hasOverflow());
	CHECK(bar.overflowRect().width == 0.0f);
}

TEST_CASE("Menu rows can carry a check, a radio mark or an icon", "[gui][menu][glyph]")
{
	auto markMenu = std::make_shared<Menu>();
	markMenu->setItems({ MenuItem::makeCheck("&Bold", true),
		MenuItem::makeRadio("&Left", true), MenuItem("&Plain") });
	markMenu->setTextMeasurer(eightBySixteen);
	place(*markMenu, 0.0f, 30.0f, 220.0f, 140.0f);

	RecordingPainter painter;
	markMenu->setTextPainter(painter.painter());
	SilentRenderer renderer;
	markMenu->render(renderer);
	REQUIRE(painter.blocks.size() == 5);
	CHECK(painter.blocks[0].text == "x");
	CHECK(painter.blocks[1].text == "Bold");
	CHECK(painter.blocks[2].text == "o");
	CHECK(painter.blocks[3].text == "Left");
	CHECK(painter.blocks[4].text == "Plain");
	// The glyph is in the leading column and every caption starts after it.
	CHECK(painter.blocks[0].topLeft.x < painter.blocks[1].topLeft.x);
	CHECK(painter.blocks[4].topLeft.x == painter.blocks[1].topLeft.x);

	// An unchecked checkable row reserves the column but paints no glyph.
	auto unchecked = std::make_shared<Menu>();
	unchecked->setItems({ MenuItem::makeCheck("&Bold", false), MenuItem("&Plain") });
	unchecked->setTextMeasurer(eightBySixteen);
	place(*unchecked, 0.0f, 30.0f, 220.0f, 100.0f);
	painter.blocks.clear();
	unchecked->setTextPainter(painter.painter());
	unchecked->render(renderer);
	REQUIRE(painter.blocks.size() == 2);
	CHECK(painter.blocks[0].text == "Bold");
	CHECK(painter.blocks[1].text == "Plain");
	CHECK(painter.blocks[0].topLeft.x > 0.0f);

	// setItemChecked changes the mark without rebuilding the rows.
	unchecked->setItemChecked(0, true);
	painter.blocks.clear();
	unchecked->render(renderer);
	REQUIRE(painter.blocks.size() == 3);
	CHECK(painter.blocks[0].text == "x");

	// A visible ListRowIcon takes the leading slot and draws a textured quad.
	auto iconMenu = std::make_shared<Menu>();
	iconMenu->setItems({ MenuItem("&Open"), MenuItem("&Save") });
	ListRowIcon icon;
	icon.binding.texture = 7u;
	icon.coordinates.first = glm::fvec2(0.1f, 0.1f);
	icon.coordinates.second = glm::fvec2(0.2f, 0.2f);
	icon.size = glm::fvec2(10.0f, 10.0f);
	iconMenu->setItemIcon(1, icon);
	iconMenu->setTextMeasurer(eightBySixteen);
	place(*iconMenu, 0.0f, 30.0f, 220.0f, 100.0f);
	class IconRecorder : public GuiRenderer {
	public:
		std::vector<ColouredTexturedQuad> textured;
		void render(const ColouredQuad&) override {}
		void render(const GradientQuad&) override {}
		void render(const ColouredTriangle&) override {}
		void render(const GradientTriangle&) override {}
		void render(const ColouredLine&) override {}
		void render(const GradientLine&) override {}
		void render(const TexturedQuad&) override {}
		void render(const ColouredTexturedQuad& quad) override { textured.push_back(quad); }
		void render(const GradientTexturedQuad&) override {}
		void flush() override {}
	};
	IconRecorder icons;
	iconMenu->render(icons);
	REQUIRE(icons.textured.size() == 1);
	CHECK(icons.textured[0].binding.texture == 7u);
	CHECK(icons.textured[0].topLeft.x >= 0.0f);
}

TEST_CASE("A menu merge follows each row's merge action and key", "[gui][menu][merge]")
{
	auto view = std::make_shared<Menu>();
	view->addItem("&Zoom");
	view->addItem("&Grid");
	auto base = std::make_shared<Menu>();
	base->setItems({ MenuItem("&File"), MenuItem("&Edit"),
		MenuItem::makeSubmenu("&View", view) });

	auto sourceView = std::make_shared<Menu>();
	MenuItem grid;
	grid.text = "&Grid Pro";
	grid.mergeAction = MenuMerge::Replace;
	grid.mergeKey = "&Grid";
	MenuItem map;
	map.text = "&Map";
	sourceView->setItems({ grid, map });

	MenuItem replaceEdit;
	replaceEdit.text = "&Preferences";
	replaceEdit.mergeAction = MenuMerge::Replace;
	replaceEdit.mergeKey = "&Edit";
	MenuItem removeFile;
	removeFile.text = "&File";
	removeFile.mergeAction = MenuMerge::Remove;
	MenuItem mergeView;
	mergeView.text = "&View";
	mergeView.mergeAction = MenuMerge::MergeItems;
	mergeView.submenu = sourceView;
	auto source = std::make_shared<Menu>();
	source->setItems({ replaceEdit, removeFile, MenuItem("&Help"), mergeView });

	base->setCurrentIndex(1);
	base->merge(*source);
	REQUIRE(base->itemCount() == 3);
	CHECK(base->item(0)->text == "&Preferences");
	CHECK(base->item(1)->text == "&View");
	CHECK(base->item(2)->text == "&Help");
	CHECK(base->currentIndex() == 0);

	// MergeItems recursed into the existing View submenu.
	REQUIRE(base->item(1)->submenu != nullptr);
	REQUIRE(base->item(1)->submenu->itemCount() == 3);
	CHECK(base->item(1)->submenu->item(0)->text == "&Zoom");
	CHECK(base->item(1)->submenu->item(1)->text == "&Grid Pro");
	CHECK(base->item(1)->submenu->item(2)->text == "&Map");

	// A Replace with no match appends, and a Remove with no match is a no-op.
	auto missing = std::make_shared<Menu>();
	MenuItem noMatch;
	noMatch.text = "&Nothing";
	noMatch.mergeAction = MenuMerge::Replace;
	noMatch.mergeKey = "&Missing";
	MenuItem removeAbsent;
	removeAbsent.text = "&Absent";
	removeAbsent.mergeAction = MenuMerge::Remove;
	missing->setItems({ noMatch, removeAbsent });
	base->merge(*missing);
	CHECK(base->itemCount() == 4);
	CHECK(base->item(3)->text == "&Nothing");
}

TEST_CASE("A merge coordinator rebuilds from the pristine base", "[gui][menu][merge]")
{
	Menu base;
	base.setItems({ MenuItem("&File"), MenuItem("&Edit"), MenuItem("&View") });
	Menu help;
	help.setItems({ MenuItem("&Contents"), MenuItem("&About") });
	Menu edit;
	MenuItem replace;
	replace.text = "&Preferences";
	replace.mergeAction = MenuMerge::Replace;
	replace.mergeKey = "&Edit";
	edit.setItems({ replace });

	MenuMergeCoordinator coordinator;
	coordinator.setBase(&base);
	coordinator.addSource(&help);
	coordinator.addSource(&edit);
	coordinator.addSource(&help); // duplicate is ignored
	CHECK(coordinator.sources().size() == 2);
	coordinator.rebuild();
	REQUIRE(base.itemCount() == 5);
	CHECK(base.item(0)->text == "&File");
	CHECK(base.item(1)->text == "&Preferences");
	CHECK(base.item(2)->text == "&View");
	CHECK(base.item(3)->text == "&Contents");
	CHECK(base.item(4)->text == "&About");

	// A second rebuild starts from the snapshot, so the Add rows do not stack.
	coordinator.rebuild();
	CHECK(base.itemCount() == 5);
	CHECK(coordinator.base() == &base);

	coordinator.removeSource(&help);
	coordinator.rebuild();
	CHECK(base.itemCount() == 3);
	CHECK(base.item(1)->text == "&Preferences");

	// A deliberate base edit becomes the new pristine state.
	base.addItem("&Help");
	coordinator.captureBase();
	coordinator.rebuild();
	CHECK(base.itemCount() == 4);
	CHECK(base.item(3)->text == "&Help");

	coordinator.clearSources();
	CHECK(coordinator.sources().empty());
	coordinator.rebuild();
	CHECK(base.itemCount() == 4);
}

TEST_CASE("A command router follows merged rows by stable command", "[gui][menu][command]")
{
	Menu base;
	MenuItem open;
	open.text = "&Open";
	open.command = "file.open";
	base.setItems({ open });
	Menu source;
	MenuItem about;
	about.text = "&About";
	about.command = "help.about";
	source.setItems({ about });
	base.merge(source);

	MenuCommandRouter router;
	std::vector<std::string> routed;
	router.bind("file.open", [&routed](Menu&, int) { routed.push_back("file.open"); });
	router.bind("help.about", [&routed](Menu& menu, int index) {
		CHECK(menu.item(index)->text == "&About");
		routed.push_back("help.about");
	});
	CHECK(router.isBound("file.open"));
	router.attach(base);
	router.attach(base); // duplicate attach ignored

	base.setCurrentIndex(0);
	CHECK(base.keyPress(key(KeyCode::Enter)));
	base.setCurrentIndex(1);
	CHECK(base.keyPress(key(KeyCode::Enter)));
	REQUIRE(routed.size() == 2);
	CHECK(routed[0] == "file.open");
	CHECK(routed[1] == "help.about");

	router.detach(base);
	base.setCurrentIndex(0);
	CHECK(base.keyPress(key(KeyCode::Enter)));
	CHECK(routed.size() == 2);

	CHECK(router.unbind("file.open"));
	CHECK_FALSE(router.isBound("file.open"));
	CHECK_FALSE(router.unbind("file.open"));
}
