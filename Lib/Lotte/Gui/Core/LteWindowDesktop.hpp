#ifndef LTEWINDOWDESKTOP_HPP
#define LTEWINDOWDESKTOP_HPP
/**
 * @file LteWindowDesktop.hpp
 * @brief Multi-window coordinator for `WindowFrame`: active focus, snapping, pinning, and layout snapshots.
 *
 * `WindowDesktop` tracks named @ref Lotte::Gui::WindowFrame instances over a @ref Lotte::Gui::RootNode,
 * enforcing single-active-window state on click-to-raise, wiring sibling-edge snapping and workspace
 * clamping, hiding unpinned windows during HUD-only gameplay mode (Morrowind style), and capturing /
 * restoring plain @ref Lotte::Gui::WindowFrameState snapshots.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Controls/LteWindowFrame.hpp>
#include <Lotte/Gui/Core/LteGuiRootNode.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Coordinates focus, z-order, sibling snapping, HUD pinning, and layout persistence for inner windows. */
class MH_LOTTE_API WindowDesktop {
public:
	/** @brief Creates a desktop optionally attached to @p root. */
	explicit WindowDesktop(RootNode* root = nullptr) noexcept;
	~WindowDesktop();

	WindowDesktop(const WindowDesktop&) = delete;
	WindowDesktop& operator=(const WindowDesktop&) = delete;

	/** @brief Replaces the z-order/tree root node used for registered windows. */
	void setRootNode(RootNode* root) noexcept { root_ = root; }
	/** @brief Current host `RootNode`, or null. */
	RootNode* rootNode() const noexcept { return root_; }

	/** @brief Sets workspace clamping bounds and clamps all registered windows inside them. */
	void setWorkspaceBounds(const Gfx::PixelRect& bounds);
	/** @brief Current workspace bounds, if configured. */
	const std::optional<Gfx::PixelRect>& workspaceBounds() const noexcept { return workspaceBounds_; }

	/** @brief Sets sibling/workspace edge snapping distance in pixels across all windows. */
	void setSnapDistance(float pixels);
	/** @brief Current edge snapping distance in pixels. */
	float snapDistance() const noexcept { return snapDistance_; }
	/** @brief Sets grid snapping increment in pixels across all windows. */
	void setGridSize(float pixels);
	/** @brief Current grid snapping increment in pixels. */
	float gridSize() const noexcept { return gridSize_; }

	/**
	 * @brief Registers a named window frame with this desktop.
	 * @param id Unique non-empty identifier used for lookup and layout snapshots.
	 * @param window Window frame to register; must be non-null.
	 * @return True on success; false when @p id is empty, duplicated, or @p window is null.
	 */
	bool addWindow(std::string id, std::shared_ptr<WindowFrame> window);
	/** @brief Unregisters the window with @p id, detaching it from @ref rootNode(). */
	bool removeWindow(std::string_view id);
	/** @brief Looks up a registered window by @p id, or null. */
	WindowFrame* findWindow(std::string_view id) const noexcept;
	/** @brief Returns the currently active window, or null. */
	WindowFrame* activeWindow() const noexcept { return activeWindow_; }

	/** @brief Activates @p window, deactivates siblings, and raises it in @ref rootNode(). */
	void activateWindow(WindowFrame* window);
	/** @brief Sets the logical open/closed state of @p id (subject to @ref hudOnlyMode()). */
	void setWindowOpen(std::string_view id, bool open);
	/** @brief Enables or disables HUD-only mode (only open + pinned windows stay visible). */
	void setHudOnlyMode(bool hudOnly);
	/** @brief True when unpinned windows are suppressed for live HUD gameplay. */
	bool hudOnlyMode() const noexcept { return hudOnlyMode_; }

	/** @brief Captures plain serializable geometry/state snapshots for all registered windows. */
	std::vector<WindowFrameState> captureLayout() const;
	/** @brief Applies matching snapshots, restores relative z-order, and respects @ref hudOnlyMode(). */
	void applyLayout(const std::vector<WindowFrameState>& states);

	/** @brief Emitted whenever the active window changes (may be null). */
	Elv::Util::Signal<WindowFrame*> activeWindowChanged;

private:
	struct Entry {
		std::string id;
		std::shared_ptr<WindowFrame> window;
		bool openState = true;
		Elv::Util::ScopedConnection<WindowFrame*> activatedConn;
		Elv::Util::ScopedConnection<WindowFrame*, bool> pinnedConn;
	};

	void syncVisibility(Entry& entry) const;
	std::vector<Gfx::PixelRect> collectSiblingRects(const WindowFrame& self) const;

	RootNode* root_ = nullptr;
	std::optional<Gfx::PixelRect> workspaceBounds_;
	float snapDistance_ = 0.0f;
	float gridSize_ = 0.0f;
	bool hudOnlyMode_ = false;
	bool inActivate_ = false;
	WindowFrame* activeWindow_ = nullptr;
	std::vector<Entry> entries_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEWINDOWDESKTOP_HPP
