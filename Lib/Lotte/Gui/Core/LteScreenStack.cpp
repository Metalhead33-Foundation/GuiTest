#include <Lotte/Gui/Core/LteScreenStack.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

const ScreenEntry* ScreenStack::find(std::string_view id) const noexcept
{
	for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
		if (it->id == id) {
			return &(*it);
		}
	}
	return nullptr;
}

InputCaptureMode ScreenStack::effectiveInputMode() const noexcept
{
	return entries_.empty() ? InputCaptureMode::GameOnly : entries_.back().inputMode;
}

bool ScreenStack::shouldPauseGame() const noexcept
{
	return std::any_of(entries_.begin(), entries_.end(),
			   [](const ScreenEntry& entry) { return entry.pauseGame; });
}

std::vector<const ScreenEntry*> ScreenStack::visibleScreens() const
{
	std::vector<const ScreenEntry*> visible;
	for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
		visible.push_back(&(*it));
		if (!it->transparentBackdrop) {
			break;
		}
	}
	std::reverse(visible.begin(), visible.end());
	return visible;
}

void ScreenStack::setBackdropTexture(GuiTextureBinding binding, glm::fvec2 texelSize) noexcept
{
	backdropTexture_ = binding;
	backdropTexelSize_ = texelSize;
}

void ScreenStack::setFocusRouter(FocusRouter* router) noexcept
{
	focusRouter_ = router;
	syncFocusScope();
}

void ScreenStack::syncFocusScope() noexcept
{
	if (focusRouter_ == nullptr) {
		return;
	}
	Widget* topRoot = (!entries_.empty() && entries_.back().root)
		? entries_.back().root.get()
		: nullptr;
	focusRouter_->setScopeRoot(topRoot);
}

void ScreenStack::notifyModeAndStack(InputCaptureMode previousMode)
{
	const InputCaptureMode nextMode = effectiveInputMode();
	stackChanged.emit();
	if (nextMode != previousMode) {
		inputModeChanged.emit(nextMode);
	}
}

void ScreenStack::push(ScreenEntry entry)
{
	const InputCaptureMode previousMode = effectiveInputMode();
	std::function<void()> pauseCallback;
	if (!entries_.empty()) {
		pauseCallback = entries_.back().onPause;
	}
	std::function<void()> enterCallback = entry.onEnter;
	entries_.push_back(std::move(entry));
	syncFocusScope();
	if (pauseCallback) {
		pauseCallback();
	}
	if (enterCallback) {
		enterCallback();
	}
	notifyModeAndStack(previousMode);
}

bool ScreenStack::pop()
{
	if (entries_.empty()) {
		return false;
	}
	const InputCaptureMode previousMode = effectiveInputMode();
	ScreenEntry removed = std::move(entries_.back());
	entries_.pop_back();
	std::function<void()> resumeCallback;
	if (!entries_.empty()) {
		resumeCallback = entries_.back().onResume;
	}
	syncFocusScope();
	if (removed.onExit) {
		removed.onExit();
	}
	if (resumeCallback) {
		resumeCallback();
	}
	notifyModeAndStack(previousMode);
	return true;
}

bool ScreenStack::popTo(std::string_view id)
{
	std::size_t targetIndex = entries_.size();
	for (std::size_t i = entries_.size(); i > 0; --i) {
		if (entries_[i - 1].id == id) {
			targetIndex = i - 1;
			break;
		}
	}
	if (targetIndex == entries_.size() || targetIndex + 1 == entries_.size()) {
		return false;
	}
	const InputCaptureMode previousMode = effectiveInputMode();
	std::vector<ScreenEntry> removed;
	removed.reserve(entries_.size() - targetIndex - 1);
	while (entries_.size() > targetIndex + 1) {
		removed.push_back(std::move(entries_.back()));
		entries_.pop_back();
	}
	std::function<void()> resumeCallback = entries_.back().onResume;
	syncFocusScope();
	for (ScreenEntry& entry : removed) {
		if (entry.onExit) {
			entry.onExit();
		}
	}
	if (resumeCallback) {
		resumeCallback();
	}
	notifyModeAndStack(previousMode);
	return true;
}

void ScreenStack::replace(ScreenEntry entry)
{
	const InputCaptureMode previousMode = effectiveInputMode();
	std::optional<ScreenEntry> removed;
	if (!entries_.empty()) {
		removed = std::move(entries_.back());
		entries_.pop_back();
	}
	std::function<void()> enterCallback = entry.onEnter;
	entries_.push_back(std::move(entry));
	syncFocusScope();
	if (removed && removed->onExit) {
		removed->onExit();
	}
	if (enterCallback) {
		enterCallback();
	}
	notifyModeAndStack(previousMode);
}

void ScreenStack::clear()
{
	if (entries_.empty()) {
		return;
	}
	const InputCaptureMode previousMode = effectiveInputMode();
	std::vector<ScreenEntry> removed = std::move(entries_);
	entries_.clear();
	syncFocusScope();
	for (auto it = removed.rbegin(); it != removed.rend(); ++it) {
		if (it->onExit) {
			it->onExit();
		}
	}
	notifyModeAndStack(previousMode);
}

void ScreenStack::update(float deltaSeconds)
{
	const std::vector<const ScreenEntry*> visible = visibleScreens();
	for (const ScreenEntry* entry : visible) {
		if (entry->root && entry->root->visible()) {
			entry->root->timedUpdate(deltaSeconds);
		}
	}
}

void ScreenStack::render(GuiRenderer& renderer) const
{
	const std::vector<const ScreenEntry*> visible = visibleScreens();
	const glm::fvec2 tl(viewportBounds_.x, viewportBounds_.y);
	const glm::fvec2 br(viewportBounds_.right(), viewportBounds_.bottom());
	const bool hasViewport = viewportBounds_.width > 0.0f && viewportBounds_.height > 0.0f;

	for (const ScreenEntry* entry : visible) {
		if (hasViewport && entry->blurBackdrop && entry->blurRadius > 0.0f
			&& backdropTexture_.texture != 0) {
			GuiEffectQuad blur;
			blur.topLeft = tl;
			blur.bottomRight = br;
			blur.sourceBinding = backdropTexture_;
			blur.texelSize = backdropTexelSize_;
			blur.kind = GuiEffectKind::BackdropBlur;
			blur.intensity = entry->blurRadius;
			renderer.render(blur);
		}
		if (hasViewport && entry->scrimColour.a > 0.0f) {
			ColouredQuad scrim;
			scrim.topLeft = tl;
			scrim.bottomRight = br;
			scrim.colour = entry->scrimColour;
			renderer.render(scrim);
		}
		if (entry->root && entry->root->visible()) {
			entry->root->render(renderer);
		}
	}
}

bool ScreenStack::routePointerMove(const glm::fvec2& point)
{
	const InputCaptureMode mode = effectiveInputMode();
	if (mode == InputCaptureMode::GameOnly) {
		return false;
	}
	bool hitWidget = false;
	for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
		if (it->root && it->root->visible()) {
			it->root->onPointerMove(point);
			if (it->root->contains(point)) {
				hitWidget = true;
			}
		}
		if (it->modal) {
			break;
		}
	}
	return mode == InputCaptureMode::UiOnly || hitWidget;
}

bool ScreenStack::routeClick(const glm::fvec2& point, std::uint8_t button,
			     std::uint8_t state, std::uint8_t clicks)
{
	const InputCaptureMode mode = effectiveInputMode();
	if (mode == InputCaptureMode::GameOnly) {
		return false;
	}
	bool consumed = false;
	bool blockedByModal = false;
	for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
		if (it->root && it->root->visible()) {
			const bool isReleaseForClicked = (state == 0)
				&& it->root->getFlag(WidgetStateFlag::Clicked);
			if (it->root->contains(point) || isReleaseForClicked) {
				if (it->root->onClick(point, button, state, clicks)) {
					consumed = true;
					break;
				}
			}
		}
		if (it->modal) {
			if (it->inputMode == InputCaptureMode::UiOnly) {
				blockedByModal = true;
			}
			break;
		}
	}
	return consumed || blockedByModal;
}

bool ScreenStack::routeKey(const KeyEvent& event)
{
	const InputCaptureMode mode = effectiveInputMode();
	if (mode == InputCaptureMode::GameOnly) {
		return false;
	}
	bool consumed = false;
	if (focusRouter_ != nullptr) {
		consumed = focusRouter_->keyPress(event);
	} else if (!entries_.empty() && entries_.back().root && entries_.back().root->visible()) {
		consumed = entries_.back().root->keyPress(event);
	}
	return consumed || (mode == InputCaptureMode::UiOnly);
}

} // namespace Gui
} // namespace Lotte
