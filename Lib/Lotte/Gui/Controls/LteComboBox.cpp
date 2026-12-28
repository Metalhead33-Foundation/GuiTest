#include "Lotte/Gui/Controls/LteComboBox.hpp"
#include "Lotte/Gui/Controls/LteAutoComplete.hpp"
#include "Lotte/Gui/Core/LteSkinDraw.hpp"
#include <algorithm>
#include <cmath>
#include <utility>
#include <Lotte/Text/LteUtf.hpp>

namespace Lotte {
namespace Gui {

namespace {

/** @brief True when @p widget is one of @p host's open levels. */
bool hostContains(const PopupHost* host, const Widget* widget)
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

} // namespace

ComboBox::ComboBox(std::vector<std::string> items, int initialIndex)
{
	setFlag(true, WidgetStateFlag::Enabled);

	listWidget = std::make_shared<ListBox>();
	// A row click commits: the list reports "the selection moved" for the arrows as well, so the
	// commit has to be its `activated` signal, which a press-release on the same row emits.
	listWidget->currentChanged.connect([this](int index) { applyCurrent(index); });
	listWidget->activated.connect([this](int) { close(); });
	setComboBoxStyle(style);
	current = initialIndex;
	setItems(std::move(items));
}

ComboBox::~ComboBox()
{
	if (popupHost != nullptr) {
		popupHost->closeContent(listWidget.get());
	}
}

void ComboBox::setItems(std::vector<std::string> items)
{
	comboModel.reset();
	listWidget->setItems(std::move(items));
	if (current >= int(listWidget->itemCount())) {
		current = listWidget->itemCount() == 0 ? -1 : int(listWidget->itemCount()) - 1;
	}
	applyCurrent(current);
	if (opened) {
		// The open list follows a changed collection: a combo box is often filled from a file and
		// then opened, and a list that still shows the old rows would be a bug the caller cannot fix.
		const Gfx::PixelRect rect = popupRect();
		listWidget->setPosition(glm::fvec2(rect.x, rect.y),
								 glm::fvec2(rect.x + rect.width, rect.y + rect.height));
	}
	layoutSimpleList();
}

void ComboBox::setModel(std::shared_ptr<AbstractItemModel> value, int column)
{
	comboModel = std::move(value);
	comboModelColumn = std::max(column, 0);
	listWidget->setModel(comboModel);
	listWidget->setModelColumn(comboModelColumn);
	if (current >= int(listWidget->itemCount())) {
		current = listWidget->itemCount() == 0 ? -1 : int(listWidget->itemCount()) - 1;
	}
	applyCurrent(current);
	listWidget->setCurrentIndex(current, false);
	layoutSimpleList();
}

void ComboBox::setModelColumn(int column)
{
	const int next = std::max(column, 0);
	if (comboModelColumn == next) {
		return;
	}
	comboModelColumn = next;
	listWidget->setModelColumn(comboModelColumn);
	applyCurrent(current);
}

void ComboBox::setCurrentIndex(int index)
{
	applyCurrent(index);
	listWidget->setCurrentIndex(current, false);
}

void ComboBox::bindCurrentIndex(std::shared_ptr<BindingValue<int>> value)
{
	currentBindingLink.disconnect();
	currentBinding.reset();
	if (!value) {
		return;
	}
	currentBinding = std::make_shared<TwoWayBinding<int>>(
		std::move(value), [this] { return current; },
		[this](const int& index) { setCurrentIndex(index); });
	currentBindingLink = Elv::Util::ScopedConnection<ComboBox*, int>(
		currentChanged.connect([this](ComboBox*, int) {
			if (currentBinding) {
				currentBinding->push();
			}
		}));
}

const std::string& ComboBox::currentText() const noexcept
{
	if (editableField && style.mode == ComboBoxMode::DropDown && freeTextActive)
		return freeText;
	return itemText(current);
}

void ComboBox::setEditable(bool value) noexcept
{
	editableField = value;
	if (!value)
		freeTextActive = false;
}

void ComboBox::setText(std::string value)
{
	if (!editableField || style.mode != ComboBoxMode::DropDown)
		return;
	freeText = std::move(value);
	freeTextActive = true;
}

void ComboBox::applyCurrent(int index)
{
	freeTextActive = false;
	const int clamped = index >= 0 && index < int(listWidget->itemCount()) ? index : -1;
	if (clamped == current) {
		return;
	}
	current = clamped;
	currentChanged(this, current);
}
Gfx::PixelRect ComboBox::popupRect() const
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float headerHeight = std::min(std::max(style.headerHeight, 0.0f),
										maximum.y - minimum.y);
	const float headerBottom = minimum.y + headerHeight;
	const glm::fvec2 extent = maximum - minimum;

	const int rows = std::max(1, std::min(style.maxVisibleItems, int(listWidget->itemCount())));
	const float rowHeight = std::max(1.0f, style.itemHeight);
	const float width = style.dropDownWidth > 0.0f ? style.dropDownWidth : extent.x;
	// The list is drawn *inside* a frame, and the frame is painted inside the rectangle: the popup
	// has to be tall enough for the rows plus the border and the content padding above and below
	// them, or the last row ends up on the border art. The border is proportional to the size, so it
	// is estimated at the row content's height and the result is used as the destination.
	const glm::fvec4 border = listWidget->frameBordersAt(glm::fvec2(width, float(rows) * rowHeight));
	const float contentPadding = std::max(listWidget->listBoxStyle().contentPadding.y, 0.0f);
	float height = float(rows) * rowHeight + border.y + border.w + 2.0f * contentPadding;

	Gfx::PixelRect rect;
	rect.x = minimum.x;
	rect.y = headerBottom;
	rect.width = width;
	rect.height = height;

	// Placement: below when it fits, above when only that side has room, clamped when neither does.
	if (popupHost != nullptr) {
		const glm::fvec2* bounds = popupHost->bounds();
		const bool fitsBelow = headerBottom + height <= bounds[1].y;
		const bool fitsAbove = minimum.y - height >= bounds[0].y;
		if (!fitsBelow && fitsAbove) {
			rect.y = minimum.y - height;
		} else if (!fitsBelow) {
			height = std::max(rowHeight, bounds[1].y - headerBottom);
			rect.height = height;
		}
		if (bounds[1].x > 0.0f && rect.x + width > bounds[1].x) {
			rect.x = std::max(bounds[0].x, bounds[1].x - width);
		}
	}
	return rect;
}

void ComboBox::open()
{
	if (style.mode == ComboBoxMode::Simple || opened || listWidget->itemCount() == 0) {
		return;
	}
	opened = true;
	const Gfx::PixelRect rect = popupRect();
	listWidget->setPosition(glm::fvec2(rect.x, rect.y),
							 glm::fvec2(rect.x + rect.width, rect.y + rect.height));
	listWidget->setCurrentIndex(current, false);
	// Centre the selection in the visible rows, the way a drop-down that opens on a long list does.
	const int visible = std::max(1, listWidget->visibleCount());
	listWidget->setTopIndex(current < 0 ? 0 : current - visible / 2);
	if (popupHost != nullptr) {
		popupHost->open(listWidget);
	}
	// The header's marker points up while the list is down, and a theme can only know that from the
	// state: "expanded" is the bit every skin lookup already matches against. Set from the host, so a
	// combo that was never given one is not "expanded" with nothing to expand.
	setFlag<WidgetStateFlag::Expanded>(isOpen());
}

bool ComboBox::activate()
{
	if (isOpen()) {
		return true;
	}
	open();
	return isOpen();
}

void ComboBox::setPopupHost(PopupHost* host)
{
	popupHost = host;
	dismissalLink.disconnect();
	levelLink.disconnect();
	if (popupHost != nullptr) {
		// A press outside the list, or Escape, closes the host; the combo has to notice, or the next
		// press on its header would think the list is still down and close it a second time.
		dismissalLink = Elv::Util::ScopedConnection<>(popupHost->dismissed.connect([this] { close(); }));
		// The host can also remove one level (a submenu above the list, or a scene that rebuilt the
		// surface); the list's owner has to learn that its own level left, not only that the stack
		// emptied.
		levelLink = Elv::Util::ScopedConnection<Widget*>(
			popupHost->levelClosed.connect([this](Widget* closed) {
				if (closed == listWidget.get()) {
					opened = false;
					setFlag<WidgetStateFlag::Expanded>(false);
				}
			}));
	}
}

void ComboBox::close()
{
	if (!opened) {
		return;
	}
	opened = false;
	setFlag<WidgetStateFlag::Expanded>(false);
	if (popupHost != nullptr) {
		// Only this combo's level (and anything above it): a menu opened on top of the list must not
		// be closed by a combo that is merely tidying up after itself.
		popupHost->closeContent(listWidget.get());
	}
}

bool ComboBox::isOpen() const noexcept
{
	return style.mode != ComboBoxMode::Simple && opened && hostContains(popupHost, listWidget.get());
}

Gfx::PixelRect ComboBox::headerRect() const
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float height = std::min(std::max(style.headerHeight, 0.0f), maximum.y - minimum.y);
	Gfx::PixelRect rect;
	rect.x = minimum.x;
	rect.y = minimum.y;
	rect.width = std::max(0.0f, maximum.x - minimum.x);
	rect.height = std::max(0.0f, height);
	return rect;
}

void ComboBox::setComboBoxStyle(const ComboBoxStyle& value)
{
	style = value;
	ListBoxStyle rowStyle = listWidget->listBoxStyle();
	rowStyle.itemHeight = std::max(1.0f, style.itemHeight);
	rowStyle.textPadding = style.textPadding.x;
	rowStyle.itemText = style.itemText;
	listWidget->setListBoxStyle(rowStyle);
	layoutSimpleList();
}

void ComboBox::setMode(ComboBoxMode value)
{
	if (style.mode == value) {
		return;
	}
	if (value == ComboBoxMode::Simple) {
		close();
	}
	style.mode = value;
	layoutSimpleList();
}

Gfx::PixelRect ComboBox::simpleListRect() const
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const Gfx::PixelRect head = headerRect();
	Gfx::PixelRect rect;
	rect.x = minimum.x;
	rect.y = head.y + head.height;
	rect.width = std::max(0.0f, maximum.x - minimum.x);
	rect.height = std::max(0.0f, maximum.y - rect.y);
	return rect;
}

void ComboBox::layoutSimpleList()
{
	if (style.mode != ComboBoxMode::Simple) {
		return;
	}
	const Gfx::PixelRect rect = simpleListRect();
	listWidget->setPosition(glm::fvec2(rect.x, rect.y),
		glm::fvec2(rect.x + rect.width, rect.y + rect.height));
}

void ComboBox::setTextPainter(TextPainter painter)
{
	textPainter = std::move(painter);
	listWidget->setTextPainter(textPainter);
}

void ComboBox::setTheme(const Theme* theme)
{
	themedTheme = theme;
	listWidget->setTheme(theme);
}

bool ComboBox::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	const glm::fvec2 point = topLeft() + offset;
	if (style.mode == ComboBoxMode::Simple) {
		layoutSimpleList();
		const Gfx::PixelRect listRect = simpleListRect();
		if (point.x >= listRect.x && point.x <= listRect.x + listRect.width
			&& point.y >= listRect.y && point.y <= listRect.y + listRect.height) {
			return listWidget->onClick(point - listWidget->topLeft(), button, state, clicks);
		}
		return true;
	}
	const Gfx::PixelRect head = headerRect();
	const bool inside = point.x >= head.x && point.x <= head.x + head.width &&
		point.y >= head.y && point.y <= head.y + head.height;
	if (state != 0) {
		headerPressed = inside;
		setFlag<WidgetStateFlag::Clicked>(inside);
		return true;
	}
	const bool completed = headerPressed && inside;
	headerPressed = false;
	setFlag<WidgetStateFlag::Clicked>(false);
	if (completed) {
		if (opened) {
			close();
		} else {
			open();
		}
	}
	return true;
}

void ComboBox::onPointerMove(const glm::fvec2& offset)
{
	const glm::fvec2 point = topLeft() + offset;
	if (style.mode == ComboBoxMode::Simple) {
		layoutSimpleList();
		listWidget->onPointerMove(point - listWidget->topLeft());
		return;
	}
	const Gfx::PixelRect head = headerRect();
	headerHover = point.x >= head.x && point.x <= head.x + head.width &&
		point.y >= head.y && point.y <= head.y + head.height;
}

bool ComboBox::keyPress(const KeyEvent& event)
{
	if (!event.pressed || hidden() || !getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	if (opened) {
		// While the list is open it owns the keys; the popup host offers it the event first and only
		// falls back to Escape handling, which it does itself.
		return false;
	}
	if (editableField && style.mode == ComboBoxMode::DropDown) {
		if (event.code == KeyCode::Backspace) {
			if (!freeTextActive) {
				freeText = currentText();
				freeTextActive = true;
			}
			if (!freeText.empty())
				freeText.pop_back();
			return true;
		}
		if (event.code == KeyCode::Enter && freeTextActive) {
			textCommitted(this, freeText);
			return true;
		}
		if (event.character >= 32 && !hasModifier(event.modifiers, KeyModifier::Control)
			&& !hasModifier(event.modifiers, KeyModifier::Alt)) {
			if (!freeTextActive) {
				freeText = currentText();
				freeTextActive = true;
			}
			if (event.character < 0x80)
				freeText.push_back(static_cast<char>(event.character));
			else
				freeText += Lotte::Text::encodeUtf8(std::u32string(1, event.character));
			return true;
		}
	}
	if (typeAheadMode != 0 && event.character != 0 && typeAheadKey(event)) {
		return true;
	}
	const int count = int(listWidget->itemCount());
	if (count == 0) {
		return false;
	}
	switch (event.code) {
		case KeyCode::Up:
			applyCurrent(current < 0 ? 0 : std::max(0, current - 1));
			return true;
		case KeyCode::Down:
			applyCurrent(current < 0 ? 0 : std::min(count - 1, current + 1));
			return true;
		case KeyCode::Home:
			applyCurrent(0);
			return true;
		case KeyCode::End:
			applyCurrent(count - 1);
			return true;
		case KeyCode::Enter:
			if (style.mode == ComboBoxMode::Simple) {
				return false;
			}
			open();
			return true;
		default:
			return false;
	}
}

void ComboBox::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const Gfx::PixelRect head = headerRect();
	if (head.width <= 0.0f || head.height <= 0.0f) {
		return;
	}
	const glm::fvec2 minimum(head.x, head.y);
	const glm::fvec2 maximum(head.x + head.width, head.y + head.height);
	// The host decides whether the list is on screen, and a theme decides which way the marker points
	// from the state - so the bit is refreshed from the host on every paint. A scene that closed the
	// popup itself (a screen switch) then costs nothing: the header is already right.
	setFlag<WidgetStateFlag::Expanded>(isOpen());
	const auto flat = [&renderer](const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
							  const glm::fvec4& colour) {
		ColouredQuad filled;
		filled.topLeft = topLeft;
		filled.bottomRight = bottomRight;
		filled.colour = colour;
		renderer.render(filled);
	};
	const auto textured = [&renderer](const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
							  const ThemeSkin& skin, const glm::fvec4& tint) {
		ColouredTexturedQuad filled;
		filled.topLeft = topLeft;
		filled.bottomRight = bottomRight;
		filled.uv[0] = skin.uv[0];
		filled.uv[1] = skin.uv[1];
		filled.binding = skin.binding;
		filled.colour = skin.tint * tint;
		renderer.render(filled);
	};

	// The header is a *field*, not a button: a frame from the theme's combo element and a drop-down
	// triangle from its own. Hover and press light the frame a little; nothing else changes, because
	// the control's job is to look like a value that can be changed, not like a push button.
	const glm::fvec4 highlight = headerPressed ? glm::fvec4(1.12f, 1.12f, 1.16f, 1.0f)
		: (headerHover ? glm::fvec4(1.06f, 1.06f, 1.08f, 1.0f) : glm::fvec4(1.0f));
	// The caption is resolved first, because the field's frame has to leave room for it: a block is
	// laid out centred in its box, so a box shorter than one line spills the glyphs over the bands.
	// The bands are fitted to the line here and used for the drawing *and* the text box.
	Text::TextAttributes attributes;
	attributes.colour = style.itemText;
	if (themedTheme != nullptr) {
		if (const std::optional<Text::TextAttributes> styled =
				themedTheme->elementTextStyle(ThemeElement::ComboBox, state())) {
			attributes = *styled;
		} else if (const std::optional<Text::TextAttributes> role =
					themedTheme->textStyle(ThemeTextRole::Label, state())) {
			attributes = *role;
			attributes.colour = style.itemText;
		}
	}
	const float padding = std::max(style.textPadding.y, 1.0f);
	const float line = std::max(attributes.size, 1.0f);
	const glm::fvec2 extent = maximum - minimum;
	// The padding yields before the line does: a header too short for both keeps its caption legible
	// and loses the breathing room, because text on the border is the worse of the two.
	const float verticalPadding = std::min(padding, std::max((extent.y - line) * 0.5f, 0.0f));

	const auto frame = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::ComboBox, state()) : std::nullopt;
	glm::fvec4 bands(0.0f);
	if (frame.has_value() && frame->binding.texture != 0u) {
		bands = fittedBorders(*frame, extent, glm::fvec2(line, line + 2.0f * verticalPadding));
		// Nine quads with the fitted bands: the field's rim keeps its authored width however wide
		// the control is, and yields to the caption when the field is too short for both.
		drawSkin(renderer, *frame, minimum, maximum, highlight, bands);
	} else {
		flat(minimum, maximum, style.background * highlight);
	}

	// The caption and the marker share one strip: inside the frame's bands and inside the style's
	// vertical padding. Both are placed from it, so neither can sit on the art - which is what the
	// frame's rounded inner corners do to a marker drawn to the whole rectangle.
	const float contentTop = minimum.y + bands.y + verticalPadding;
	const float contentBottom = maximum.y - bands.w - verticalPadding;
	const float contentLeft = minimum.x + bands.x + std::max(style.captionPadding, 0.0f);

	// The marker fills the strip inside the frame - between the top and bottom bands, the same area
	// the caption sits in - and its width follows from the tile's aspect ratio, so it is never a
	// squashed button. Both numbers are data: the strip comes from the bands the frame was drawn
	// with, the shape from the part's own size. A theme can therefore give the header a different
	// marker without this code knowing anything about it.
	const auto arrowSkin = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::ComboBoxArrow, state()) : std::nullopt;
	const float aspect = (arrowSkin.has_value() && arrowSkin->sourceSize.x > 0.0f
						  && arrowSkin->sourceSize.y > 0.0f)
		? arrowSkin->sourceSize.x / arrowSkin->sourceSize.y : 1.0f;
	const float arrowHeight = std::max(contentBottom - contentTop, 0.0f);
	const glm::fvec2 arrowSize(arrowHeight * aspect, arrowHeight);
	// Against the frame's inner edge - `bands.z` in, because the band *is* the rim - with the same
	// air the caption gets, and never the caption's own horizontal inset, which is a much larger
	// number and used to leave the marker floating in the middle of the field.
	const glm::fvec2 arrowMinimum(
		maximum.x - bands.z - std::max(style.captionPadding, 0.0f) - arrowSize.x, contentTop);
	if (arrowSize.y > 1.0f && arrowSkin.has_value() && arrowSkin->binding.texture != 0u) {
		textured(arrowMinimum, arrowMinimum + arrowSize, *arrowSkin, highlight);
	} else if (arrowSize.y > 1.0f) {
		// No theme: a flat triangle, pointing the way the list went.
		ColouredTriangle triangle;
		if (opened) {
			triangle.position[0] = arrowMinimum + glm::fvec2(0.0f, arrowSize.y);
			triangle.position[1] = arrowMinimum + arrowSize;
			triangle.position[2] = arrowMinimum + glm::fvec2(arrowSize.x * 0.5f, 0.0f);
		} else {
			triangle.position[0] = arrowMinimum;
			triangle.position[1] = arrowMinimum + glm::fvec2(arrowSize.x, 0.0f);
			triangle.position[2] = arrowMinimum + glm::fvec2(arrowSize.x * 0.5f, arrowSize.y);
		}
		triangle.colour = style.arrow * highlight;
		renderer.render(triangle);
	}

	if (!textPainter) {
		return;
	}
	TextBlock block;
	block.text = currentText();
	block.attributes = attributes;
	// The caption lives inside the frame: past the band plus the style's air, and stopping before the
	// marker so the two can never overlap.
	const float captionRight =
		std::max(arrowMinimum.x - std::max(style.captionPadding, 4.0f), contentLeft);
	block.topLeft = glm::fvec2(contentLeft, contentTop);
	block.bottomRight = glm::fvec2(captionRight, contentBottom);
	block.align = LabelAlign::Left;
	if (renderer.supportsClipping()) {
		renderer.pushClip(Gfx::PixelRect{ contentLeft, minimum.y + bands.y,
										  std::max(captionRight - contentLeft, 0.0f),
										  std::max(extent.y - bands.y - bands.w, 0.0f) });
		textPainter(block, renderer);
		renderer.popClip();
	} else {
		textPainter(block, renderer);
	}
	if (style.mode == ComboBoxMode::Simple) {
		layoutSimpleList();
		listWidget->render(renderer);
	}
}

void ComboBox::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void ComboBox::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

AccessibleRole ComboBox::accessibleRole() const noexcept
{
	return AccessibleRole::ComboBox;
}

AccessibleInfo ComboBox::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	info.value = currentText();
	if (isOpen()) {
		info.states |= AccessibleStateFlag::Expanded;
		info.actions.push_back(AccessibleAction::Collapse);
	} else {
		info.states |= AccessibleStateFlag::Collapsed;
		info.actions.push_back(AccessibleAction::Expand);
	}
	return info;
}

bool ComboBox::performAccessibleAction(AccessibleAction action, int row, int column)
{
	(void)row;
	(void)column;
	if (action == AccessibleAction::Expand) {
		if (!isOpen()) {
			open();
		}
		return true;
	}
	if (action == AccessibleAction::Collapse) {
		if (isOpen()) {
			close();
		}
		return true;
	}
	return Widget::performAccessibleAction(action, row, column);
}

void ComboBox::setAutoCompleteMode(AutoCompleteMode value)
{
	typeAheadMode = static_cast<std::uint8_t>(value);
	typeAheadPrefix.clear();
}

AutoCompleteMode ComboBox::autoCompleteMode() const noexcept
{
	return static_cast<AutoCompleteMode>(typeAheadMode);
}

void ComboBox::clearTypeAhead() noexcept
{
	typeAheadPrefix.clear();
}

void ComboBox::onFocusChanged(bool value)
{
	Widget::onFocusChanged(value);
	if (!value) {
		typeAheadPrefix.clear();
	}
}

bool ComboBox::typeAheadKey(const KeyEvent& event)
{
	// Printable ASCII only: a Control chord must reach the application, and a code point outside
	// ASCII has no byte representation in the single-character search the items are matched with.
	if (event.character < 0x20 || event.character > 0x7f) {
		return false;
	}
	if (hasModifier(event.modifiers, KeyModifier::Control) || hasModifier(event.modifiers, KeyModifier::Alt)) {
		return false;
	}
	const int count = int(listWidget->itemCount());
	if (count == 0) {
		return false;
	}
	const char typed = static_cast<char>(event.character);
	// A repeated single character cycles through the items that start with it, the way a desktop
	// list does; typing further characters narrows the search instead.
	const bool cycle = typeAheadPrefix.size() == 1 && typeAheadPrefix[0] == typed;
	std::string candidate = cycle ? typeAheadPrefix : typeAheadPrefix + typed;
	const int start = cycle ? (current < 0 ? 0 : (current + 1) % count) : 0;
	int found = -1;
	for (int step = 0; step < count; ++step) {
		const int index = (start + step) % count;
		if (completionHasPrefix(listWidget->itemText(index), candidate, false)) {
			found = index;
			break;
		}
	}
	if (found < 0 && !cycle && candidate.size() > 1) {
		// "zx" with no match starts a fresh "x" search rather than leaving the buffer stuck.
		candidate = std::string(1, typed);
		for (int index = 0; index < count; ++index) {
			if (completionHasPrefix(listWidget->itemText(index), candidate, false)) {
				found = index;
				break;
			}
		}
	}
	if (found < 0) {
		typeAheadPrefix.clear();
		// The key belonged to the search even when nothing matched; it must not fall through as
		// an unhandled printable key.
		return true;
	}
	typeAheadPrefix = candidate;
	applyCurrent(found);
	return true;
}

} // namespace Gui
} // namespace Lotte
