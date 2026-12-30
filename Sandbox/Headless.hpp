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
 * `move`/`click` take window pixels, exactly what a window delivers; `key` types text into the
 * focused field; `state` writes `<out>/<name>.json` and `frame` writes `<out>/<name>.png`; `wait`
 * skips that many frames; `waitScene` blocks until the 3D scene reports `Playing` (the value is an
 * optional frame budget, default 120000); `quit` ends the run immediately. A step is applied once
 * per frame, and the run ends when the list is exhausted - so a script cannot race the renderer.
 * The typical Sponza capture is:
 *
 * ```json
 * { "steps": [
 *     { "move": [320, 150] },
 *     { "click": [320, 150] },
 *     { "waitScene": true },
 *     { "frame": "sponza" },
 *     { "quit": true } ] }
 * ```
 *
 * @section sandbox_headless_injection Where a step goes
 *
 * Every scripted input is *injected* into the window (`Sph::Window::injectEvent`) and then drained
 * by the loop's own dispatcher, so a step exercises the same `pollEvent()` -> `dispatchEvent()` ->
 * handler path a real key or click takes. Sepha documents `injectEvent` as exactly that hook: it
 * posts *after* translation, so it proves what the host does with an event and needs no platform
 * support. The alternative - calling the handlers directly - is what this module used to do, and it
 * tested a path that only the harness walked.
 */
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Sepha/SphWindow.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <string>
#include <vector>

namespace Sandbox {



/** @brief What `--headless` and its options asked for. */
struct HeadlessOptions {
	/** @brief True when the mode is on; false means "run normally". */
	bool enabled = false;
	/** @brief Directory for the JSON and PNG outputs; created on demand. */
	std::string outDir = "headless-out";
	/** @brief Steps document; empty means "no steps, just load and idle". */
	std::string stepsPath;
	/** @brief Fixed frame delta in seconds for deterministic captures; `0` uses wall time. */
	float fixedDelta = 0.0f;
	/** @brief Directory of captured PNG frames to analyse; empty disables report mode. */
	std::string shadowReportDir;
	/** @brief Destination JSON for the shadow stability report. */
	std::string shadowReportPath = "shadow-report.json";
	/** @brief True when per-pass GPU/CPU frame profiling logs are enabled (`--profile`). */
	bool profile = false;
	/** @brief Optional Kaldi backend override (`--backend`), e.g. `libKaldiVK.so` or `vulkan`. */
	std::string backendLibrary;
	/** @brief Optional renderer override (`--renderer=forward|deferred`). */
	std::string renderer;
	/** @brief Enables assembled `SpirvAsm` Core-PBR node-graph materials (`--graph-materials`). */
	bool graphMaterials = false;
	/** @brief Enables Screen Space Displacement (`--ssd`). */
	bool screenSpaceDisplacement = false;
	/** @brief Optional SSD world-space scale override (`--ssd-scale`); `0` keeps config/default. */
	float screenSpaceDisplacementScale = 0.0f;
};

/**
 * @brief Removes the headless options from an argument list and returns them.
 * @param argc Argument count, updated in place.
 * @param argv Argument vector; the headless options are blanked out of it.
 * @return The parsed options.
 *
 * The options are removed rather than merely read so the rest of the application keeps seeing
 * only what it understands - a window backend parses `argv` itself, and an unknown flag there is
 * fatal.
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
 * @param name `tab`, `shift+tab`, `enter`, `space`, `escape`, `left`, `right`, `up`, `down`, `f3`.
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
		Press, /**< Press the key named in `text`: `tab`, `shift+tab`, `enter`, `space`, `f3`. */
		Wait,  /**< Render @ref frames frames and do nothing else. */
		WaitScene, /**< Block until the 3D scene reaches `Playing`, then continue. */
		Quit,  /**< End the headless run immediately. */
		State, /**< Write the widget tree to `<out>/<name>.json`. */
		Frame, /**< Capture the window to `<out>/<name>.png`. */
		Camera /**< Set the active scene camera pose before the next frame. */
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
	/** @brief Camera pose supplied by a `camera` step. */
	glm::fvec3 cameraPosition { 0.0f };
	float cameraYaw = 0.0f;
	float cameraPitch = 0.0f;
	float cameraFov = 1.0f;
	bool hasCameraPosition = false;
	bool hasCameraYaw = false;
	bool hasCameraPitch = false;
	bool hasCameraFov = false;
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
 * @param window Window to read; needs a native drawable and an X11-family backend.
 * @param path Destination path on the host filesystem.
 * @param error Receives a message on failure.
 * @return True when the file was written.
 *
 * The pixels are read back with `XGetImage` and encoded through Euphemy's PNG writer. A backend
 * without a host-visible window (a pure offscreen target) cannot be captured: Lotte exposes no
 * readback yet, and pretending otherwise would produce a black image.
 *
 * Both X11 backends are served, and the difference matters: a `Kld::WindowSystem::X11` window
 * hands over a `Display*` that can be used as it is, while an `Xcb` window hands over an
 * `xcb_connection_t*` and no `Display*` at all - by design, since Sepha's XCB backend links no
 * Xlib. The XID is server-wide (XIDs are not per connection), so the capture opens its own,
 * short-lived Xlib connection to the same display for the one call that needs one.
 */
bool captureWindowPng(Sph::Window& window, const std::string& path, std::string& error);

/**
 * @brief Analyses a directory of captured luma frames for shadow stability.
 * @param frameDirectory Host directory containing PNG captures, sorted by filename.
 * @param outputPath Destination JSON report path.
 * @param error Receives a message on failure.
 * @return True when the report was written.
 *
 * Frames are decoded through Euphemy's PNG reader, converted to Rec. 709 luma and passed to
 * `Lotte::Gfx::measureShadowStability`; this is the measurement half of the camera-motion shadow
 * study in `docs/graphics/RENDERING_ROADMAP.md` §5.3.
 */
bool writeShadowReport(const std::string& frameDirectory, const std::string& outputPath,
					   std::string& error);

/**
 * @brief Restates a GUI key event in Sepha's vocabulary, so it can be injected into a window.
 * @param event Event from @ref keyEventFromName.
 * @return The same key press as a `Sph::KeyEvent`.
 *
 * The reverse of `GameSystem`'s `guiKeyCodeOf()`: a scripted run names a key in the GUI's
 * vocabulary, and only `Sph::Window::injectEvent()` can hand it to the loop. The mapping is
 * explicit for the same reason the forward one is - the two enums are aligned, not shared.
 */
Sph::KeyEvent sephaKeyEventOf(const Lotte::Gui::KeyEvent& event);

} // namespace Sandbox

#endif // SANDBOX_HEADLESS_HPP
