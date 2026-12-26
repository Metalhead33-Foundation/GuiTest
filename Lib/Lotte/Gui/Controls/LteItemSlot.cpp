#include <Lotte/Gui/Controls/LteItemSlot.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

constexpr float kTwoPi = 6.283185307179586f;
constexpr float kHalfPi = 1.5707963267948966f;

std::string readLine(std::string_view text, std::size_t& pos)
{
	if (pos >= text.size()) {
		return {};
	}
	const std::size_t nl = text.find('\n', pos);
	if (nl == std::string_view::npos) {
		std::string out(text.substr(pos));
		pos = text.size();
		return out;
	}
	std::string out(text.substr(pos, nl - pos));
	pos = nl + 1;
	return out;
}

} // namespace

DataObject makeItemSlotDataObject(const ItemSlotPayload& payload)
{
	DataObject object;
	std::string encoded;
	encoded.reserve(payload.sourceSlotId.size() + payload.itemId.size()
			+ payload.itemTypeTag.size() + 2);
	encoded.append(payload.sourceSlotId);
	encoded.push_back('\n');
	encoded.append(payload.itemId);
	encoded.push_back('\n');
	encoded.append(payload.itemTypeTag);
	object.addText(ItemSlotDataFormat, encoded);
	return object;
}

std::optional<ItemSlotPayload> parseItemSlotDataObject(const DataObject& object)
{
	std::string encoded;
	if (!object.text(ItemSlotDataFormat, &encoded)) {
		return std::nullopt;
	}
	std::size_t pos = 0;
	ItemSlotPayload payload;
	payload.sourceSlotId = readLine(encoded, pos);
	payload.itemId = readLine(encoded, pos);
	payload.itemTypeTag = readLine(encoded, pos);
	if (payload.itemId.empty()) {
		return std::nullopt;
	}
	return payload;
}

ItemSlot::ItemSlot(std::string slotId)
	: slotId_(std::move(slotId))
{
	setFlag(true, WidgetStateFlag::Enabled);
}

bool ItemSlot::acceptsItemType(std::string_view typeTag) const noexcept
{
	if (acceptedTypes_.empty()) {
		return true;
	}
	for (const std::string& allowed : acceptedTypes_) {
		if (allowed == typeTag) {
			return true;
		}
	}
	return false;
}

bool ItemSlot::acceptsData(const DataObject& data) const noexcept
{
	const std::optional<ItemSlotPayload> payload = parseItemSlotDataObject(data);
	if (!payload.has_value()) {
		return false;
	}
	return acceptsItemType(payload->itemTypeTag);
}

void ItemSlot::setItem(ItemSlotData data)
{
	item_ = std::move(data);
	item_.cooldownFraction = std::clamp(item_.cooldownFraction, 0.0f, 1.0f);
	if (item_.durabilityFraction >= 0.0f) {
		item_.durabilityFraction = std::clamp(item_.durabilityFraction, 0.0f, 1.0f);
	}
}

void ItemSlot::clearItem()
{
	item_ = ItemSlotData {};
}

void ItemSlot::setCooldownFraction(float fraction) noexcept
{
	item_.cooldownFraction = std::clamp(fraction, 0.0f, 1.0f);
}

void ItemSlot::setDurabilityFraction(float fraction) noexcept
{
	item_.durabilityFraction = fraction < 0.0f ? -1.0f : std::clamp(fraction, 0.0f, 1.0f);
}

void ItemSlot::triggerSecondaryAction()
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return;
	}
	secondaryClicked.emit(this);
}

AccessibleInfo ItemSlot::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = AccessibleRole::Button;
	info.name = !item_.label.empty() ? item_.label
		: (!item_.itemId.empty() ? item_.itemId : slotId_);
	if (item_.stackCount > 1 || (item_.showSingleStackCount && item_.stackCount == 1)) {
		info.value = std::to_string(item_.stackCount);
	}
	return info;
}

bool ItemSlot::activate()
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	activated.emit(this);
	return true;
}

bool ItemSlot::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		       std::uint8_t clicks)
{
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	if (button == 1) {
		if (state != 0) {
			leftPressed_ = true;
			dragStarted_ = false;
			pressPos_ = offset;
			setFlag(true, WidgetStateFlag::Clicked);
			return true;
		}
		const bool wasPressed = leftPressed_;
		const bool wasDrag = dragStarted_;
		leftPressed_ = false;
		dragStarted_ = false;
		setFlag(false, WidgetStateFlag::Clicked);
		if (wasPressed && !wasDrag && contains(offset)) {
			clicked.emit(this);
			activated.emit(this);
		}
		return wasPressed;
	}
	if (button == 3) {
		if (state != 0) {
			rightPressed_ = true;
			return true;
		}
		const bool wasRight = rightPressed_;
		rightPressed_ = false;
		if (wasRight && contains(offset)) {
			secondaryClicked.emit(this);
		}
		return wasRight;
	}
	return false;
}

void ItemSlot::onPointerMove(const glm::fvec2& offset)
{
	hovered_ = contains(offset);
	setFlag(hovered_, WidgetStateFlag::InMouseFocus);

	if (leftPressed_ && !dragStarted_ && !isEmpty() && dragDrop_ != nullptr
		&& !dragDrop_->isDragging()) {
		const glm::fvec2 delta = offset - pressPos_;
		const float thresh = std::max(0.0f, style_.dragThreshold);
		if (glm::dot(delta, delta) >= thresh * thresh) {
			ItemSlotPayload payload;
			payload.sourceSlotId = slotId_;
			payload.itemId = item_.itemId;
			payload.itemTypeTag = item_.itemTypeTag;
			DragImage image;
			image.size = glm::max(topLeft(), bottomRight()) - glm::min(topLeft(), bottomRight());
			image.tint = item_.iconTint;
			dragDrop_->setDragImage(std::move(image));
			if (dragDrop_->beginDrag(*this, makeItemSlotDataObject(payload),
						 DropEffect::Move | DropEffect::Copy)) {
				dragStarted_ = true;
			}
		}
	}
}

DropEffects ItemSlot::dragEnter(const DataObject& data, const glm::fvec2&)
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return static_cast<DropEffects>(DropEffect::None);
	}
	if (acceptsData(data)) {
		validDropHover_ = true;
		invalidDropHover_ = false;
		return static_cast<DropEffects>(DropEffect::Move);
	}
	validDropHover_ = false;
	invalidDropHover_ = true;
	return static_cast<DropEffects>(DropEffect::None);
}

DropEffects ItemSlot::dragOver(const DataObject& data, const glm::fvec2& point)
{
	return dragEnter(data, point);
}

void ItemSlot::dragLeave()
{
	validDropHover_ = false;
	invalidDropHover_ = false;
}

DropEffects ItemSlot::drop(const DataObject& data, const glm::fvec2&)
{
	validDropHover_ = false;
	invalidDropHover_ = false;
	if (!getFlag(WidgetStateFlag::Enabled) || !acceptsData(data)) {
		return static_cast<DropEffects>(DropEffect::None);
	}
	const DropEffects effect = static_cast<DropEffects>(DropEffect::Move);
	itemDropped.emit(this, data, effect);
	return effect;
}

void ItemSlot::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}

	glm::fvec4 borderColour = style_.defaultBorder;
	if (selected_) {
		borderColour = style_.selectedBorder;
	} else if (validDropHover_) {
		borderColour = style_.selectedBorder;
	} else if (item_.rarityColour.a > 0.0f) {
		borderColour = item_.rarityColour;
	}

	SdfRect frame;
	frame.topLeft = tl;
	frame.bottomRight = br;
	frame.cornerRadii = glm::fvec4(std::max(0.0f, style_.cornerRadius));
	frame.fillColour = style_.background;
	frame.borderWidth = std::max(0.0f, style_.borderWidth);
	frame.borderColour = borderColour;
	renderer.render(frame);

	const float pad = std::max(0.0f, style_.iconPadding);
	const glm::fvec2 iconTl = tl + glm::fvec2(pad);
	const glm::fvec2 iconBr = br - glm::fvec2(pad);
	if (!isEmpty() && item_.icon.texture != 0 && iconBr.x > iconTl.x && iconBr.y > iconTl.y) {
		ColouredTexturedQuad iconQuad;
		iconQuad.topLeft = iconTl;
		iconQuad.bottomRight = iconBr;
		iconQuad.uv[0] = item_.iconUv.first;
		iconQuad.uv[1] = item_.iconUv.second;
		iconQuad.binding = item_.icon;
		iconQuad.colour = item_.iconTint;
		renderer.render(iconQuad);
	}

	if (!isEmpty() && item_.cooldownFraction > 0.0f && iconBr.x > iconTl.x && iconBr.y > iconTl.y) {
		const glm::fvec2 center = (iconTl + iconBr) * 0.5f;
		const float radius = std::min(iconBr.x - iconTl.x, iconBr.y - iconTl.y) * 0.5f;
		SdfArc cooldown;
		cooldown.centre = center;
		cooldown.innerRadius = 0.0f;
		cooldown.outerRadius = radius;
		cooldown.startAngleRadians = -kHalfPi;
		cooldown.sweepAngleRadians = item_.cooldownFraction * kTwoPi;
		cooldown.fillColour = style_.cooldownOverlay;
		renderer.render(cooldown);
	}

	if (!isEmpty() && item_.durabilityFraction >= 0.0f) {
		const float barH = std::min(std::max(1.0f, style_.durabilityHeight), (br.y - tl.y) * 0.35f);
		const float barLeft = tl.x + pad;
		const float barRight = br.x - pad;
		if (barRight > barLeft) {
			ColouredQuad track;
			track.topLeft = glm::fvec2(barLeft, br.y - pad - barH);
			track.bottomRight = glm::fvec2(barRight, br.y - pad);
			track.colour = style_.durabilityBackground;
			renderer.render(track);

			ColouredQuad fill;
			fill.topLeft = track.topLeft;
			fill.bottomRight = glm::fvec2(
				barLeft + (barRight - barLeft) * item_.durabilityFraction,
				track.bottomRight.y);
			fill.colour = item_.durabilityFraction <= 0.25f
				? style_.durabilityLowFill : style_.durabilityFill;
			renderer.render(fill);
		}
	}

	if (invalidDropHover_) {
		ColouredQuad overlay;
		overlay.topLeft = tl;
		overlay.bottomRight = br;
		overlay.colour = style_.invalidDropTint;
		renderer.render(overlay);
	} else if (hovered_) {
		ColouredQuad overlay;
		overlay.topLeft = tl;
		overlay.bottomRight = br;
		overlay.colour = style_.hoverTint;
		renderer.render(overlay);
	}

	if (!isEmpty() && textPainter_
		&& (item_.stackCount > 1 || (item_.showSingleStackCount && item_.stackCount == 1))) {
		TextBlock badge;
		badge.text = std::to_string(item_.stackCount);
		badge.attributes.colour = style_.stackTextColour;
		badge.attributes.size = 13.0f;
		badge.attributes.bold = true;
		badge.topLeft = glm::fvec2(tl.x + pad, br.y - pad - 18.0f);
		badge.bottomRight = glm::fvec2(br.x - pad, br.y - pad - 2.0f);
		badge.align = LabelAlign::Right;
		textPainter_(badge, renderer);
	}
}

SlotGrid::SlotGrid(std::size_t columns, std::size_t rows, glm::fvec2 slotSize, float gap)
	: columns_(columns), rows_(rows), slotSize_(glm::max(slotSize, glm::fvec2(1.0f))),
	  gap_(std::max(0.0f, gap))
{
	setFlag(true, WidgetStateFlag::Enabled);
	const std::size_t count = columns_ * rows_;
	slots_.reserve(count);
	for (std::size_t i = 0; i < count; ++i) {
		auto slotWidget = std::make_shared<ItemSlot>("slot_" + std::to_string(i));
		slotWidget->activated.connect([this](ItemSlot* s) { slotActivated.emit(s); });
		slotWidget->secondaryClicked.connect([this](ItemSlot* s) { slotSecondaryClicked.emit(s); });
		slotWidget->itemDropped.connect([this](ItemSlot* s, const DataObject& d, DropEffects e) {
			slotDropped.emit(s, d, e);
		});
		slots_.push_back(std::move(slotWidget));
	}
	layoutSlots();
}

std::shared_ptr<ItemSlot> SlotGrid::slot(std::size_t col, std::size_t row) const noexcept
{
	if (col >= columns_ || row >= rows_) {
		return nullptr;
	}
	return slots_[row * columns_ + col];
}

std::shared_ptr<ItemSlot> SlotGrid::slotAt(std::size_t index) const noexcept
{
	return index < slots_.size() ? slots_[index] : nullptr;
}

void SlotGrid::layoutSlots()
{
	const glm::fvec2 origin = glm::min(topLeft(), bottomRight());
	for (std::size_t r = 0; r < rows_; ++r) {
		for (std::size_t c = 0; c < columns_; ++c) {
			const glm::fvec2 tl(
				origin.x + float(c) * (slotSize_.x + gap_),
				origin.y + float(r) * (slotSize_.y + gap_));
			slots_[r * columns_ + c]->setPosition(tl, tl + slotSize_);
		}
	}
}

void SlotGrid::setPosition(const glm::fvec2& topLeft, const glm::fvec2& bottomRight)
{
	Widget::setPosition(topLeft, bottomRight);
	layoutSlots();
}

void SlotGrid::setTextPainter(const TextPainter& painter)
{
	for (const auto& s : slots_) {
		s->setTextPainter(painter);
	}
}

void SlotGrid::setTheme(const Theme* theme)
{
	for (const auto& s : slots_) {
		s->setTheme(theme);
	}
}

void SlotGrid::setDragDropManager(DragDropManager* manager)
{
	for (const auto& s : slots_) {
		s->setDragDropManager(manager);
	}
}

void SlotGrid::setItemSlotStyle(const ItemSlotStyle& style)
{
	for (const auto& s : slots_) {
		s->setItemSlotStyle(style);
	}
}

bool SlotGrid::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		       std::uint8_t clicks)
{
	for (const auto& s : slots_) {
		if (s->visible() && s->contains(offset)) {
			if (s->onClick(offset, button, state, clicks)) {
				return true;
			}
		}
	}
	return false;
}

void SlotGrid::onPointerMove(const glm::fvec2& offset)
{
	for (const auto& s : slots_) {
		if (s->visible()) {
			s->onPointerMove(offset);
		}
	}
}

void SlotGrid::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	for (const auto& s : slots_) {
		s->render(renderer);
	}
}

void SlotGrid::iterateOverChildren(const ChildIterator& iterator)
{
	for (const auto& s : slots_) {
		iterator(*s);
	}
}

void SlotGrid::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const auto& s : slots_) {
		iterator(*s);
	}
}

void Paperdoll::setBackdropTexture(GuiTextureBinding binding, TextureCoordDuo uv) noexcept
{
	backdropTexture_ = binding;
	backdropUv_ = uv;
}

void Paperdoll::setBackdropWidget(std::shared_ptr<Widget> widget)
{
	backdropWidget_ = std::move(widget);
	layoutSlots();
}

std::shared_ptr<ItemSlot> Paperdoll::addEquipmentSlot(std::string slotId,
						      glm::fvec2 normalizedCenter,
						      glm::fvec2 slotSize,
						      std::vector<std::string> acceptedTypes)
{
	if (slotId.empty() || slot(slotId) != nullptr) {
		return nullptr;
	}
	auto itemSlot = std::make_shared<ItemSlot>(slotId);
	itemSlot->setAcceptedTypes(std::move(acceptedTypes));
	itemSlot->activated.connect([this](ItemSlot* s) { slotActivated.emit(s); });
	itemSlot->secondaryClicked.connect([this](ItemSlot* s) { slotSecondaryClicked.emit(s); });
	itemSlot->itemDropped.connect([this](ItemSlot* s, const DataObject& d, DropEffects e) {
		slotDropped.emit(s, d, e);
	});
	entries_.push_back(Entry{ std::move(slotId), normalizedCenter,
				  glm::max(slotSize, glm::fvec2(1.0f)), itemSlot });
	layoutSlots();
	return itemSlot;
}

ItemSlot* Paperdoll::slot(std::string_view slotId) const noexcept
{
	for (const Entry& entry : entries_) {
		if (entry.slotId == slotId) {
			return entry.slot.get();
		}
	}
	return nullptr;
}

void Paperdoll::layoutSlots()
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const glm::fvec2 extent = br - tl;
	if (backdropWidget_) {
		backdropWidget_->setPosition(tl, br);
	}
	for (Entry& entry : entries_) {
		const glm::fvec2 center = tl + extent * entry.normalizedCenter;
		const glm::fvec2 half = entry.size * 0.5f;
		entry.slot->setPosition(center - half, center + half);
	}
}

void Paperdoll::setPosition(const glm::fvec2& topLeft, const glm::fvec2& bottomRight)
{
	Widget::setPosition(topLeft, bottomRight);
	layoutSlots();
}

void Paperdoll::setTextPainter(const TextPainter& painter)
{
	for (const Entry& entry : entries_) {
		entry.slot->setTextPainter(painter);
	}
}

void Paperdoll::setTheme(const Theme* theme)
{
	for (const Entry& entry : entries_) {
		entry.slot->setTheme(theme);
	}
}

void Paperdoll::setDragDropManager(DragDropManager* manager)
{
	for (const Entry& entry : entries_) {
		entry.slot->setDragDropManager(manager);
	}
}

bool Paperdoll::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
			std::uint8_t clicks)
{
	for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
		if (it->slot->visible() && it->slot->contains(offset)) {
			if (it->slot->onClick(offset, button, state, clicks)) {
				return true;
			}
		}
	}
	if (backdropWidget_ && backdropWidget_->visible() && backdropWidget_->contains(offset)) {
		return backdropWidget_->onClick(offset, button, state, clicks);
	}
	return false;
}

void Paperdoll::onPointerMove(const glm::fvec2& offset)
{
	if (backdropWidget_ && backdropWidget_->visible()) {
		backdropWidget_->onPointerMove(offset);
	}
	for (const Entry& entry : entries_) {
		if (entry.slot->visible()) {
			entry.slot->onPointerMove(offset);
		}
	}
}

void Paperdoll::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	if (backdropTexture_.texture != 0 && br.x > tl.x && br.y > tl.y) {
		ColouredTexturedQuad quad;
		quad.topLeft = tl;
		quad.bottomRight = br;
		quad.uv[0] = backdropUv_.first;
		quad.uv[1] = backdropUv_.second;
		quad.binding = backdropTexture_;
		renderer.render(quad);
	}
	if (backdropWidget_ && backdropWidget_->visible()) {
		backdropWidget_->render(renderer);
	}
	for (const Entry& entry : entries_) {
		entry.slot->render(renderer);
	}
}

void Paperdoll::iterateOverChildren(const ChildIterator& iterator)
{
	if (backdropWidget_) {
		iterator(*backdropWidget_);
	}
	for (const Entry& entry : entries_) {
		iterator(*entry.slot);
	}
}

void Paperdoll::iterateOverChildren(const ConstChildIterator& iterator) const
{
	if (backdropWidget_) {
		iterator(*backdropWidget_);
	}
	for (const Entry& entry : entries_) {
		iterator(*entry.slot);
	}
}

} // namespace Gui
} // namespace Lotte
