#ifndef LTESCREENSTACK_HPP
#define LTESCREENSTACK_HPP
/**
 * @file LteScreenStack.hpp
 * @brief Lightweight screen/overlay stack with input-capture modes, scrims, and lifecycle hooks.
 *
 * Separates live HUD, cursor-toggle overlays (`UiOverGame`, Morrowind style), and blocking
 * menus (`UiOnly`) into an explicit stack. Modality, pause state, dim/blur backdrops, and
 * `FocusRouter` scoping are driven automatically from the active stack entries.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief How the active top screen arbitrates input with the underlying game. */
enum class InputCaptureMode : std::uint8_t {
	GameOnly,  /**< Live gameplay input; UI renders non-interactively (e.g. pinned HUD). */
	UiOnly,    /**< Modal UI capture (menus, pause, settings); blocks game input. */
	UiOverGame /**< Cursor-toggle overlay: hits go to UI, misses fall through to game. */
};

/** @brief One screen or overlay pushed onto a @ref Lotte::Gui::ScreenStack. */
struct ScreenEntry {
	/** @brief Identifier used by @ref ScreenStack::find() and @ref ScreenStack::popTo(). */
	std::string id;
	/** @brief Root widget tree for this screen. */
	std::shared_ptr<Widget> root;
	/** @brief Input capture policy while this screen is on top. */
	InputCaptureMode inputMode = InputCaptureMode::UiOnly;
	/** @brief When true, stops input from falling through to screens below this one. */
	bool modal = true;
	/** @brief When true, screens beneath remain visible and are rendered underneath. */
	bool transparentBackdrop = false;
	/** @brief When true, @ref ScreenStack::shouldPauseGame() returns true while on stack. */
	bool pauseGame = false;
	/** @brief Optional viewport-sized scrim drawn behind this screen when `a > 0`. */
	glm::fvec4 scrimColour = glm::fvec4(0.0f);
	/** @brief Enables backdrop blur effect quad behind this screen when a backdrop texture is set. */
	bool blurBackdrop = false;
	/** @brief Blur radius in texels used when @ref blurBackdrop is true. */
	float blurRadius = 0.0f;
	/** @brief Called once after this screen is pushed or replaces the top. */
	std::function<void()> onEnter;
	/** @brief Called once after this screen is removed from the stack. */
	std::function<void()> onExit;
	/** @brief Called when another screen is pushed on top of this one. */
	std::function<void()> onPause;
	/** @brief Called when this screen becomes top again after screens above it are popped. */
	std::function<void()> onResume;
};

/** @brief Manages stacked UI screens, backdrop scrims/blur, focus scoping, and input routing. */
class MH_LOTTE_API ScreenStack {
public:
	/** @brief Pushes @p entry on top, pausing the previous top and updating focus scope. */
	void push(ScreenEntry entry);
	/** @brief Pops the top screen, resuming the one below it. Returns false if empty. */
	bool pop();
	/**
	 * @brief Pops every screen above @p id and resumes @p id.
	 * @return False without mutating the stack when @p id is not present.
	 */
	bool popTo(std::string_view id);
	/** @brief Exits the current top (without resuming below) and pushes @p entry. */
	void replace(ScreenEntry entry);
	/** @brief Exits all screens from top to bottom and clears the stack. */
	void clear();

	/** @brief True when no screens are pushed. */
	bool empty() const noexcept { return entries_.empty(); }
	/** @brief Number of stacked screens. */
	std::size_t depth() const noexcept { return entries_.size(); }
	/** @brief Top screen entry, or null when empty. */
	const ScreenEntry* top() const noexcept { return entries_.empty() ? nullptr : &entries_.back(); }
	/** @brief Top screen entry, mutable, or null when empty. */
	ScreenEntry* top() noexcept { return entries_.empty() ? nullptr : &entries_.back(); }
	/** @brief Finds the topmost screen with @p id, or null. */
	const ScreenEntry* find(std::string_view id) const noexcept;
	/** @brief Full stack ordered bottom to top. */
	const std::vector<ScreenEntry>& entries() const noexcept { return entries_; }

	/** @brief Active capture mode (`GameOnly` when stack is empty). */
	InputCaptureMode effectiveInputMode() const noexcept;
	/** @brief True when any entry currently on the stack requests @ref ScreenEntry::pauseGame. */
	bool shouldPauseGame() const noexcept;
	/** @brief Visible screens ordered bottom to top (stops at first opaque backdrop). */
	std::vector<const ScreenEntry*> visibleScreens() const;

	/** @brief Sets the viewport bounds covered by scrims and backdrop blur quads. */
	void setViewportBounds(const Gfx::PixelRect& bounds) noexcept { viewportBounds_ = bounds; }
	/** @brief Current viewport bounds used for scrims and backdrop blur quads. */
	const Gfx::PixelRect& viewportBounds() const noexcept { return viewportBounds_; }
	/** @brief Installs an optional backdrop texture sampled by @ref ScreenEntry::blurBackdrop. */
	void setBackdropTexture(GuiTextureBinding binding, glm::fvec2 texelSize = glm::fvec2(0.0f)) noexcept;
	/** @brief Attaches an optional @ref Lotte::Gui::FocusRouter whose scope tracks the top screen. */
	void setFocusRouter(FocusRouter* router) noexcept;

	/** @brief Advances visible screens' root widgets. */
	void update(float deltaSeconds);
	/** @brief Renders visible screens bottom to top with optional blur and scrims. */
	void render(GuiRenderer& renderer) const;

	/** @brief Routes pointer motion. Returns false when input should fall through to the game. */
	bool routePointerMove(const glm::fvec2& point);
	/** @brief Routes pointer clicks/releases. Returns false when input should fall through. */
	bool routeClick(const glm::fvec2& point, std::uint8_t button,
			std::uint8_t state, std::uint8_t clicks);
	/** @brief Routes key events via @ref FocusRouter (if attached) or the top screen root. */
	bool routeKey(const KeyEvent& event);

	/** @brief Emitted whenever stack membership changes. */
	Elv::Util::Signal<> stackChanged;
	/** @brief Emitted whenever @ref effectiveInputMode() changes. */
	Elv::Util::Signal<InputCaptureMode> inputModeChanged;

private:
	void syncFocusScope() noexcept;
	void notifyModeAndStack(InputCaptureMode previousMode);

	std::vector<ScreenEntry> entries_;
	Gfx::PixelRect viewportBounds_{};
	GuiTextureBinding backdropTexture_{};
	glm::fvec2 backdropTexelSize_{ 0.0f };
	FocusRouter* focusRouter_ = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTESCREENSTACK_HPP
