#include <Lotte/Gui/Core/LteDragDrop.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <utility>

namespace Lotte {
namespace Gui {

bool DragDropManager::beginDrag(Widget& source, DataObject payload, DropEffects allowedEffects)
{
	if (dragging || allowedEffects == 0) {
		return false;
	}
	dragging = true;
	source_ = &source;
	payload_ = std::move(payload);
	allowed_ = allowedEffects;
	proposed_ = 0;
	hover_ = 0;
	target_ = nullptr;
	hotspot_ = glm::fvec2(0.0f);
	image_ = DragImage {};
	return true;
}

void DragDropManager::setDragImage(DragImage image)
{
	image_ = image.valid() ? std::move(image) : DragImage {};
}

void DragDropManager::paintDragImage(GuiRenderer& renderer, const glm::fvec2& pointerPosition) const
{
	if (!hasDragImage())
		return;
	const glm::fvec2 corner = pointerPosition - hotspot_;
	ColouredQuad quad;
	quad.topLeft = corner;
	quad.bottomRight = corner + image_.size;
	quad.colour = image_.tint;
	renderer.render(quad);
}

void DragDropManager::leaveTarget()
{
	if (target_ != nullptr) {
		Widget* const previous = target_;
		target_ = nullptr;
		previous->dragLeave();
	}
}

void DragDropManager::reset()
{
	dragging = false;
	source_ = nullptr;
	payload_ = DataObject {};
	allowed_ = 0;
	proposed_ = 0;
	hover_ = 0;
	target_ = nullptr;
}

DropEffects DragDropManager::dragMove(Widget* target, const glm::fvec2& localPoint)
{
	if (!dragging) {
		return 0;
	}
	Widget* const previousTarget = target_;
	const DropEffects previousEffect = hover_;
	DropEffects targetAllowed = 0;
	if (target != target_) {
		leaveTarget();
		if (target != nullptr) {
			target_ = target;
			targetAllowed = target->dragEnter(payload_, localPoint);
		}
	} else if (target != nullptr) {
		targetAllowed = target->dragOver(payload_, localPoint);
	}
	hover_ = chooseDropEffect(allowed_, targetAllowed, proposed_);
	if (previousTarget != target_ || previousEffect != hover_) {
		hoverChanged(target_, hover_);
	}
	return hover_;
}

DropEffects DragDropManager::drop(Widget* target, const glm::fvec2& localPoint)
{
	if (!dragging) {
		return 0;
	}
	const DropEffects effect = dragMove(target, localPoint);
	Widget* const droppedOn = target_;
	if (droppedOn == nullptr || effect == 0) {
		leaveTarget();
		reset();
		cancelled();
		return 0;
	}
	// The target reports what it performed; the intersection with the effective hover effect is
	// what the source is told, so a target cannot claim an effect the drag never allowed.
	const DropEffects performed =
		chooseDropEffect(effect, droppedOn->drop(payload_, localPoint), 0);
	if (performed == 0) {
		// The target saw the drop and refused it: the source learns through `cancelled`, not
		// through a zero-effect `dropped`, so a host never has to test for both.
		leaveTarget();
		reset();
		cancelled();
		return 0;
	}
	DataObject delivered = std::move(payload_);
	reset();
	dropped(droppedOn, delivered, performed);
	return performed;
}

void DragDropManager::cancel()
{
	if (!dragging) {
		return;
	}
	leaveTarget();
	reset();
	cancelled();
}

} // namespace Gui
} // namespace Lotte
