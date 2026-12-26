#include <Lotte/Gui/Core/LteWindowDesktop.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

WindowDesktop::WindowDesktop(RootNode* root) noexcept
	: root_(root)
{
}

WindowDesktop::~WindowDesktop()
{
	for (Entry& entry : entries_) {
		if (entry.window) {
			entry.window->setSnapTargetsProvider({});
			if (entry.window->zOrderHost() == root_) {
				entry.window->setZOrderHost(nullptr);
			}
		}
	}
}

void WindowDesktop::setWorkspaceBounds(const Gfx::PixelRect& bounds)
{
	workspaceBounds_ = bounds;
	for (Entry& entry : entries_) {
		if (entry.window) {
			entry.window->setWorkspaceBounds(bounds);
			entry.window->clampToWorkspace();
		}
	}
}

void WindowDesktop::setSnapDistance(float pixels)
{
	snapDistance_ = std::max(0.0f, pixels);
	for (Entry& entry : entries_) {
		if (entry.window) {
			entry.window->setSnapDistance(snapDistance_);
		}
	}
}

void WindowDesktop::setGridSize(float pixels)
{
	gridSize_ = std::max(0.0f, pixels);
	for (Entry& entry : entries_) {
		if (entry.window) {
			entry.window->setGridSize(gridSize_);
		}
	}
}

std::vector<Gfx::PixelRect> WindowDesktop::collectSiblingRects(const WindowFrame& self) const
{
	std::vector<Gfx::PixelRect> rects;
	rects.reserve(entries_.size());
	for (const Entry& entry : entries_) {
		if (!entry.window || entry.window.get() == &self || !entry.window->visible()) {
			continue;
		}
		const glm::fvec2 tl = glm::min(entry.window->topLeft(), entry.window->bottomRight());
		const glm::fvec2 br = glm::max(entry.window->topLeft(), entry.window->bottomRight());
		rects.push_back(Gfx::PixelRect{ tl.x, tl.y, br.x - tl.x, br.y - tl.y });
	}
	return rects;
}

void WindowDesktop::syncVisibility(Entry& entry) const
{
	if (!entry.window) {
		return;
	}
	const bool shouldShow = entry.openState && (!hudOnlyMode_ || entry.window->isPinned());
	entry.window->setHidden(!shouldShow);
}

bool WindowDesktop::addWindow(std::string id, std::shared_ptr<WindowFrame> window)
{
	if (id.empty() || !window) {
		return false;
	}
	if (findWindow(id) != nullptr) {
		return false;
	}
	Entry entry;
	entry.id = std::move(id);
	entry.openState = window->visible();
	entry.window = std::move(window);
	entry.window->setZOrderHost(root_);
	if (workspaceBounds_.has_value()) {
		entry.window->setWorkspaceBounds(workspaceBounds_);
		entry.window->clampToWorkspace();
	}
	entry.window->setSnapDistance(snapDistance_);
	entry.window->setGridSize(gridSize_);
	entry.window->setSnapTargetsProvider(
		[this](const WindowFrame& self) { return collectSiblingRects(self); });
	entry.activatedConn = Elv::Util::ScopedConnection<WindowFrame*>(
		entry.window->activated.connect([this](WindowFrame* frame) { activateWindow(frame); }));
	entry.pinnedConn = Elv::Util::ScopedConnection<WindowFrame*, bool>(
		entry.window->pinnedChanged.connect([this](WindowFrame* frame, bool) {
			for (Entry& item : entries_) {
				if (item.window.get() == frame) {
					syncVisibility(item);
					break;
				}
			}
		}));
	if (root_ != nullptr) {
		root_->addChild(entry.window);
	}
	syncVisibility(entry);
	entries_.push_back(std::move(entry));
	return true;
}

bool WindowDesktop::removeWindow(std::string_view id)
{
	const auto found = std::find_if(entries_.begin(), entries_.end(),
		[id](const Entry& entry) { return entry.id == id; });
	if (found == entries_.end()) {
		return false;
	}
	WindowFrame* removedPtr = found->window.get();
	if (removedPtr != nullptr) {
		removedPtr->setSnapTargetsProvider({});
		if (removedPtr->zOrderHost() == root_) {
			removedPtr->setZOrderHost(nullptr);
		}
		if (root_ != nullptr) {
			root_->removeChild(removedPtr);
		}
	}
	entries_.erase(found);
	if (activeWindow_ == removedPtr) {
		activeWindow_ = nullptr;
		activeWindowChanged.emit(nullptr);
	}
	return true;
}

WindowFrame* WindowDesktop::findWindow(std::string_view id) const noexcept
{
	for (const Entry& entry : entries_) {
		if (entry.id == id) {
			return entry.window.get();
		}
	}
	return nullptr;
}

void WindowDesktop::activateWindow(WindowFrame* window)
{
	if (inActivate_) {
		return;
	}
	inActivate_ = true;
	const bool changed = (activeWindow_ != window);
	activeWindow_ = window;
	for (Entry& entry : entries_) {
		if (entry.window) {
			entry.window->setActive(entry.window.get() == window);
		}
	}
	if (root_ != nullptr && window != nullptr) {
		root_->bringToFront(window);
	}
	inActivate_ = false;
	if (changed) {
		activeWindowChanged.emit(activeWindow_);
	}
}

void WindowDesktop::setWindowOpen(std::string_view id, bool open)
{
	for (Entry& entry : entries_) {
		if (entry.id == id) {
			entry.openState = open;
			syncVisibility(entry);
			return;
		}
	}
}

void WindowDesktop::setHudOnlyMode(bool hudOnly)
{
	if (hudOnlyMode_ == hudOnly) {
		return;
	}
	hudOnlyMode_ = hudOnly;
	for (Entry& entry : entries_) {
		syncVisibility(entry);
	}
}

std::vector<WindowFrameState> WindowDesktop::captureLayout() const
{
	std::vector<WindowFrameState> states;
	states.reserve(entries_.size());
	for (const Entry& entry : entries_) {
		if (!entry.window) {
			continue;
		}
		WindowFrameState state = entry.window->captureState(entry.id);
		state.visible = entry.openState;
		states.push_back(std::move(state));
	}
	return states;
}

void WindowDesktop::applyLayout(const std::vector<WindowFrameState>& states)
{
	std::vector<std::pair<int, Entry*>> zOrdered;
	zOrdered.reserve(states.size());
	for (const WindowFrameState& state : states) {
		for (Entry& entry : entries_) {
			if (entry.id == state.id && entry.window) {
				entry.openState = state.visible;
				entry.window->applyState(state);
				syncVisibility(entry);
				zOrdered.emplace_back(state.zOrder, &entry);
				break;
			}
		}
	}
	if (root_ != nullptr && !zOrdered.empty()) {
		std::stable_sort(zOrdered.begin(), zOrdered.end(),
			[](const auto& a, const auto& b) { return a.first < b.first; });
		for (const auto& [z, entry] : zOrdered) {
			root_->bringToFront(entry->window.get());
			entry->window->setZIndex(z);
		}
	}
}

} // namespace Gui
} // namespace Lotte
