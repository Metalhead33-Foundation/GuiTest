#include "Lotte/Gui/Controls/LteMenu.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/** @brief A caption with its `&` mnemonic removed, and where the marked code point landed. */
struct ParsedCaption {
	std::string display;
	char32_t mnemonic = 0;
	std::size_t mnemonicByte = 0;
	std::size_t mnemonicLength = 0;
};

/** @brief ASCII case folding; non-ASCII mnemonics compare exactly. */
char32_t foldMnemonic(char32_t character) noexcept
{
	return character >= U'A' && character <= U'Z' ? character + (U'a' - U'A') : character;
}

/** @brief Parses the reference's ampersand syntax: `&File`, `&&` and a trailing `&`. */
ParsedCaption parseCaption(std::string_view raw)
{
	ParsedCaption parsed;
	for (std::size_t index = 0; index < raw.size();) {
		if (raw[index] != '&') {
			parsed.display.push_back(raw[index]);
			++index;
			continue;
		}
		if (index + 1 >= raw.size()) {
			parsed.display.push_back('&');
			++index;
			continue;
		}
		if (raw[index + 1] == '&') {
			parsed.display.push_back('&');
			index += 2;
			continue;
		}
		// One byte plus its continuation bytes is the code point the mnemonic names, even when the
		// face has no ASCII letter for it.
		std::size_t length = 1;
		while (index + 1 + length < raw.size()
			   && (static_cast<unsigned char>(raw[index + 1 + length]) & 0xC0u) == 0x80u) {
			++length;
		}
		const std::u32string decoded = Lotte::Text::decodeUtf8(raw.substr(index + 1, length));
		parsed.mnemonic = decoded.empty() ? 0 : decoded.front();
		parsed.mnemonicByte = parsed.display.size();
		parsed.mnemonicLength = length;
		parsed.display.append(raw.substr(index + 1, length));
		index += 1 + length;
	}
	return parsed;
}

/**
 * @brief Draws the mnemonic underline below the marked code point.
 *
 * The caption painter owns the glyphs, so the bar cannot ask it for a per-run underline without a
 * second text contract. It can measure the prefix and the marked code point, though, which is enough
 * for the one line a mnemonic needs - and it works for any host painter that also has a measurer.
 */
void underlineMnemonic(GuiRenderer& renderer, const ParsedCaption& caption,
					   const glm::fvec2& textTopLeft, float rowHeight,
					   const Text::TextAttributes& attributes, const TextMeasurer& measurer)
{
	if (!measurer || caption.mnemonic == 0 || caption.mnemonicLength == 0) {
		return;
	}
	const glm::fvec2 full = measurer(caption.display, attributes);
	const float offset =
		measurer(caption.display.substr(0, caption.mnemonicByte), attributes).x;
	const float width =
		measurer(caption.display.substr(caption.mnemonicByte, caption.mnemonicLength),
				 attributes).x;
	const float textHeight = full.y > 0.0f ? full.y : attributes.size;
	const float thickness = std::max(1.0f, textHeight * 0.06f);
	const float textTop = textTopLeft.y + (rowHeight - textHeight) * 0.5f;
	const float y = std::min(textTop + textHeight * 0.88f,
							 textTopLeft.y + rowHeight - thickness - 1.0f);
	ColouredQuad line;
	line.topLeft = glm::fvec2(textTopLeft.x + offset, y);
	line.bottomRight = glm::fvec2(textTopLeft.x + offset + std::max(width, 1.0f),
								  y + thickness);
	line.colour = attributes.colour;
	renderer.render(line);
}

/** @brief The bit a state flag stands for, so a mask can be built without a new operator. */
constexpr WidgetState bit(WidgetStateFlag flag) noexcept
{
	return static_cast<WidgetState>(flag);
}

/** @brief True when @p widget is one of @p host's open levels. */
bool hostHas(const PopupHost* host, const Widget* widget)
{
	if (host == nullptr || widget == nullptr) {
		return false;
	}
	for (const std::shared_ptr<Widget>& level : host->contents()) {
		if (level.get() == widget) {
			return true;
		}
	}
	return false;
}

/** @brief The next index from @p index in @p direction that is neither a separator nor disabled. */
int nextSelectable(const std::vector<MenuItem>& items, int index, int direction)
{
	const int count = int(items.size());
	if (count == 0) {
		return -1;
	}
	for (int step = 1; step <= count; ++step) {
		int candidate = (index + direction * step) % count;
		if (candidate < 0) {
			candidate += count;
		}
		const MenuItem& item = items[std::size_t(candidate)];
		if (!item.separator && item.enabled) {
			return candidate;
		}
	}
	return -1;
}

} // namespace

Menu::Menu()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

void Menu::setItems(std::vector<MenuItem> items)
{
	itemList = std::move(items);
	forgetSubmenu();
	pressedRow = -1;
	current = firstSelectableIndex();
}

const MenuItem* Menu::item(int index) const noexcept
{
	if (index < 0 || index >= int(itemList.size())) {
		return nullptr;
	}
	return &itemList[std::size_t(index)];
}

void Menu::addItem(MenuItem item)
{
	itemList.push_back(std::move(item));
	if (current < 0) {
		current = firstSelectableIndex();
	}
}

void Menu::addItem(std::string text)
{
	MenuItem item;
	item.text = std::move(text);
	addItem(std::move(item));
}

void Menu::addSeparator()
{
	addItem(MenuItem::makeSeparator());
}

void Menu::addSubmenu(std::string caption, std::shared_ptr<Menu> submenu)
{
	addItem(MenuItem::makeSubmenu(std::move(caption), std::move(submenu)));
}

void Menu::setItemText(int index, std::string text)
{
	if (index < 0 || index >= int(itemList.size())) {
		return;
	}
	itemList[std::size_t(index)].text = std::move(text);
}

void Menu::setItemEnabled(int index, bool enabled)
{
	if (index < 0 || index >= int(itemList.size())) {
		return;
	}
	MenuItem& target = itemList[std::size_t(index)];
	target.enabled = enabled;
	if (!enabled && current == index) {
		current = firstSelectableIndex();
	}
}

void Menu::setItemChecked(int index, bool checked)
{
	if (index < 0 || index >= int(itemList.size())) {
		return;
	}
	MenuItem& target = itemList[std::size_t(index)];
	if (target.separator) {
		return;
	}
	target.checked = checked;
	target.checkable = true;
}

void Menu::setItemIcon(int index, const ListRowIcon& icon)
{
	if (index < 0 || index >= int(itemList.size())) {
		return;
	}
	itemList[std::size_t(index)].icon = icon;
}

int Menu::mergeIndexFor(const std::string& key) const
{
	for (std::size_t index = 0; index < itemList.size(); ++index) {
		const MenuItem& item = itemList[index];
		if (item.separator) {
			continue;
		}
		const std::string& itemKey = item.mergeKey.empty() ? item.text : item.mergeKey;
		if (itemKey == key) {
			return int(index);
		}
	}
	return -1;
}

void Menu::merge(const Menu& source)
{
	bool changed = false;
	for (const MenuItem& incoming : source.itemList) {
		const std::string key = incoming.mergeKey.empty() ? incoming.text : incoming.mergeKey;
		const int match = mergeIndexFor(key);
		switch (incoming.mergeAction) {
		case MenuMerge::Add:
			itemList.push_back(incoming);
			changed = true;
			break;
		case MenuMerge::Replace:
			if (match >= 0) {
				itemList[std::size_t(match)] = incoming;
			} else {
				itemList.push_back(incoming);
			}
			changed = true;
			break;
		case MenuMerge::Remove:
			if (match >= 0) {
				itemList.erase(itemList.begin() + match);
				changed = true;
			}
			break;
		case MenuMerge::MergeItems:
			if (match >= 0 && itemList[std::size_t(match)].submenu && incoming.submenu) {
				itemList[std::size_t(match)].submenu->merge(*incoming.submenu);
				changed = true;
			} else {
				itemList.push_back(incoming);
				changed = true;
			}
			break;
		}
	}
	if (changed) {
		forgetSubmenu();
		pressedRow = -1;
		current = firstSelectableIndex();
	}
}

void Menu::setCurrentIndex(int index)
{
	if (index < 0 || index >= int(itemList.size())) {
		current = -1;
		return;
	}
	const MenuItem& target = itemList[std::size_t(index)];
	current = (!target.separator && target.enabled) ? index : -1;
}

int Menu::firstSelectableIndex() const noexcept
{
	for (std::size_t index = 0; index < itemList.size(); ++index) {
		if (!itemList[index].separator && itemList[index].enabled) {
			return int(index);
		}
	}
	return -1;
}

int Menu::mnemonicIndex(char32_t character) const
{
	const char32_t folded = foldMnemonic(character);
	for (std::size_t index = 0; index < itemList.size(); ++index) {
		const MenuItem& entry = itemList[index];
		if (entry.separator || !entry.enabled) {
			continue;
		}
		const char32_t mnemonic = parseCaption(entry.text).mnemonic;
		if (mnemonic != 0 && foldMnemonic(mnemonic) == folded) {
			return int(index);
		}
	}
	return -1;
}

bool Menu::activateMnemonic(char32_t character)
{
	const int index = mnemonicIndex(character);
	return index >= 0 && activateIndex(index);
}

void Menu::setPopupHost(PopupHost* popupHost)
{
	host = popupHost;
	levelLink.disconnect();
	dismissalLink.disconnect();
	if (host == nullptr) {
		forgetSubmenu();
		return;
	}
	// The host can close our submenu on its own (Escape, a press outside, a replacement); the
	// bookkeeping follows instead of holding a row marked open with nothing beside it.
	levelLink = Elv::Util::ScopedConnection<Widget*>(
		host->levelClosed.connect([this](Widget* closed) {
			const std::shared_ptr<Menu> open = openSubmenuWidget.lock();
			if (open && closed == open.get()) {
				forgetSubmenu();
			}
		}));
	dismissalLink = Elv::Util::ScopedConnection<>(host->dismissed.connect([this] {
		forgetSubmenu();
		pressedRow = -1;
	}));
}

bool Menu::isOpen() const noexcept
{
	return hostHas(host, this);
}

bool Menu::hasLeadingContent() const noexcept
{
	for (const MenuItem& entry : itemList) {
		if (!entry.separator && (entry.checkable || entry.icon.visible())) {
			return true;
		}
	}
	return false;
}

glm::fvec2 Menu::preferredSize() const
{
	// The bands are estimated without a destination: the authored slice is what a normal-size menu
	// wears, and `borderWidths` clamps only when the destination is too small to hold it.
	glm::fvec4 bands(style.frameWidth);
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin = themedTheme->skin(ThemeElement::Menu, state())) {
			if (skin->binding.texture != 0u) {
				bands = skin->borderWidths(glm::fvec2(1.0e6f));
			}
		}
	}
	float textWidth = 0.0f;
	bool hasSubmenu = false;
	std::size_t separators = 0;
	// Measuring uses the style of a real row, not the "no row" state: a theme is allowed to answer a
	// disabled or hovered variant with a different size, and neither is the width the menu needs.
	const int sample = std::max(firstSelectableIndex(), 0);
	const Text::TextAttributes attributes = rowAttributes(sample);
	for (const MenuItem& entry : itemList) {
		if (entry.separator) {
			++separators;
			continue;
		}
		hasSubmenu = hasSubmenu || (entry.submenu != nullptr);
		if (measurer) {
			textWidth = std::max(textWidth,
				measurer(parseCaption(entry.text).display, attributes).x);
		}
	}
	const float rows = float(itemList.size() - separators) * std::max(style.rowHeight, 1.0f);
	const float separatorHeight = float(separators) * std::max(style.separatorHeight, 0.0f);
	const float leading = hasLeadingContent()
		? std::max(style.leadingWidth, 0.0f) + std::max(style.leadingGap, 0.0f) : 0.0f;
	const float width = std::max(style.minimumWidth,
		textWidth + leading + 2.0f * std::max(style.textPadding, 0.0f)
			+ (hasSubmenu ? std::max(style.submenuWidth, 0.0f) : 0.0f)
			+ bands.x + bands.z + 2.0f * std::max(style.contentPadding.x, 0.0f));
	const float height = rows + separatorHeight + bands.y + bands.w
		+ 2.0f * std::max(style.contentPadding.y, 0.0f);
	return glm::fvec2(std::max(width, 1.0f), std::max(height, 1.0f));
}

glm::fvec4 Menu::frameBands() const
{
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin = themedTheme->skin(ThemeElement::Menu, state())) {
			if (skin->binding.texture != 0u) {
				return clampedBorders(*skin, size());
			}
		}
	}
	const float band = std::max(style.frameWidth, 0.0f);
	return glm::fvec4(band);
}

Gfx::PixelRect Menu::itemRect(int index) const
{
	Gfx::PixelRect rect;
	if (index < 0 || index >= int(itemList.size())) {
		return rect;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec4 bands = frameBands();
	const float left = minimum.x + bands.x + std::max(style.contentPadding.x, 0.0f);
	const float width = std::max(0.0f,
		maximum.x - minimum.x - bands.x - bands.z - 2.0f * std::max(style.contentPadding.x, 0.0f));
	float y = minimum.y + bands.y + std::max(style.contentPadding.y, 0.0f);
	for (int row = 0; row < index; ++row) {
		y += itemList[std::size_t(row)].separator ? std::max(style.separatorHeight, 0.0f)
												  : std::max(style.rowHeight, 1.0f);
	}
	const float height = itemList[std::size_t(index)].separator
		? std::max(style.separatorHeight, 0.0f)
		: std::max(style.rowHeight, 1.0f);
	rect.x = left;
	rect.y = y;
	rect.width = width;
	rect.height = height;
	return rect;
}

int Menu::itemAt(const glm::fvec2& offset) const
{
	const glm::fvec2 point = topLeft() + offset;
	for (int index = 0; index < int(itemList.size()); ++index) {
		const Gfx::PixelRect rect = itemRect(index);
		if (point.x >= rect.x && point.x <= rect.x + rect.width && point.y >= rect.y
			&& point.y <= rect.y + rect.height) {
			return index;
		}
	}
	return -1;
}

WidgetState Menu::rowState(int index) const noexcept
{
	const MenuItem* target = item(index);
	WidgetState bits = 0;
	if (target != nullptr && target->enabled && !target->separator) {
		bits |= bit(WidgetStateFlag::Enabled);
	}
	if (index >= 0 && index == current) {
		bits |= bit(WidgetStateFlag::InMouseFocus);
	}
	if (index >= 0 && index == openSubmenuIndex) {
		bits |= bit(WidgetStateFlag::Clicked);
	}
	return bits;
}

Text::TextAttributes Menu::rowAttributes(int index) const
{
	Text::TextAttributes attributes;
	bool fromTheme = false;
	if (themedTheme != nullptr) {
		const WidgetState bits = rowState(index);
		if (const std::optional<Text::TextAttributes> element =
				themedTheme->elementTextStyle(ThemeElement::MenuItem, bits)) {
			attributes = *element;
			fromTheme = true;
		} else if (const std::optional<Text::TextAttributes> role =
					   themedTheme->textStyle(ThemeTextRole::Label, bits)) {
			attributes = *role;
			fromTheme = true;
		}
	}
	const MenuItem* target = item(index);
	const bool enabled = target == nullptr || (target->enabled && !target->separator);
	if (!fromTheme) {
		attributes.colour = !enabled ? style.itemTextDisabled
			: (index >= 0 && index == current ? style.itemTextHover : style.itemText);
	} else if (!enabled) {
		// A disabled row must look disabled whatever the theme says; the state bits already ask for
		// the disabled variant, and this is the fallback for a theme that does not answer one.
		attributes.colour = style.itemTextDisabled;
	}
	return attributes;
}

void Menu::forgetSubmenu()
{
	openSubmenuIndex = -1;
	openSubmenuWidget.reset();
}


void Menu::moveCurrent(int direction)
{
	if (itemList.empty()) {
		return;
	}
	if (current < 0) {
		// A menu that just opened starts at the first selectable row whichever arrow moved it.
		current = firstSelectableIndex();
		return;
	}
	const int next = nextSelectable(itemList, current, direction);
	if (next >= 0) {
		current = next;
	}
}

bool Menu::activateIndex(int index)
{
	const MenuItem* target = item(index);
	if (target == nullptr || target->separator || !target->enabled) {
		return false;
	}
	if (target->submenu) {
		if (openSubmenuIndex == index && host != nullptr
			&& host->content() == target->submenu.get()) {
			closeSubmenu();
		} else {
			openSubmenu(index);
		}
		return true;
	}
	// Close first, then report: a handler is allowed to open a dialog, and a menu that closed itself
	// afterwards would dismiss that dialog's surface instead of its own.
	const int committed = index;
	if (host != nullptr) {
		host->close();
	}
	triggered(this, committed);
	return true;
}

void Menu::openSubmenu(int index)
{
	MenuItem* target = index >= 0 && index < int(itemList.size()) ? &itemList[std::size_t(index)]
																  : nullptr;
	if (target == nullptr || target->separator || !target->enabled || !target->submenu
		|| host == nullptr) {
		return;
	}
	current = index;
	const std::shared_ptr<Menu> submenu = target->submenu;
	if (host->content() == submenu.get()) {
		openSubmenuIndex = index;
		openSubmenuWidget = submenu;
		return;
	}
	// A row can only have one open child: close the previous one before the new one is placed.
	if (const std::shared_ptr<Menu> open = openSubmenuWidget.lock()) {
		if (host->content() == open.get()) {
			host->closeTop();
		}
	}
	submenu->setPopupHost(host);
	submenu->setTextPainter(textPainter);
	submenu->setTextMeasurer(measurer);
	submenu->setTheme(themedTheme);
	submenu->setMenuStyle(style);

	const Gfx::PixelRect row = itemRect(index);
	const glm::fvec2 extent = submenu->preferredSize();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	// The submenu's first *row* lines up with the parent row: a frame and its padding are art, and
	// aligning the frames instead would drop the first caption half a band below the one beside it.
	const float rowInset = submenu->itemCount() > 0
		? submenu->itemRect(0).y - submenu->topLeft().y : 0.0f;
	glm::fvec2 origin(maximum.x - 1.0f, row.y - rowInset);
	const glm::fvec2* bounds = host->bounds();
	if (bounds[1].x > 0.0f && bounds[1].y > 0.0f) {
		if (origin.x + extent.x > bounds[1].x) {
			// No room on the right: open to the left of the parent, then clamp if even that does not
			// fit (a menu wider than the window is still shown, clipped by the surface).
			origin.x = minimum.x - extent.x + 1.0f;
		}
		origin.x = std::max(bounds[0].x, std::min(origin.x, bounds[1].x - extent.x));
		origin.y = std::max(bounds[0].y, std::min(origin.y, bounds[1].y - extent.y));
	}
	submenu->setPosition(origin, origin + extent);
	submenu->setCurrentIndex(submenu->firstSelectableIndex());
	openSubmenuIndex = index;
	openSubmenuWidget = submenu;
	host->push(submenu);
}


void Menu::closeSubmenu()
{
	if (const std::shared_ptr<Menu> open = openSubmenuWidget.lock()) {
		if (host != nullptr && host->content() == open.get()) {
			host->closeTop();
		}
	}
	forgetSubmenu();
}

bool Menu::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				   std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	const int row = itemAt(offset);
	if (state != 0) {
		pressedRow = row;
		const MenuItem* target = item(row);
		if (target != nullptr && !target->separator && target->enabled) {
			current = row;
			if (target->submenu) {
				// A submenu opens on the press, so the press that chose the parent row and the
				// release that follows both belong to the parent and neither reaches the child.
				if (openSubmenuIndex == row && host != nullptr
					&& host->content() == target->submenu.get()) {
					closeSubmenu();
				} else {
					openSubmenu(row);
				}
			} else if (openSubmenuIndex >= 0) {
				closeSubmenu();
			}
		} else {
			current = -1;
			if (openSubmenuIndex >= 0) {
				closeSubmenu();
			}
		}
		return true;
	}
	const bool completed = pressedRow >= 0 && row == pressedRow;
	const int committed = pressedRow;
	pressedRow = -1;
	if (completed) {
		const MenuItem* target = item(committed);
		if (target != nullptr && !target->separator && target->enabled && !target->submenu) {
			activateIndex(committed);
		}
	}
	return true;
}

void Menu::onPointerMove(const glm::fvec2& offset)
{
	const glm::fvec2 point = topLeft() + offset;
	if (!contains(point)) {
		// Leaving the menu must not close its submenu: the pointer is on its way to the child, which
		// is beside this rectangle, not inside it.
		return;
	}
	const int row = itemAt(offset);
	if (row < 0) {
		// The pointer is on the frame or in the padding, not on a row. Crossing that strip is how a
		// pointer travels from a submenu's parent row to the child itself, so closing here would make
		// the child unreachable; a click still clears the highlight.
		return;
	}
	const MenuItem* target = item(row);
	const bool selectable = target != nullptr && !target->separator && target->enabled;
	if (row == current) {
		if (selectable && target->submenu && openSubmenuIndex != row) {
			openSubmenu(row);
		}
		return;
	}
	current = selectable ? row : -1;
	if (selectable && target->submenu) {
		openSubmenu(row);
	} else if (openSubmenuIndex >= 0) {
		closeSubmenu();
	}
}


bool Menu::keyPress(const KeyEvent& event)
{
	if (!event.pressed || hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	// A menu is modal, so the bare mnemonic letter is enough; Alt is accepted because the same
	// events arrive at an open menu from a backend that was still in "menu mode".
	if (event.character != 0 && !hasModifier(event.modifiers, KeyModifier::Control)
		&& activateMnemonic(event.character)) {
		return true;
	}
	switch (event.code) {
	case KeyCode::Up:
		moveCurrent(-1);
		return true;
	case KeyCode::Down:
		moveCurrent(1);
		return true;
	case KeyCode::Home:
		current = firstSelectableIndex();
		return true;
	case KeyCode::End: {
		for (int index = int(itemList.size()) - 1; index >= 0; --index) {
			if (!itemList[std::size_t(index)].separator && itemList[std::size_t(index)].enabled) {
				current = index;
				break;
			}
		}
		return true;
	}
	case KeyCode::Enter:
	case KeyCode::Space:
		return current >= 0 ? activateIndex(current) : false;
	case KeyCode::Right:
		if (current >= 0 && item(current) != nullptr && item(current)->submenu != nullptr) {
			openSubmenu(current);
			return true;
		}
		return false;
	case KeyCode::Left:
		// Left closes the child first; on a menu that has none, it backs out of a submenu towards
		// the base menu, which is the keyboard's version of moving the pointer left.
		if (openSubmenuIndex >= 0) {
			closeSubmenu();
			return true;
		}
		if (host != nullptr && !host->contents().empty()
			&& host->contents().front().get() != this) {
			host->closeTop();
			return true;
		}
		return false;
	case KeyCode::Escape:
	case KeyCode::Tab:
		return false;
	default:
		return false;
	}
}

void Menu::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void Menu::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

void Menu::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	// The body asks for `Expanded` while a submenu is open, so a theme can style a menu that has
	// unfolded something without a menu-specific flag.
	setFlag<WidgetStateFlag::Expanded>(openSubmenuIndex >= 0);
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}
	const auto flat = [&renderer](const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
								  const glm::fvec4& colour) {
		ColouredQuad quad;
		quad.topLeft = topLeft;
		quad.bottomRight = bottomRight;
		quad.colour = colour;
		renderer.render(quad);
	};

	bool skinDrawn = false;
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin = themedTheme->skin(ThemeElement::Menu, state())) {
			if (skin->binding.texture != 0u) {
				drawSkin(renderer, *skin, minimum, maximum, glm::fvec4(1.0f),
						 clampedBorders(*skin, size()));
				skinDrawn = true;
			}
		}
	}
	if (!skinDrawn) {
		flat(minimum, maximum, style.background);
		const float band = std::max(style.frameWidth, 0.0f);
		if (band > 0.0f) {
			flat(minimum, glm::fvec2(minimum.x + band, maximum.y), style.frame);
			flat(glm::fvec2(maximum.x - band, minimum.y), maximum, style.frame);
			flat(glm::fvec2(minimum.x + band, minimum.y),
				 glm::fvec2(maximum.x - band, minimum.y + band), style.frame);
			flat(glm::fvec2(minimum.x + band, maximum.y - band),
				 glm::fvec2(maximum.x - band, maximum.y), style.frame);
		}
	}

	const bool leadingColumn = hasLeadingContent();
	for (int index = 0; index < int(itemList.size()); ++index) {
		const MenuItem& entry = itemList[std::size_t(index)];
		const Gfx::PixelRect rect = itemRect(index);
		if (rect.width <= 0.0f || rect.height <= 0.0f) {
			continue;
		}
		const glm::fvec2 rowTopLeft(rect.x, rect.y);
		const glm::fvec2 rowBottomRight(rect.x + rect.width, rect.y + rect.height);
		if (entry.separator) {
			const float thickness = std::max(1.0f, rect.height * 0.12f);
			const float y = rect.y + (rect.height - thickness) * 0.5f;
			flat(glm::fvec2(rect.x, y), glm::fvec2(rect.x + rect.width, y + thickness),
				 style.separator);
			continue;
		}

		if (index == current || index == openSubmenuIndex) {
			bool highlightDrawn = false;
			if (themedTheme != nullptr) {
				if (const std::optional<ThemeSkin> skin =
						themedTheme->skin(ThemeElement::MenuItem, rowState(index))) {
					if (skin->binding.texture != 0u) {
						drawSkin(renderer, *skin, rowTopLeft, rowBottomRight, glm::fvec4(1.0f));
						highlightDrawn = true;
					}
				}
			}
			if (!highlightDrawn) {
				flat(rowTopLeft, rowBottomRight, style.highlight);
			}
		}

		const bool hasSubmenu = entry.submenu != nullptr;
		const ParsedCaption caption = parseCaption(entry.text);
		const Text::TextAttributes attributes = rowAttributes(index);
		float textLeft = rect.x + std::max(style.textPadding, 0.0f);
		if (leadingColumn) {
			const float leadingWidth = std::max(style.leadingWidth, 0.0f);
			const float leadingLeft = textLeft;
			if (entry.icon.visible()) {
				const float height = std::min(entry.icon.size.y, std::max(rect.height, 1.0f));
				const float width = std::min(entry.icon.size.x * (height / entry.icon.size.y),
											 leadingWidth);
				const float iconTop = rect.y + (rect.height - height) * 0.5f;
				ColouredTexturedQuad quad;
				quad.topLeft = glm::fvec2(leadingLeft, iconTop);
				quad.bottomRight = glm::fvec2(leadingLeft + width, iconTop + height);
				quad.uv[0] = entry.icon.coordinates.first;
				quad.uv[1] = entry.icon.coordinates.second;
				quad.binding = entry.icon.binding;
				quad.colour = glm::fvec4(1.0f);
				renderer.render(quad);
			} else if (entry.checkable && entry.checked && textPainter) {
				const std::string& mark = entry.radio ? style.radioMark : style.checkMark;
				if (!mark.empty()) {
					TextBlock glyph;
					glyph.text = mark;
					glyph.attributes = attributes;
					glyph.topLeft = glm::fvec2(leadingLeft, rect.y);
					glyph.bottomRight = glm::fvec2(leadingLeft + leadingWidth,
												  rect.y + rect.height);
					glyph.align = LabelAlign::Centre;
					textPainter(glyph, renderer);
				}
			}
			textLeft += leadingWidth + std::max(style.leadingGap, 0.0f);
		}
		if (textPainter) {
			TextBlock block;
			block.text = caption.display;
			block.attributes = attributes;
			block.topLeft = glm::fvec2(textLeft, rect.y);
			block.bottomRight = glm::fvec2(
				rect.x + rect.width - (hasSubmenu ? std::max(style.submenuWidth, 0.0f) : 0.0f),
				rect.y + rect.height);
			block.align = LabelAlign::Left;
			textPainter(block, renderer);
			underlineMnemonic(renderer, caption, block.topLeft, rect.height, block.attributes,
							  measurer);
		}

		if (hasSubmenu) {
			const float size = std::min(std::max(style.arrowSize, 1.0f), rect.height * 0.6f);
			const glm::fvec2 tip(rect.x + rect.width - std::max(style.submenuWidth, 0.0f) * 0.35f,
								 rect.y + rect.height * 0.5f);
			ColouredTriangle arrow;
			arrow.position[0] = tip + glm::fvec2(-size * 0.5f, -size * 0.5f);
			arrow.position[1] = tip + glm::fvec2(-size * 0.5f, size * 0.5f);
			arrow.position[2] = tip + glm::fvec2(size * 0.5f, 0.0f);
			arrow.colour = entry.enabled ? style.arrow : style.itemTextDisabled;
			renderer.render(arrow);
		}
	}
}

MenuBar::MenuBar()
{
	setFlag<WidgetStateFlag::Enabled>(true);
}

MenuBar::~MenuBar()
{
	// Disconnect first: closing a level emits `dismissed`, and this bar's own handler must not try to
	// open a menu while the bar is being destroyed.
	dismissPointLink.disconnect();
	dismissalLink.disconnect();
	overflowLink.disconnect();
	// The host keeps a shared reference to an open menu, so a bar that is destroyed while its menu
	// is up would leave a pop-up with no owner. Close only our own levels, never somebody else's.
	if (host != nullptr) {
		if (overflow && hostHas(host, overflow.get())) {
			host->closeContent(overflow.get());
		}
		for (const Entry& entry : entries) {
			if (entry.menu && hostHas(host, entry.menu.get())) {
				host->closeContent(entry.menu.get());
			}
		}
	}
}

void MenuBar::setMenus(std::vector<Entry> menuEntries)
{
	if (host != nullptr) {
		closeMenu();
	}
	entries = std::move(menuEntries);
	openMenuIndex = -1;
	hoveredTitle = -1;
	pendingTitle = -1;
	overflowLink.disconnect();
	overflow.reset();
	overflowFirst = -1;
	overflowOpen = false;
	overflowHovered = false;
	for (Entry& entry : entries) {
		if (entry.menu) {
			prepareMenu(*entry.menu);
		}
	}
}

void MenuBar::addMenu(std::string title, std::shared_ptr<Menu> menu)
{
	Entry entry;
	entry.title = std::move(title);
	entry.menu = std::move(menu);
	if (entry.menu) {
		prepareMenu(*entry.menu);
	}
	entries.push_back(std::move(entry));
	overflowFirst = -1;
}

Menu* MenuBar::menuAt(int index) const noexcept
{
	if (index < 0 || index >= int(entries.size())) {
		return nullptr;
	}
	return entries[std::size_t(index)].menu.get();
}

void MenuBar::prepareMenu(Menu& menu) const
{
	menu.setTextPainter(textPainter);
	menu.setTextMeasurer(measurer);
	menu.setTheme(themedTheme);
	if (hasSubmenuStyle) {
		menu.setMenuStyle(submenuStyle);
	}
	if (host != nullptr) {
		menu.setPopupHost(host);
	}
	for (const MenuItem& item : menu.items()) {
		if (item.submenu) {
			prepareMenu(*item.submenu);
		}
	}
}

void MenuBar::setSubmenuStyle(const MenuStyle& value)
{
	submenuStyle = value;
	hasSubmenuStyle = true;
	for (Entry& entry : entries) {
		if (entry.menu) {
			prepareMenu(*entry.menu);
		}
	}
	if (overflow) {
		prepareMenu(*overflow);
	}
}

Text::TextAttributes MenuBar::titleAttributes() const
{
	Text::TextAttributes attributes;
	attributes.colour = style.titleText;
	if (themedTheme != nullptr) {
		if (const std::optional<Text::TextAttributes> element =
				themedTheme->elementTextStyle(ThemeElement::MenuBar, state())) {
			return *element;
		}
		if (const std::optional<Text::TextAttributes> role =
				themedTheme->textStyle(ThemeTextRole::Label, state())) {
			return *role;
		}
	}
	return attributes;
}

WidgetState MenuBar::titleState(int index) const noexcept
{
	WidgetState bits = bit(WidgetStateFlag::Enabled);
	if (index >= 0 && index == openMenuIndex) {
		bits |= bit(WidgetStateFlag::Clicked);
	} else if (index >= 0 && index == hoveredTitle) {
		bits |= bit(WidgetStateFlag::InMouseFocus);
	}
	return bits;
}

float MenuBar::titleWidth(int index) const
{
	if (style.titleWidth > 0.0f) {
		return style.titleWidth;
	}
	if (index >= 0 && index < int(entries.size()) && measurer) {
		return measurer(parseCaption(entries[std::size_t(index)].title).display,
			titleAttributes()).x
			+ 2.0f * std::max(style.titlePadding, 0.0f);
	}
	return std::max(style.minimumTitleWidth, 1.0f);
}

int MenuBar::visibleTitleCount() const
{
	if (entries.empty()) {
		return 0;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float available = std::max(maximum.x - minimum.x, 0.0f);
	float total = 0.0f;
	for (int index = 0; index < int(entries.size()); ++index) {
		total += titleWidth(index);
	}
	// The epsilon keeps a bar whose titles exactly fill it from reserving a chevron for nothing.
	if (total <= available + 0.01f) {
		return int(entries.size());
	}
	const float reserve = std::max(style.overflowWidth, 1.0f);
	const float room = available - reserve;
	float used = 0.0f;
	int count = 0;
	for (int index = 0; index < int(entries.size()); ++index) {
		const float width = titleWidth(index);
		if (used + width > room + 0.01f) {
			break;
		}
		used += width;
		++count;
	}
	return count;
}

int MenuBar::overflowFirstIndex() const
{
	const int visible = visibleTitleCount();
	return visible < int(entries.size()) ? visible : -1;
}

bool MenuBar::hasOverflow() const
{
	return overflowFirstIndex() >= 0;
}

Gfx::PixelRect MenuBar::overflowRect() const
{
	Gfx::PixelRect rect;
	const int first = overflowFirstIndex();
	if (first < 0) {
		return rect;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	float x = minimum.x;
	for (int index = 0; index < first; ++index) {
		x += titleWidth(index);
	}
	rect.x = std::min(x, maximum.x);
	rect.y = minimum.y;
	rect.width = std::min(std::max(style.overflowWidth, 1.0f), std::max(maximum.x - rect.x, 0.0f));
	rect.height = std::max(maximum.y - minimum.y, 0.0f);
	return rect;
}

void MenuBar::refreshOverflow()
{
	const int first = overflowFirstIndex();
	if (first < 0) {
		if (host != nullptr && overflowOpen && overflow && hostHas(host, overflow.get())) {
			host->close();
		}
		overflowLink.disconnect();
		overflow.reset();
		overflowFirst = -1;
		overflowOpen = false;
		return;
	}
	const int hidden = int(entries.size()) - first;
	if (overflow && overflowFirst == first && int(overflow->itemCount()) == hidden) {
		return;
	}
	if (!overflow) {
		overflow = std::make_shared<Menu>();
		overflowLink = Elv::Util::ScopedConnection<Menu*, int>(
			overflow->triggered.connect([this](Menu*, int row) {
				const int target = overflowFirst + row;
				overflowOpen = false;
				if (target >= 0 && target < int(entries.size())) {
					openMenu(target);
				}
			}));
	}
	std::vector<MenuItem> rows;
	rows.reserve(std::size_t(hidden));
	for (int index = first; index < int(entries.size()); ++index) {
		MenuItem row;
		row.text = entries[std::size_t(index)].title;
		row.enabled = entries[std::size_t(index)].menu != nullptr;
		rows.push_back(std::move(row));
	}
	overflow->setItems(std::move(rows));
	overflowFirst = first;
	prepareMenu(*overflow);
}

void MenuBar::toggleOverflow()
{
	refreshOverflow();
	if (!overflow || overflowFirst < 0 || host == nullptr) {
		return;
	}
	if (overflowOpen && hostHas(host, overflow.get())) {
		overflowOpen = false;
		host->close();
		return;
	}
	prepareMenu(*overflow);
	const Gfx::PixelRect chevron = overflowRect();
	const glm::fvec2 extent = overflow->preferredSize();
	float x = chevron.x;
	float y = chevron.y + chevron.height;
	if (const glm::fvec2* bounds = host->bounds()) {
		if (bounds[1].x > 0.0f && bounds[1].y > 0.0f) {
			if (y + extent.y > bounds[1].y && chevron.y - extent.y >= bounds[0].y) {
				y = chevron.y - extent.y;
			}
			x = std::max(bounds[0].x, std::min(x, bounds[1].x - extent.x));
			y = std::max(bounds[0].y, std::min(y, bounds[1].y - extent.y));
		}
	}
	overflow->setPosition(glm::fvec2(x, y), glm::fvec2(x + extent.x, y + extent.y));
	overflow->setCurrentIndex(overflow->firstSelectableIndex());
	host->open(overflow);
	overflowOpen = true;
	openMenuIndex = -1;
	pendingTitle = -1;
}

Gfx::PixelRect MenuBar::titleRect(int index) const
{
	Gfx::PixelRect rect;
	if (index < 0 || index >= int(entries.size())) {
		return rect;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	float x = minimum.x;
	for (int previous = 0; previous < index; ++previous) {
		x += titleWidth(previous);
	}
	rect.x = x;
	rect.y = minimum.y;
	rect.width = std::min(titleWidth(index), std::max(maximum.x - x, 0.0f));
	rect.height = std::max(maximum.y - minimum.y, 0.0f);
	return rect;
}

int MenuBar::titleAt(const glm::fvec2& offset) const
{
	const glm::fvec2 point = topLeft() + offset;
	return titleAtPoint(point);
}

int MenuBar::titleAtPoint(const glm::fvec2& point) const
{
	const int visible = visibleTitleCount();
	for (int index = 0; index < visible; ++index) {
		const Gfx::PixelRect rect = titleRect(index);
		if (point.x >= rect.x && point.x <= rect.x + rect.width && point.y >= rect.y
			&& point.y <= rect.y + rect.height) {
			return index;
		}
	}
	return -1;
}

Gfx::PixelRect MenuBar::menuRect(int index) const
{
	Gfx::PixelRect rect;
	Menu* menu = menuAt(index);
	if (menu == nullptr) {
		return rect;
	}
	const Gfx::PixelRect title = titleRect(index);
	const glm::fvec2 extent = menu->preferredSize();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	rect.x = title.x;
	rect.y = maximum.y;
	rect.width = extent.x;
	rect.height = extent.y;
	if (host != nullptr) {
		const glm::fvec2* bounds = host->bounds();
		if (bounds[1].x > 0.0f && bounds[1].y > 0.0f) {
			const bool fitsBelow = rect.y + rect.height <= bounds[1].y;
			const bool fitsAbove = minimum.y - rect.height >= bounds[0].y;
			if (!fitsBelow && fitsAbove) {
				// At the top of the window a bar opens down; at the bottom it opens up, so the menu
				// never leaves the surface it is drawn on.
				rect.y = minimum.y - rect.height;
			}
			rect.x = std::max(bounds[0].x, std::min(rect.x, bounds[1].x - rect.width));
			rect.y = std::max(bounds[0].y, std::min(rect.y, bounds[1].y - rect.height));
		}
	}
	return rect;
}


void MenuBar::setPopupHost(PopupHost* popupHost)
{
	host = popupHost;
	dismissPointLink.disconnect();
	dismissalLink.disconnect();
	if (host == nullptr) {
		openMenuIndex = -1;
		overflowOpen = false;
		return;
	}
	for (Entry& entry : entries) {
		if (entry.menu) {
			entry.menu->setPopupHost(host);
		}
	}
	if (overflow) {
		overflow->setPopupHost(host);
	}
	// The press that dismissed a menu landed somewhere. If it was on one of our titles, the host
	// consumed it before this bar could see it; the point travels with the dismissal so the bar can
	// still switch (or close) the menu the user actually clicked.
	dismissPointLink = Elv::Util::ScopedConnection<glm::fvec2>(
		host->dismissedAt.connect([this](glm::fvec2 point) {
			pendingTitle = titleAtPoint(point);
		}));
	dismissalLink = Elv::Util::ScopedConnection<>(host->dismissed.connect([this] {
		const int target = pendingTitle;
		pendingTitle = -1;
		const int previous = openMenuIndex;
		openMenuIndex = -1;
		overflowOpen = false;
		// The same title toggles closed; a different one switches, which is what a menu bar does
		// when the user rolls along it with a menu down.
		if (target >= 0 && target != previous) {
			openMenu(target);
		}
	}));
}

void MenuBar::setTextPainter(TextPainter value)
{
	textPainter = std::move(value);
	for (Entry& entry : entries) {
		if (entry.menu) {
			entry.menu->setTextPainter(textPainter);
		}
	}
	if (overflow) {
		overflow->setTextPainter(textPainter);
	}
}

void MenuBar::setTextMeasurer(TextMeasurer value)
{
	measurer = std::move(value);
	overflowFirst = -1;
	for (Entry& entry : entries) {
		if (entry.menu) {
			entry.menu->setTextMeasurer(measurer);
		}
	}
	if (overflow) {
		overflow->setTextMeasurer(measurer);
	}
}

void MenuBar::setTheme(const Theme* theme)
{
	themedTheme = theme;
	for (Entry& entry : entries) {
		if (entry.menu) {
			entry.menu->setTheme(theme);
		}
	}
	if (overflow) {
		overflow->setTheme(theme);
	}
}

void MenuBar::syncOpen() const
{
	if (host == nullptr) {
		openMenuIndex = -1;
		overflowOpen = false;
		return;
	}
	if (overflowOpen && (!overflow || !hostHas(host, overflow.get()))) {
		overflowOpen = false;
	}
	if (openMenuIndex < 0) {
		return;
	}
	Menu* open = menuAt(openMenuIndex);
	if (open == nullptr || !hostHas(host, open)) {
		openMenuIndex = -1;
	}
}

void MenuBar::openMenu(int index)
{
	syncOpen();
	Menu* menu = menuAt(index);
	if (host == nullptr || menu == nullptr) {
		return;
	}
	prepareMenu(*menu);
	const Gfx::PixelRect rect = menuRect(index);
	menu->setPosition(glm::fvec2(rect.x, rect.y),
					  glm::fvec2(rect.x + rect.width, rect.y + rect.height));
	menu->setCurrentIndex(menu->firstSelectableIndex());
	host->open(entries[std::size_t(index)].menu);
	openMenuIndex = index;
	overflowOpen = false;
	hoveredTitle = index;
	menuOpened(this, index);
}

void MenuBar::closeMenu()
{
	// Clear the bookkeeping before the host emits: its `dismissed` handler is this bar's own, and it
	// must see "nothing was open" rather than the title that was open a moment ago.
	const bool ownsLevel = [this] {
		if (host == nullptr) {
			return false;
		}
		for (const Entry& entry : entries) {
			if (entry.menu && hostHas(host, entry.menu.get())) {
				return true;
			}
		}
		return false;
	}();
	const bool ownsOverflow = host != nullptr && overflowOpen && overflow
		&& hostHas(host, overflow.get());
	openMenuIndex = -1;
	overflowOpen = false;
	pendingTitle = -1;
	if (ownsLevel || ownsOverflow) {
		// Close the stack only when one of *our* menus is on it: the scene's surface is shared with
		// combo boxes, and a bar tidying up after itself must not dismiss somebody else's drop-down.
		host->close();
	}
}

void MenuBar::toggleMenu(int index)
{
	syncOpen();
	if (isMenuOpen(index)) {
		closeMenu();
	} else {
		openMenu(index);
	}
}

int MenuBar::openIndex() const
{
	syncOpen();
	return openMenuIndex;
}

bool MenuBar::isMenuOpen(int index) const
{
	return host != nullptr && hostHas(host, menuAt(index));
}

int MenuBar::mnemonicIndex(char32_t character) const
{
	const char32_t folded = foldMnemonic(character);
	for (std::size_t index = 0; index < entries.size(); ++index) {
		if (!entries[index].menu) {
			continue;
		}
		const char32_t mnemonic = parseCaption(entries[index].title).mnemonic;
		if (mnemonic != 0 && foldMnemonic(mnemonic) == folded) {
			return int(index);
		}
	}
	return -1;
}

bool MenuBar::activateMnemonic(char32_t character)
{
	syncOpen();
	if (openMenuIndex >= 0) {
		if (Menu* open = menuAt(openMenuIndex)) {
			if (open->activateMnemonic(character)) {
				return true;
			}
		}
	}
	const int index = mnemonicIndex(character);
	if (index < 0) {
		return false;
	}
	openMenu(index);
	return true;
}

bool MenuBar::keyPress(const KeyEvent& event)
{
	if (!event.pressed || hidden() || !getFlag(WidgetStateFlag::Enabled) || host == nullptr) {
		return false;
	}
	syncOpen();
	if (event.code == KeyCode::F10) {
		if (openMenuIndex >= 0) {
			closeMenu();
			return true;
		}
		if (overflowOpen) {
			overflowOpen = false;
			host->close();
			return true;
		}
		for (int index = 0; index < int(entries.size()); ++index) {
			if (entries[std::size_t(index)].menu) {
				openMenu(index);
				return true;
			}
		}
		return false;
	}
	if (hasModifier(event.modifiers, KeyModifier::Alt) && event.character != 0) {
		return activateMnemonic(event.character);
	}
	if ((event.code == KeyCode::Left || event.code == KeyCode::Right) && openMenuIndex >= 0) {
		// A bar with a menu down is in menu mode: the in-menu arrows had the first refusal, so a
		// Left/Right that reached here means "move to the neighbouring title".
		const int direction = event.code == KeyCode::Right ? 1 : -1;
		for (int step = 1; step <= int(entries.size()); ++step) {
			const int candidate = openMenuIndex + direction * step;
			if (candidate < 0 || candidate >= int(entries.size())) {
				break;
			}
			if (entries[std::size_t(candidate)].menu) {
				openMenu(candidate);
				return true;
			}
		}
		return true;
	}
	return false;
}


bool MenuBar::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					  std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	syncOpen();
	if (state == 0) {
		return true;
	}
	if (hasOverflow()) {
		const Gfx::PixelRect chevron = overflowRect();
		const glm::fvec2 point = topLeft() + offset;
		if (point.x >= chevron.x && point.x <= chevron.x + chevron.width && point.y >= chevron.y
			&& point.y <= chevron.y + chevron.height) {
			toggleOverflow();
			return true;
		}
	}
	const int title = titleAt(offset);
	if (title < 0) {
		// A press on the bar but not on a title is the same as a press outside a menu: it closes.
		if (openMenuIndex >= 0) {
			closeMenu();
		}
		return true;
	}
	toggleMenu(title);
	return true;
}

void MenuBar::onPointerMove(const glm::fvec2& offset)
{
	syncOpen();
	overflowHovered = false;
	if (hasOverflow()) {
		const Gfx::PixelRect chevron = overflowRect();
		const glm::fvec2 point = topLeft() + offset;
		if (point.x >= chevron.x && point.x <= chevron.x + chevron.width && point.y >= chevron.y
			&& point.y <= chevron.y + chevron.height) {
			overflowHovered = true;
			hoveredTitle = -1;
			return;
		}
	}
	const int title = titleAt(offset);
	hoveredTitle = title;
	// Rolling along the bar with a menu down switches menus; this is the half the host cannot do
	// for the bar, because motion is not a press.
	if ((openMenuIndex >= 0 || overflowOpen) && title >= 0 && title != openMenuIndex) {
		openMenu(title);
	}
}

void MenuBar::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	syncOpen();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}
	bool skinDrawn = false;
	if (themedTheme != nullptr) {
		if (const std::optional<ThemeSkin> skin = themedTheme->skin(ThemeElement::MenuBar, state())) {
			if (skin->binding.texture != 0u) {
				drawSkin(renderer, *skin, minimum, maximum, glm::fvec4(1.0f),
						 clampedBorders(*skin, size()));
				skinDrawn = true;
			}
		}
	}
	if (!skinDrawn) {
		ColouredQuad bar;
		bar.topLeft = minimum;
		bar.bottomRight = maximum;
		bar.colour = style.background;
		renderer.render(bar);
	}

	const Text::TextAttributes attributes = titleAttributes();
	const int visible = visibleTitleCount();
	for (int index = 0; index < visible; ++index) {
		const Gfx::PixelRect rect = titleRect(index);
		if (rect.width <= 0.0f || rect.height <= 0.0f) {
			continue;
		}
		const WidgetState bits = titleState(index);
		const glm::fvec2 topLeft(rect.x, rect.y);
		const glm::fvec2 bottomRight(rect.x + rect.width, rect.y + rect.height);
		if ((bits & (bit(WidgetStateFlag::Clicked) | bit(WidgetStateFlag::InMouseFocus))) != 0) {
			bool highlightDrawn = false;
			if (themedTheme != nullptr) {
				if (const std::optional<ThemeSkin> skin =
						themedTheme->skin(ThemeElement::MenuItem, bits)) {
					if (skin->binding.texture != 0u) {
						drawSkin(renderer, *skin, topLeft, bottomRight, glm::fvec4(1.0f));
						highlightDrawn = true;
					}
				}
			}
			if (!highlightDrawn) {
				ColouredQuad highlight;
				highlight.topLeft = topLeft;
				highlight.bottomRight = bottomRight;
				highlight.colour = (bits & bit(WidgetStateFlag::Clicked)) != 0 ? style.titleActive
																		 : style.titleHover;
				renderer.render(highlight);
			}
		}
		if (textPainter) {
			const ParsedCaption caption = parseCaption(entries[std::size_t(index)].title);
			TextBlock block;
			block.text = caption.display;
			block.attributes = attributes;
			block.topLeft = topLeft;
			block.bottomRight = bottomRight;
			block.align = LabelAlign::Centre;
			textPainter(block, renderer);
			if (measurer) {
				const float textWidth = measurer(caption.display, attributes).x;
				const float textLeft = topLeft.x + (rect.width - textWidth) * 0.5f;
				underlineMnemonic(renderer, caption, glm::fvec2(textLeft, topLeft.y), rect.height,
								  attributes, measurer);
			}
		}
	}
	if (hasOverflow()) {
		const Gfx::PixelRect rect = overflowRect();
		if (rect.width > 0.0f && rect.height > 0.0f) {
			const glm::fvec2 topLeft(rect.x, rect.y);
			const glm::fvec2 bottomRight(rect.x + rect.width, rect.y + rect.height);
			if (overflowOpen || overflowHovered) {
				WidgetState bits = bit(WidgetStateFlag::Enabled);
				if (overflowOpen) {
					bits |= bit(WidgetStateFlag::Clicked);
				} else {
					bits |= bit(WidgetStateFlag::InMouseFocus);
				}
				bool highlightDrawn = false;
				if (themedTheme != nullptr) {
					if (const std::optional<ThemeSkin> skin =
							themedTheme->skin(ThemeElement::MenuItem, bits)) {
						if (skin->binding.texture != 0u) {
							drawSkin(renderer, *skin, topLeft, bottomRight, glm::fvec4(1.0f));
							highlightDrawn = true;
						}
					}
				}
				if (!highlightDrawn) {
					ColouredQuad highlight;
					highlight.topLeft = topLeft;
					highlight.bottomRight = bottomRight;
					highlight.colour = overflowOpen ? style.titleActive : style.titleHover;
					renderer.render(highlight);
				}
			}
			if (textPainter && !style.overflowCaption.empty()) {
				TextBlock block;
				block.text = style.overflowCaption;
				block.attributes = attributes;
				block.topLeft = topLeft;
				block.bottomRight = bottomRight;
				block.align = LabelAlign::Centre;
				textPainter(block, renderer);
			}
		}
	}
}

void MenuBar::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void MenuBar::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

bool Menu::activateItem(int index)
{
	return index >= 0 && index < int(itemList.size()) && activateIndex(index);
}

AccessibleRole Menu::accessibleRole() const noexcept
{
	return AccessibleRole::Menu;
}

AccessibleInfo Menu::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	return info;
}

void Menu::appendAccessibleChildren(std::vector<AccessibleNode>& out) const
{
	for (int index = 0; index < int(itemList.size()); ++index) {
		const MenuItem& item = itemList[std::size_t(index)];
		if (item.separator)
			continue;
		AccessibleNode node;
		node.ref = AccessibleNodeRef { this, index, -1 };
		node.role = AccessibleRole::MenuItem;
		node.name = item.text;
		if (item.enabled)
			node.states |= AccessibleStateFlag::Enabled;
		if (item.checkable) {
			node.states |= AccessibleStateFlag::Checkable;
			if (item.checked)
				node.states |= AccessibleStateFlag::Checked;
		}
		if (item.submenu) {
			node.states |= item.submenu->isOpen() ? AccessibleStateFlag::Expanded
				: AccessibleStateFlag::Collapsed;
		}
		node.actions.push_back(AccessibleAction::Select);
		node.actions.push_back(AccessibleAction::Activate);
		if (item.checkable)
			node.actions.push_back(AccessibleAction::Toggle);
		if (item.submenu) {
			node.actions.push_back(AccessibleAction::Expand);
			node.actions.push_back(AccessibleAction::Collapse);
		}
		const Gfx::PixelRect rect = itemRect(index);
		node.topLeft = glm::fvec2(float(rect.x), float(rect.y));
		node.bottomRight = glm::fvec2(float(rect.x + rect.width), float(rect.y + rect.height));
		out.push_back(std::move(node));
	}
}

bool Menu::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)column;
	if (row < 0 || row >= int(itemList.size()))
		return Widget::performAccessibleAction(action, row, column);
	const MenuItem& item = itemList[std::size_t(row)];
	if (item.separator || !item.enabled)
		return false;
	if (action == AccessibleAction::Select) {
		setCurrentIndex(row);
		return true;
	}
	if (action == AccessibleAction::Activate)
		return activateIndex(row);
	if (action == AccessibleAction::Toggle && item.checkable) {
		setItemChecked(row, !item.checked);
		return true;
	}
	if (action == AccessibleAction::Expand && item.submenu)
		return activateIndex(row);
	if (action == AccessibleAction::Collapse && item.submenu
		&& openSubmenuIndex == row) {
		closeSubmenu();
		return true;
	}
	return Widget::performAccessibleAction(action, row, column);
}

AccessibleRole MenuBar::accessibleRole() const noexcept
{
	return AccessibleRole::MenuBar;
}

AccessibleInfo MenuBar::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	return info;
}

void MenuBar::appendAccessibleChildren(std::vector<AccessibleNode>& out) const
{
	for (int index = 0; index < int(entries.size()); ++index) {
		const Entry& entry = entries[std::size_t(index)];
		AccessibleNode node;
		node.ref = AccessibleNodeRef { this, index, -1 };
		node.role = AccessibleRole::Menu;
		node.name = entry.title;
		if (entry.menu)
			node.states |= AccessibleStateFlag::Enabled;
		node.states |= isMenuOpen(index) ? AccessibleStateFlag::Expanded
			: AccessibleStateFlag::Collapsed;
		node.actions.push_back(isMenuOpen(index) ? AccessibleAction::Collapse : AccessibleAction::Expand);
		node.actions.push_back(AccessibleAction::Activate);
		const Gfx::PixelRect rect = titleRect(index);
		node.topLeft = glm::fvec2(float(rect.x), float(rect.y));
		node.bottomRight = glm::fvec2(float(rect.x + rect.width), float(rect.y + rect.height));
		out.push_back(std::move(node));
	}
}

bool MenuBar::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)column;
	if (row < 0 || row >= int(entries.size()) || !entries[std::size_t(row)].menu)
		return Widget::performAccessibleAction(action, row, column);
	if (action == AccessibleAction::Activate || action == AccessibleAction::Expand
		|| action == AccessibleAction::Select) {
		openMenu(row);
		return isMenuOpen(row);
	}
	if (action == AccessibleAction::Collapse) {
		if (!isMenuOpen(row))
			return false;
		closeMenu();
		return !isMenuOpen(row);
	}
	return Widget::performAccessibleAction(action, row, column);
}

} // namespace Gui
} // namespace Lotte
