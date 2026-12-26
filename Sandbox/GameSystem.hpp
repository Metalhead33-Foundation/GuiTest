#ifndef GAMESYSTEM_HPP
#define GAMESYSTEM_HPP
#include "AudioLock.hpp"
#include "AppSystem.hpp"
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Config/EuphConfiguration.hpp>
#include <Euphemy/Localization/EuphLocalization.hpp>
#include <Haruka/Core/HrkMixer.hpp>
#include <Haruka/Core/HrkSoundPlayer.hpp>
#include <Lotte/GFX/LteKaldiContext.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteWriteableTexture2D.hpp>
#include <Lotte/Gui/Core/LteCursor.hpp>
#include <Lotte/Gui/Core/LteKaldiGuiRenderer.hpp>
#include <Lotte/Text/LteFontRepository.hpp>
#include <Lotte/Text/LteTextLayout.hpp>
#include <Lotte/Text/LteTextRenderer.hpp>
#include <memory>
#include <string>
#include <vector>
#include "Headless.hpp"
#include "RenderSurfaceView.hpp"
#include "SceneView.hpp"
#include "GltfSceneView.hpp"
#include "ThemeHotReloader.hpp"
#include <Lotte/Gui/Controls/LteGroupBox.hpp>
#include <Lotte/Gui/Controls/LteLoadingScreen.hpp>

namespace JS {
class Core;
}

namespace Sandbox {
class GuiScene;
struct RichTextRequest;
struct ScriptHost;
}

namespace Lotte {
namespace Gui {
class DefinitionTheme;
}
}

class GameSystem : public AppSystem
{
private:
	/**
	 * @brief One loadable cursor: its file, its GPU texture and its origin logic.
	 *
	 * The texture is declared before the cursor so the cursor (which only stores a
	 * raw handle) is destroyed first and never outlives the handle it names.
	 */
	struct CursorEntry {
		std::string path;
		std::unique_ptr<Lotte::Gfx::WriteableTexture2D> texture;
		Lotte::Gui::Cursor cursor;
	};

	Elv::Io::System& iosys;
	Euph::Conf::Configuration& config;
	Hrk::sMixer mixer;
	/**
	 * @brief Plays the short sounds a script starts.
	 *
	 * Declared right after the mixer because it unregisters its voices from it when it
	 * is destroyed: the mixer's child map stores raw `Playable*`, so a voice must never
	 * outlive the mixer that pulls it.
	 */
	Hrk::sSoundPlayer soundPlayer;
	/** @brief Cached decoded UI sound cues keyed by theme cue path. */
	std::unordered_map<std::string, Hrk::SoundBufferHandle> uiSoundCache;
	/**
	 * @brief The loaded captions, in the language the configuration asked for.
	 *
	 * Filled by @ref loadLocalization() and read by the `Localization` module and by
	 * `GUI.Label`; empty when no localization file was readable, which turns every
	 * caption into its own key rather than into an empty string.
	 */
	Euph::Loc::Localization localization;
	/**
	 * @brief The output device the mixer feeds, or null when no device could be opened.
	 *
	 * `Hrk::PortAudioDevice` opens one PortAudio stream and pulls `mixer` from its
	 * callback. It never throws and never fails to construct: a machine with no sound
	 * card gets an object whose `isValid()` is false, `lock()` is a no-op and whose
	 * `errorMessage()` says why, which is why nothing downstream branches on null.
	 */
	std::unique_ptr<Sandbox::AudioDevice> audioDevice;
	/**
	 * @brief Engine services the script modules talk to.
	 *
	 * Declared before the context and the scene: module finalizers run while the
	 * context dies and still reach the mixer and the audio device through it.
	 */
	std::unique_ptr<Sandbox::ScriptHost> scriptHost;
	/**
	 * @brief The script context.
	 *
	 * The script is executed on this thread, not a worker one: a click handler
	 * runs from the window's event loop and has to observe and mutate the same state
	 * the frame does. A blocking script pauses the frame, which is an accepted
	 * property of the playground (see `README.md`).
	 */
	std::unique_ptr<JS::Core> jsCore;

	/**
	 * @brief The Lotte rendering context, or null when the backend could not start.
	 *
	 * Declared before every object that owns a Kaldi proxy: the renderer's buffers,
	 * pipelines, sampler and the cursor textures record their destroy commands into
	 * this context's dispatcher, so they must be released before it.
	 */
	std::unique_ptr<Lotte::Gfx::KaldiContext> kaldi;
	/**
	 * @brief Compiled-shader cache, or null when `[Graphics] bShaderCache` is off.
	 *
	 * Declared before the renderers because both take the pointer and use it while
	 * they construct, and because the cache must outlive the log line that reports
	 * its counters.
	 */
	/** @brief Records GUI geometry into the context's dispatcher. */
	std::unique_ptr<Lotte::Gui::KaldiGuiRenderer> guiRenderer;
	/**
	 * @brief The data theme the appearance wrapper delegates to; must outlive @ref theme.
	 *
	 * Declared before the scene so it is destroyed *after* the widgets: a widget only
	 * borrows the theme (it queries it every frame), so the theme must outlive them.
	 */
	std::unique_ptr<Lotte::Gui::DefinitionTheme> definitionTheme;
	/**
	 * @brief The appearance wrapper the scene and the script ask for text and metrics; must be
	 * destroyed before @ref definitionTheme, which it references.
	 */
	std::unique_ptr<Lotte::Gui::Theme> theme;
	/** @brief Watches theme JSON and layout files on disk for live reloads. */
	std::unique_ptr<Sandbox::ThemeHotReloader> themeHotReloader;
	/**
	 * @brief Widgets and textures the script created, or null without graphics.
	 *
	 * Destroyed before the script context: a widget holds a JavaScript root through
	 * its click callback.
	 */
	std::unique_ptr<Sandbox::GuiScene> guiScene;
	/** @brief Owns the loaded faces and their lazy glyph atlases. */
	std::unique_ptr<Lotte::Text::FontRepository> fontRepository;
	/** @brief Records SDF text into the context's dispatcher. */
	std::unique_ptr<Lotte::Text::TextRenderer> textRenderer;
	/** @brief Layout of the text the script last requested; empty until it does. */
	Lotte::Text::TextLayout sampleLayout;
	/** @brief True once a font and the text renderer are available. */
	bool fontReady = false;
	/** @brief True once the first text frame has been rendered, for the one-shot log. */
	bool textRendered = false;
	/** @brief The cursors loaded from `cursors/`; Tab cycles, 1-9 set the anchor. */
	std::vector<CursorEntry> cursors;
	/** @brief Index into @ref cursors of the cursor being drawn. */
	std::size_t activeCursor = 0;
	/** @brief Last known mouse position in window pixels. */
	glm::fvec2 cursorPosition = glm::fvec2(0.0f);
	/**
	 * @brief The framebuffer size the GUI and the text pass render into.
	 *
	 * Not the construction size: a resize or a fullscreen switch changes it, and every renderer
	 * that draws in pixels has to be told - the GUI viewport, the text viewport and the swapchain
	 * all read from here instead of from the window the application was born with.
	 */
	glm::uvec2 windowPixels = glm::uvec2(0u);
	/** @brief Linear RGBA the window is cleared to every frame (`[Graphics]`). */
	float clearColor[4] = { 0.05f, 0.06f, 0.09f, 1.0f };
	/** @brief True once a frame has failed, so the log is not spammed per frame. */
	bool frameFailureLogged = false;
	/**
	 * @brief Seconds of run time so far, for the one-shot audio self-check.
	 *
	 * A device that opened, started and reports itself active while never calling back is
	 * silent with nothing to show for it - the exact failure Haruka now guards against, and
	 * the reason this counter exists: one line a second in says whether the machine is
	 * actually being fed.
	 */
	float audioCheckSeconds = 0.0f;
	/** @brief True once @ref audioCheckSeconds passed the one-second mark. */
	bool audioChecked = false;

	/** @brief Loads the backend, the GUI renderer and the cursor textures. */
	void startGraphics();
	/** @brief Loads the `.wodf` face and creates the text renderer; lays out no text. */
	void loadFont();
	/** @brief Logs the shader cache's hit/miss counters and timings. */
	/**
	 * @brief Logs the shader modules compiled into this build.
	 *
	 * This replaces the cache report of the previous branch: there is nothing to hit
	 * or miss any more, so what is worth printing is *what shipped* - and it doubles
	 * as the check that the build really embedded the modules the renderers ask for.
	 */
	void logEmbeddedShaders();
	/** @brief Decodes the cursor PNGs and builds their @ref Lotte::Gui::Cursor objects. */
	void loadCursors();
	/** @brief Replaces the active cursor's anchor and re-resolves its origin. */
	void setActiveCursorAnchor(Lotte::Gui::CursorAnchor anchor);
	/** @brief Creates the script host and context, and runs `main.js`. */
	void startScript();
	/** @brief Loads the theme document, uploads its atlases and installs the theme. */
	void startTheme();
	/** @brief Reads the configured language's localization files into @ref localization. */
	void loadLocalization();
	/** @brief Installs the label layout producer that uses the loaded fonts. */
	void installLabelLayout();
	/** @brief Releases the widgets, then the context, then the host. */
	void stopScript();

	/** @brief Applies one scripted step per frame; a no-op unless `--headless` is on. */
	void advanceHeadless();
	/** @brief Serialises every widget and every painted caption as JSON. */
	std::string describeGuiState() const;
	/** @brief Writes @ref describeGuiState() to `<out>/<name>.json`. */
	void writeGuiState(const std::string& name) const;
	/** @brief Writes `config.ini` through the PhysFS-backed I/O system (headless exit path). */
	void writeConfiguration();
	/** @brief Captures the window to `<out>/<name>.png` when the backend allows it. */
	void captureFrame(const std::string& name);

	/** @brief What `--headless` asked for; `enabled` is false in a normal run. */
	Sandbox::HeadlessOptions headless;
	/** @brief The scripted steps, in order. */
	std::vector<Sandbox::HeadlessStep> headlessSteps;
	/** @brief Index of the next step to apply. */
	std::size_t headlessCursor = 0;
	/** @brief Frames still to skip before the next step is applied. */
	int headlessWait = 0;
	/** @brief True while a `waitScene` step is blocked on the scene state. */
	bool headlessWaitingForScene = false;
	/** @brief Frames spent in the current `waitScene` step. */
	int headlessSceneWaitFrames = 0;
	/** @brief Frame budget of the current `waitScene`; zero means no finite budget. */
	int headlessSceneWaitLimit = 0;
	/** @brief Name of the frame to capture, or empty. */
	std::string pendingCapture;
	/** @brief Size the swapchain should be rebuilt at before the next frame, or zero. */
	glm::uvec2 swapchainResize = glm::uvec2(0u);
	/** @brief Frames to render before @ref pendingCapture is taken; the swapchain needs one. */
	int pendingCaptureDelay = 0;

	/** @brief What the demonstration level view is doing. */
	enum class SceneState : std::uint8_t { None, Loading, Playing, Paused };
	/// @brief The state of the demonstration view.
	SceneState sceneState = SceneState::None;
	/// @brief The status line shown while the scene is open.
	std::string sceneStatus;
	/// @brief The scene list discovered from the mounted glTF-Sample-Assets tree, Sponza first.
	std::vector<Sandbox::GltfSceneView::SceneDescription> scenes_;
	/// @brief Names mirrored into `ScriptHost::sceneNames` for the selector.
	std::vector<std::string> sceneNames_;
	/// @brief Display name of the currently selected/loading scene.
	std::string sceneTitle_ = "Sponza Demo";
	/// @brief Virtual path of the voice the loading scene speaks once it plays, or empty.
	std::string sceneVoice_;
	/// @brief A small offscreen scene used by the F3 nested-surface demo.
	std::shared_ptr<Lotte::Gfx::RenderSurface> nestedScene;
	/// @brief The GUI view that presents @ref nestedScene.
	std::shared_ptr<Sandbox::RenderSurfaceView> nestedView;
	/// @brief The panel that frames @ref nestedView; hiding it hides the whole demo.
	std::shared_ptr<Lotte::Gui::GroupBox> nestedPanel;

	/// @brief The 3D scene, once "New Game" opened one: a `GltfSceneView` for a glTF document or
	///        a `Sandbox::BspScene` for a BSP level (`SceneSurface.hpp` is the shared contract).
	std::unique_ptr<Sandbox::SceneSurface> sceneView;
	/// @brief The modal cover shown while @ref sceneView loads.
	std::shared_ptr<Lotte::Gui::LoadingScreen> loadingScreen;
	/// @brief Movement keys held this frame (scancodes, so the binding follows the keys). */
	bool levelForward = false;
	/// @brief See @ref levelForward. */
	bool levelBack = false;
	/// @brief See @ref levelForward. */
	bool levelLeft = false;
	/// @brief See @ref levelForward. */
	bool levelRight = false;
	/// @brief See @ref levelForward. */
	bool levelUp = false;
	/// @brief See @ref levelForward. */
	bool levelDown = false;
	/// @brief Shift held: the camera moves faster. */
	bool levelFast = false;

	/** @brief FPS accumulator: time and frames since the last display update. */
	float fpsWindowSeconds_ = 0.0f;
	/// @brief Last displayed frames per second; starts at zero before the first window closes.
	float fpsDisplay_ = 0.0f;
	/// @brief Laid-out HUD text, rendered alongside @ref sampleLayout.
	Lotte::Text::TextLayout fpsLayout_;
	/// @brief Window pixel size @ref fpsLayout_ was positioned for.
	glm::uvec2 fpsLayoutPixels_ = glm::uvec2(0u);
	/// @brief True when the FPS caption or its position must be laid out again.
	bool fpsLayoutDirty_ = true;

	/** @brief Opens the selected scene and hands it the camera controls. */
	bool startScene(const std::string& sceneName);
	/** @brief Leaves the scene and clears its status text. */
	void stopScene();
	/** @brief Parks the running scene behind the menu; Continue resumes it. */
	void pauseScene();
	/** @brief Returns from the menu to the parked scene. */
	bool resumeScene();
	/** @brief Rebuilds the top-right FPS text layout. */
	void rebuildFpsLayout();
	/** @brief Creates and installs the modal loading cover. */
	void showLoadingScreen();
	/** @brief Removes and drops the loading cover. */
	void hideLoadingScreen();
	/** @brief Copies the current scene progress into the loading cover. */
	void updateLoadingScreen();
	/**
	 * @brief Renders and presents the full-window 3D surface before the GUI paint pass.
	 *
	 * This is the root-composition placement, not a widget: the scene keeps its own target and
	 * depth, the shell restores the window/depth state, and the GUI tree paints over the image.
	 */
	void renderRootSurface();
	/** @brief Creates the nested scene/panel once, on first use. */
	void ensureNestedPreview();
	/** @brief Shows or hides the F3 nested-surface demo. */
	void toggleNestedPreview();
	/** @brief Prepares the visible nested surface before the GUI paint pass. */
	void renderNestedSurface();
	/** @brief Rebinds the window and disables depth after a surface pass. */
	void restoreInterfaceState();
	/** @brief Puts @ref sceneStatus on screen through the rich-text path, if a font exists. */
	void showSceneStatus();
public:
	GameSystem(Euph::Conf::Configuration& config, Elv::Io::System& iosys,
			   Sandbox::HeadlessOptions headless = {});
	/** @brief Releases the script before the window and the audio device go away. */
	~GameSystem() override;

	/**
	 * @brief Lays out and replaces the rendered rich text.
	 * @param request MML source and layout options a script asked for.
	 * @throws std::runtime_error When no font or text renderer is available.
	 */
	void setRichText(const Sandbox::RichTextRequest& request);

	/** @brief The `AppSystem` callbacks this system fills in. */
protected:
	void initialize() override;
	void updateLogic(float deltaSeconds) override;
	void render(float deltaSeconds) override;
	void handleKeyboardEvent(const Sph::KeyEvent& event) override;
	void handleMouseMotionEvent(const Sph::MouseMoveEvent& event) override;
	void handleMouseButtonEvent(const Sph::MouseButtonEvent& event) override;
	void handleMouseWheelEvent(const Sph::MouseWheelEvent& event) override;
	void handleTextInputEvent(const Sph::TextEvent& event) override;
	void handleTextEditingEvent(const Sph::TextEditingEvent& event) override;
	void handleWindowEvent(const Sph::WindowEvent& event) override;
	void handleQuitEvent() override;
};

#endif // GAMESYSTEM_HPP
