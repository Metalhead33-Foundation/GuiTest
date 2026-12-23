#ifndef LTETABBER_HPP
#define LTETABBER_HPP
/**
 * @file LteTabber.hpp
 * @brief A tab strip plus one visible page per tab.
 *
 * A tabber is what a `RadioGroup` is for. Each tab is a `Button` whose caption is the title, the
 * group makes the headers exclusive, and `RadioGroup::selectionChanged` is what switches the page
 * - so there is no second "selected index" state machine to keep in step with the buttons. The
 * pages are ordinary widgets: the current one is shown, the others are hidden, and the tabber
 * positions all of them in the content rectangle below the strip.
 *
 * @section lte_tabber_layout Layout
 *
 * The strip is `tabHeight` pixels tall and divides its width equally between the tabs; the pages
 * fill the rest. That is the whole layout - a tabber is not a layout engine, and a title longer
 * than its share clips. Headers and pages keep absolute rectangles, like every control here.
 *
 * @section lte_tabber_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the exclusive headers | `Button` + `RadioGroup` (`LteCheckBox.hpp`) | a tab-specific selection list |
 * | the page container | `std::shared_ptr<Widget>` children, as `GroupBox`/`ScrollArea` use | a page base class |
 * | the text | `Button::caption` and its `TextPainter` | a tab-title drawing path |
 * | geometry and state | `Gui::Widget` | a second widget base |
 *
 * @section lte_tabber_todos Deferred
 *
 * Overflow (a scrolling strip when the tabs do not fit), closable tabs, and keyboard traversal of
 * the strip; the last one waits for the focus router.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Which edge the tab strip sits on. */
enum class TabAlignment : std::uint8_t {
	Top,    /**< Strip above the pages. */
	Bottom, /**< Strip below the pages. */
	Left,   /**< Strip left of the pages. */
	Right   /**< Strip right of the pages. */
};

/** @brief The look a tabber falls back to. */
struct TabberStyle {
	/** @brief Strip background. */
	glm::fvec4 strip { 0.12f, 0.13f, 0.16f, 1.0f };
	/** @brief Strip height in pixels (also the strip width for Left/Right). */
	float tabHeight = 28.0f;
	/** @brief Gap between two headers, in pixels. */
	float tabGap = 2.0f;
	/** @brief Edge the strip occupies. */
	TabAlignment alignment = TabAlignment::Top;
	/** @brief Wrap headers into further rows when they do not fit. */
	bool multiline = false;
	/** @brief Smallest header width before a multiline strip wraps. */
	float minTabWidth = 52.0f;
	/** @brief Draw a close glyph on each header. */
	bool closable = false;
	/** @brief Size of the close glyph box. */
	float closeSize = 10.0f;
	/** @brief Close glyph colour. */
	glm::fvec4 closeColour { 0.82f, 0.80f, 0.72f, 1.0f };
};

/** @brief A tab strip with one visible page per tab. */
class MH_LOTTE_API Tabber : public Widget {
public:
	/** @brief Creates an empty tabber. */
	Tabber();

	/// @name Tabs
	///@{
	/**
	 * @brief Appends a tab.
	 * @param title Caption of the header (UTF-8).
	 * @param page Page widget shown when the tab is current; may be null for a title-only tab.
	 * @return Index of the new tab.
	 */
	int addTab(std::string title, std::shared_ptr<Widget> page = nullptr);
	/**
	 * @brief Removes a tab and its header.
	 * @param index Tab to remove.
	 * @return True when the index was in range.
	 */
	bool removeTab(int index);
	/** @brief Removes every tab. */
	void clearTabs();
	/** @brief Number of tabs. */
	std::size_t tabCount() const noexcept { return tabs.size(); }
	/** @brief The title of one tab, or an empty string. */
	const std::string& tabTitle(int index) const noexcept;
	/** @brief Replaces one tab's title. */
	void setTabTitle(int index, std::string title);
	/** @brief The page of one tab, or null. */
	const std::shared_ptr<Widget>& tabPage(int index) const noexcept;
	///@}

	/// @name Selection
	///@{
	/** @brief Index of the visible page, or `-1` when there is none. */
	int currentIndex() const noexcept { return current; }
	/** @brief Shows @p index and checks its header; out-of-range hides every page. */
	void setCurrentIndex(int index);
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const TabberStyle& tabberStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look and relayouts. */
	void setTabberStyle(const TabberStyle& value);
	/** @brief Installs the text painter the headers use (the caption seam). */
	void setHeaderPainter(TextPainter painter);
	/** @brief Draws the headers and the pages through a theme. */
	void setTheme(const Theme* theme);
	/** @brief A tabber reports the tab-list role and the current tab title as its value. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Role and current tab title value. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief The header button of one tab, or null. */
	Button* header(int index) noexcept;
	/** @brief The header rectangle of one tab, in window pixels. */
	Gfx::PixelRect tabHeaderRect(int index) const;
	/** @brief The close glyph rectangle of one tab, in window pixels. */
	Gfx::PixelRect closeRect(int index) const;
	///@}

	/// @name Widget
	///@{
	/** @brief Forwards the click to a header or to the current page. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Forwards motion to the headers and the current page. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Draws the strip and lays the tabs out; the children draw themselves. */
	void render(GuiRenderer& renderer) override;
	/** @brief Left/Right, Home/End (and Ctrl+Tab when it reaches the strip) select a tab. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief The strip takes the arrows and Ctrl+Tab, so it takes focus. */
	bool selectable() const noexcept override { return true; }
	/** @brief Yields the headers and the pages. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the headers and the pages. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the new index whenever the visible page changes. */
	Elv::Util::Signal<Tabber*, int> currentChanged;
	/** @brief Emitted when a close glyph is pressed; the host decides whether to remove the tab. */
	Elv::Util::Signal<int> tabCloseRequested;

protected:
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief One tab: its title, its page and its header button. */
	struct Tab {
		/** @brief Caption text, kept next to the button's caption for `tabTitle`. */
		std::string title;
		/** @brief The page; null for a title-only tab. */
		std::shared_ptr<Widget> page;
		/** @brief The header button; heap-owned so its address survives a vector move. */
		std::unique_ptr<Button> header;
	};

	/** @brief Positions the headers and the pages from the tabber's own rectangle. */
	void layout() override;
	/** @brief Applies @p index to the headers and the page visibility; emits when it changes. */
	void applyCurrent(int index);
	/** @brief Index of a header pointer, or `-1`. */
	int indexOfHeader(const AbstractButton* header) const noexcept;

	/** @brief The tabs, in strip order. */
	std::vector<Tab> tabs;
	/** @brief Makes the headers exclusive; it is what selects a tab. */
	RadioGroup headerGroup;
	/** @brief Index of the visible page, or `-1`. */
	int current = -1;
	/** @brief Set while the selection is being applied, so the group cannot re-enter. */
	bool applying = false;
	/** @brief Fallback look. */
	TabberStyle style;
	/** @brief Theme applied to headers and pages, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief The caption painter the headers use. */
	TextPainter headerPainter;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETABBER_HPP
