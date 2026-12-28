#ifndef LTEMENU_HPP
#define LTEMENU_HPP
/**
 * @file LteMenu.hpp
 * @brief A menu bar and the pop-up menus (with submenus) it opens.
 *
 * A menu is the first pop-up that is **not a list**. It has rows, arrows, separators and disabled
 * entries, it opens submenus *from itself*, and the parent has to stay visible and interactive while
 * a child is on screen. The row engine a list uses cannot express that without a second policy on
 * top of its selection modes, so this is a widget of its own - and the pop-up host grew a stack
 * rather than a second surface.
 *
 * @section lte_menu_stack The stack is the design
 *
 * A menu bar opens its menu on the @ref Lotte::Gui::PopupHost as the base level; choosing an item
 * with a submenu pushes the submenu on top. Both are drawn, both receive motion, and a press goes to
 * the topmost level under the pointer - which is why clicking the parent while the child is open
 * still reaches the parent, and why Escape closes one level at a time. The host's
 * @ref Lotte::Gui::PopupHost::dismissedAt signal is what lets a bar switch menus: the press that
 * dismissed the old menu landed on one of the bar's titles, so the bar reopens *that* title.
 *
 * @section lte_menu_model Items are data
 *
 * A @ref Lotte::Gui::MenuItem is a caption, an enabled flag, or a separator - plus an optional
 * submenu. There is no per-item widget and no per-item callback registry: the menu owns one vector,
 * draws it, and reports a commit through `triggered(Menu*, int)`. A host that wants commands maps
 * the index to whatever it likes (the sandbox wrapper carries a command table), which keeps the
 * library free of application vocabulary.
 *
 * @section lte_menu_theme Theme
 *
 * Three elements are enough, and none of them is menu-specific machinery:
 *
 * - `MenuBar` - the strip behind the titles;
 * - `Menu` - the pop-up body, drawn nine-sliced like every other frame;
 * - `MenuItem` - a row, asked for `InMouseFocus` while it is the current row and `Clicked` while
 *   its submenu is open, exactly the vocabulary a list row and a button already use.
 *
 * The fallback in @ref Lotte::Gui::MenuStyle / @ref Lotte::Gui::MenuBarStyle keeps an unthemed menu
 * readable. Captions come from the element's own text block, then the `Label` role, then the style -
 * the same three-step order a text field uses.
 *
 * @section lte_menu_mnemonics Mnemonics
 *
 * A caption is the reference's ampersand syntax: `&File` is drawn as "File" with the `F` underlined,
 * `&&` is a literal `&`, and the host can either call @ref Lotte::Gui::MenuBar::activateMnemonic or
 * let the bar's `keyPress` see Alt+letter. While a menu is open, Alt+letter (or the bare letter) is
 * first offered to that menu's rows, then to a sibling title; F10 opens the first menu and closes
 * the open one. With a menu down, Left/Right move to the neighbouring title. The parser is in the
 * row renderer, so a menu item and a title use one rule.
 *
 * @section lte_menu_glyphs Check, radio and icon rows
 *
 * `MenuItem::makeCheck()` and `makeRadio()` set a boolean the row renderer paints in a leading
 * column (`MenuStyle::checkMark`/`radioMark`); `MenuItem::icon` puts a `ListRowIcon` in the same
 * column, and the icon wins when both are present. A menu reserves the column only when one of its
 * rows uses it, so an ordinary command menu keeps the old insets.
 *
 * @section lte_menu_merge Merging
 *
 * `Menu::merge()` applies each incoming row's @ref Lotte::Gui::MenuMerge : `Add` appends, `Replace`
 * overwrites the row with the same @ref Lotte::Gui::MenuItem::mergeKey (or appends), `Remove` deletes
 * the match, and `MergeItems` recurses into two matching submenus. An empty merge key means the raw
 * caption. The current row is re-clamped after a merge, because a merge can remove the row it was on.
 *
 * @section lte_menu_deferred Deferred
 *
 * - A scene-wide menu merge coordinator (which bars/context menus merge into which) is application
 *   policy; this menu exposes the row operation and leaves the ownership to the caller.
 *
 * @section lte_menu_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the surface a submenu opens on | `PopupHost` (`LtePopupHost.hpp`), now a stack | a second overlay or a menu-only window |
 * | the quad vocabulary | `GuiRenderer` | a second draw interface |
 * | frame skins and nine-slicing | `Theme::skin`, `drawSkin`/`clampedBorders` (`LteSkinDraw.hpp`) | a menu-specific frame layout |
 * | row highlight and caption styling | `ThemeElement::MenuItem`, `ThemeTextRole::Label` | a new state enum |
 * | text output and measurement | `TextPainter` / `TextBlock` / `TextMeasurer` (`LteLabel.hpp`) | a menu text renderer |
 * | geometry and state bits | `Widget` | a second node base |
 * | the host's dismissal bookkeeping | `PopupHost::dismissed` / `levelClosed` / `dismissedAt` | a menu-owned stack |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LtePopupHost.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

class Menu;

/**
 * @brief One row of a @ref Lotte::Gui::Menu.
 *
 * A separator is a row with `separator = true`; its caption and submenu are ignored. A row with a
 * submenu opens it instead of committing. A disabled row is painted dimmed and skipped by the
 * keyboard, which is the only difference between "cannot be chosen" and "is not there".
 */
/** @brief How one row participates when a menu is merged into another. */
enum class MenuMerge : std::uint8_t {
	Add,        /**< Append the row. */
	Replace,    /**< Replace the row with the same merge key, or append it. */
	Remove,     /**< Remove the row with the same merge key. */
	MergeItems  /**< Merge into the submenu with the same merge key. */
};

struct MenuItem {
	/** @brief Caption, UTF-8; empty for a separator. */
	std::string text;
	/** @brief Whether the row can be chosen at all. */
	bool enabled = true;
	/** @brief Whether the row is a separator line. */
	bool separator = false;
	/** @brief Whether a check/radio row is marked. */
	bool checked = false;
	/** @brief Whether the row participates in the leading check/radio column. */
	bool checkable = false;
	/** @brief True for a radio mark (`o`), false for a check (`x`). */
	bool radio = false;
	/** @brief Optional leading image; an icon wins over a check/radio mark. */
	ListRowIcon icon;
	/** @brief The menu this row opens, or null for a leaf. */
	std::shared_ptr<Menu> submenu;
	/** @brief Policy used when this row arrives through @ref Menu::merge. */
	MenuMerge mergeAction = MenuMerge::Add;
	/** @brief Matching key for merge; empty means @ref text. */
	std::string mergeKey;
	/** @brief Application command routed by @ref MenuCommandRouter; empty means none. */
	std::string command;

	/** @brief A row with a check mark. */
	static MenuItem makeCheck(std::string caption, bool checked)
	{
		MenuItem item;
		item.text = std::move(caption);
		item.checked = checked;
		item.checkable = true;
		return item;
	}
	/** @brief A row with a radio mark. */
	static MenuItem makeRadio(std::string caption, bool checked)
	{
		MenuItem item;
		item.text = std::move(caption);
		item.checked = checked;
		item.checkable = true;
		item.radio = true;
		return item;
	}

	/** @brief A separator row. */
	static MenuItem makeSeparator()
	{
		MenuItem item;
		item.separator = true;
		item.enabled = false;
		return item;
	}
	/**
	 * @brief A row that opens @p menu.
	 * @param caption Visible row text.
	 * @param menu Submenu to open; may be null.
	 */
	static MenuItem makeSubmenu(std::string caption, std::shared_ptr<Menu> menu)
	{
		MenuItem item;
		item.text = std::move(caption);
		item.submenu = std::move(menu);
		return item;
	}
};

/** @brief The look a menu falls back to when no theme covers it. */
struct MenuStyle {
	/** @brief Pop-up body fill. */
	glm::fvec4 background { 0.10f, 0.11f, 0.14f, 1.0f };
	/** @brief Frame colour and width when the theme has no `menu` skin. */
	glm::fvec4 frame { 0.55f, 0.50f, 0.32f, 1.0f };
	float frameWidth = 1.0f;
	/** @brief Caption colour of an enabled row. */
	glm::fvec4 itemText { 0.88f, 0.90f, 0.96f, 1.0f };
	/** @brief Caption colour of a disabled row. */
	glm::fvec4 itemTextDisabled { 0.52f, 0.54f, 0.58f, 0.75f };
	/** @brief Caption colour of the current row. */
	glm::fvec4 itemTextHover { 1.00f, 0.94f, 0.72f, 1.0f };
	/** @brief Highlight behind the current row; translucent so the body shows through. */
	glm::fvec4 highlight { 0.55f, 0.62f, 0.85f, 0.32f };
	/** @brief Separator line colour. */
	glm::fvec4 separator { 0.55f, 0.52f, 0.44f, 0.70f };
	/** @brief Submenu marker colour. */
	glm::fvec4 arrow { 0.86f, 0.88f, 0.94f, 1.0f };
	/** @brief Row pitch in pixels. */
	float rowHeight = 26.0f;
	/** @brief Height of a separator row in pixels. */
	float separatorHeight = 9.0f;
	/** @brief Air between the frame and the rows, in pixels. */
	glm::fvec2 contentPadding { 4.0f, 4.0f };
	/** @brief Inset of a caption from the row's left edge, in pixels. */
	float textPadding = 12.0f;
	/** @brief Leading check/radio/icon column width, in pixels. */
	float leadingWidth = 18.0f;
	/** @brief Gap between the leading column and the caption, in pixels. */
	float leadingGap = 6.0f;
	/** @brief Glyph painted for a checked check row. */
	std::string checkMark = "x";
	/** @brief Glyph painted for a checked radio row. */
	std::string radioMark = "o";
	/** @brief Strip reserved on the right of a row that has a submenu, in pixels. */
	float submenuWidth = 18.0f;
	/** @brief Size of the submenu triangle, in pixels. */
	float arrowSize = 7.0f;
	/** @brief Width used when the host has no measurer, in pixels. */
	float minimumWidth = 160.0f;

	/** @brief Returns a copy with pixel dimensions scaled by @p uiScale (and row height by @p rowScale). */
	[[nodiscard]] MenuStyle scaled(float uiScale, float rowScale = 0.0f) const noexcept
	{
		const float k = uiScale > 0.0f ? uiScale : 1.0f;
		const float rk = rowScale > 0.0f ? rowScale : k;
		MenuStyle out = *this;
		out.frameWidth = std::max(1.0f, frameWidth * k);
		out.rowHeight = std::max(1.0f, rowHeight * rk);
		out.separatorHeight = std::max(1.0f, separatorHeight * rk);
		out.contentPadding *= k;
		out.textPadding *= k;
		out.leadingWidth *= k;
		out.leadingGap *= k;
		out.submenuWidth *= k;
		out.arrowSize = std::max(1.0f, arrowSize * k);
		out.minimumWidth *= k;
		return out;
	}
};

/**
 * @brief A vertical menu drawn on the pop-up surface.
 *
 * The menu owns its items, its current row and (through each item) its submenus. It is shown by a
 * @ref Lotte::Gui::MenuBar or by its parent menu; on its own it is still a complete widget, so a
 * test can drive the keyboard and the pointer without a scene.
 */
class MH_LOTTE_API Menu : public Widget
{
public:
	/** @brief Creates an empty menu. */
	Menu();

	/// @name Items
	///@{
	/** @brief Replaces the rows and resets the current row to the first selectable one. */
	void setItems(std::vector<MenuItem> items);
	/** @brief The rows, in display order. */
	const std::vector<MenuItem>& items() const noexcept { return itemList; }
	/** @brief Number of rows, separators included. */
	std::size_t itemCount() const noexcept { return itemList.size(); }
	/** @brief One row, or null for an index that does not exist. */
	const MenuItem* item(int index) const noexcept;
	/** @brief Appends a row. */
	void addItem(MenuItem item);
	/** @brief Appends a plain text row. */
	void addItem(std::string text);
	/** @brief Appends a separator. */
	void addSeparator();
	/** @brief Appends a row that opens @p submenu. */
	void addSubmenu(std::string caption, std::shared_ptr<Menu> submenu);
	/** @brief Replaces one row's caption. */
	void setItemText(int index, std::string text);
	/** @brief Enables or disables one row. */
	void setItemEnabled(int index, bool enabled);
	/** @brief Marks or unmarks a check/radio row. */
	void setItemChecked(int index, bool checked);
	/** @brief Sets a row's leading image; an empty icon removes it. */
	void setItemIcon(int index, const ListRowIcon& icon);
	/**
	 * @brief Merges @p source into these rows using each source row's @ref MenuMerge.
	 *
	 * Matching is by @ref MenuItem::mergeKey, or by the raw caption when the key is empty. `Add`
	 * appends, `Replace` overwrites the matched row (or appends), `Remove` deletes the match, and
	 * `MergeItems` recursively merges two matching submenus. The current row is re-clamped and any
	 * open submenu is forgotten, because a merge can remove the row that opened it.
	 */
	void merge(const Menu& source);
	///@}

	/// @name Current row
	///@{
	/** @brief The row the keyboard and the pointer highlight, or `-1`. */
	int currentIndex() const noexcept { return current; }
	/** @brief Sets the highlighted row; out-of-range clears it. */
	void setCurrentIndex(int index);
	/** @brief Activates row @p index: commits a leaf or opens its submenu; separators/disabled rows fail. */
	bool activateItem(int index);
	/** @brief First row that is neither a separator nor disabled, or `-1`. */
	int firstSelectableIndex() const noexcept;
	/** @brief The row whose caption marks @p character as its mnemonic, or `-1`. */
	int mnemonicIndex(char32_t character) const;
	/** @brief Activates the row whose mnemonic is @p character; false when none matches. */
	bool activateMnemonic(char32_t character);
	///@}

	/// @name The pop-up
	///@{
	/** @brief Installs the surface submenus open on; null keeps them closed (headless use). */
	void setPopupHost(PopupHost* host);
	/** @brief The surface in force, or null. */
	PopupHost* popupHost() const noexcept { return host; }
	/** @brief True while this menu (or one of its submenus) is on the host's stack. */
	bool isOpen() const noexcept;
	/** @brief The size the menu wants for its items, in window pixels. */
	glm::fvec2 preferredSize() const;
	/** @brief One row's rectangle in window pixels. */
	Gfx::PixelRect itemRect(int index) const;
	/** @brief The row under a widget-local point, or `-1`. */
	int itemAt(const glm::fvec2& offset) const;
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const MenuStyle& menuStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look. */
	void setMenuStyle(const MenuStyle& value) noexcept { style = value; }
	/** @brief The painter that draws the captions. */
	void setTextPainter(TextPainter value) noexcept { textPainter = std::move(value); }
	/** @brief The painter that draws the captions, or an empty function. */
	const TextPainter& painter() const noexcept { return textPainter; }
	/** @brief Installs the measurer that decides how wide the menu is. */
	void setTextMeasurer(TextMeasurer value) noexcept { measurer = std::move(value); }
	/** @brief The measurer, empty when the menu cannot size itself. */
	const TextMeasurer& textMeasurer() const noexcept { return measurer; }
	/** @brief Draws through a theme; null restores @ref menuStyle. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	/** @brief The theme in force, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	///@}

	/// @name Widget
	///@{
	/** @brief A press highlights; a release on the same row commits or opens its submenu. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Highlights the row under the pointer, and opens or closes its submenu. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Arrows move, Enter commits, Right opens a submenu, Left closes one. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws the body, the rows and the captions. */
	void render(GuiRenderer& renderer) override;
	/** @brief A menu reports the menu role; rows are accessible MenuItem children. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Role and states; rows are appended as item children. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief Appends one MenuItem node per non-separator row. */
	void appendAccessibleChildren(std::vector<AccessibleNode>& out) const override;
	/** @brief Select/Activate/Toggle/Expand/Collapse operate on the addressed row. */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	/** @brief A menu is a pop-up, not a Tab stop. */
	bool selectable() const noexcept override { return false; }
	/** @brief The highlighted row is the visible sign of the keyboard. */
	bool wantsFocusRing() const noexcept override { return false; }
	/** @brief Leaves: rows are data, not child widgets. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: rows are data, not child widgets. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the committed row's index. */
	Elv::Util::Signal<Menu*, int> triggered;

protected:
	/** @brief No animation; a menu repaints on input only. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief The frame bands the rows are laid out inside. */
	glm::fvec4 frameBands() const;
	/** @brief The text attributes one row is drawn with. */
	Text::TextAttributes rowAttributes(int index) const;
	/** @brief True when any row has an icon or a check/radio mark. */
	bool hasLeadingContent() const noexcept;
	/** @brief The row matching a merge key, or `-1`. */
	int mergeIndexFor(const std::string& key) const;
	/** @brief The state bits a row's skin lookup uses. */
	WidgetState rowState(int index) const noexcept;
	/** @brief Moves the current row by @p direction, skipping separators and disabled rows. */
	void moveCurrent(int direction);
	/** @brief Commits @p index, or opens its submenu. */
	bool activateIndex(int index);
	/** @brief Opens (or toggles) the submenu of @p index. */
	void openSubmenu(int index);
	/** @brief Closes the submenu this menu opened, if it is still on the stack. */
	void closeSubmenu();
	/** @brief Resets the submenu bookkeeping without touching the host. */
	void forgetSubmenu();

	/** @brief The rows. */
	std::vector<MenuItem> itemList;
	/** @brief Highlighted row, or `-1`. */
	int current = -1;
	/** @brief Row a press started on, or `-1`. */
	int pressedRow = -1;
	/** @brief Row whose submenu this menu opened, or `-1`. */
	int openSubmenuIndex = -1;
	/** @brief The submenu that is open, if this menu opened it. */
	std::weak_ptr<Menu> openSubmenuWidget;
	/** @brief The surface submenus open on, or null. */
	PopupHost* host = nullptr;
	/** @brief Fallback look. */
	MenuStyle style;
	/** @brief The caption painter. */
	TextPainter textPainter;
	/** @brief The host measurer used for sizing. */
	TextMeasurer measurer;
	/** @brief Theme captions and frames draw through, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief Resets the submenu state when the host closes it. */
	Elv::Util::ScopedConnection<Widget*> levelLink;
	/** @brief Resets the press and submenu state when the whole stack closes. */
	Elv::Util::ScopedConnection<> dismissalLink;
};

/** @brief The look a menu bar falls back to when no theme covers it. */
struct MenuBarStyle {
	/** @brief Bar fill. */
	glm::fvec4 background { 0.09f, 0.10f, 0.13f, 1.0f };
	/** @brief Bar text colour. */
	glm::fvec4 titleText { 0.86f, 0.88f, 0.94f, 1.0f };
	/** @brief Highlight behind a title under the pointer. */
	glm::fvec4 titleHover { 0.55f, 0.62f, 0.85f, 0.24f };
	/** @brief Highlight behind the title whose menu is open. */
	glm::fvec4 titleActive { 0.55f, 0.62f, 0.85f, 0.40f };
	/** @brief Air on each side of a title caption, in pixels. */
	float titlePadding = 14.0f;
	/** @brief Width every title gets when it is greater than zero; zero measures the caption. */
	float titleWidth = 0.0f;
	/** @brief Width used when there is no measurer and @ref titleWidth is zero. */
	float minimumTitleWidth = 72.0f;
	/** @brief Width of the overflow button when some titles do not fit. */
	float overflowWidth = 24.0f;
	/** @brief Caption drawn on the overflow button; the chevron is UTF-8. */
	std::string overflowCaption = "\xC2\xBB";
	/** @brief Default bar height, in pixels (a scene still owns the rectangle). */
	float barHeight = 28.0f;

	/** @brief Returns a copy with pixel dimensions scaled by @p uiScale. */
	[[nodiscard]] MenuBarStyle scaled(float uiScale) const noexcept
	{
		const float k = uiScale > 0.0f ? uiScale : 1.0f;
		MenuBarStyle out = *this;
		out.titlePadding *= k;
		if (titleWidth > 0.0f) {
			out.titleWidth *= k;
		}
		out.minimumTitleWidth *= k;
		out.overflowWidth *= k;
		out.barHeight *= k;
		return out;
	}
};

/**
 * @brief A horizontal strip of menu titles, each opening a @ref Lotte::Gui::Menu.
 *
 * The bar owns its menus (shared, so a script or a caller may keep one too) and the open-menu
 * bookkeeping. It does not draw the menus: they are levels on the scene's
 * @ref Lotte::Gui::PopupHost. Clicking a title opens its menu below the bar (above it when only that
 * side has room); while one is open, moving onto another title switches menus and clicking another
 * title switches too, even though the host consumed that click - the host reports the dismissing
 * point through @ref Lotte::Gui::PopupHost::dismissedAt, which is exactly what the bar needs.
 *
 * Titles that do not fit the bar's rectangle do not spill past its edge: the bar reserves
 * @ref Lotte::Gui::MenuBarStyle::overflowWidth at the right for a chevron, and the chevron opens a
 * menu of the hidden titles. Choosing one opens that title's menu, so overflow is a second route to
 * the same menus rather than a separate mode.
 */
class MH_LOTTE_API MenuBar : public Widget
{
public:
	/** @brief One title and the menu it opens. */
	struct Entry {
		/** @brief Caption shown in the bar. */
		std::string title;
		/** @brief The menu the title opens; may be null (a disabled-looking title). */
		std::shared_ptr<Menu> menu;
	};

	/** @brief Creates an empty bar. */
	MenuBar();
	/** @brief Closes this bar's menu before the menus are released. */
	~MenuBar() override;

	/// @name Menus
	///@{
	/** @brief Replaces every title/menu pair. */
	void setMenus(std::vector<Entry> entries);
	/** @brief Appends a title and the menu it opens. */
	void addMenu(std::string title, std::shared_ptr<Menu> menu);
	/** @brief The titles and menus, in display order. */
	const std::vector<Entry>& menus() const noexcept { return entries; }
	/** @brief Number of titles. */
	std::size_t menuCount() const noexcept { return entries.size(); }
	/** @brief The menu at @p index, or null. */
	Menu* menuAt(int index) const noexcept;
	///@}

	/// @name Geometry and the pop-up
	///@{
	/** @brief One title's rectangle in window pixels. */
	Gfx::PixelRect titleRect(int index) const;
	/** @brief The rectangle the menu of @p index opens in, in window pixels. */
	Gfx::PixelRect menuRect(int index) const;
	/** @brief The first title that fits the bar, or the count when every title fits. */
	int visibleTitleCount() const;
	/** @brief True when at least one title is in the overflow menu. */
	bool hasOverflow() const;
	/** @brief The overflow chevron's rectangle, or an empty rectangle when none is needed. */
	Gfx::PixelRect overflowRect() const;
	/** @brief The menu of hidden titles, or null when every title fits. */
	Menu* overflowMenu() const noexcept { return overflow.get(); }
	/** @brief True while the overflow menu is the host's open level. */
	bool isOverflowOpen() const noexcept { return overflowOpen; }
	/** @brief The title under a widget-local point, or `-1`. */
	int titleAt(const glm::fvec2& offset) const;
	/** @brief Installs the surface the menus open on; null keeps them closed. */
	void setPopupHost(PopupHost* host);
	/** @brief The surface in force, or null. */
	PopupHost* popupHost() const noexcept { return host; }
	/** @brief Opens the menu at @p index, replacing whatever the host showed. */
	void openMenu(int index);
	/** @brief Closes the open menu (and any submenu above it). */
	void closeMenu();
	/** @brief Opens @p index when it is closed and closes it when it is open. */
	void toggleMenu(int index);
	/** @brief The index of the menu this bar opened, or `-1`. */
	int openIndex() const;
	/** @brief True when the menu at @p index is on the host's stack. */
	bool isMenuOpen(int index) const;
	/** @brief The title whose caption marks @p character as its mnemonic, or `-1`. */
	int mnemonicIndex(char32_t character) const;
	/**
	 * @brief Opens the title whose mnemonic is @p character.
	 *
	 * With a menu down, the open menu's own rows get the first refusal (so Alt+O inside File can
	 * choose Open); only then is the letter matched against the bar's titles.
	 */
	bool activateMnemonic(char32_t character);
	/** @brief Default bar height from the style, for a wrapper that has no explicit height. */
	float preferredBarHeight() const noexcept { return style.barHeight; }
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const MenuBarStyle& menuBarStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look. */
	void setMenuBarStyle(const MenuBarStyle& value) noexcept
	{
		style = value;
		overflowFirst = -1;
	}
	/** @brief Applies @p value to the bar's overflow menu and to every submenu prepared by the bar. */
	void setSubmenuStyle(const MenuStyle& value);
	/** @brief Installs the caption painter on the bar and every menu it owns. */
	void setTextPainter(TextPainter value);
	/** @brief The bar's caption painter. */
	const TextPainter& painter() const noexcept { return textPainter; }
	/** @brief Installs the measurer on the bar and every menu it owns. */
	void setTextMeasurer(TextMeasurer value);
	/** @brief The bar's measurer. */
	const TextMeasurer& textMeasurer() const noexcept { return measurer; }
	/** @brief Draws through a theme and applies it to every menu it owns. */
	void setTheme(const Theme* theme);
	/** @brief The theme in force, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	///@}

	/// @name Widget
	///@{
	/** @brief A press on a title opens or closes its menu. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Highlights the title under the pointer; switches menus while one is open. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief F10 opens/closes the first menu; Alt+letter opens the matching title; Left/Right switch
	 * titles while a menu is down. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws the strip and the titles. */
	void render(GuiRenderer& renderer) override;
	/** @brief A menu bar reports the menu-bar role; titles are accessible Menu children. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Role and states; titles are appended as item children. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief Appends one Menu node per title. */
	void appendAccessibleChildren(std::vector<AccessibleNode>& out) const override;
	/** @brief Activate/Expand/Select open the addressed menu, Collapse closes it. */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;
	/** @brief A bar is chrome, not a Tab stop. */
	bool selectable() const noexcept override { return false; }
	/** @brief The open title is the visible sign of the active menu. */
	bool wantsFocusRing() const noexcept override { return false; }
	/** @brief Leaves: menus are pop-up levels, not child widgets. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: menus are pop-up levels, not child widgets. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the index of the menu that was just opened. */
	Elv::Util::Signal<MenuBar*, int> menuOpened;


protected:
	/** @brief No animation; the bar repaints on input only. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief Refreshes @ref openMenuIndex from the host's stack. */
	void syncOpen() const;
	/** @brief The width of one title, measured or from the style. */
	float titleWidth(int index) const;
	/** @brief Applies the bar's painter, measurer and theme to one menu. */
	void prepareMenu(Menu& menu) const;
	/** @brief Title under a window-space point, or `-1`. */
	int titleAtPoint(const glm::fvec2& point) const;
	/** @brief The text attributes a title is drawn with. */
	Text::TextAttributes titleAttributes() const;
	/** @brief The state bits a title's skin lookup uses. */
	WidgetState titleState(int index) const noexcept;
	/** @brief Rebuilds the hidden-title menu when the visible count or captions change. */
	void refreshOverflow();
	/** @brief Opens the chevron's menu, or closes it when it is already open. */
	void toggleOverflow();
	/** @brief The first title in the overflow menu, or `-1` when every title fits. */
	int overflowFirstIndex() const;

	/** @brief The titles and their menus. */
	std::vector<Entry> entries;
	/** @brief The surface the menus open on, or null. */
	PopupHost* host = nullptr;
	/** @brief Index of the menu this bar opened, or `-1`. */
	mutable int openMenuIndex = -1;
	/** @brief Title hovered by the pointer, or `-1`. */
	int hoveredTitle = -1;
	/** @brief Title the dismissing press landed on, consumed by @ref Lotte::Gui::PopupHost::dismissed. */
	int pendingTitle = -1;
	/** @brief The menu of titles that do not fit, or null. */
	std::shared_ptr<Menu> overflow;
	/** @brief First title index in @ref overflow, or `-1`. */
	int overflowFirst = -1;
	/** @brief True while the chevron's menu is on the host. */
	mutable bool overflowOpen = false;
	/** @brief True while the pointer is over the chevron. */
	bool overflowHovered = false;
	/** @brief Opens the entry a row of @ref overflow names. */
	Elv::Util::ScopedConnection<Menu*, int> overflowLink;
	/** @brief Fallback look. */
	MenuBarStyle style;
	/** @brief Optional scaled style applied to owned popup menus and the overflow menu. */
	MenuStyle submenuStyle {};
	/** @brief True when @ref setSubmenuStyle has been called. */
	bool hasSubmenuStyle = false;
	/** @brief Caption painter, applied to titles and menus. */
	TextPainter textPainter;
	/** @brief Host measurer, applied to titles and menus. */
	TextMeasurer measurer;
	/** @brief Theme, applied to titles and menus. */
	const Theme* themedTheme = nullptr;
	/** @brief Remembers the outside press that dismissed a menu. */
	Elv::Util::ScopedConnection<glm::fvec2> dismissPointLink;
	/** @brief Clears the open state when the stack closes. */
	Elv::Util::ScopedConnection<> dismissalLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEMENU_HPP

