#ifndef LTEDRAGDROP_HPP
#define LTEDRAGDROP_HPP
/**
 * @file LteDragDrop.hpp
 * @brief A drag session: one payload, one hover target and the deterministic effect it performs.
 *
 * Drag and drop is three questions the widgets cannot answer alone: which effect the drag source
 * allows, which effect the widget under the pointer accepts, and which one the user asked for
 * with the modifier keys. `DragDropManager` keeps the session that combines them. The host
 * resolves the pointer to a widget (it already does that for clicks) and calls `dragMove()` or
 * `drop()` with the widget and the pointer in that widget's local coordinates; the manager calls
 * the widget's @ref Lotte::Gui::Widget::dragEnter "dragEnter()", `dragOver()`, `dragLeave()` and
 * `drop()` hooks and applies `chooseDropEffect()`.
 *
 * @section lte_drag_drop_rules The rules that make it deterministic
 *
 * - the hover effect is always `chooseDropEffect()` of the source's allowed mask, the current
 *   target's accepted mask and the proposed effect: never a value some widget guessed;
 * - entering another target leaves the previous one exactly once; `dragMove(nullptr, ...)` leaves
 *   it and hovers nothing;
 * - `drop()` clamps what the target reports it performed to the hover effect, and a zero result
 *   is a cancellation - the target hears `dragLeave()` and the source hears `cancelled`;
 * - a successful drop clears the hover without `dragLeave()` (the drop replaced it) and emits
 *   `dropped` with the performed effect.
 *
 * The manager knows nothing about windows or OS handles: an OS adapter fills `Sph::DragEvent`
 * position and effects, the host resolves the target and turns the platform's drag data into a
 * `DataObject`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteDataObject.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>

namespace Lotte {
namespace Gui {

/** @brief What the pointer carries while dragging: size, tint, hotspot and optional RGBA pixels. */
struct DragImage {
	glm::fvec2 size { 0.0f };    ///< Display size in pixels.
	glm::fvec4 tint { 1.0f };    ///< Quad tint (solid helper) or image modulation.
	std::uint32_t width = 0;     ///< Bitmap width, `0` when there is no bitmap.
	std::uint32_t height = 0;    ///< Bitmap height.
	std::vector<std::uint8_t> rgba; ///< Row-major RGBA8 pixels, optional.
	/// @brief True when the image has a positive size.
	[[nodiscard]] bool valid() const noexcept { return size.x > 0.0f && size.y > 0.0f; }
	/// @brief True when @ref rgba holds `width * height * 4` bytes.
	[[nodiscard]] bool hasPixels() const noexcept
	{
		return width > 0 && height > 0 && rgba.size() == std::size_t(width) * height * 4u;
	}
};

/**
 * @brief Drives one drag-and-drop session from `beginDrag` to `drop` or `cancel`.
 */
class MH_LOTTE_API DragDropManager {
public:
	/**
	 * @brief Starts a drag of @p payload from @p source.
	 * @param source Widget the drag started on; borrowed, not owned.
	 * @param payload Data offered to drop targets.
	 * @param allowedEffects Effects the source allows; zero refuses the drag.
	 * @return False when a drag is already running or @p allowedEffects is empty; the existing
	 *         session is left untouched.
	 */
	bool beginDrag(Widget& source, DataObject payload,
		DropEffects allowedEffects = static_cast<DropEffects>(DropEffect::Copy));
	/** @brief True while a drag session is active. */
	bool isDragging() const noexcept { return dragging; }
	/** @brief The widget the drag started on, or null. */
	const Widget* dragSource() const noexcept { return source_; }
	/** @brief The payload being dragged. */
	const DataObject& data() const noexcept { return payload_; }
	/** @brief The effects the source allows. */
	DropEffects allowedEffects() const noexcept { return allowed_; }
	/** @brief The effect the host proposes from the modifier keys; zero when none. */
	DropEffects proposedEffect() const noexcept { return proposed_; }
	/** @brief Sets the proposed effect; takes effect on the next @ref dragMove. */
	void setProposedEffect(DropEffects value) noexcept { proposed_ = value; }
	/** @brief Offset of the drag image's hotspot from the pointer; stored for the host. */
	const glm::fvec2& hotspot() const noexcept { return hotspot_; }
	/** @brief Replaces @ref hotspot. */
	void setHotspot(const glm::fvec2& point) noexcept { hotspot_ = point; }
	/** @brief Installs the drag image shown under the pointer; invalid clears it. */
	void setDragImage(DragImage image);
	/** @brief Removes the drag image. */
	void clearDragImage() noexcept { image_ = DragImage {}; }
	/** @brief The installed drag image.
	 *  @return Image; @ref DragImage::valid is false when none is set.
	 */
	[[nodiscard]] const DragImage& dragImage() const noexcept { return image_; }
	/// @brief True when a valid drag image is installed.
	[[nodiscard]] bool hasDragImage() const noexcept { return image_.valid(); }
	/** @brief Paints the drag image centred on @p pointerPosition (hotspot places the pointer). */
	void paintDragImage(GuiRenderer& renderer, const glm::fvec2& pointerPosition) const;
	/** @brief The widget currently under the drag, or null. */
	Widget* hoverTarget() const noexcept { return target_; }
	/** @brief The effective effect at the current hover position. */
	DropEffects hoverEffect() const noexcept { return hover_; }

	///@name Driving the session
	///@{
	/**
	 * @brief Moves the drag to @p target at @p localPoint (widget-local pixels).
	 * @return The effective hover effect, zero when nothing accepts the drag.
	 *
	 * A different target from the previous call receives `dragLeave()` on the old one and
	 * `dragEnter()` on the new one; the same target receives `dragOver()`.
	 */
	DropEffects dragMove(Widget* target, const glm::fvec2& localPoint);
	/**
	 * @brief Drops the drag on @p target at @p localPoint.
	 * @return The performed effect, or zero when there was no target or it refused.
	 *
	 * The target's `drop()` result is clamped to the effective hover effect; a zero result
	 * cancels the session (with `dragLeave()` and @ref cancelled), a non-zero one emits
	 * @ref dropped and ends the session.
	 */
	DropEffects drop(Widget* target, const glm::fvec2& localPoint);
	/** @brief Cancels the active drag; emits @ref cancelled (and `dragLeave()` on the hover). */
	void cancel();
	///@}

	/** @brief Emitted when the hover target or its effective effect changed. */
	Elv::Util::Signal<Widget*, DropEffects> hoverChanged;
	/** @brief Emitted when a drop was accepted: the target, the payload and the effect. */
	Elv::Util::Signal<Widget*, const DataObject&, DropEffects> dropped;
	/** @brief Emitted when the session ended without a drop (explicit or refused). */
	Elv::Util::Signal<> cancelled;

private:
	/** @brief Calls `dragLeave()` on the hover target, if any, and clears it. */
	void leaveTarget();
	/** @brief Resets the session fields without calling a target. */
	void reset();

	bool dragging = false;
	Widget* source_ = nullptr;
	DataObject payload_;
	DropEffects allowed_ = 0;
	DropEffects proposed_ = 0;
	DropEffects hover_ = 0;
	Widget* target_ = nullptr;
	glm::fvec2 hotspot_ { 0.0f };
	DragImage image_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEDRAGDROP_HPP
