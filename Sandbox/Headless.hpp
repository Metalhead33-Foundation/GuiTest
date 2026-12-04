#ifndef SANDBOX_HEADLESS_HPP
#define SANDBOX_HEADLESS_HPP
/**
 * @file Headless.hpp
 * @brief Drives the sandbox without a user: scripted input, JSON state, PNG frames.
 *
 * The menu is a runtime artefact - a widget responds to a click, a screen shows or hides - and
 * until now the only way to see whether that still worked was to open the window and click. This
 * module is the alternative: `Sandbox --headless` runs the same application, replays a list of
 * steps against the same `GuiScene`, writes the widget tree after each requested step and captures
 * the window after each requested frame.
 *
 * @section sandbox_headless_display The display
 *
 * A GPU window still has to exist: the renderer is Vulkan (or OpenGL) and Lotte has no offscreen
 * present path, so "headless" means *unseen*, not *windowless*. When `DISPLAY` is unset the module
 * starts an `Xvfb` server of its own and tears it down on exit, which is what makes the mode work
 * on a build machine. When one is set, the mode uses it.
 *
 * @section sandbox_headless_steps The step format
 *
 * ```json
 * { "steps": [
 *     { "move": [320, 262] },
 *     { "click": [320, 262] },
 *     { "key": "Ada" },
 *     { "state": "settings" },
 *     { "frame": "settings" },
 *     { "wait": 2 } ] }
 * ```
 *
 * `move`/`click` take window pixels, exactly what SDL would deliver; `key` types text into the
 * focused field; `state` writes `<out>/<name>.json` and `frame` writes `<out>/<name>.png`; `wait`
 * skips that many frames. A step is applied once per frame, and the run ends when the list is
 * exhausted - so a script cannot race the renderer.
 */
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <string>
#include <vector>

class SDL_Window;

namespace Sandbox {

/** @brief What `--headless` and its options asked for. */
struct HeadlessOptions {
	/** @brief True when the mode is on; false means "run normally". */
	bool enabled = false;
	/** @brief Directory for the JSON and PNG outputs; created on demand. */
	std::string outDir = "headless-out";
	/** @brief Steps document; empty means "no steps, just load and idle". */
	std::string stepsPath;
};

/**
 * @brief Removes the headless options from an argument list and returns them.
 * @param argc Argument count, updated in place.
 * @param argv Argument vector; the headless options are blanked out of it.
 * @return The parsed options.
 *
 * The options are removed rather than merely read so the rest of the application keeps seeing
 * only what it understands - SDL itself parses `argv`, and an unknown flag there is fatal.
 */
HeadlessOptions parseHeadlessArguments(int& argc, char** argv);

/**
 * @brief Starts a virtual X server when the environment has no display.
 * @param options Receives the chosen display, for the log line.
 * @return True when a display is available afterwards.
 *
 * Does nothing when `DISPLAY` is already set: an interactive run with `--headless` should use the
 * real one, which is what makes the mode debuggable from a terminal that has a screen.
 */
bool ensureHeadlessDisplay(HeadlessOptions& options);

/** @brief Stops the virtual X server started by @ref ensureHeadlessDisplay, if any. */
void releaseHeadlessDisplay();

/**
 * @brief Maps a `press` step's name to a key event.
 * @param name `tab`, `shift+tab`, `enter`, `space`, `escape`, `left`, `right`, `up`, `down`.
 * @return The event; an unknown name gives @ref Lotte::Gui::KeyCode::Unknown.
 *
 * A scripted key *code* is a different thing from scripted *text* (`key: "Ada"`): the focus chain
 * moves on Tab and activates on Enter and Space, and none of those can be expressed as typed text.
 */
Lotte::Gui::KeyEvent keyEventFromName(std::string_view name);

/** @brief One scripted interaction. */
struct HeadlessStep {
	/**
	 * @brief What the step does; the JSON keys map one to one.
	 *
	 * `Drag` is the pointer gesture the step vocabulary was missing: a press at `point`, a handful
	 * of interpolated motions, and a release at `endPoint`. A click cannot exercise a divider, a
	 * slider thumb or a scroll bar thumb, because every one of them needs motion *between* the press
	 * and the release; a real window never delivers that in one event either.
	 */
	enum class Kind {
		Move,  /**< Move the pointer to @ref point. */
		Click, /**< Press and release the primary button at @ref point. */
		Drag,  /**< Press at @ref point, move to @ref endPoint, release there. */
		Key,   /**< Type @ref text into the focused field. */
		Press, /**< Press the key named in `text`: `tab`, `shift+tab`, `enter`, `space`. */
		Wait,  /**< Render @ref frames frames and do nothing else. */
		State, /**< Write the widget tree to `<out>/<name>.json`. */
		Frame  /**< Capture the window to `<out>/<name>.png`. */
	};

	/** @brief What to do. */
	Kind kind = Kind::Wait;
	/** @brief Window-pixel position for @ref Kind::Move, @ref Kind::Click and a drag's start. */
	glm::fvec2 point = glm::fvec2(0.0f);
	/** @brief Window-pixel release position for @ref Kind::Drag. */
	glm::fvec2 endPoint = glm::fvec2(0.0f);
	/** @brief Text to type, or the output name of a state/frame step. */
	std::string text;
	/** @brief Frames to skip for @ref Kind::Wait. */
	int frames = 1;
};

/**
 * @brief Reads a steps document.
 * @param path Path on the host filesystem.
 * @param error Receives a message on failure.
 * @return The steps in document order; empty on failure.
 *
 * A host path and not a PhysFS path: the steps are a test artefact the caller writes, not a game
 * asset, and an output directory nobody can find from a shell would defeat the purpose.
 */
std::vector<HeadlessStep> readHeadlessSteps(const std::string& path, std::string& error);

/**
 * @brief Writes a window's current contents as a PNG.
 * @param window Window to read.
 * @param path Destination path on the host filesystem.
 * @param error Receives a message on failure.
 * @return True when the file was written.
 *
 * X11 only: the window's pixels are read back with `XGetImage` and encoded through Euphemy's PNG
 * writer. A backend without a host-visible window (a pure offscreen target) is a future: Lotte
 * exposes no readback yet, and pretending otherwise would produce a black image.
 */
bool captureWindowPng(SDL_Window* window, const std::string& path, std::string& error);

} // namespace Sandbox

#endif // SANDBOX_HEADLESS_HPP
