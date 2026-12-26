#ifndef LTEWINDOWFRAME_HPP
#define LTEWINDOWFRAME_HPP
/**
 * @file LteWindowFrame.hpp
 * @brief Movable, resizable inner window frame with title bar, close button and clipped client area.
 *
 * `WindowFrame` provides an in-canvas MDI/floating panel built from Lotte's existing
 * `Widget`, `Label`, `Theme` and `RootNode` primitives. Dragging the title bar moves the
 * frame (optionally clamped to a workspace rectangle); dragging any enabled edge or corner
 * resizes it within configured minimum/maximum sizes; clicking raises it inside an optional
 * `RootNode` z-order host. The client widget is clipped via `GuiRenderer::pushClip()`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteGuiRootNode.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Bitmask identifying which edges of a @ref WindowFrame are hit or dragged. */
enum class WindowResizeEdge : std::uint8_t {
	None = 0,          /**< No edge or corner. */
	Left = 1u << 0,    /**< Left edge. */
	Right = 1u << 1,   /**< Right edge. */
	Top = 1u << 2,     /**< Top edge. */
	Bottom = 1u << 3   /**< Bottom edge. */
};

/** @brief Combines two @ref WindowResizeEdge flags. */
constexpr WindowResizeEdge operator|(WindowResizeEdge left, WindowResizeEdge right) noexcept
{
	return static_cast<WindowResizeEdge>(static_cast<std::uint8_t>(left)
		| static_cast<std::uint8_t>(right));
}

/** @brief Tests whether @p flag is set in @p mask. */
constexpr bool hasResizeEdge(WindowResizeEdge mask, WindowResizeEdge flag) noexcept
{
	return (static_cast<std::uint8_t>(mask) & static_cast<std::uint8_t>(flag)) != 0;
}

/** @brief Fallback geometry and palette used when no theme skin covers a part. */
struct WindowFrameStyle {
	/** @brief Height of the draggable title bar, in pixels. */
	float titleBarHeight = 26.0f;
	/** @brief Thickness of the outer edge/corner resize grab band, in pixels. */
	float borderThickness = 6.0f;
	/** @brief Inner padding around the client widget, in pixels. */
	float contentPadding = 4.0f;
	/** @brief Side length of the square close button inside the title bar, in pixels. */
	float buttonSize = 18.0f;
	/** @brief Client-area background colour. */
	glm::fvec4 background { 0.12f, 0.13f, 0.16f, 0.96f };
	/** @brief Frame border colour. */
	glm::fvec4 border { 0.34f, 0.37f, 0.44f, 1.0f };
	/** @brief Inactive title-bar fill. */
	glm::fvec4 titleBar { 0.18f, 0.21f, 0.27f, 1.0f };
	/** @brief Active title-bar fill. */
	glm::fvec4 titleBarActive { 0.24f, 0.30f, 0.42f, 1.0f };
	/** @brief Close-button fill in its normal state. */
	glm::fvec4 closeButton { 0.55f, 0.22f, 0.24f, 1.0f };
	/** @brief Close-button fill while hovered or pressed. */
	glm::fvec4 closeButtonHover { 0.78f, 0.28f, 0.30f, 1.0f };
	/** @brief Glyph colour for the close button's cross mark. */
	glm::fvec4 closeGlyph { 0.96f, 0.96f, 0.98f, 1.0f };
};

/** @brief Plain serializable geometry and state snapshot of a @ref Lotte::Gui::WindowFrame. */
struct WindowFrameState {
	/** @brief Logical window identifier supplied by the host or desktop. */
	std::string id;
	/** @brief Top-left corner in pixels. */
	glm::fvec2 position = glm::fvec2(0.0f);
	/** @brief Outer expanded size in pixels. */
	glm::fvec2 size = glm::fvec2(0.0f);
	/** @brief True when shaded to the title bar. */
	bool collapsed = false;
	/** @brief True when pinned to stay visible in HUD-only mode. */
	bool pinned = false;
	/** @brief True when visible outside HUD-only suppression. */
	bool visible = true;
	/** @brief Stacking order inside the host `RootNode`. */
	int zOrder = 0;
};

/** @brief Movable, resizable inner window frame hosting one clipped content widget. */
class MH_LOTTE_API WindowFrame : public Widget {
public:
	/** @brief Creates an empty movable, resizable, closable frame. */
	WindowFrame();
	/** @brief Creates a frame with the given UTF-8 title. */
	explicit WindowFrame(std::string title);

	/// @name Title and appearance
	///@{
	/** @brief Current UTF-8 window title. */
	const std::string& title() const noexcept { return titleLabel_.text(); }
	/** @brief Replaces the window title. */
	void setTitle(std::string value);
	/** @brief The title label rendered inside the title bar. */
	Label& titleLabel() noexcept { return titleLabel_; }
	/** @brief The title label (const). */
	const Label& titleLabel() const noexcept { return titleLabel_; }
	/** @brief Installs the text painter used by the title label. */
	void setTextPainter(TextPainter painter);
	/** @brief Current fallback style. */
	const WindowFrameStyle& windowFrameStyle() const noexcept { return style_; }
	/** @brief Replaces the fallback style and refreshes child layout. */
	void setWindowFrameStyle(const WindowFrameStyle& value);
	/** @brief Applies an optional theme (`WindowBackground`, `WindowBorder`, `WindowTitleBar`). */
	void setTheme(const Theme* theme) noexcept { themedTheme_ = theme; }
	/** @brief The theme in force, or null. */
	const Theme* themedBy() const noexcept { return themedTheme_; }
	///@}

	/// @name Behaviour flags
	///@{
	/** @brief Whether dragging the title bar moves the frame. */
	bool isMovable() const noexcept { return movable_; }
	/** @brief Enables or disables title-bar dragging. */
	void setMovable(bool value) noexcept { movable_ = value; }
	/** @brief Whether dragging edges/corners resizes the frame. */
	bool isResizable() const noexcept { return resizable_; }
	/** @brief Enables or disables edge/corner resizing. */
	void setResizable(bool value) noexcept { resizable_ = value; }
	/** @brief Whether the close button is displayed and interactive. */
	bool isClosable() const noexcept { return closable_; }
	/** @brief Shows or hides the close button. */
	void setClosable(bool value) noexcept { closable_ = value; }
	/** @brief Whether the frame is collapsed (shaded) to its title bar. */
	bool isCollapsed() const noexcept { return collapsed_; }
	/** @brief Collapses or expands the frame, remembering the expanded height. */
	void setCollapsed(bool value);
	/** @brief Whether the frame is styled as the active window. */
	bool isActive() const noexcept { return active_; }
	/** @brief Updates the active highlight flag. */
	void setActive(bool value) noexcept { active_ = value; }
	/** @brief Whether the frame stays visible during HUD-only gameplay mode. */
	bool isPinned() const noexcept { return pinned_; }
	/** @brief Pins or unpins the frame for HUD-only mode, emitting @ref pinnedChanged. */
	void setPinned(bool value);
	///@}

	/// @name Geometry constraints
	///@{
	/** @brief Minimum outer size enforced while resizing. */
	glm::fvec2 minimumSize() const noexcept { return minimumSize_; }
	/** @brief Sets the minimum outer size (clamped to non-negative). */
	void setMinimumSize(glm::fvec2 value) noexcept;
	/** @brief Maximum outer size enforced while resizing; zero component means unconstrained. */
	glm::fvec2 maximumSize() const noexcept { return maximumSize_; }
	/** @brief Sets the maximum outer size (zero on an axis disables the cap). */
	void setMaximumSize(glm::fvec2 value) noexcept;
	/** @brief Optional workspace bounds clamping move/resize operations. */
	const std::optional<Gfx::PixelRect>& workspaceBounds() const noexcept { return workspaceBounds_; }
	/** @brief Installs or clears the workspace clamping rectangle. */
	void setWorkspaceBounds(std::optional<Gfx::PixelRect> bounds) noexcept { workspaceBounds_ = bounds; }
	/** @brief Edge snap distance in pixels (`0` disables edge snapping). */
	float snapDistance() const noexcept { return snapDistance_; }
	/** @brief Sets the edge snap distance in pixels (clamped to non-negative). */
	void setSnapDistance(float pixels) noexcept;
	/** @brief Grid snap increment in pixels (`0` disables grid snapping). */
	float gridSize() const noexcept { return gridSize_; }
	/** @brief Sets the grid snap increment in pixels (clamped to non-negative). */
	void setGridSize(float pixels) noexcept;
	/** @brief Callback supplying sibling window rectangles to snap edges against. */
	using SnapTargetsProvider = std::function<std::vector<Gfx::PixelRect>(const WindowFrame&)>;
	/** @brief Installs or clears the sibling edge snap targets provider. */
	void setSnapTargetsProvider(SnapTargetsProvider provider);
	/** @brief Clamps the frame's current size and position inside @ref workspaceBounds(). */
	void clampToWorkspace();
	/** @brief Captures a plain serializable state snapshot. */
	WindowFrameState captureState(std::string_view id = {}) const;
	/** @brief Restores geometry, collapsed/pinned flags, visibility, and z-order. */
	void applyState(const WindowFrameState& state);
	///@}

	/// @name Content and z-order
	///@{
	/** @brief Installs or clears the client widget hosted inside the frame. */
	void setContent(std::shared_ptr<Widget> widget);
	/** @brief The client widget, or null. */
	std::shared_ptr<Widget> content() const noexcept { return content_; }
	/** @brief Optional `RootNode` used to bring this frame to front on interaction. */
	void setZOrderHost(RootNode* root) noexcept { zOrderHost_ = root; }
	/** @brief The registered z-order host, or null. */
	RootNode* zOrderHost() const noexcept { return zOrderHost_; }
	/** @brief Raises this frame in @ref zOrderHost(), marks it active and emits @ref activated. */
	void bringToFront();
	///@}

	/// @name Hit rectangles
	///@{
	/** @brief Title-bar rectangle in top-left pixels. */
	Gfx::PixelRect titleBarRect() const noexcept;
	/** @brief Close-button rectangle in top-left pixels (empty when not closable). */
	Gfx::PixelRect closeButtonRect() const noexcept;
	/** @brief Clipped client-area rectangle in top-left pixels. */
	Gfx::PixelRect clientRect() const noexcept;
	/** @brief Returns the resize edges hit by @p point, or @ref WindowResizeEdge::None. */
	WindowResizeEdge hitTestResizeEdge(const glm::fvec2& point) const noexcept;
	///@}

	/// @name Accessibility
	///@{
	/** @brief Window role. */
	AccessibleRole accessibleRole() const noexcept override { return AccessibleRole::Window; }
	/** @brief Window role with title as accessible name. */
	AccessibleInfo accessibleInfo() const override;
	///@}

	/// @name Widget
	///@{
	/** @brief Cursor shape corresponding to the hovered resize edge or drag state. */
	PointerCursor pointerCursor() const noexcept override { return hoverCursor_; }
	/** @brief Handles press/release for close, resize, title-bar move and client forwarding. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Drives active move/resize drags, updates hover cursor and forwards to content. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Brackets its content inside `GuiRenderer::pushClip(clientRect())`. */
	bool rendersOwnChildren() const noexcept override { return true; }
	/** @brief Draws the frame, title bar, close button and clipped client widget. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields the content widget when non-null and not collapsed. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the content widget when non-null and not collapsed. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted when title-bar dragging moves the frame's top-left corner. */
	Elv::Util::Signal<WindowFrame*, glm::fvec2> moved;
	/** @brief Emitted when edge/corner dragging changes the frame's outer size. */
	Elv::Util::Signal<WindowFrame*, glm::fvec2> resized;
	/** @brief Emitted when the close button is clicked and released inside its bounds. */
	Elv::Util::Signal<WindowFrame*> closeRequested;
	/** @brief Emitted when @ref bringToFront runs. */
	Elv::Util::Signal<WindowFrame*> activated;
	/** @brief Emitted when @ref setCollapsed changes the collapsed state. */
	Elv::Util::Signal<WindowFrame*, bool> collapsedChanged;
	/** @brief Emitted when @ref setPinned changes the pinned-in-HUD state. */
	Elv::Util::Signal<WindowFrame*, bool> pinnedChanged;

protected:
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Returns the cursor shape corresponding to a resize edge mask. */
	static PointerCursor cursorForEdge(WindowResizeEdge edges) noexcept;
	/** @brief Updates the content widget bounds to fit @ref clientRect(). */
	void layoutContent();

	Label titleLabel_;
	std::shared_ptr<Widget> content_;
	WindowFrameStyle style_;
	const Theme* themedTheme_ = nullptr;
	RootNode* zOrderHost_ = nullptr;

	bool movable_ = true;
	bool resizable_ = true;
	bool closable_ = true;
	bool collapsed_ = false;
	bool active_ = false;
	bool pinned_ = false;
	float expandedHeight_ = 0.0f;

	glm::fvec2 minimumSize_ { 120.0f, 64.0f };
	glm::fvec2 maximumSize_ { 0.0f, 0.0f };
	std::optional<Gfx::PixelRect> workspaceBounds_;
	float snapDistance_ = 0.0f;
	float gridSize_ = 0.0f;
	SnapTargetsProvider snapTargetsProvider_;

	bool draggingMove_ = false;
	glm::fvec2 moveOffset_ { 0.0f };
	WindowResizeEdge activeResizeEdges_ = WindowResizeEdge::None;
	glm::fvec2 resizeStartPointer_ { 0.0f };
	glm::fvec2 resizeStartMin_ { 0.0f };
	glm::fvec2 resizeStartMax_ { 0.0f };
	bool closePressed_ = false;
	bool closeHovered_ = false;
	PointerCursor hoverCursor_ = PointerCursor::Arrow;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEWINDOWFRAME_HPP
