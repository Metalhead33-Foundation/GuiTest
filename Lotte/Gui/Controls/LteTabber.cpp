/**
 * @file LteTabber.cpp
 * @brief `Tabber`: the strip, the exclusive headers and the page switch.
 */
#include <Lotte/Gui/Controls/LteTabber.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/** @brief The empty title `tabTitle` returns for an out-of-range index. */
const std::string& noTitle() noexcept
{
	static const std::string empty;
	return empty;
}

/** @brief The null page `tabPage` returns for an out-of-range index. */
const std::shared_ptr<Widget>& noPage() noexcept
{
	static const std::shared_ptr<Widget> empty;
	return empty;
}

} // namespace

Tabber::Tabber()
{
	// A control that never opted in would start "disabled" (every bit clear means disabled).
	setFlag(true, WidgetStateFlag::Enabled);
	// The group is the only owner of the selection: a click on a header checks it, the group
	// unchecks the others and reports the new member, and that report changes the page. There is
	// deliberately no second "clicked header" path.
	headerGroup.selectionChanged.connect([this](RadioGroup*, AbstractButton* button) {
		if (!applying) {
			setCurrentIndex(indexOfHeader(button));
		}
	});
}

int Tabber::addTab(std::string title, std::shared_ptr<Widget> page)
{
	Tab tab;
	tab.title = title;
	tab.page = std::move(page);
	tab.header = std::make_unique<Button>();
	tab.header->setCaptionText(tab.title);
	tab.header->setCaptionAlign(LabelAlign::Centre);
	if (headerPainter) {
		tab.header->setCaptionPainter(headerPainter);
	}
	if (themedTheme) {
		tab.header->setTheme(themedTheme, ThemeElement::Button);
	}
	tab.header->setCheckable(true);
	headerGroup.add(*tab.header);
	tabs.push_back(std::move(tab));

	const int index = static_cast<int>(tabs.size()) - 1;
	if (current < 0) {
		// Only the first tab auto-selects: adding a second tab must not steal the page the caller
		// already showed, and it must not fire a selection change nobody caused.
		applyCurrent(index);
	} else if (tabs.back().page) {
		// Later tabs arrive hidden; `applyCurrent` is what would have done it.
		tabs.back().page->setHidden(true);
	}
	layout();
	return index;
}

bool Tabber::removeTab(int index)
{
	if (index < 0 || index >= static_cast<int>(tabs.size())) {
		return false;
	}
	headerGroup.remove(*tabs[index].header);
	tabs.erase(tabs.begin() + index);
	const int before = current;
	if (tabs.empty()) {
		applyCurrent(-1);
	} else if (current >= static_cast<int>(tabs.size())) {
		applyCurrent(static_cast<int>(tabs.size()) - 1);
	} else if (current == index) {
		applyCurrent(std::min(index, static_cast<int>(tabs.size()) - 1));
	} else if (current > index) {
		current = current - 1;
	}
	if (current != before) {
		currentChanged.emit(this, current);
	}
	layout();
	return true;
}

void Tabber::clearTabs()
{
	if (current != -1) {
		current = -1;
		currentChanged.emit(this, current);
	}
	headerGroup.clear();
	tabs.clear();
	layout();
}

const std::string& Tabber::tabTitle(int index) const noexcept
{
	if (index < 0 || index >= static_cast<int>(tabs.size())) {
		return noTitle();
	}
	return tabs[index].title;
}

void Tabber::setTabTitle(int index, std::string title)
{
	if (index < 0 || index >= static_cast<int>(tabs.size())) {
		return;
	}
	tabs[index].title = std::move(title);
	tabs[index].header->setCaptionText(tabs[index].title);
}

const std::shared_ptr<Widget>& Tabber::tabPage(int index) const noexcept
{
	if (index < 0 || index >= static_cast<int>(tabs.size())) {
		return noPage();
	}
	return tabs[index].page;
}

void Tabber::setCurrentIndex(int index)
{
	if (index < -1 || index >= static_cast<int>(tabs.size())) {
		index = -1;
	}
	if (index == current) {
		return;
	}
	applyCurrent(index);
	currentChanged.emit(this, current);
}

void Tabber::applyCurrent(int index)
{
	// The group is told first so `setCheckedIndex` cannot loop back through `selectionChanged`.
	applying = true;
	current = index;
	headerGroup.setCheckedIndex(index);
	for (std::size_t i = 0; i < tabs.size(); ++i) {
		if (tabs[i].page) {
			tabs[i].page->setHidden(static_cast<int>(i) != index);
		}
	}
	applying = false;
	layout();
}

void Tabber::setTabberStyle(const TabberStyle& value)
{
	style = value;
	layout();
}

void Tabber::setHeaderPainter(TextPainter painter)
{
	headerPainter = std::move(painter);
	for (Tab& tab : tabs) {
		tab.header->setCaptionPainter(headerPainter);
	}
}

void Tabber::setTheme(const Theme* theme)
{
	themedTheme = theme;
	for (Tab& tab : tabs) {
		tab.header->setTheme(theme, ThemeElement::Button);
	}
}

Button* Tabber::header(int index) noexcept
{
	if (index < 0 || index >= static_cast<int>(tabs.size())) {
		return nullptr;
	}
	return tabs[index].header.get();
}

int Tabber::indexOfHeader(const AbstractButton* target) const noexcept
{
	if (target == nullptr) {
		return -1;
	}
	for (std::size_t i = 0; i < tabs.size(); ++i) {
		if (tabs[i].header.get() == target) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

void Tabber::layout()
{
	if (layoutSuspended()) {
		return;
	}
	const glm::fvec2 origin = topLeft();
	const glm::fvec2 extent = size();
	const std::size_t count = tabs.size();
	if (count == 0) {
		return;
	}
	const float gap = std::max(style.tabGap, 0.0f);
	const float tabHeight = std::max(style.tabHeight, 1.0f);
	glm::fvec2 pageMin = origin;
	glm::fvec2 pageMax = origin + extent;

	if (style.alignment == TabAlignment::Left || style.alignment == TabAlignment::Right) {
		const float stripWidth = std::min(tabHeight, std::max(extent.x, 0.0f));
		const float stripX = style.alignment == TabAlignment::Left ? origin.x
			: origin.x + extent.x - stripWidth;
		float y = origin.y;
		for (Tab& tab : tabs) {
			tab.header->setPosition(glm::fvec2(stripX, y),
				glm::fvec2(stripX + stripWidth, std::min(y + tabHeight, origin.y + extent.y)));
			y += tabHeight + gap;
		}
		if (style.alignment == TabAlignment::Left) {
			pageMin.x = stripX + stripWidth;
		} else {
			pageMax.x = stripX;
		}
	} else {
		const float width = std::max(extent.x, 0.0f);
		int perRow = int(count);
		if (style.multiline) {
			const float minimum = std::max(style.minTabWidth, 1.0f);
			perRow = std::max(1, int(std::floor((width + gap) / (minimum + gap))));
		}
		perRow = std::max(1, std::min(perRow, int(count)));
		const int rows = (int(count) + perRow - 1) / perRow;
		const float contentWidth = std::max(width - gap * float(perRow - 1), 0.0f);
		const float tabWidth = perRow > 0 ? contentWidth / float(perRow) : width;
		const float stripHeight = float(rows) * tabHeight + float(rows - 1) * gap;
		const float stripY = style.alignment == TabAlignment::Top ? origin.y
			: origin.y + extent.y - stripHeight;
		for (std::size_t i = 0; i < count; ++i) {
			const int row = int(i) / perRow;
			const int column = int(i) % perRow;
			const float x = origin.x + float(column) * (tabWidth + gap);
			const float y = stripY + float(row) * (tabHeight + gap);
			tabs[i].header->setPosition(glm::fvec2(x, y),
				glm::fvec2(std::min(x + tabWidth, origin.x + width), y + tabHeight));
		}
		if (style.alignment == TabAlignment::Top) {
			pageMin.y = stripY + stripHeight;
		} else {
			pageMax.y = stripY;
		}
	}
	for (Tab& tab : tabs) {
		if (tab.page) {
			tab.page->setPosition(pageMin, pageMax);
		}
	}
}

Gfx::PixelRect Tabber::tabHeaderRect(int index) const
{
	Gfx::PixelRect rect;
	if (index < 0 || index >= int(tabs.size())) {
		return rect;
	}
	const glm::fvec2 minimum = glm::min(tabs[std::size_t(index)].header->topLeft(),
		tabs[std::size_t(index)].header->bottomRight());
	const glm::fvec2 maximum = glm::max(tabs[std::size_t(index)].header->topLeft(),
		tabs[std::size_t(index)].header->bottomRight());
	rect.x = minimum.x;
	rect.y = minimum.y;
	rect.width = maximum.x - minimum.x;
	rect.height = maximum.y - minimum.y;
	return rect;
}

Gfx::PixelRect Tabber::closeRect(int index) const
{
	Gfx::PixelRect rect;
	if (!style.closable || index < 0 || index >= int(tabs.size())) {
		return rect;
	}
	const Gfx::PixelRect headerRect = tabHeaderRect(index);
	const float size = std::min(std::max(style.closeSize, 2.0f),
		std::min(headerRect.width, headerRect.height));
	rect.x = headerRect.x + headerRect.width - size - 3.0f;
	rect.y = headerRect.y + (headerRect.height - size) * 0.5f;
	rect.width = size;
	rect.height = size;
	return rect;
}

bool Tabber::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					 std::uint8_t clicks)
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	const glm::fvec2 point = topLeft() + offset;
	if (state != 0 && style.closable) {
		for (int index = 0; index < int(tabs.size()); ++index) {
			const Gfx::PixelRect close = closeRect(index);
			if (point.x >= close.x && point.x <= close.x + close.width
				&& point.y >= close.y && point.y <= close.y + close.height) {
				tabCloseRequested(index);
				return true;
			}
		}
	}
	for (Tab& tab : tabs) {
		if (tab.header->contains(point)) {
			return tab.header->onClick(point - tab.header->topLeft(), button, state, clicks);
		}
	}
	if (current >= 0 && current < static_cast<int>(tabs.size()) && tabs[current].page) {
		Widget& page = *tabs[current].page;
		if (page.contains(point)) {
			return page.onClick(point - page.topLeft(), button, state, clicks);
		}
	}
	return true;
}

void Tabber::onPointerMove(const glm::fvec2& offset)
{
	const glm::fvec2 point = topLeft() + offset;
	for (Tab& tab : tabs) {
		if (tab.header->contains(point)) {
			tab.header->onPointerMove(point - tab.header->topLeft());
		} else if (tab.header->getFlag(WidgetStateFlag::InMouseFocus)) {
			// A far-away local point clears the hover bit the header would otherwise keep.
			tab.header->onPointerMove(glm::fvec2(-1.0f, -1.0f));
		}
	}
	if (current >= 0 && current < static_cast<int>(tabs.size()) && tabs[current].page) {
		Widget& page = *tabs[current].page;
		page.onPointerMove(point - page.topLeft());
	}
}

bool Tabber::keyPress(const KeyEvent& event)
{
	if (!event.pressed || tabs.empty() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	const int last = int(tabs.size()) - 1;
	// Ctrl+Tab is the strip's shortcut when the scene lets the strip see it; the plain arrows are
	// its everyday keyboard, and they work because the tabber itself is the focus stop.
	const bool ctrlTab = event.code == KeyCode::Tab
		&& hasModifier(event.modifiers, KeyModifier::Control);
	const bool previous = event.code == KeyCode::Left
		|| (ctrlTab && hasModifier(event.modifiers, KeyModifier::Shift));
	const bool next = event.code == KeyCode::Right || (ctrlTab && !previous);
	if (previous) {
		setCurrentIndex(current > 0 ? current - 1 : 0);
		return true;
	}
	if (next) {
		setCurrentIndex(current >= 0 && current < last ? current + 1 : std::max(current, 0));
		return true;
	}
	if (event.code == KeyCode::Home) {
		setCurrentIndex(0);
		return true;
	}
	if (event.code == KeyCode::End) {
		setCurrentIndex(last);
		return true;
	}
	return false;
}

void Tabber::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	layout();
	if (tabs.empty()) {
		return;
	}
	glm::fvec2 stripMin = glm::min(tabs.front().header->topLeft(), tabs.front().header->bottomRight());
	glm::fvec2 stripMax = glm::max(tabs.front().header->topLeft(), tabs.front().header->bottomRight());
	for (const Tab& tab : tabs) {
		stripMin = glm::min(stripMin, glm::min(tab.header->topLeft(), tab.header->bottomRight()));
		stripMax = glm::max(stripMax, glm::max(tab.header->topLeft(), tab.header->bottomRight()));
	}
	ColouredQuad strip;
	strip.topLeft = stripMin;
	strip.bottomRight = stripMax;
	strip.colour = style.strip;
	renderer.render(strip);

	if (style.closable) {
		for (int index = 0; index < int(tabs.size()); ++index) {
			const Gfx::PixelRect close = closeRect(index);
			const glm::fvec2 near(close.x + close.width * 0.25f, close.y + close.height * 0.25f);
			const glm::fvec2 far(close.x + close.width * 0.75f, close.y + close.height * 0.75f);
			ColouredLine first;
			first.position[0] = near;
			first.position[1] = far;
			first.colour = style.closeColour;
			first.thickness = 1.0f;
			renderer.render(first);
			ColouredLine second;
			second.position[0] = glm::fvec2(far.x, near.y);
			second.position[1] = glm::fvec2(near.x, far.y);
			second.colour = style.closeColour;
			second.thickness = 1.0f;
			renderer.render(second);
		}
	}
}

void Tabber::iterateOverChildren(const ChildIterator& iterator)
{
	for (Tab& tab : tabs) {
		iterator(*tab.header);
		if (tab.page) {
			iterator(*tab.page);
		}
	}
}

void Tabber::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const Tab& tab : tabs) {
		iterator(*tab.header);
		if (tab.page) {
			iterator(*tab.page);
		}
	}
}

void Tabber::timedUpdate(float)
{
}

AccessibleRole Tabber::accessibleRole() const noexcept
{
	return AccessibleRole::TabList;
}

AccessibleInfo Tabber::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	if (current >= 0)
		info.value = tabTitle(current);
	return info;
}

} // namespace Gui
} // namespace Lotte
