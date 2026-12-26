#ifndef LTEITEMSLOT_HPP
#define LTEITEMSLOT_HPP
/**
 * @file LteItemSlot.hpp
 * @brief Game-agnostic inventory/equipment slot, grid, and paperdoll widgets.
 *
 * Provides the reusable primitives behind Baldur's Gate / TES inventory grids,
 * paperdoll gear screens, and tactical loadout slots without encoding game rules:
 * filter tags, stack count badges, radial cooldown sweeps (`SdfArc`), durability bars,
 * rarity frame tints, and drag-and-drop over @ref Lotte::Gui::DragDropManager and
 * @ref Lotte::Gui::DataObject.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteDataObject.hpp>
#include <Lotte/Gui/Core/LteDragDrop.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief MIME-style format identifier carried by @ref Lotte::Gui::ItemSlot drag payloads. */
inline constexpr std::string_view ItemSlotDataFormat = "application/x-lotte-item-slot";

/** @brief Plain UTF-8 drag payload identifying the source slot and offered item. */
struct ItemSlotPayload {
	/** @brief Identifier of the originating @ref Lotte::Gui::ItemSlot. */
	std::string sourceSlotId;
	/** @brief Opaque game item identifier. */
	std::string itemId;
	/** @brief Slot-filter tag matched against @ref ItemSlot::acceptedTypes(). */
	std::string itemTypeTag;
};

/** @brief Encodes @p payload as newline-delimited UTF-8 text inside a @ref Lotte::Gui::DataObject. */
MH_LOTTE_API DataObject makeItemSlotDataObject(const ItemSlotPayload& payload);
/** @brief Decodes a @ref Lotte::Gui::ItemSlotPayload from @p object, or `std::nullopt` when absent. */
MH_LOTTE_API std::optional<ItemSlotPayload> parseItemSlotDataObject(const DataObject& object);

/** @brief Display and filter metadata for one item occupying an @ref Lotte::Gui::ItemSlot. */
struct ItemSlotData {
	/** @brief Opaque item identifier; empty means the slot is empty. */
	std::string itemId;
	/** @brief Type tag matched against a target slot's accepted filter list. */
	std::string itemTypeTag;
	/** @brief Texture and sampler for the item icon. */
	GuiTextureBinding icon {};
	/** @brief Normalized UV rectangle within @ref icon. */
	TextureCoordDuo iconUv {};
	/** @brief Tint applied to the item icon. */
	glm::fvec4 iconTint { 1.0f };
	/** @brief Stack quantity shown in the bottom-right corner. */
	std::uint32_t stackCount = 0;
	/** @brief When true, displays `"1"` even for a single-item stack. */
	bool showSingleStackCount = false;
	/** @brief Cooldown progress in `[0, 1]` (`0` = ready, `1` = full radial overlay). */
	float cooldownFraction = 0.0f;
	/** @brief Durability/charge fraction in `[0, 1]`; negative hides the bottom bar. */
	float durabilityFraction = -1.0f;
	/** @brief Border tint for rarity when `a > 0`; zero alpha uses default border. */
	glm::fvec4 rarityColour { 0.0f };
	/** @brief Optional display label / caption for accessibility and tooltips. */
	std::string label;
};

/** @brief Fallback geometry and palette used by @ref Lotte::Gui::ItemSlot. */
struct ItemSlotStyle {
	/** @brief Slot background fill. */
	glm::fvec4 background { 0.10f, 0.11f, 0.15f, 0.94f };
	/** @brief Hover highlight overlay tint. */
	glm::fvec4 hoverTint { 1.0f, 0.95f, 0.78f, 0.18f };
	/** @brief Border colour when selected. */
	glm::fvec4 selectedBorder { 0.96f, 0.82f, 0.36f, 1.0f };
	/** @brief Overlay tint when hovering an incompatible drag payload. */
	glm::fvec4 invalidDropTint { 0.85f, 0.18f, 0.18f, 0.32f };
	/** @brief Border colour when unselected and item has no rarity colour. */
	glm::fvec4 defaultBorder { 0.36f, 0.39f, 0.46f, 1.0f };
	/** @brief Radial cooldown sweep colour. */
	glm::fvec4 cooldownOverlay { 0.04f, 0.05f, 0.08f, 0.68f };
	/** @brief Durability bar track colour. */
	glm::fvec4 durabilityBackground { 0.06f, 0.06f, 0.08f, 0.90f };
	/** @brief Durability bar fill colour above `25%`. */
	glm::fvec4 durabilityFill { 0.36f, 0.78f, 0.42f, 1.0f };
	/** @brief Durability bar fill colour at or below `25%`. */
	glm::fvec4 durabilityLowFill { 0.90f, 0.28f, 0.24f, 1.0f };
	/** @brief Stack count badge text colour. */
	glm::fvec4 stackTextColour { 0.98f, 0.96f, 0.90f, 1.0f };
	/** @brief Border thickness in pixels. */
	float borderWidth = 2.0f;
	/** @brief Corner radius in pixels. */
	float cornerRadius = 4.0f;
	/** @brief Inset padding around the item icon in pixels. */
	float iconPadding = 4.0f;
	/** @brief Height of the durability bar in pixels. */
	float durabilityHeight = 4.0f;
	/** @brief Pointer travel distance in pixels before starting a drag session. */
	float dragThreshold = 6.0f;
};

/** @brief Single interactive inventory or equipment slot. */
class MH_LOTTE_API ItemSlot : public Widget {
public:
	/** @brief Creates an empty slot with optional @p slotId. */
	explicit ItemSlot(std::string slotId = {});

	/// @name Identity and filtering
	///@{
	/** @brief Logical slot identifier carried in drag payloads and lookup tables. */
	const std::string& slotId() const noexcept { return slotId_; }
	/** @brief Replaces the logical slot identifier. */
	void setSlotId(std::string id) { slotId_ = std::move(id); }
	/** @brief Accepted item type tags; empty accepts any item type. */
	const std::vector<std::string>& acceptedTypes() const noexcept { return acceptedTypes_; }
	/** @brief Replaces the accepted item type filter list. */
	void setAcceptedTypes(std::vector<std::string> tags) { acceptedTypes_ = std::move(tags); }
	/** @brief True when @p typeTag passes this slot's filter. */
	bool acceptsItemType(std::string_view typeTag) const noexcept;
	///@}

	/// @name Item state
	///@{
	/** @brief Current item occupying this slot. */
	const ItemSlotData& item() const noexcept { return item_; }
	/** @brief Replaces the occupying item. */
	void setItem(ItemSlotData data);
	/** @brief Clears the slot back to empty. */
	void clearItem();
	/** @brief True when no item occupies this slot. */
	bool isEmpty() const noexcept { return item_.itemId.empty(); }
	/** @brief Updates the radial cooldown progress clamped to `[0, 1]`. */
	void setCooldownFraction(float fraction) noexcept;
	/** @brief Updates the durability bar fraction (`< 0` hides it, otherwise clamped to `[0, 1]`). */
	void setDurabilityFraction(float fraction) noexcept;
	/** @brief True when this slot is marked selected. */
	bool isSelected() const noexcept { return selected_; }
	/** @brief Sets the selection highlight flag. */
	void setSelected(bool value) noexcept { selected_ = value; }
	///@}

	/// @name Styling and services
	///@{
	/** @brief Fallback style struct. */
	const ItemSlotStyle& itemSlotStyle() const noexcept { return style_; }
	/** @brief Replaces the fallback style struct. */
	void setItemSlotStyle(const ItemSlotStyle& value) noexcept { style_ = value; }
	/** @brief Installs the text painter used for stack count badges. */
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }
	/** @brief Installs an optional theme. */
	void setTheme(const Theme* theme) noexcept { themedTheme_ = theme; }
	/** @brief Attaches the shared @ref Lotte::Gui::DragDropManager used for drag initiation. */
	void setDragDropManager(DragDropManager* manager) noexcept { dragDrop_ = manager; }
	///@}

	/** @brief Emits @ref secondaryClicked (keyboard/gamepad quick-use or inspect helper). */
	void triggerSecondaryAction();

	/// @name Accessibility
	///@{
	AccessibleRole accessibleRole() const noexcept override { return AccessibleRole::Button; }
	AccessibleInfo accessibleInfo() const override;
	///@}

	/// @name Widget
	///@{
	bool selectable() const noexcept override { return true; }
	bool activate() override;
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	DropEffects dragEnter(const DataObject& data, const glm::fvec2& point) override;
	DropEffects dragOver(const DataObject& data, const glm::fvec2& point) override;
	void dragLeave() override;
	DropEffects drop(const DataObject& data, const glm::fvec2& point) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}
	///@}

	/** @brief Emitted on completed primary left-click. */
	Elv::Util::Signal<ItemSlot*> clicked;
	/** @brief Emitted on primary activation (left-click or keyboard/gamepad confirm). */
	Elv::Util::Signal<ItemSlot*> activated;
	/** @brief Emitted on right-click or @ref triggerSecondaryAction(). */
	Elv::Util::Signal<ItemSlot*> secondaryClicked;
	/** @brief Emitted when a compatible item payload is dropped onto this slot. */
	Elv::Util::Signal<ItemSlot*, const DataObject&, DropEffects> itemDropped;

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	bool acceptsData(const DataObject& data) const noexcept;

	std::string slotId_;
	std::vector<std::string> acceptedTypes_;
	ItemSlotData item_;
	ItemSlotStyle style_;
	TextPainter textPainter_;
	const Theme* themedTheme_ = nullptr;
	DragDropManager* dragDrop_ = nullptr;

	bool selected_ = false;
	bool leftPressed_ = false;
	bool rightPressed_ = false;
	bool dragStarted_ = false;
	bool hovered_ = false;
	bool validDropHover_ = false;
	bool invalidDropHover_ = false;
	glm::fvec2 pressPos_ { 0.0f };
};

/** @brief 2D grid container owning `columns * rows` @ref Lotte::Gui::ItemSlot children. */
class MH_LOTTE_API SlotGrid : public Widget {
public:
	/** @brief Creates a grid with @p columns x @p rows slots of size @p slotSize separated by @p gap. */
	SlotGrid(std::size_t columns, std::size_t rows,
		 glm::fvec2 slotSize = glm::fvec2(56.0f, 56.0f), float gap = 6.0f);

	std::size_t columns() const noexcept { return columns_; }
	std::size_t rows() const noexcept { return rows_; }
	std::size_t slotCount() const noexcept { return slots_.size(); }
	glm::fvec2 slotSize() const noexcept { return slotSize_; }
	float gap() const noexcept { return gap_; }

	/** @brief Returns the slot at `(col, row)`, or null if out of bounds. */
	std::shared_ptr<ItemSlot> slot(std::size_t col, std::size_t row) const noexcept;
	/** @brief Returns the slot at flat @p index, or null if out of bounds. */
	std::shared_ptr<ItemSlot> slotAt(std::size_t index) const noexcept;

	/** @brief Updates slot positions inside this widget's rectangle. */
	void layoutSlots();
	void setPosition(const glm::fvec2& topLeft, const glm::fvec2& bottomRight);

	/** @brief Propagates a text painter to every slot in the grid. */
	void setTextPainter(const TextPainter& painter);
	/** @brief Propagates a theme to every slot in the grid. */
	void setTheme(const Theme* theme);
	/** @brief Propagates a drag-and-drop manager to every slot in the grid. */
	void setDragDropManager(DragDropManager* manager);
	/** @brief Propagates a style struct to every slot in the grid. */
	void setItemSlotStyle(const ItemSlotStyle& style);

	bool selectable() const noexcept override { return false; }
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator& iterator) override;
	void iterateOverChildren(const ConstChildIterator& iterator) const override;

	/** @brief Forwarded from child slots on activation. */
	Elv::Util::Signal<ItemSlot*> slotActivated;
	/** @brief Forwarded from child slots on secondary click. */
	Elv::Util::Signal<ItemSlot*> slotSecondaryClicked;
	/** @brief Forwarded from child slots on compatible drop. */
	Elv::Util::Signal<ItemSlot*, const DataObject&, DropEffects> slotDropped;

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	std::size_t columns_ = 0;
	std::size_t rows_ = 0;
	glm::fvec2 slotSize_ { 56.0f, 56.0f };
	float gap_ = 6.0f;
	std::vector<std::shared_ptr<ItemSlot>> slots_;
};

/** @brief Equipment paperdoll placing named @ref Lotte::Gui::ItemSlot widgets over a backdrop. */
class MH_LOTTE_API Paperdoll : public Widget {
public:
	Paperdoll() { setFlag(true, WidgetStateFlag::Enabled); }

	/** @brief Sets an optional backdrop image drawn behind the equipment slots. */
	void setBackdropTexture(GuiTextureBinding binding, TextureCoordDuo uv = {}) noexcept;
	/** @brief Sets an optional backdrop widget (e.g. a `ModelPreview`) drawn behind slots. */
	void setBackdropWidget(std::shared_ptr<Widget> widget);
	std::shared_ptr<Widget> backdropWidget() const noexcept { return backdropWidget_; }

	/**
	 * @brief Adds a named equipment slot centered at normalized coordinates `(u, v)` in `[0, 1]`.
	 * @param slotId Unique logical slot identifier (e.g. `"helm"`, `"weapon"`).
	 * @param normalizedCenter Slot center inside this paperdoll's rectangle.
	 * @param slotSize Slot pixel dimensions.
	 * @param acceptedTypes Optional filter tags restricting accepted drops.
	 * @return Created slot, or null if @p slotId is empty or already exists.
	 */
	std::shared_ptr<ItemSlot> addEquipmentSlot(std::string slotId,
						   glm::fvec2 normalizedCenter,
						   glm::fvec2 slotSize,
						   std::vector<std::string> acceptedTypes = {});
	/** @brief Looks up a slot by @p slotId, or null. */
	ItemSlot* slot(std::string_view slotId) const noexcept;
	std::size_t slotCount() const noexcept { return entries_.size(); }

	/** @brief Recomputes backdrop and slot rectangles from current bounds. */
	void layoutSlots();
	void setPosition(const glm::fvec2& topLeft, const glm::fvec2& bottomRight);

	/** @brief Propagates a text painter to all equipment slots. */
	void setTextPainter(const TextPainter& painter);
	/** @brief Propagates a theme to all equipment slots. */
	void setTheme(const Theme* theme);
	/** @brief Propagates a drag-and-drop manager to all equipment slots. */
	void setDragDropManager(DragDropManager* manager);

	bool selectable() const noexcept override { return false; }
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator& iterator) override;
	void iterateOverChildren(const ConstChildIterator& iterator) const override;

	/** @brief Forwarded from equipment slots on activation. */
	Elv::Util::Signal<ItemSlot*> slotActivated;
	/** @brief Forwarded from equipment slots on secondary click. */
	Elv::Util::Signal<ItemSlot*> slotSecondaryClicked;
	/** @brief Forwarded from equipment slots on compatible drop. */
	Elv::Util::Signal<ItemSlot*, const DataObject&, DropEffects> slotDropped;

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	struct Entry {
		std::string slotId;
		glm::fvec2 normalizedCenter { 0.5f };
		glm::fvec2 size { 56.0f, 56.0f };
		std::shared_ptr<ItemSlot> slot;
	};

	GuiTextureBinding backdropTexture_ {};
	TextureCoordDuo backdropUv_ {};
	std::shared_ptr<Widget> backdropWidget_;
	std::vector<Entry> entries_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEITEMSLOT_HPP
