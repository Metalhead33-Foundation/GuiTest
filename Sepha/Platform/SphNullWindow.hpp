#ifndef SPHNULLWINDOW_HPP
#define SPHNULLWINDOW_HPP
/**
 * @file SphNullWindow.hpp
 * @brief The window that exists everywhere and draws nowhere.
 *
 * `NullWindow` implements the whole @ref Sph::Window contract without touching a windowing system: it
 * records what it is told, reports the size it was created with, and produces no events of its
 * own. It is what `Sph::createWindow()` falls back to on a host with no native backend, and what
 * a host asks for *deliberately* when it wants the application to run without a window - a
 * headless capture, a server build, a unit test that drives the parts of the application that do
 * not need a drawable.
 *
 * @section sph_null_window_contract What it answers
 *
 * | Question | Answer |
 * |---|---|
 * | `backendName()` | `"null"` |
 * | `system()` | `Kld::WindowSystem::Unknown` |
 * | `isValid()` | @c false - there is no window, and that is the honest answer |
 * | `nativeWindowInfo()` | a default descriptor, so `usable()` is @c false and no backend can be built from it |
 * | `clientSize()` / `position()` | what the descriptor asked for, then whatever the host set |
 * | `pollEvent()` | @c false, except one @ref Sph::EventKind::Quit after @ref Sph::NullWindow::requestClose |
 * | `waitForEvents()` | returns immediately |
 *
 * @note `waitForEvents()` deliberately does not sleep. A headless host paces itself from its own
 *       clock - a scripted run wants the next frame now, not in 16 ms - so a null window that
 *       slept would make every headless run real-time for no reason. A host that genuinely wants
 *       to idle waits itself.
 *
 * @note This is also where the application's scripted-input support belongs when it lands: a
 *       `NullWindow` that can be handed a queue of synthetic events would let the headless step
 *       format drive the real event loop instead of calling handlers directly. It is not
 *       modelled yet - see the module TODO list.
 */
#include <Sepha/SphWindow.hpp>
#include <string>

namespace Sph {

/** @brief A window with no windowing system behind it. */
class MH_SEPHA_API NullWindow final : public Window
{
public:
	/**
	 * @brief Creates a window that records @p descriptor and owns no native resource.
	 * @param descriptor Size, position, title and mode the window starts with.
	 */
	explicit NullWindow(const WindowDescriptor& descriptor);

	/** @brief Always `"null"`. */
	const char* backendName() const noexcept override;
	/** @brief Always @ref Kld::WindowSystem::Unknown. */
	Kld::WindowSystem system() const noexcept override;
	/** @brief Always @c false: no native window exists. */
	bool isValid() const noexcept override;
	/** @brief A default descriptor, so `usable()` is @c false. */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief The size the host last asked for. */
	Extent clientSize() const override;
	/** @brief Records @p size and, on a visible window, forgets nothing else. */
	void resize(const Extent& size) override;
	/** @brief The position the host last asked for. */
	Position position() const override;
	/** @brief Records @p position. */
	void move(const Position& position) override;
	/** @brief Copies @p title into the window. */
	void setTitle(std::string_view title) override;
	/** @brief Marks the window visible. */
	void show() override;
	/** @brief Marks the window hidden. */
	void hide() override;
	/** @brief Whether @ref show was the last visibility call. */
	bool isVisible() const override;
	/** @brief Records the mode; nothing changes size, because nothing is drawn. */
	void setFullscreen(bool fullscreen) override;
	/** @brief Whether fullscreen was the last mode asked for. */
	bool isFullscreen() const override;
	/** @brief Records the request; there is no pointer to hide. */
	void setCursorVisible(bool visible) override;
	/** @brief Records the request; there is no input method to notify. */
	void setTextInputEnabled(bool enabled) override;
	/** @brief Reports one @ref EventKind::Quit after @ref requestClose, then @c false. */
	bool pollEvent(Event& event) override;
	/** @brief Returns immediately; see the file block on why it does not sleep. */
	void waitForEvents(int timeoutMilliseconds) override;
	/** @brief Arms the single @ref EventKind::Quit that @ref pollEvent reports next. */
	void requestClose() override;

	/** @brief The title the window currently holds. */
	const std::string& title() const noexcept { return title_; }
	/** @brief Whether the pointer was last asked to be visible. */
	bool isCursorVisible() const noexcept { return cursorVisible_; }
	/** @brief Whether platform text input was last asked to be on. */
	bool isTextInputEnabled() const noexcept { return textInputEnabled_; }

private:
	/** @brief Client size the host last asked for. */
	Extent size_;
	/** @brief Screen position the host last asked for. */
	Position position_;
	/** @brief Title the host last set. */
	std::string title_;
	/** @brief True while the window is mapped, in this window's own bookkeeping. */
	bool visible_;
	/** @brief True while the window is fullscreen, in this window's own bookkeeping. */
	bool fullscreen_;
	/** @brief Last pointer-visibility request. */
	bool cursorVisible_;
	/** @brief Last text-input request. */
	bool textInputEnabled_;
	/** @brief True when a close was requested and not yet reported. */
	bool quitRequested_;
};

}
#endif // SPHNULLWINDOW_HPP
