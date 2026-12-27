#include "GameSystem.hpp"
#include "BspScene.hpp"
#include "BuildScene.hpp"
#include "DaggerfallScene.hpp"
#include "JklScene.hpp"
#include <cstdio>
#include <chrono>
#include <Euphemy/Io/EuphFile.hpp>
#include "AtSpiBridge.hpp"
#include "IconGpuView.hpp"
#include <Kaldi/KaldiOperation.hpp>
#include "Headless.hpp"
#include "Log.hpp"
#include "SoundPrepare.hpp"
#include <Elvavena/Io/ElvStreamBuffer.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteScrollBar.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
#include <Lotte/Gui/Controls/LteDial.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <nlohmann/json.hpp>
#include <functional>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <ostream>
#include <Euphemy/Localization/EuphLocalization.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <Haruka/Core/HrkSoundPlayer.hpp>
#include <Lotte/GFX/LteImageConvert.hpp>
#include <Lotte/Text/LteMml.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Gui/Core/LteThemeColorScheme.hpp>
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Procedural/LteProceduralMaterialEval.hpp>
#include <Lotte/Material/LteTransparency.hpp>
#include <Lotte/Text/LteRichText.hpp>
#include <algorithm>
#include <Lotte/Text/LteUtf.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <optional>
#include <string_view>
#include <utility>
#include "GuiScene.hpp"
#include "LocalizationYaml.hpp"
#include "ScriptHost.hpp"
#include "ThemeDemo.hpp"
#include "ThemeJson.hpp"
#include "GuiAtlasJson.hpp"
#include <Scripting/QuickJS/JsCore.hpp>
#include <Scripting/Binary/BinaryQuickJs.hpp>
#include "AudioQuickJs.hpp"
#include "IOQuickJs.hpp"
#include "LocalizationQuickJs.hpp"
#include "JS/Wrappers/GUI/JsGuiCheckBox.hpp"
#include "JS/Wrappers/GUI/JsGuiComboBox.hpp"
#include "JS/Wrappers/GUI/JsGuiMenuBar.hpp"
#include "JS/Wrappers/GUI/JsGuiModels.hpp"
#include "JS/Wrappers/GUI/JsGuiSplitter.hpp"
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include "JS/Wrappers/GUI/JsGuiLabel.hpp"
#include "JS/Wrappers/GUI/JsGuiLayout.hpp"
#include "JS/Wrappers/GUI/JsGuiSlider.hpp"
#include "JS/Wrappers/GUI/JsGuiDial.hpp"
#include "JS/Wrappers/GUI/JsGuiTextInput.hpp"
#include "JS/Wrappers/GUI/JsGuiWidget.hpp"
#include "JS/Wrappers/GUI/JsGuiWrappers.hpp"
#include "JS/Wrappers/System/JsSystem.hpp"
#include "JS/Wrappers/Util/JsRandom.hpp"

namespace {

/**
 * @brief Maps a Sepha key to the GUI's editing vocabulary.
 * @param key Named key from a backend-neutral `Sph::KeyCode`.
 * @return The matching key, or `std::nullopt` for a key the GUI does not name.
 *
 * Only the editing subset is translated; a printable character never arrives through a key
 * code, because a key code cannot carry a composed character. That is what `Sph::TextEvent`
 * and @ref Lotte::Gui::TextInput::insertText are for, and the two are separate events on both
 * sides of this seam for the same reason.
 *
 * The switch is explicit rather than a cast because the two enums are *aligned*, not shared:
 * `Sph::KeyCode` is a strict superset (F1-F12, Insert, the modifier keys, the locks), so the
 * enumerator values do not line up and pretending they do would silently map Page Down onto
 * something else the day either side gains a case. `docs/REUSE.md` §3.2 says why the layering
 * forbids sharing the type itself - Lotte sits above Kaldi and Sepha sits below every consumer.
 */
std::optional<Lotte::Gui::KeyCode> guiKeyCodeOf(Sph::KeyCode key)
{
	switch (key) {
	case Sph::KeyCode::Backspace: return Lotte::Gui::KeyCode::Backspace;
	case Sph::KeyCode::Delete: return Lotte::Gui::KeyCode::Delete;
	case Sph::KeyCode::Left: return Lotte::Gui::KeyCode::Left;
	case Sph::KeyCode::Right: return Lotte::Gui::KeyCode::Right;
	case Sph::KeyCode::Up: return Lotte::Gui::KeyCode::Up;
	case Sph::KeyCode::Down: return Lotte::Gui::KeyCode::Down;
	case Sph::KeyCode::Home: return Lotte::Gui::KeyCode::Home;
	case Sph::KeyCode::End: return Lotte::Gui::KeyCode::End;
	case Sph::KeyCode::PageUp: return Lotte::Gui::KeyCode::PageUp;
	case Sph::KeyCode::PageDown: return Lotte::Gui::KeyCode::PageDown;
	case Sph::KeyCode::Enter: return Lotte::Gui::KeyCode::Enter;
	case Sph::KeyCode::Tab: return Lotte::Gui::KeyCode::Tab;
	case Sph::KeyCode::Escape: return Lotte::Gui::KeyCode::Escape;
	case Sph::KeyCode::Space: return Lotte::Gui::KeyCode::Space;
	case Sph::KeyCode::F10: return Lotte::Gui::KeyCode::F10;
	case Sph::KeyCode::F3: return Lotte::Gui::KeyCode::F3;
	default: return std::nullopt;
	}
}

/**
 * @brief The printable key a chord used, as a code point; `0` for keys a chord does not need.
 * @param event Key event as Sepha delivered it.
 *
 * A text field owns Control+A/C/X/V, and a Control chord produces no text event, so the letter
 * has to come from the key event. `Sph::KeyEvent::character` is filled for exactly this: a
 * backend resolves the layout and reports the unmodified character, so `Control+Shift+C` arrives
 * as `c` here just as it did through SDL's symbol.
 */
char32_t guiCharacterOf(const Sph::KeyEvent& event)
{
	return event.character;
}

/**
 * @brief Translates a Sepha modifier mask into the GUI's bitmask.
 * @param modifiers `Sph::KeyModifiers` of the event.
 *
 * A cast, not a table: the two masks are the *same four bits in the same order*, which
 * `SphWindow.hpp` states as a contract ("identical modifier bit values"). The types stay
 * separate for the layering reason above; the values do not.
 */
Lotte::Gui::KeyModifiers guiKeyModifiersOf(Sph::KeyModifiers modifiers)
{
	return static_cast<Lotte::Gui::KeyModifiers>(modifiers);
}

/** @brief Expands a packed `0xAARRGGBB` colour into four linear RGBA components. */
void expandColor(std::uint32_t packed, float (&out)[4])
{
	out[0] = float((packed >> 16) & 0xFFu) / 255.0f;
	out[1] = float((packed >> 8) & 0xFFu) / 255.0f;
	out[2] = float(packed & 0xFFu) / 255.0f;
	out[3] = float((packed >> 24) & 0xFFu) / 255.0f;
}

/** @brief The nine anchors the number keys 1-9 select, in declaration order. */
constexpr Lotte::Gui::CursorAnchor numberKeyAnchors[] = {
	Lotte::Gui::CursorAnchor::TopLeft,
	Lotte::Gui::CursorAnchor::Top,
	Lotte::Gui::CursorAnchor::TopRight,
	Lotte::Gui::CursorAnchor::Left,
	Lotte::Gui::CursorAnchor::Center,
	Lotte::Gui::CursorAnchor::Right,
	Lotte::Gui::CursorAnchor::BottomLeft,
	Lotte::Gui::CursorAnchor::Bottom,
	Lotte::Gui::CursorAnchor::BottomRight
};

/**
 * @brief Maps the physical number row to a cursor anchor, or @c std::nullopt for any other key.
 * @param scancode Physical key from the event.
 *
 * Keyed on the *position*, not the symbol: "1" is `1` on QWERTY and `&` on AZERTY, but the key
 * left of `2` is the same finger on both. SDL's symbol check (`SDLK_1..SDLK_9`) quietly meant
 * "top-left key" too, and only worked because the layouts it was tried on agree about digits.
 */
std::optional<Lotte::Gui::CursorAnchor> anchorForNumberKey(Sph::Scancode scancode)
{
	if (scancode < Sph::Scancode::D1 || scancode > Sph::Scancode::D9) {
		return std::nullopt;
	}
	const auto index = static_cast<std::size_t>(scancode)
		- static_cast<std::size_t>(Sph::Scancode::D1);
	return numberKeyAnchors[index];
}

/** @brief Routes a backend's shader-cache diagnostics into the sandbox log. */
void logShaderCacheMessage(void*, const char* message)
{
	Sandbox::log("[shadercache] %s", message != nullptr ? message : "");
}

/** @brief Short name of a clip-space y axis, for the startup log. */
const char* clipSpaceAxisName(Kld::ClipSpaceYAxis axis) noexcept
{
	return axis == Kld::ClipSpaceYAxis::Down ? "down (Vulkan-style)" : "up (GL/D3D-style)";
}

} // namespace


GameSystem::GameSystem(Euph::Conf::Configuration& config, Elv::Io::System& iosys,
							   Sandbox::HeadlessOptions headlessOptions)
	: AppSystem(std::string(config.getString("Game", "sTitle", "GameDemo")),
				0,
				0,
				config.getUInteger("Video","uWidth", 640),
				config.getUInteger("Video","uHeight", 480),
				config.getBool("Video","bFullscreen", false)), iosys(iosys), config(config),
	  windowPixels(std::uint32_t(width), std::uint32_t(height)),
	  headless(std::move(headlessOptions))
{
	if (headless.enabled) {
		// A scripted run is a debugging run: the focus ring is drawn so a capture shows where the
		// keyboard is. A normal run leaves it off - a game does not have a wireframe around its buttons.
		Lotte::Gui::setFocusRingEnabled(true);
		// The outputs directory is the caller's to look at afterwards; creating it here means a
		// first run does not have to be preceded by a `mkdir`. A host path, like the steps file:
		// this is test output, not a game asset.
		std::error_code directoryError;
		std::filesystem::create_directories(headless.outDir, directoryError);
		if (!headless.stepsPath.empty()) {
			std::string error;
			headlessSteps = Sandbox::readHeadlessSteps(headless.stepsPath, error);
			if (headlessSteps.empty()) {
				Sandbox::log("Headless: no steps (%s)", error.c_str());
			} else {
				Sandbox::log("Headless: %zu step(s) from %s", headlessSteps.size(),
						headless.stepsPath.c_str());
			}
		}
		// A run with no steps still has to end: an empty list makes the first tick quit, which is
		// exactly "load the script, prove it booted, exit".
	}
	// Declare the renderer and texture-budget settings before the script engine snapshots
	// `CONFIG`; the TypeScript graphics screen reads them and writes them back through
	// `System.setConfig`. The defaults are the current forward renderer and 1K texture cap.
	config.getUInteger("Graphics", "uTextureSize", 1024);
	config.getString("Graphics", "sRenderer", "forward");
	config.getString("Game", "sScene", "Sponza Demo");
	auto samplerate = config.getUInteger("Audio","uSamplerate",48000);
	auto channels = config.getUInteger("Audio","uChannels",2);
	auto bufferSize = config.getUInteger("Audio","uBufferSize",4096);
	// A device may be named explicitly (`iDevice` by index, or `sDevice` by a substring of its
	// name - the portable one, since indices come from enumeration order); the default asks
	// Haruka to find a routable, verified one.
	auto deviceIndex = config.getInteger("Audio","iDevice",-1);
	const std::string deviceName { config.getString("Audio","sDevice","") };
	audioDevice = std::make_unique<Sandbox::AudioDevice>(
		samplerate,
		channels,
		bufferSize,
		deviceIndex,
		deviceName
		);
	if (!audioDevice->isValid()) {
		// A normal state on a build machine: no host API, no sound card, or a build of
		// Haruka without PortAudio. Everything else keeps working, silently.
		Sandbox::log("Audio disabled: %s", audioDevice->errorMessage());
		// Then the list, because the fix is almost always "name one": a machine with several
		// sinks (a session mixer beside the raw card beside a patchbay) gets the choice wrong
		// long before it gets it right, and the names are not guessable.
		for (const std::string& line : Hrk::outputDeviceNames()) {
			Sandbox::log("Audio:   %s", line.c_str());
		}
	} else {
		// Worth a line: an application that is silent because it is playing into the wrong
		// sink should say which sink that is.
		Sandbox::log("Audio: '%s' at %d Hz, %u channel(s), %u frame(s) per buffer",
			audioDevice->deviceName(), audioDevice->getFreq(),
			unsigned(audioDevice->getChannels()), unsigned(audioDevice->getSamples()));
	}
	mixer = Elv::Util::pmr_make_shared<Hrk::Mixer>(std::pmr::get_default_resource(),
		Hrk::ChannelCount(channels), Hrk::InterleavingType::INTERLEAVED, Hrk::SampleRate(samplerate), Hrk::FrameCount(bufferSize)
		);
	soundPlayer = Elv::Util::pmr_make_shared<Hrk::SoundPlayer>(std::pmr::get_default_resource(),
		*mixer);
	audioDevice->setPlayable(mixer);
	startGraphics();
}

void GameSystem::installLabelLayout()
{
	if (!guiScene) {
		return;
	}
	guiScene->setLabelLayoutService([this](const Sandbox::ScriptLabel& label) {
		Lotte::Text::TextLayout empty;
		if (!fontRepository) {
			return empty;
		}
		Lotte::Text::TextRunList runs;
		Lotte::Text::TextRun run;
		run.text = Lotte::Text::decodeUtf8(label.text());
		run.attributes = label.attributes();
		runs.push_back(std::move(run));
		Lotte::Text::TextLayoutOptions options;
		// The service lays the text out around the origin; the scene centres the result
		// inside the label's box, so nothing here needs to know the box.
		//
		// Two scales meet here and both are wanted: `scale()` is the script's own
		// multiplier, `pixelScale()` is the viewport's (real pixels per canvas unit). A
		// 34 canvas-unit caption on a 0.8x viewport lays out at 27.2 px, and the SDF
		// atlas rasterizes that size rather than the canvas size, so the text stays sharp
		// instead of being a scaled bitmap.
		options.scale = label.scale() * label.pixelScale();
		return Lotte::Text::layoutRuns(runs,
			[this](const std::string& family, Lotte::Text::FontWeight weight) {
				return fontRepository->faceFor(family, weight);
			},
			options);
	});
	// The same font metrics, exposed as the GUI's measure seam. A text field needs it to turn a
	// pointer press into a caret, and `GuiScene::textPainter` needs it to draw a selection plate:
	// both must measure with the scale the painter will draw with, which is the viewport's.
	guiScene->setTextMeasurer([this](const std::string& text,
									 const Lotte::Text::TextAttributes& attributes) {
		if (!fontRepository || !guiScene || text.empty()) {
			return glm::fvec2(0.0f);
		}
		Lotte::Text::TextRunList runs;
		Lotte::Text::TextRun run;
		run.text = Lotte::Text::decodeUtf8(text);
		run.attributes = attributes;
		runs.push_back(std::move(run));
		Lotte::Text::TextLayoutOptions options;
		const auto viewport = guiScene->viewport();
		options.scale = viewport ? viewport->scale() * viewport->displayScale().text : 1.0f;
		const Lotte::Text::TextLayout layout = Lotte::Text::layoutRuns(runs,
			[this](const std::string& family, Lotte::Text::FontWeight weight) {
				return fontRepository->faceFor(family, weight);
			},
			options);
		const Lotte::Text::TextBounds bounds = layout.bounds();
		const float width = std::max(bounds.width(), layout.endOffset.x);
		const float height = layout.hasTypographicMetrics
			? layout.typographicHeight()
			: bounds.height();
		return glm::fvec2(width, height);
	});
}

void GameSystem::loadLocalization()
{
	localization.clear();
	const std::string language { config.getString("Game", "sLanguage", "english") };
	const std::string directory = "/localization/" + language;
	std::size_t files = 0;
	// PhysFS enumeration gives the full virtual path, which is what the device opens;
	// the files are independent, so they simply merge into one table.
	iosys.enumerate(directory.c_str(),
		[this, &files](Elv::Io::System*, const char* fullpath, const char* /*name*/) {
			Elv::Io::uDevice device;
			try {
				device = iosys.openUnique(fullpath, Elv::Io::Mode::READ);
			} catch (const std::exception& error) {
				Sandbox::log("Localization '%s' unreadable: %s", fullpath, error.what());
				return;
			}
			if (!device || !device->isValid()) {
				return;
			}
			const Sandbox::LocalizationParseResult parsed =
				Sandbox::parseLocalizationYaml(device->readAllAsString<char>());
			for (const std::string& problem : parsed.problems) {
				Sandbox::log("Localization '%s': %s", fullpath, problem.c_str());
			}
			if (parsed.ok) {
				localization.merge(parsed.table);
				++files;
			}
		});
	Sandbox::log("Localization '%s': %zu key(s) from %zu file(s)", language.c_str(),
			localization.size(), files);
}

void GameSystem::startGraphics()
{
	Lotte::Gfx::KaldiContextSettings settings;
	settings.backendLibrary =
		// The default is the GL backend rather than Vulkan: it is the one that runs on Mesa's
		// software rasteriser without a driver-specific setup, which is what a playground (and a
		// headless capture) wants first. A config.ini can still name any backend soname.
		// Default is the OpenGL backend on purpose: it is the one this playground is developed
		// against, and it has no device-memory pool of its own to exhaust. The configuration still
		// selects another one (`libKaldiVK.so`, `libKaldiGLES.so`) when it names one.
		std::string(config.getString("Graphics", "sBackendLibrary", "libKaldiGL.so"));
	if (!headless.backendLibrary.empty()) {
		settings.backendLibrary = headless.backendLibrary;
	}
	// 10-bit output is an opt-in (`[Graphics] bTenBitOutput`): forwarded to the backend as
	// `MhRenderingDeviceCreationInfo::tenBitOutput`, which only a backend whose surface offers a
	// ten-bit format honours (`HalCapabilities::presentationFormat` reports what was got).
	settings.tenBitOutput = config.getBool("Graphics", "bTenBitOutput", false);
	// The configuration parses numbers in base 10, so the packed colour travels as a
	// string: "0xAARRGGBB" or "AARRGGBB", whichever reads better in the ini file.
	const std::string clearColorText { config.getString("Graphics", "sClearColor", "0xFF102030") };
	const std::uint32_t packedColor =
		static_cast<std::uint32_t>(std::strtoul(clearColorText.c_str(), nullptr, 16));
	expandColor(packedColor, clearColor);
	for (int index = 0; index < 4; ++index) {
		settings.clearColor[index] = clearColor[index];
	}
	// The frontend has no shader compiler to cache any more: Lotte's modules are
	// embedded at build time. What is still worth storing is the *driver's* artefact,
	// which Lotte can never produce - it never sees a GL context. That is the
	// backend's own store (`GlProgramCache`), and it is attached through these three
	// fields. The directory lives under the write dir PhysFS was given in `main()`.
	if (config.getBool("Graphics", "bShaderCache", true)) {
		settings.shaderCacheSystem = &iosys;
		settings.shaderCacheDirectory = "/shadercache";
		settings.shaderCacheLog = logShaderCacheMessage;
		settings.shaderCacheLogUserData = nullptr;
	}
	try {
		kaldi = std::make_unique<Lotte::Gfx::KaldiContext>(windowInfo,
				std::uint16_t(width), std::uint16_t(height), settings);
		Sandbox::log("Kaldi HAL %s via %s (%s), clip-space y %s, clearing to 0x%08X every frame",
			kaldi->halVersionName().c_str(), kaldi->rendererName().data(),
			kaldi->backendVersion().data(),
			clipSpaceAxisName(kaldi->resources().conventions().yAxis()),
			static_cast<unsigned>(packedColor));
		Sandbox::log("[shadercache] backend artefact store: %s",
			kaldi->hasShaderCache() ? "attached" : "not available");
		if (kaldi->device() != nullptr) {
			const Kld::HalCapabilities& capabilities = kaldi->device()->capabilities();
			Sandbox::log("Presentation: %s, ten-bit storage images: %s (bTenBitOutput=%s)",
				capabilities.presentationFormat == Kld::TextureFormat::RGB10A2U
					? "RGB10A2U (10-bit)" : "8-bit",
				capabilities.supportsTenBitStorageImage ? "supported" : "not supported",
				settings.tenBitOutput ? "true" : "false");
		}
		Lotte::Gui::KaldiGuiRendererSettings guiSettings;
		guiSettings.viewportWidth = std::uint16_t(width);
		guiSettings.viewportHeight = std::uint16_t(height);
		guiRenderer = std::make_unique<Lotte::Gui::KaldiGuiRenderer>(kaldi->resources(), guiSettings);
		guiScene = std::make_unique<Sandbox::GuiScene>(kaldi->resources());
		// Until a script asks for a designed canvas (`new GUI.Layout`), the canvas is the
		// window itself: one canvas unit is one pixel, which is what a layout written in
		// window pixels expects. The scene owns the mapping from here on, so a script can
		// replace it without the application caring.
		{
			Lotte::Gui::ViewportSettings viewportSettings;
			viewportSettings.canvas = glm::fvec2(float(width), float(height));
			auto viewport = std::make_shared<Lotte::Gui::GuiViewport>(
				viewportSettings, glm::fvec2(float(width), float(height)));
			// Seed the GUI scale from the window so text and pixel metrics start at the right
			// size; later changes arrive as `ScaleChanged` window events.
			if (window) {
				const Sph::WindowScale scale = window->scale();
				viewport->setDisplayScale(Lotte::Gui::DpiScale { scale.device, scale.text });
			}
			guiScene->setViewport(std::move(viewport));
		}
		loadFont();
		logEmbeddedShaders();
		loadCursors();
		// Pipeline creation, texture creation and the initial texture uploads are
		// all recorded; hand them to the backend before the first frame.
		const Kld::HalStatus status = kaldi->submit();
		if (!status.ok()) {
			Sandbox::log("Graphics upload failed (%d): %s", static_cast<int>(status.code),
				status.message != nullptr ? status.message : "(no message)");
		}
		// The engine draws its own cursor now, so the window system's pointer must not overlap
		// it. It comes back when the window loses focus (see handleWindowEvent) and when the
		// application shuts down.
		setSystemCursorVisible(false);
		// A focused `Lotte::Gui::TextInput` inserts text events, and a window only receives them
		// while it has asked for them - which is what also turns composition on for a session
		// that has an input method.
		setTextInputEnabled(true);
		if (!window->supportsTextComposition()) {
			// Not an error: the backends derive committed text from the keysym when no input
			// method answers, so typing still works. What is missing is multi-key composition
			// (a dead key, an IME), and a headless `Xvfb` run reports exactly this.
			Sandbox::log("Text: no input method on this session; typing works, composition does not");
		}
	} catch (const std::exception& error) {
		// Rendering is optional here: without a usable GPU the audio half still runs
		// and `render()` becomes a no-op, which keeps the playground usable.
		textRenderer.reset();
		fontRepository.reset();
		fontReady = false;
		guiScene.reset();
		cursors.clear();
		guiRenderer.reset();
		kaldi.reset();
		Sandbox::log("Graphics disabled: %s", error.what());
		// A missing backend is the one failure that produces a blank window while the audio half
		// keeps working, so the line names the two things that actually fix it rather than leaving
		// a user staring at a clear colour.
		Sandbox::log("Graphics disabled: the window will stay blank; check [Graphics] sBackendLibrary "
				"and that its soname is on LD_LIBRARY_PATH (the backend is dlopen'ed by name)");
	}
}

GameSystem::~GameSystem()
{
	setSystemCursorVisible(true);
	stopScript();
}

void GameSystem::stopScript()
{
	// Order matters. A widget's click callback owns a JavaScript root, so the widgets
	// have to die while the context is still usable; the widgets also borrow the theme,
	// so it is released only after them; the context has to die before the renderer and
	// the resource factory its textures point into; and the host has to outlive the
	// context, because module finalizers reach the mixer and the audio device through it.
	// The one-shot voices go first of all: they are registered in the mixer, which the
	// audio callback reads independently of the script.
	if (soundPlayer) {
		Sandbox::AudioLock lock(audioDevice.get());
		soundPlayer->stopAll();
	}
	guiScene.reset();
	// Dropping the scene's shared_ptr list is not enough: the script wrappers still own
	// native handles to the widgets, and the widgets' signal callbacks root those same
	// wrappers - a cycle QuickJS cannot see. Releasing the native handles here lets the
	// widgets and their callback roots die while the context and the theme are valid.
	if (jsCore) {
		jsCore->releaseNativeObjects();
	}
	theme.reset();
	jsCore.reset();
	scriptHost.reset();
}

/**
 * @brief Logs the shader modules that were compiled into this build.
 *
 * `offline-shaders-experiment` removed the run-time compiler, so the interesting
 * number is no longer "how long did compiling take" but "what is in this binary".
 * The list comes from the table `ShaderGen` generated, and the tag names the DX
 * compiler and the SPIR-V optimizer that produced it.
 */
void GameSystem::logEmbeddedShaders()
{
	const std::span<const Lotte::Gfx::EmbeddedShader> shaders = Lotte::Gfx::embeddedShaders();
	Sandbox::log("[shaders] %zu module(s) embedded at build time by %s", shaders.size(),
			Lotte::Gfx::embeddedShaderToolchainTag().data());
	for (const Lotte::Gfx::EmbeddedShader& shader : shaders) {
		Sandbox::log("[shaders]   %-18s %-9s %5zu bytes (%s)", shader.name,
				Lotte::Gfx::shaderStageName(shader.stage), shader.byteSize(), shader.sourceLanguage);
	}
}

void GameSystem::loadFont()
{
	try {
		const std::string path {
			config.getString("Graphics", "sFont", "vinque.wodf")
		};
		Lotte::Text::FontAtlasSettings atlasSettings;
		atlasSettings.pageWidth = 1024;
		atlasSettings.pageHeight = 1024;
		atlasSettings.gutter = 1;

		fontRepository = std::make_unique<Lotte::Text::FontRepository>(kaldi->resources(),
																	  atlasSettings);
		const auto face = fontRepository->addFaceFromFile("Vinque", iosys, path);
		fontRepository->setDefaultFaceId("Vinque");

		Lotte::Text::TextRendererSettings rendererSettings;
		rendererSettings.viewportWidth = std::uint16_t(width);
		rendererSettings.viewportHeight = std::uint16_t(height);
		textRenderer = std::make_unique<Lotte::Text::TextRenderer>(kaldi->resources(),
																   *fontRepository,
																   rendererSettings);
		fontReady = true;
		Sandbox::log("Font '%s': %zu stored glyphs, %u px tiles", face->familyName.c_str(),
				face->glyphs.size(), face->storedBitmapSize());
	} catch (const std::exception& error) {
		textRenderer.reset();
		fontRepository.reset();
		fontReady = false;
		Sandbox::log("Text disabled: %s", error.what());
	}
}

void GameSystem::setRichText(const Sandbox::RichTextRequest& request)
{
	if (!textRenderer || !fontRepository) {
		throw std::runtime_error("setRichText: no font is loaded");
	}
	Lotte::Text::RichTextProcessor processor;
	Lotte::Text::MmlParser parser(&processor);
	parser.parse(request.mml);
	processor.flush();
	if (processor.getRuns().empty()) {
		// An empty request clears the text: dropping the old layout is the only
		// honest answer, because its face pointers may already be stale.
		sampleLayout.clear();
		textRendered = false;
		return;
	}
	Lotte::Text::TextLayoutOptions options;
	options.origin = request.origin;
	options.spacing = request.spacing;
	options.wordSpacing = request.wordSpacing;
	options.scale = request.scale;
	sampleLayout = Lotte::Text::layoutRuns(
		processor.getRuns(),
		[this](const std::string& family, Lotte::Text::FontWeight weight) {
			return fontRepository->faceFor(family, weight);
		},
		options);
	// The next frame renders the new layout, so the one-shot log may report again.
	textRendered = false;
	Sandbox::log("Text: %zu glyphs from %zu runs", sampleLayout.glyphs.size(),
			processor.getRuns().size());
}

void GameSystem::loadCursors()
{
	const std::string primary { config.getString("Graphics", "sCursor", "/gfx/wodmouse.png") };
	const std::vector<std::string> paths = { primary, "/gfx/hourglass2.png" };
	for (const std::string& path : paths) {
		Elv::Io::uDevice file;
		try {
			file = iosys.openUnique(path.c_str(), Elv::Io::Mode::READ);
		} catch (const std::exception& error) {
			Sandbox::log("Could not open cursor image '%s': %s", path.c_str(), error.what());
			continue;
		}
		if (!file || !file->isValid()) {
			Sandbox::log("Could not open cursor image: %s", path.c_str());
			continue;
		}
		try {
			Euph::Media::Image::DecodeTarget decoded;
			Euph::Media::Image::PNG::decode(*file, decoded);
			const Lotte::Gui::AlphaCoverage coverage =
				Lotte::Gui::AlphaCoverage::fromDecodeTarget(decoded);
			CursorEntry entry;
			entry.path = path;
			entry.texture = std::make_unique<Lotte::Gfx::WriteableTexture2D>(
				Lotte::Gfx::WriteableTexture2D::fromDecodeTarget(
					kaldi->resources(), decoded));
			Lotte::Gui::CursorMetadata metadata;
			metadata.alphaCrawl = true;
			// The hourglass is authored around its center, the arrow around its tip.
			metadata.anchor = path.find("hourglass") != std::string::npos
				? Lotte::Gui::CursorAnchor::Center
				: Lotte::Gui::CursorAnchor::TopLeft;
			Lotte::Gui::CursorImageVisual visual;
			visual.texture = entry.texture->handle();
			visual.pixelSize = glm::uvec2(entry.texture->width(),
						      entry.texture->height());
			entry.cursor = Lotte::Gui::Cursor(visual, &coverage, metadata);
			const glm::fvec2 hotspot = entry.cursor.hotspotPixels();
			Sandbox::log("Cursor '%s' %ux%u, anchor %s, hotspot (%.1f, %.1f)", path.c_str(),
				unsigned(entry.texture->width()), unsigned(entry.texture->height()),
				Lotte::Gui::cursorAnchorName(metadata.anchor), hotspot.x, hotspot.y);
			cursors.push_back(std::move(entry));
		} catch (const std::exception& error) {
			Sandbox::log("Could not load cursor '%s': %s", path.c_str(), error.what());
		}
	}
	activeCursor = 0;
	cursorPosition = glm::fvec2(float(width) * 0.5f, float(height) * 0.5f);
}

void GameSystem::setActiveCursorAnchor(Lotte::Gui::CursorAnchor anchor)
{
	if (cursors.empty()) {
		return;
	}
	CursorEntry& entry = cursors[activeCursor];
	Lotte::Gui::CursorMetadata metadata = entry.cursor.metadata();
	metadata.anchor = anchor;
	entry.cursor.setMetadata(metadata);
	const glm::fvec2 hotspot = entry.cursor.hotspotPixels();
	Sandbox::log("Cursor '%s': anchor %s, hotspot (%.1f, %.1f)", entry.path.c_str(),
		Lotte::Gui::cursorAnchorName(anchor), hotspot.x, hotspot.y);
}

void GameSystem::initialize()
{
	// The stream was opened paused: without this the callback never runs, so a module the
	// script inserts into the mixer is never pulled. A no-op on an invalid device.
	audioDevice->pause(false);
	// The captions come first: the script reads them the moment it runs, and they need
	// neither a GPU nor a font.
	loadLocalization();
	// The scene selector is filled from the mounted glTF-Sample-Assets tree, with Sponza first.
	scenes_ = Sandbox::GltfSceneView::discoverScenes(iosys);
	sceneNames_.clear();
	for (const Sandbox::GltfSceneView::SceneDescription& scene : scenes_)
		sceneNames_.push_back(scene.name);
	Sandbox::log("Scenes: %zu available (%s first)",
		sceneNames_.size(), sceneNames_.empty() ? "none" : sceneNames_.front().c_str());
	// The theme comes next: the script's `GUI.Button`s are dressed through it, and the
	// scene has to know the atlases before the first widget asks for a skin.
	startTheme();
	startScript();
}

void GameSystem::startTheme()
{
	if (!guiScene) {
		Sandbox::log("Theme skipped: graphics is disabled");
		return;
	}
	const std::string text = Sandbox::readVirtualFile(iosys, "gfx/theme_000.json");
	if (text.empty()) {
		Sandbox::log("Theme skipped: gfx/theme_000.json is not readable");
		return;
	}
	Sandbox::ThemeParseResult parsed = Sandbox::parseThemeJson(text);
	for (const std::string& problem : parsed.problems) {
		Sandbox::log("Theme: %s", problem.c_str());
	}
	if (!parsed.ok) {
		return;
	}
	// The appearance the theme is resolved for: an explicit mode, or the system's when asked.
	// The system half comes from the config for now - there is no OS colour-scheme query yet.
	Lotte::Gui::ThemeColorMode colorMode = Lotte::Gui::ThemeColorMode::Classic;
	const std::string colorModeText { config.getString("Gui", "sColorMode", "classic") };
	if (!Lotte::Gui::parseThemeColorMode(colorModeText, colorMode)) {
		Sandbox::log("Theme: unknown [Gui] sColorMode '%s'; using classic", colorModeText.c_str());
		colorMode = Lotte::Gui::ThemeColorMode::Classic;
	}
	Lotte::Gui::SystemThemePreference systemPreference;
	systemPreference.prefersDark = config.getBool("Gui", "bSystemPrefersDark", false);
	systemPreference.highContrast = config.getBool("Gui", "bSystemHighContrast", false);
	const Lotte::Gui::ThemeAppearance appearance = Lotte::Gui::resolveThemeAppearance(
		Lotte::Gui::ThemeAppearance { colorMode, config.getBool("Gui", "bHighContrast", false) },
		systemPreference);
	Sandbox::log("Theme appearance: %s%s", Lotte::Gui::themeColorModeName(appearance.mode),
		appearance.highContrast ? ", high contrast" : "");
	std::size_t uploaded = 0;
	for (const Lotte::Gui::ThemeAtlasDefinition& atlas : parsed.definition.atlases) {
		if (atlas.source != Lotte::Gui::ThemeAtlasSource::Procedural) {
			std::string manifestPath = atlas.manifestPath;
			if (manifestPath.empty()) {
				const std::string sidecar = Sandbox::guiAtlasSidecarManifestPath(atlas.path);
				std::string probe;
				if (Sandbox::readVirtualTextQuiet(iosys, sidecar, probe))
					manifestPath = sidecar;
			}
			const Sandbox::LoadedGuiAtlas loaded = Sandbox::loadGuiAtlasFiles(iosys, atlas.path,
				manifestPath);
			for (const std::string& problem : loaded.problems)
				Sandbox::log("Theme atlas '%s': %s", atlas.alias.c_str(), problem.c_str());
			if (!loaded.ok) continue;
			const Lotte::Procedural::GuiAtlas* manifest =
				loaded.manifestLoaded ? &loaded.atlas : nullptr;
			if (!guiScene->addAtlas(atlas.alias, loaded.atlas.image, manifest)) {
				Sandbox::log("Theme atlas '%s': upload failed for '%s'", atlas.alias.c_str(),
					atlas.path.c_str());
				continue;
			}
			++uploaded;
			Sandbox::log("Theme atlas '%s': %ux%u from %s (%s)", atlas.alias.c_str(),
				loaded.atlas.image.getDimensions().width,
				loaded.atlas.image.getDimensions().height, atlas.path.c_str(),
				loaded.manifestLoaded ? "manifest loaded" : "no manifest");
			continue;
		}
		if (!atlas.cachePath.empty()) {
			const Sandbox::LoadedGuiAtlas cached = Sandbox::loadGuiAtlasFiles(iosys,
				atlas.cachePath + ".png", atlas.cachePath + ".json");
			if (cached.ok && cached.manifestLoaded) {
				if (guiScene->addAtlas(atlas.alias, cached.atlas.image, &cached.atlas)) {
					++uploaded;
					Sandbox::log("Theme atlas '%s': %ux%u from cache %s",
						atlas.alias.c_str(), cached.atlas.image.getDimensions().width,
						cached.atlas.image.getDimensions().height, atlas.cachePath.c_str());
					continue;
				}
				Sandbox::log("Theme atlas '%s': cache upload failed for %s",
					atlas.alias.c_str(), atlas.cachePath.c_str());
			} else {
				Sandbox::log("Theme atlas '%s': cache miss at %s", atlas.alias.c_str(),
					atlas.cachePath.c_str());
				for (const std::string& problem : cached.problems)
					Sandbox::log("Theme atlas '%s': %s", atlas.alias.c_str(), problem.c_str());
			}
		}
		const Lotte::Procedural::GuiAtlas built =
			Lotte::Procedural::buildGuiAtlas(Sandbox::atlasSettingsFor(atlas));
		if (built.image.getDimensions().width == 0 || built.image.getDimensions().height == 0) {
			Sandbox::log("Theme atlas '%s': the generator produced no image", atlas.alias.c_str());
			continue;
		}
		if (guiScene->addAtlas(atlas.alias, built.image, &built)) ++uploaded;
		Sandbox::log("Theme atlas '%s': %ux%u", atlas.alias.c_str(),
				built.image.getDimensions().width, built.image.getDimensions().height);
	}
	// The scene owns the atlases and answers the alias/part questions; the theme is a
	// thin layer over the parsed document that resolves those answers into skins.
	definitionTheme = std::make_unique<Lotte::Gui::DefinitionTheme>(
		parsed.definition, [this](std::string_view alias) { return guiScene->resolveAtlas(alias); });
	// The appearance wraps the built theme, so the styles CSS resolved are what gets repaired and
	// the wrapper always wins regardless of construction order.
	theme = std::make_unique<Lotte::Gui::AppearanceTheme>(*definitionTheme, appearance);
	guiScene->setTheme(theme.get());
	// The focus ring is the one piece of chrome painted in pixels rather than through a theme
	// skin: its colour and geometry come from the resolved appearance's tokens, scaled by the
	// window's display scale.
	if (guiScene->viewport()) {
		const Lotte::Gui::ThemeColourTokens tokens = Lotte::Gui::themeColourTokens(appearance);
		const Lotte::Gui::ThemeMetricTokens metrics = Lotte::Gui::scaledMetricTokens(
			Lotte::Gui::themeMetricTokens(appearance), guiScene->viewport()->displayScale());
		guiScene->focus().ringColour = tokens.accent;
		guiScene->focus().ringInset = metrics.focusInset;
		guiScene->focus().ringDash = metrics.focusDash;
	}
	Sandbox::log("Theme '%s': %zu atlas(es) uploaded", std::string(theme->name()).c_str(), uploaded);
	if (!themeHotReloader) {
		themeHotReloader = std::make_unique<Sandbox::ThemeHotReloader>();
		themeHotReloader->onThemeChanged = [this](const std::filesystem::path& path) {
			Sandbox::log("Theme hot-reload triggered by %s", path.c_str());
			startTheme();
			if (scriptHost) {
				scriptHost->theme = theme.get();
			}
		};
	}
	const std::filesystem::path themeFile("gfx/theme_000.json");
	std::error_code themeEc;
	if (std::filesystem::exists(themeFile, themeEc)) {
		themeHotReloader->watchThemeFile(themeFile);
	}
}

void GameSystem::startScript()
{
	scriptHost = std::make_unique<Sandbox::ScriptHost>(iosys, mixer);
	scriptHost->audio = audioDevice.get();
	scriptHost->gui = guiScene.get();
	scriptHost->theme = theme.get();
	scriptHost->viewport = glm::uvec2(std::uint32_t(width), std::uint32_t(height));
	scriptHost->localization = &localization;
	scriptHost->soundPlayer = soundPlayer.get();
	if (guiScene) {
		guiScene->sounds().setSink([this](const Lotte::Gui::UiSoundEvent& event) {
			if (event.cueId.empty() || !soundPlayer || !mixer) {
				return;
			}
			auto it = uiSoundCache.find(event.cueId);
			if (it == uiSoundCache.end()) {
				Hrk::SoundBufferHandle buffer =
					Sandbox::prepareSound(iosys, mixer.get(), event.cueId);
				it = uiSoundCache.emplace(event.cueId, std::move(buffer)).first;
			}
			if (it->second.valid()) {
				Sandbox::AudioLock lock(audioDevice.get());
				soundPlayer->play(it->second, 1.0f);
			}
		});
	}
	scriptHost->config = &config;
	scriptHost->requestQuit = [this] { requestQuit(); };
	// The demonstration level: the menu asks, the application loads and presents.
	scriptHost->requestNewGame = [this](const std::string& scene) { return startScene(scene); };
	scriptHost->requestContinueGame = [this] { return resumeScene(); };
	scriptHost->sceneNames = &sceneNames_;
	// The window is the application's, not the script's: the host gets the one operation a
	// settings screen needs and nothing else. The window manager answers a mode switch by resizing
	// the drawable, and `handleWindowEvent()` turns that `Resized` event into a new GUI resolution
	// and a deferred swapchain rebuild - which is what makes a *live* switch safe now.
	scriptHost->setFullscreen = [this](bool fullscreen) {
		// Applied immediately, and it is the deferred rebuild that makes it work: the swapchain is
		// replaced at the next frame boundary rather than inside the resize, so the frame that
		// switches cannot record into an image the backend has already destroyed. Before Sepha this
		// was stored-only, because nothing told the renderers that the extent had changed.
		setFullscreen(fullscreen);
		Sandbox::log("Fullscreen %s: the window manager applies it now; the setting is stored either way",
				fullscreen ? "on" : "off");
	};
	scriptHost->setRichText = [this](const Sandbox::RichTextRequest& request) {
		setRichText(request);
	};
	installLabelLayout();

	jsCore = std::make_unique<JS::Core>(iosys);
	jsCore->insertRawModule("random", [](JSContext* ctx, JSValueConst obj) {
		JS::RegisterRandomModule(ctx, obj);
	});
	jsCore->insertRawModule("CONFIG", [this](JSContext* ctx, JSValueConst obj) {
		for (auto it = std::begin(config); it != std::end(config); ++it) {
			JSValue section = JS_NewObjectProto(ctx, JS_NULL);
			for (auto zt = std::begin(it->second); zt != std::end(it->second); ++zt) {
				switch (zt->second.type) {
					case Euph::Conf::ConfigurationElementType::CONF_BOOL:
						JS_DefinePropertyValueStr(ctx, section, zt->first.c_str(),
							JS_NewBool(ctx, zt->second.storage.b), JS_PROP_ENUMERABLE);
						break;
					case Euph::Conf::ConfigurationElementType::CONF_FLOAT:
						JS_DefinePropertyValueStr(ctx, section, zt->first.c_str(),
							JS_NewFloat64(ctx, double(zt->second.storage.f)), JS_PROP_ENUMERABLE);
						break;
					case Euph::Conf::ConfigurationElementType::CONF_INT:
						JS_DefinePropertyValueStr(ctx, section, zt->first.c_str(),
							JS_NewInt32(ctx, zt->second.storage.i), JS_PROP_ENUMERABLE);
						break;
					case Euph::Conf::ConfigurationElementType::CONF_UINT:
						JS_DefinePropertyValueStr(ctx, section, zt->first.c_str(),
							JS_NewUint32(ctx, zt->second.storage.u), JS_PROP_ENUMERABLE);
						break;
					case Euph::Conf::ConfigurationElementType::CONF_STRING: {
						auto strview = zt->second.storage.s.asStringView();
						JS_DefinePropertyValueStr(ctx, section, zt->first.c_str(),
							JS_NewStringLen(ctx, strview.data(), strview.size()), JS_PROP_ENUMERABLE);
						break;
					}
					default: break;
				}
			}
			JS_DefinePropertyValueStr(ctx, obj, it->first.c_str(), section, JS_PROP_ENUMERABLE);
		}
	});
	jsCore->insertRawModule("System", [this](JSContext* ctx, JSValueConst obj) {
		JS::RegisterSystemModule(ctx, obj, *scriptHost);
	});
	jsCore->insertRawModule("Audio", [this](JSContext* ctx, JSValueConst obj) {
		Sandbox::JsAudio::setHost(*scriptHost);
		Mh::Scripting::Generated::Audio::registerAudioQuickJsModule(ctx, obj);
	});
	jsCore->insertRawModule("GUI", [this](JSContext* ctx, JSValueConst obj) {
		JS::RegisterGuiClasses(ctx, obj, *scriptHost);
		JS::RegisterGuiSliderClass(ctx, obj, *scriptHost);
		JS::RegisterGuiDialClass(ctx, obj, *scriptHost);
		JS::RegisterGuiLabelClass(ctx, obj, *scriptHost);
		JS::RegisterGuiLayoutClass(ctx, obj, *scriptHost);
		// The first script-visible Lotte control: it exercises the widget renderer, the
		// scene's TextPainter bridge and the window's key/text routing at once.
		JS::RegisterGuiTextInputClass(ctx, obj, *scriptHost);
		JS::RegisterGuiCheckBoxClass(ctx, obj, *scriptHost);
		JS::RegisterGuiComboBoxClass(ctx, obj, *scriptHost);
		JS::RegisterGuiMenuBarClass(ctx, obj, *scriptHost);
		JS::RegisterGuiSplitterClass(ctx, obj, *scriptHost);
		// The delegation surface: models and composite widgets are implemented by the
		// script, so they are registered after the concrete controls their children use.
		JS::RegisterGuiModelClasses(ctx, obj, *scriptHost);
		JS::RegisterGuiListBoxClass(ctx, obj, *scriptHost);
		JS::RegisterGuiWidgetClass(ctx, obj, *scriptHost);
	});
	jsCore->insertRawModule("IO", [this](JSContext* ctx, JSValueConst obj) {
		Sandbox::JsIo::setHost(*scriptHost);
		Mh::Scripting::Generated::IO::registerIOQuickJsModule(ctx, obj);
	});
	jsCore->insertRawModule("Binary", [](JSContext* ctx, JSValueConst obj) {
		Mh::Scripting::Binary::registerBinaryQuickJsModule(ctx, obj);
	});
	jsCore->insertRawModule("Localization", [this](JSContext* ctx, JSValueConst obj) {
		Sandbox::JsLoc::setHost(*scriptHost);
		Mh::Scripting::Generated::Localization::registerLocalizationQuickJsModule(ctx, obj);
		Sandbox::JsLoc::exportDynamicKeys(ctx, obj, *scriptHost);
	});

	try {
		// `run()` executes `main.js` once. The script declares the scene and
		// returns; its callbacks stay rooted in the context and are invoked from the
		// event handlers, so nothing has to poll JavaScript per frame.
		jsCore->run();
	} catch (const std::exception& error) {
		Sandbox::log("Script failed: %s", error.what());
	}

	if (kaldi) {
		// Textures the script created recorded their create/upload commands; hand
		// them to the backend before the first frame opens a render pass.
		const Kld::HalStatus status = kaldi->submit();
		if (!status.ok()) {
			Sandbox::log("Script upload failed (%d): %s", static_cast<int>(status.code),
				status.message != nullptr ? status.message : "(no message)");
		}
	}
	Sandbox::log("Script ready: %zu button(s)", guiScene ? guiScene->buttonCount() : std::size_t(0));
}

void GameSystem::updateLogic(float deltaSeconds)
{
	if (headless.enabled && headless.fixedDelta > 0.0f)
		deltaSeconds = headless.fixedDelta;
	if (sceneState == SceneState::Loading && sceneView) {
		sceneView->update(deltaSeconds);
		updateLoadingScreen();
		if (sceneView->failed()) {
			const std::string reason = sceneView->error();
			sceneStatus = "Cannot load the 3D scene: " + reason;
			Sandbox::log("Scene: %s", reason.c_str());
			hideLoadingScreen();
			sceneView.reset();
			sceneState = SceneState::None;
			showSceneStatus();
		} else if (sceneView->isReady()) {
			sceneState = SceneState::Playing;
			hideLoadingScreen();
			// A demo with a voice (the lip-sync head) starts the sound on the same frame the scene's
			// morph-weight clips start from, so the mouth and the line are in step.
			if (!sceneVoice_.empty() && soundPlayer && mixer) {
				const Hrk::SoundBufferHandle voice
					= Sandbox::prepareSound(iosys, mixer.get(), sceneVoice_);
				if (voice.valid()) {
					Sandbox::AudioLock lock(audioDevice.get());
					soundPlayer->play(voice, 1.0f);
					Sandbox::log("Scene: voice '%s'", sceneVoice_.c_str());
				}
			}
			if (nestedPanel)
				nestedPanel->setHidden(true);
			if (window) {
				window->setRelativePointerMode(true);
				window->setCursorVisible(false);
			}
			Sandbox::log("Scene: %u triangles, %zu material draw(s)",
				sceneView->triangles(), sceneView->drawCount());
			sceneStatus = sceneTitle_ + " - WASD move, Q/E down/up, mouse looks, Esc menu";
			showSceneStatus();
		}
	}
	if (sceneState == SceneState::Playing && sceneView) {
		sceneView->update(deltaSeconds);
		// Walk/run speeds scale with the loaded scene: Sponza is roughly 30 world units across,
		// while a Sample Asset is typically a couple of units.
		const float walkSpeed = sceneView->moveSpeed();
		const float sprintSpeed = walkSpeed * 4.0f;
		const float speed = (levelFast ? sprintSpeed : walkSpeed) * deltaSeconds;
		const float forward = (levelForward ? 1.0f : 0.0f) - (levelBack ? 1.0f : 0.0f);
		const float right = (levelRight ? 1.0f : 0.0f) - (levelLeft ? 1.0f : 0.0f);
		const float up = (levelUp ? 1.0f : 0.0f) - (levelDown ? 1.0f : 0.0f);
		sceneView->camera().move(forward * speed, right * speed, up * speed);
	}
	// FPS: exponential smoothing over frame time, with the caption rebuilt at most four times a
	// second so the readout stays readable instead of flickering. The first frame seeds the
	// value immediately, so the overlay never shows a placeholder while the window is fresh.
	if (deltaSeconds > 0.0f) {
		const float instant = 1.0f / deltaSeconds;
		if (fpsDisplay_ <= 0.0f) {
			fpsDisplay_ = instant;
			fpsLayoutDirty_ = true;
		} else {
			fpsDisplay_ += (instant - fpsDisplay_) * std::min(1.0f, deltaSeconds * 4.0f);
		}
		fpsWindowSeconds_ += deltaSeconds;
		if (fpsWindowSeconds_ >= 0.25f) {
			fpsWindowSeconds_ = 0.0f;
			fpsLayoutDirty_ = true;
		}
	}
	// A one-shot voice stops itself when its buffer runs out; somebody has to take it
	// out of the mixer, and that somebody is the frame thread.
	if (soundPlayer) {
		Sandbox::AudioLock lock(audioDevice.get());
		soundPlayer->update();
	}
	// The caret blink and every other accumulating animation advance by real time, so a
	// machine that renders at 30 Hz blinks at the same speed as one that renders at 300.
	if (guiScene) {
		guiScene->update(deltaSeconds);
	}
	if (themeHotReloader) {
		(void)themeHotReloader->poll();
	}
	// One line, one second in: the callback count is the only honest answer to "is this
	// machine actually being fed?". A stream that opened and started but is never pulled is
	// silent with nothing to show for it, which is a bug report nobody can act on.
	if (!audioChecked) {
		audioCheckSeconds += deltaSeconds;
		if (audioCheckSeconds >= 1.0f) {
			audioChecked = true;
			if (audioDevice->isValid()) {
				Sandbox::log("Audio: %lu callback(s) in the first second on '%s'",
					audioDevice->callbacks(), audioDevice->deviceName());
			} else {
				Sandbox::log("Audio: silent, no usable device - %s",
					audioDevice->errorMessage());
			}
		}
	}
	// One scripted step per tick: the scheduler is the frame clock, so a step can never overtake
	// the frame that is supposed to show its effect.
	if (headless.enabled) {
		advanceHeadless();
	}
}

void GameSystem::advanceHeadless()
{
	if (headlessWaitingForScene) {
		++headlessSceneWaitFrames;
		if (sceneState == SceneState::Playing) {
			headlessWaitingForScene = false;
			Sandbox::log("Headless: scene is playing after %d frame(s)",
				headlessSceneWaitFrames);
			return;
		}
		if (sceneState == SceneState::None) {
			// A failed load clears the view and leaves `None`; a wait that cannot ever finish is a
			// failed harness step, not something to hide behind the frame budget.
			headlessWaitingForScene = false;
			Sandbox::log("Headless: scene wait failed after %d frame(s)",
				headlessSceneWaitFrames);
			return;
		}
		if (headlessSceneWaitLimit > 0 && headlessSceneWaitFrames >= headlessSceneWaitLimit) {
			headlessWaitingForScene = false;
			Sandbox::log("Headless: scene wait timed out after %d frame(s)",
				headlessSceneWaitFrames);
			return;
		}
		return;
	}
	if (headlessWait > 0) {
		--headlessWait;
		return;
	}
	// A capture needs two more presents before the window holds the pixels a `frame` step asked
	// for. Consuming the next step meanwhile would photograph the *following* interaction, which
	// is exactly the kind of off-by-one a screenshot cannot explain away.
	if (pendingCaptureDelay > 0) {
		return;
	}
	// Every scripted input is fed through the window's own queue and drained by the loop's own
	// dispatcher. That is the whole point of doing it this way: a step proves `pollEvent()` ->
	// `dispatchEvent()` -> the handler, not a second path beside it. `Sph::Window::injectEvent()`
	// is documented as exactly this hook ("the backend needs no platform support for it").
	auto inject = [this](const Sph::Event& event) {
		window->injectEvent(event);
		drainEvents();
	};
	while (headlessCursor < headlessSteps.size()) {
		const Sandbox::HeadlessStep& step = headlessSteps[headlessCursor++];
		switch (step.kind) {
			case Sandbox::HeadlessStep::Kind::Move: {
				Sph::Event event;
				event.kind = Sph::EventKind::MouseMove;
				event.mouseMove.x = int(step.point.x);
				event.mouseMove.y = int(step.point.y);
				inject(event);
				return;
			}
			case Sandbox::HeadlessStep::Kind::Click: {
				Sph::Event event;
				event.kind = Sph::EventKind::MouseButton;
				event.mouseButton.x = int(step.point.x);
				event.mouseButton.y = int(step.point.y);
				event.mouseButton.button = Sph::MouseButton::Left;
				event.mouseButton.clicks = 1;
				event.mouseButton.pressed = true;
				window->injectEvent(event);
				event.mouseButton.pressed = false;
				inject(event);
				return;
			}
			case Sandbox::HeadlessStep::Kind::Drag: {
				// A drag is a press, motion and a release. The motions are real events because a
				// divider or a slider updates on motion, not on the press: one jump to the end would
				// exercise the final state but never the gesture in between.
				Sph::Event event;
				event.kind = Sph::EventKind::MouseButton;
				event.mouseButton.x = int(step.point.x);
				event.mouseButton.y = int(step.point.y);
				event.mouseButton.button = Sph::MouseButton::Left;
				event.mouseButton.clicks = 1;
				event.mouseButton.pressed = true;
				window->injectEvent(event);
				constexpr int Segments = 8;
				for (int segment = 1; segment <= Segments; ++segment) {
					Sph::Event motion;
					motion.kind = Sph::EventKind::MouseMove;
					const float t = float(segment) / float(Segments);
					motion.mouseMove.x = int(step.point.x + (step.endPoint.x - step.point.x) * t);
					motion.mouseMove.y = int(step.point.y + (step.endPoint.y - step.point.y) * t);
					window->injectEvent(motion);
				}
				event.mouseButton.pressed = false;
				event.mouseButton.x = int(step.endPoint.x);
				event.mouseButton.y = int(step.endPoint.y);
				inject(event); // the whole gesture drains as one batch, like a real drag
				return;
			}
			case Sandbox::HeadlessStep::Kind::Key: {
				// A window delivers typing one composed sequence at a time, and `Sph::TextEvent`
				// holds a single short one, so the step's text is fed one code point per event.
				// Decoding and re-encoding reuses Lotte's UTF-8 helpers instead of scanning for
				// lead bytes here, and it keeps a multi-byte character from being cut in half.
				for (char32_t codePoint : Lotte::Text::decodeUtf8(step.text)) {
					std::string bytes;
					Lotte::Text::appendCodePointUtf8(bytes, codePoint);
					Sph::Event event;
					event.kind = Sph::EventKind::Text;
					event.text.length = std::uint8_t(
						std::min<std::size_t>(bytes.size(), Sph::maxTextBytes));
					std::memcpy(event.text.text, bytes.data(), event.text.length);
					inject(event);
				}
				return;
			}
			case Sandbox::HeadlessStep::Kind::Press: {
				// A key *code*, for the things typed text cannot say: Tab moves the focus chain, Enter
				// and Space activate, and Escape closes. Injected as a press, which is what the GUI's
				// `KeyEvent` acts on, and it travels the same path a real key event does.
				const Sph::KeyEvent event =
					Sandbox::sephaKeyEventOf(Sandbox::keyEventFromName(step.text));
				if (event.code != Sph::KeyCode::Unknown || event.character != 0) {
					Sph::Event keyEvent;
					keyEvent.kind = Sph::EventKind::Key;
					keyEvent.key = event;
					inject(keyEvent);
				}
				return;
			}
			case Sandbox::HeadlessStep::Kind::Wait:
				headlessWait = step.frames;
				return;
			case Sandbox::HeadlessStep::Kind::WaitScene:
				headlessWaitingForScene = true;
				headlessSceneWaitFrames = 0;
				headlessSceneWaitLimit = step.frames;
				return;
			case Sandbox::HeadlessStep::Kind::Quit:
				Sandbox::log("Headless: quit requested");
				writeConfiguration();
				std::cout.flush();
				std::_Exit(0);
				return;
			case Sandbox::HeadlessStep::Kind::State:
				writeGuiState(step.text);
				// One step per tick, always: a `state` followed by a `click` in the same tick would dump
				// the scene the click already changed, and a `frame` would photograph it.
				return;
			case Sandbox::HeadlessStep::Kind::Frame:
				// Two frames: the one that is about to be drawn, and the present that follows it,
				// so the X server has the pixels by the time they are read back.
				pendingCapture = step.text;
				pendingCaptureDelay = 2;
				return;
			case Sandbox::HeadlessStep::Kind::Camera: {
				if (sceneView && sceneView->isValid()) {
					Sandbox::SceneCamera& camera = sceneView->camera();
					if (step.hasCameraPosition)
						camera.position = step.cameraPosition;
					if (step.hasCameraYaw)
						camera.yaw = step.cameraYaw;
					if (step.hasCameraPitch)
						camera.pitch = step.cameraPitch;
					if (step.hasCameraFov)
						camera.fovY = step.cameraFov;
				}
				return;
			}
		}
	}
	// Out of steps: the run is over. `_Exit` rather than `postQuitEvent()` because the teardown of
	// this application still trips a glibc arena check on some runs (`corrupted double-linked
	// list`) *after* every artefact has been written - and a harness that reports failure after
	// doing its job is worse than one that leaves the last destructor to the operating system.
	Sandbox::log("Headless: %zu step(s) done", headlessSteps.size());
	writeConfiguration();
	std::cout.flush();
	std::_Exit(0);
}

void GameSystem::writeConfiguration()
{
	try {
		Elv::Io::uDevice file = iosys.openUnique("config.ini", Elv::Io::Mode::WRITE);
		if (!file || !file->isValid()) {
			return;
		}
		Elv::Io::DeviceStreamBuffer<char> buffer(*file);
		std::ostream stream(&buffer);
		stream << config << std::endl;
	} catch (const std::exception& error) {
		Sandbox::log("Configuration: could not write config.ini: %s", error.what());
	}
}

std::string GameSystem::describeGuiState() const
{
	nlohmann::json document;
	document["viewport"] = { width, height };
	document["cursor"] = { cursorPosition.x, cursorPosition.y };

	nlohmann::json widgets = nlohmann::json::array();
	if (guiScene != nullptr) {
		std::function<void(const Lotte::Gui::Renderable&)> visit =
			[&](const Lotte::Gui::Renderable& node) {
				if (const auto* widget = dynamic_cast<const Lotte::Gui::Widget*>(&node)) {
					const glm::fvec2 topLeft = widget->topLeft();
					const glm::fvec2 bottomRight = widget->bottomRight();
					nlohmann::json entry;
					if (dynamic_cast<const Lotte::Gui::ComboBox*>(&node) != nullptr) {
						entry["type"] = "combo";
					} else if (dynamic_cast<const Lotte::Gui::MenuBar*>(&node) != nullptr) {
						entry["type"] = "menubar";
					} else if (dynamic_cast<const Lotte::Gui::Menu*>(&node) != nullptr) {
						entry["type"] = "menu";
					} else if (dynamic_cast<const Lotte::Gui::Splitter*>(&node) != nullptr) {
						entry["type"] = "splitter";
					} else if (dynamic_cast<const Lotte::Gui::ListBox*>(&node) != nullptr) {
						entry["type"] = "listbox";
					} else if (dynamic_cast<const Lotte::Gui::ToolTip*>(&node) != nullptr) {
						entry["type"] = "tooltip";
					} else if (dynamic_cast<const Lotte::Gui::ScrollBar*>(&node) != nullptr) {
						entry["type"] = "scrollbar";
					} else if (dynamic_cast<const Lotte::Gui::Slider*>(&node) != nullptr) {
						entry["type"] = "slider";
					} else if (dynamic_cast<const Lotte::Gui::Dial*>(&node) != nullptr) {
						entry["type"] = "dial";
					} else if (dynamic_cast<const Lotte::Gui::TextInput*>(&node) != nullptr) {
						entry["type"] = "textinput";
					} else if (dynamic_cast<const Lotte::Gui::CheckBox*>(&node) != nullptr) {
						entry["type"] = "checkbox";
					} else if (const auto* label = dynamic_cast<const Sandbox::ScriptLabel*>(&node)) {
						// A script caption is a widget, not a text block: without this case the dump
						// would describe the settings screen with no words on it at all.
						entry["type"] = "label";
						entry["text"] = label->text();
					} else {
						entry["type"] = "widget";
					}
					entry["rect"] = { topLeft.x, topLeft.y, bottomRight.x - topLeft.x,
									  bottomRight.y - topLeft.y };
					entry["enabled"] =
						widget->getFlag(Lotte::Gui::WidgetStateFlag::Enabled);
					entry["hidden"] = widget->hidden();
					if (const auto* slider = dynamic_cast<const Lotte::Gui::Slider*>(&node)) {
						entry["value"] = slider->value();
						entry["minimum"] = slider->minimum();
						entry["maximum"] = slider->maximum();
						entry["discrete"] = slider->discrete();
						entry["stopCount"] = static_cast<std::uint32_t>(slider->stopCount());
					}
					if (const auto* dial = dynamic_cast<const Lotte::Gui::Dial*>(&node)) {
						entry["value"] = dial->value();
						entry["minimum"] = dial->minimum();
						entry["maximum"] = dial->maximum();
						entry["discrete"] = dial->discrete();
						entry["stopCount"] = static_cast<std::uint32_t>(dial->stopCount());
					}
					if (const auto* checkBox = dynamic_cast<const Lotte::Gui::CheckBox*>(&node)) {
						entry["checked"] = checkBox->isChecked();
						entry["text"] = checkBox->captionText();
					}
					if (const auto* input = dynamic_cast<const Lotte::Gui::TextInput*>(&node)) {
						entry["text"] = input->text();
						entry["focused"] = input->hasFocus();
						entry["caret"] = input->caret();
						entry["selectionStart"] = input->selectionStart();
						entry["selectionLength"] = input->selectionLength();
					}
					if (const auto* combo = dynamic_cast<const Lotte::Gui::ComboBox*>(&node)) {
						entry["index"] = combo->currentIndex();
						entry["text"] = combo->currentText();
						entry["open"] = combo->isOpen();
					}
					if (const auto* bar = dynamic_cast<const Lotte::Gui::MenuBar*>(&node)) {
						entry["openIndex"] = bar->openIndex();
						entry["menuCount"] = int(bar->menuCount());
						nlohmann::json titles = nlohmann::json::array();
						for (const Lotte::Gui::MenuBar::Entry& menu : bar->menus()) {
							titles.push_back(menu.title);
						}
						entry["titles"] = std::move(titles);
					}
					if (const auto* menu = dynamic_cast<const Lotte::Gui::Menu*>(&node)) {
						entry["itemCount"] = int(menu->itemCount());
					}
					if (const auto* split = dynamic_cast<const Lotte::Gui::Splitter*>(&node)) {
						entry["position"] = split->splitPosition();
						entry["ratio"] = split->splitRatio();
						entry["orientation"] = split->orientation()
							== Lotte::Gui::SplitOrientation::Horizontal ? "horizontal" : "vertical";
					}
					if (const auto* tip = dynamic_cast<const Lotte::Gui::ToolTip*>(&node)) {
						entry["text"] = tip->text();
						entry["shown"] = tip->isShown();
					}
					widgets.push_back(std::move(entry));
				}
				node.iterateOverChildren([&](const Lotte::Gui::Renderable& child) {
					visit(child);
				});
			};
		guiScene->rootNode().iterateOverChildren([&](const Lotte::Gui::Renderable& child) {
			visit(child);
		});
	}
	document["widgets"] = std::move(widgets);

	nlohmann::json captions = nlohmann::json::array();
	if (guiScene != nullptr) {
		for (const Sandbox::GuiScene::PaintedTextInfo& text : guiScene->lastTexts()) {
			nlohmann::json caption;
			caption["text"] = text.text;
			caption["rect"] = { text.topLeft.x, text.topLeft.y,
								text.bottomRight.x - text.topLeft.x,
								text.bottomRight.y - text.topLeft.y };
			// The painter report is the half a screenshot cannot explain: a plate is a quad, but
			// *which bytes* it covers is what a test can assert.
			if (!text.selection.empty()) {
				caption["selection"] = { text.selection.begin, text.selection.length() };
			}
			captions.push_back(std::move(caption));
		}
	}
	document["captions"] = std::move(captions);
	return document.dump(2);
}

void GameSystem::writeGuiState(const std::string& name) const
{
	const std::string path = headless.outDir + "/" + name + ".json";
	Euph::Io::File stream(path.c_str(), Elv::Io::Mode::WRITE);
	if (!stream.isValid()) {
		Sandbox::log("Headless: cannot write '%s'", path.c_str());
		return;
	}
	const std::string text = describeGuiState();
	stream.write(text.data(), 1, text.size());
	stream.flush();
	Sandbox::log("Headless: wrote %s", path.c_str());
}

void GameSystem::captureFrame(const std::string& name)
{
	const std::string path = headless.outDir + "/" + name + ".png";
	std::string error;
	if (Sandbox::captureWindowPng(*window, path, error)) {
		Sandbox::log("Headless: wrote %s", path.c_str());
	} else {
		Sandbox::log("Headless: no frame '%s': %s", path.c_str(), error.c_str());
	}
}

void GameSystem::render(float deltaSeconds)
{
	(void)deltaSeconds; // the frame is a snapshot; nothing here integrates over time
	if (!kaldi || !guiRenderer) {
		return;
	}
	// New glyphs create/upload atlas pages. On a backend with render passes that
	// has to happen before beginFrame(), so prepare() and submit() are separate.
	if (textRenderer && fontReady) {
		try {
			// Text a control painted last frame becomes transient labels here, so the layout
			// service and the glyph preparation see it in the same pass as the script's labels.
			if (guiScene) {
				guiScene->beginTextFrame();
			}
			if (fpsLayoutDirty_ || fpsLayoutPixels_ != windowPixels)
				rebuildFpsLayout();
			bool recorded = textRenderer->prepare(sampleLayout);
			recorded = textRenderer->prepare(fpsLayout_) || recorded;
			if (guiScene) {
				// Labels are prepared with the sample layout's pass: their glyphs have to
				// exist and be uploaded before the frame opens.
				recorded = guiScene->prepareText(*textRenderer) || recorded;
			}
			if (recorded) {
				const Kld::HalStatus upload = kaldi->submit();
				if (!upload.ok()) {
					if (!frameFailureLogged) {
						frameFailureLogged = true;
						Sandbox::log("Text upload failed (%d): %s", static_cast<int>(upload.code),
								upload.message != nullptr ? upload.message : "(no message)");
					}
					textRenderer.reset();
					fontRepository.reset();
					fontReady = false;
					sampleLayout.clear();
					fpsLayout_.clear();
				}
			}
		} catch (const std::exception& error) {
			Sandbox::log("Text disabled: %s", error.what());
			textRenderer.reset();
			fontRepository.reset();
			fontReady = false;
			sampleLayout.clear();
			fpsLayout_.clear();
		}
	}
	// A resize or a mode switch asked for a new swapchain; build it before this frame records into
	// the old one.
	if (swapchainResize.x > 0u && swapchainResize.y > 0u) {
		const Kld::HalStatus rebuilt = kaldi->resizeSwapchain(
			std::uint16_t(swapchainResize.x), std::uint16_t(swapchainResize.y));
		Sandbox::log("Swapchain rebuilt for %ux%u: %s", swapchainResize.x, swapchainResize.y,
				rebuilt.ok() ? "ok" : (rebuilt.message != nullptr ? rebuilt.message : "failed"));
		swapchainResize = glm::uvec2(0u);
	}
	const Kld::HalStatus beginStatus = kaldi->beginFrame();
	if (!beginStatus.ok()) {
		if (!frameFailureLogged) {
			frameFailureLogged = true;
			Sandbox::log("Kaldi beginFrame failed (%d): %s", static_cast<int>(beginStatus.code),
				beginStatus.message != nullptr ? beginStatus.message : "(no message)");
		}
		return;
	}
	guiRenderer->beginFrame();
	// A level replaces the menu instead of sitting under it: the widgets keep their state and are
	// simply not drawn, which is what makes Esc return to the menu the player left. The status line
	// is not a widget - it is the text block below - so it keeps drawing over the picture.
	const bool drawInterface = sceneState != SceneState::Playing;
	double sceneRecordMs = 0.0;
	bool recordHostProfile = false;
	if (sceneState == SceneState::Playing && sceneView && sceneView->isValid()) {
		if (auto* gltf = dynamic_cast<Sandbox::GltfSceneView*>(sceneView.get());
			gltf != nullptr && gltf->profilingEnabled()) {
			recordHostProfile = true;
			const auto t0 = std::chrono::steady_clock::now();
			renderRootSurface();
			const auto t1 = std::chrono::steady_clock::now();
			sceneRecordMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
		} else {
			renderRootSurface();
		}
	}
	if (drawInterface) {
		// Nested surfaces are prepassed here, before the GUI batch, not from their widgets.
		renderNestedSurface();
	}
	const bool interleavedText = textRenderer && fontReady;
	if (interleavedText) {
		textRenderer->setViewportSize(std::uint16_t(windowPixels.x), std::uint16_t(windowPixels.y));
		textRenderer->beginFrame();
	}
	// Widgets and text flush together per z-layer so overlays (pop-ups, tooltips, stacked
	// windows) naturally occlude underlying captions without dropping whole labels.
	if (guiScene && drawInterface) {
		guiScene->render(*guiRenderer, interleavedText ? textRenderer.get() : nullptr);
	}
	guiRenderer->flush();
	if (interleavedText) {
		try {
			const std::size_t glyphs = textRenderer->render(sampleLayout)
				+ textRenderer->render(fpsLayout_);
			const std::size_t runs = textRenderer->queuedRunCount();
			textRenderer->flush();
			if (!textRendered && glyphs > 0) {
				textRendered = true;
				Lotte::Text::FontAtlas* atlas =
					fontRepository->atlasFor(fontRepository->defaultFaceId());
				Sandbox::log("Text: %zu glyphs, %zu atlas glyphs in %zu pages, %zu draw runs",
						glyphs, atlas != nullptr ? atlas->glyphCount() : 0,
						atlas != nullptr ? atlas->pageCount() : 0, runs);
			}
		} catch (const std::exception& error) {
			Sandbox::log("Text disabled: %s", error.what());
			textRenderer.reset();
			fontRepository.reset();
			fontReady = false;
			sampleLayout.clear();
			fpsLayout_.clear();
		}
	}
	if (!cursors.empty() && drawInterface) {
		if (guiScene && guiScene->hoveredPointerCursor() == Lotte::Gui::PointerCursor::Text) {
			// The software cursor is a texture; an I-beam is three lines, so draw it directly and
			// skip the arrow. The outline keeps it visible over light and dark fields.
			auto line = [this](glm::fvec2 from, glm::fvec2 to, float width, glm::fvec4 colour) {
				Lotte::Gui::ColouredLine segment;
				segment.position[0] = from;
				segment.position[1] = to;
				segment.thickness = width;
				segment.colour = colour;
				guiRenderer->render(segment);
			};
			const glm::fvec2 p = cursorPosition;
			const glm::fvec4 outline(0.0f, 0.0f, 0.0f, 0.75f);
			const glm::fvec4 fill(1.0f);
			for (const auto& [from, to] : {
					 std::pair { glm::fvec2(p.x, p.y - 8.0f), glm::fvec2(p.x, p.y + 8.0f) },
					 std::pair { glm::fvec2(p.x - 3.0f, p.y - 8.0f), glm::fvec2(p.x + 3.0f, p.y - 8.0f) },
					 std::pair { glm::fvec2(p.x - 3.0f, p.y + 8.0f), glm::fvec2(p.x + 3.0f, p.y + 8.0f) } }) {
				line(from, to, 3.0f, outline);
				line(from, to, 1.0f, fill);
			}
		} else {
			cursors[activeCursor].cursor.render(*guiRenderer, cursorPosition);
		}
	}
	guiRenderer->flush();
	const auto endStart = recordHostProfile
		? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point {};
	const Kld::HalStatus status = kaldi->endFrame();
	if (recordHostProfile) {
		const auto endStop = std::chrono::steady_clock::now();
		const double endFrameMs = std::chrono::duration<double, std::milli>(endStop - endStart).count();
		if (auto* gltf = dynamic_cast<Sandbox::GltfSceneView*>(sceneView.get())) {
			gltf->recordHostTimings(sceneRecordMs, endFrameMs, double(deltaSeconds) * 1000.0);
		}
	}
	if (!status.ok()) {
		if (status.code == Kld::HalStatusCode::SwapchainLost) {
			// The window changed size or mode and the backend destroyed the images it can no longer
			// present. Rebuild for the window's current size; the next frame draws into a fresh
			// swapchain instead of failing forever on a dead one.
			const Sph::Extent extent = clientSize();
			const int windowWidth = extent.width > 0 ? extent.width : 1;
			const int windowHeight = extent.height > 0 ? extent.height : 1;
			const Kld::HalStatus rebuilt = kaldi->resizeSwapchain(std::uint16_t(std::max(windowWidth, 1)),
																  std::uint16_t(std::max(windowHeight, 1)));
			Sandbox::log("Swapchain rebuilt for %dx%d: %s", windowWidth, windowHeight,
					rebuilt.ok() ? "ok" : (rebuilt.message != nullptr ? rebuilt.message : "failed"));
			frameFailureLogged = false;
		} else if (!frameFailureLogged) {
			// `status.message` is backend storage: log it now instead of keeping it.
			frameFailureLogged = true;
			Sandbox::log("Kaldi frame failed (%d): %s", static_cast<int>(status.code),
				status.message != nullptr ? status.message : "(no message)");
		}
	}
	// A capture step waits two frames: the one it was scheduled in and the present that follows,
	// so the window holds the pixels by the time they are read back.
	if (pendingCaptureDelay > 0 && --pendingCaptureDelay == 0 && !pendingCapture.empty()) {
		captureFrame(pendingCapture);
		pendingCapture.clear();
	}
}

void GameSystem::handleKeyboardEvent(const Sph::KeyEvent& event)
{
	if (sceneState == SceneState::Loading) {
		if (event.code == Sph::KeyCode::Escape && event.pressed && !event.repeat)
			stopScene();
		// A loading cover is modal: WASD and menu chords must not leak into the menu behind it.
		return;
	}
	if (sceneState == SceneState::Playing && sceneView) {
		// Scancodes, not characters: the binding is "the key under the finger", so it works on
		// AZERTY too. The interface gets nothing while a level is up - its widgets are hidden, and
		// a stray chord must not type into a field behind the picture.
		const bool held = event.pressed && !event.repeat;
		switch (event.scancode) {
			case Sph::Scancode::W: levelForward = held; return;
			case Sph::Scancode::S: levelBack = held; return;
			case Sph::Scancode::A: levelLeft = held; return;
			case Sph::Scancode::D: levelRight = held; return;
			case Sph::Scancode::E: levelUp = held; return;
			case Sph::Scancode::Q: levelDown = held; return;
			case Sph::Scancode::LeftShift: levelFast = held; return;
			default: break;
		}
		if (event.code == Sph::KeyCode::F4 && held) {
			if (auto* gltf = dynamic_cast<Sandbox::GltfSceneView*>(sceneView.get())) {
				const bool next = !gltf->profilingEnabled();
				gltf->setProfilingEnabled(next);
				Sandbox::log("Profile: %s (F4)", next ? "enabled" : "disabled");
			}
			return;
		}
		if (event.code == Sph::KeyCode::F5 && held) {
			if (sceneView) {
				Lotte::Gfx::ScreenSpaceDisplacementSettings ssd =
					sceneView->screenSpaceDisplacement();
				ssd.enabled = !ssd.enabled;
				sceneView->setScreenSpaceDisplacement(ssd);
				Sandbox::log("SSD: %s (scale=%.3f) (F5)",
					ssd.enabled ? "enabled" : "disabled", ssd.scale);
			}
			return;
		}
		if (event.code == Sph::KeyCode::Escape && held) {
			// Press only. The *release* of the same key used to fall through to the quit branch
			// below, so leaving a level closed the application a frame later - which is exactly what
			// it looked like: the menu, for a moment, then nothing. The scene stays alive behind
			// the menu so Continue can return to it.
			pauseScene();
		}
		// A level swallows everything else: the interface is not on screen to receive it.
		return;
	}
	// F3 is the C++-only nested-surface demo: the widget is a TextureView, and no 3D primitive is
	// exposed to the script layer.
	if (event.pressed && !event.repeat && event.code == Sph::KeyCode::F3) {
		toggleNestedPreview();
		return;
	}
	// The GUI sees the key first, and only when a text field has focus: everything else is the
	// playground's. `KeyEvent` is Lotte's backend-neutral vocabulary (`LteKeyEvent.hpp`), so this
	// mapping is the only place a window-system key meets the GUI.
	if (guiScene != nullptr) {
		Lotte::Gui::KeyEvent key;
		key.pressed = event.pressed;
		key.repeat = event.repeat;
		key.modifiers = guiKeyModifiersOf(event.modifiers);
		key.character = guiCharacterOf(event);
		const std::optional<Lotte::Gui::KeyCode> code = guiKeyCodeOf(event.code);
		if (code.has_value()) {
			key.code = *code;
		}
		// A named key is always offered; a printable one only when a chord is held, because a plain
		// letter belongs to the text event and offering it here would be a second text path.
		const Lotte::Gui::KeyModifiers chordModifiers =
			static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Control)
			| static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Alt)
			| static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Super);
		const bool chord = key.character != 0 && (key.modifiers & chordModifiers) != 0;
		if ((code.has_value() || chord) && guiScene->handleKeyEvent(key)) {
			return;
		}
		// A focused field owns printable keys, including digits. The cursor-anchor shortcuts
		// below are playground controls, not editing keys: letting them see a digit typed into a
		// spin box moved the software cursor's hotspot while the text was inserted, so the visible
		// cursor and the hit-test point drifted apart by up to a cursor-sized offset.
		if (guiScene->focusedTextInput() != nullptr) {
			return;
		}
	}
	// While paused the menu is up, but Escape is still the pause toggle: the second press
	// resumes instead of falling through to the playground's quit shortcut.
	if (sceneState == SceneState::Paused && event.code == Sph::KeyCode::Escape) {
		if (event.pressed && !event.repeat)
			resumeScene();
		return;
	}
	// Escape is the "abort" of a playground session; it goes through the same path as the Exit
	// menu entry so the configuration still gets written.
	if (event.code == Sph::KeyCode::Escape) {
		// Press only, here too: a key's release is not a second order.
		if (event.pressed && !event.repeat)
			requestQuit();
		return;
	}
	if (!event.pressed || event.repeat) return;
	if (event.code == Sph::KeyCode::Tab && !cursors.empty()) {
		activeCursor = (activeCursor + 1) % cursors.size();
		Sandbox::log("Cursor switched to '%s'", cursors[activeCursor].path.c_str());
		return;
	}
	if (const std::optional<Lotte::Gui::CursorAnchor> anchor = anchorForNumberKey(event.scancode)) {
		setActiveCursorAnchor(*anchor);
	}
}

void GameSystem::handleMouseMotionEvent(const Sph::MouseMoveEvent& event)
{
	cursorPosition = glm::fvec2(float(event.x), float(event.y));
	if (sceneState == SceneState::Playing && sceneView) {
		// Mouse look, without pointer capture: a moved pointer turns the camera. A real game would
		// capture and hide it; a viewer that grabs the cursor is a worse neighbour on a desktop.
		constexpr float kLookSensitivity = 0.0022f;
		// `dx` turns: to the right when the pointer goes right, which is `+yaw` in this camera's
		// convention (`forward` at yaw 0 is `-Z`, and `+yaw` swings it towards `+X`, the right
		// vector). `dy` is inverted because window coordinates grow downwards while the pitch
		// grows upwards. Getting the first sign wrong is a camera that turns away from the hand.
		sceneView->camera().look(float(event.dx) * kLookSensitivity,
							 -float(event.dy) * kLookSensitivity);
	}
	if (guiScene) {
		guiScene->setMousePosition(cursorPosition);
	}
}

void GameSystem::handleMouseButtonEvent(const Sph::MouseButtonEvent& event)
{
	cursorPosition = glm::fvec2(float(event.x), float(event.y));
	if (event.pressed && event.button == Sph::MouseButton::Left && sceneState == SceneState::Playing
		&& sceneView && sceneView->isReady()) {
		const Sandbox::GltfSceneView::PickResult hit =
			sceneView->select(cursorPosition, glm::fvec2(sceneView->size()));
		if (hit.hit) {
			Sandbox::log("Pick: node '%s' material '%s' primitive %u distance %.2f at %.2f %.2f %.2f",
				hit.node.c_str(), hit.material.c_str(), hit.primitive, double(hit.distance),
				double(hit.point.x), double(hit.point.y), double(hit.point.z));
		}
	}
	// Only the primary button activates a widget; the scene stays backend-neutral and receives the
	// button index for the widget that wants to know. Sepha numbers them Left=0, Middle=1,
	// Right=2 - the order the scene's own parameter documents - so this is a cast now, and no
	// longer a renaming of SDL's 1/2/3. The modifiers ride on the event instead of being fetched
	// from a global, so a click cannot be attributed the state of a later one.
	if (!guiScene) {
		return;
	}
	guiScene->setMouseButton(cursorPosition, static_cast<std::uint8_t>(event.button),
							 event.pressed, event.clicks,
							 guiKeyModifiersOf(event.modifiers));
}

void GameSystem::handleMouseWheelEvent(const Sph::MouseWheelEvent& event)
{
	cursorPosition = glm::fvec2(float(event.x), float(event.y));
	if (!guiScene || event.deltaY == 0.0f) {
		return;
	}
	// One detent of a wheel is one unit, and a precise device reports the fraction it produced -
	// which is what the scene's `setWheel()` has always meant by its argument, so the float
	// travels through instead of being narrowed to a notch count first.
	guiScene->setWheel(event.deltaY, cursorPosition);
}

void GameSystem::handleTextEditingEvent(const Sph::TextEditingEvent& event)
{
	// Composition is not drawn yet. The event is real - an X11 session with an input method
	// delivers it, and `Sph::Window::supportsTextComposition()` says whether *this session* can -
	// so the pre-edit text is available the day a field wants to underline it. Until then the
	// committed text still arrives through `handleTextInputEvent`, which is what typing needs.
	(void)event;
}

void GameSystem::handleTextInputEvent(const Sph::TextEvent& event)
{
	// The backend's text event, not a key code: this is how a composed character, a dead key or
	// an IME result reaches a focused field. The payload is not NUL-terminated - `length` is
	// authoritative - so it becomes a view, and `insertText` filters what the field accepts.
	if (guiScene != nullptr && event.length > 0) {
		guiScene->handleTextInput(std::string_view(event.text, event.length));
	}
}

void GameSystem::handleWindowEvent(const Sph::WindowEvent& event)
{
	// The engine cursor only replaces the system pointer while the window is focused; losing
	// focus must give the pointer back so the desktop stays usable.
	switch (event.kind) {
		case Sph::WindowEventKind::Resized:
			// The canvas viewport fits itself to the window, so the new size is all it needs. The
			// script's `viewport` stays put: a layout written against the designed canvas must not
			// move when the player toggles fullscreen.
			if (event.size.width > 0 && event.size.height > 0) {
				windowPixels = glm::uvec2(std::uint32_t(event.size.width),
										  std::uint32_t(event.size.height));
				if (guiScene) {
					guiScene->setResolution(glm::fvec2(float(event.size.width),
													   float(event.size.height)));
				}
				if (loadingScreen) {
					loadingScreen->setPosition(glm::fvec2(0.0f),
						glm::fvec2(float(event.size.width), float(event.size.height)));
				}
				// Three renderers keep their own copy of the size, and each one clips or scales by
				// it: the GUI pass, the text pass and the swapchain. A fullscreen switch that
				// updated only one of them drew a 640x480 layout into a 1280x800 window.
				if (guiRenderer) {
					guiRenderer->setViewportSize(std::uint16_t(event.size.width),
												 std::uint16_t(event.size.height));
				}
				// Deferred: the rebuild is submitted at the next frame boundary, not from inside
				// the event handler - a swapchain cannot be replaced between recorded commands.
				swapchainResize = windowPixels;
			}
			break;
		case Sph::WindowEventKind::ScaleChanged:
			// The canvas mapping is resolution independent, so the scale does not move rects; it
			// changes how text sizes and logical-pixel metrics are resolved from here on.
			if (guiScene) {
				guiScene->setDisplayScale(
					Lotte::Gui::DpiScale { event.scale.device, event.scale.text });
			}
			break;
		case Sph::WindowEventKind::FocusGained:
			if (kaldi && guiRenderer) {
				setSystemCursorVisible(false);
			}
			break;
		case Sph::WindowEventKind::FocusLost:
			setSystemCursorVisible(true);
			break;
		default:
			break;
	}
}

void GameSystem::handleQuitEvent()
{
	// The window was closed, or `System.quit()` asked for it: leave the loop. Nothing is torn down
	// here - every destructor runs once `run()` returns, in the order the members declare, which is
	// the order the comments in the header explain.
}


void GameSystem::restoreInterfaceState()
{
	if (!kaldi) {
		return;
	}
	Lotte::CommandBuffer& commands = kaldi->resources().commands();
	commands.push({ Kld::Opcode::BindFramebuffer,
					{ .opBindFramebuffer = { Kld::DefaultFramebuffer } } });
	// The scene pass records a material cull mode; a render pass is not a state stack, so the GUI
	// task must put the fixed-function default back before its own two-triangle quads. Without
	// this reset the last scene material can cull one half of the root presentation quad, leaving
	// the window clear colour visible in a diagonal wedge.
	Kld::OpSetRasterizerState raster {};
	raster.cullMode = Kld::CullMode::NoCulling;
	raster.frontFace = kaldi->resources().conventions().frontFace(
		Kld::FrontFace::CounterClockwise);
	raster.polygonMode = Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState,
		{ .opSetRasterizerState = raster } });
	Kld::OpSetDepthStencilState depthOff {};
	depthOff.depthTestEnabled = false;
	depthOff.depthWriteEnabled = false;
	depthOff.depthCompare = Kld::CompareOp::AlwaysPass;
	depthOff.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState,
					{ .opSetDepthStencilState = depthOff } });
}

void GameSystem::ensureNestedPreview()
{
	if (nestedPanel || !kaldi || !guiScene || !guiRenderer) {
		return;
	}
	const bool iconCompute = config.getBool("Graphics", "bIconCompute", false);
	if (iconCompute) {
		const std::uint32_t iconSize = config.getUInteger("Graphics", "uIconSize", 128);
		const std::string styleName { config.getString("Graphics", "sIconStyle", "cube") };
		const Lotte::Procedural::IconStyle style = styleName == "flat"
			? Lotte::Procedural::IconStyle::Flat : Lotte::Procedural::IconStyle::Cube;
		std::shared_ptr<Sandbox::IconGpuView> icon = Sandbox::IconGpuView::create(*kaldi,
			iconSize, style);
		if (!icon || !icon->isValid()) {
			Sandbox::log("Nested icon surface: %s", icon ? icon->error().c_str()
				: "creation failed");
			return;
		}
		nestedScene = icon;
	} else {
		Sandbox::SceneView scene = Sandbox::SceneView::create(*kaldi, 320u, 200u);
		if (!scene.isValid()) {
			Sandbox::log("Nested surface: %s", scene.error().c_str());
			return;
		}
		nestedScene = std::make_shared<Sandbox::SceneView>(std::move(scene));
	}
	nestedView = std::make_shared<Sandbox::RenderSurfaceView>(nestedScene);
	if (iconCompute)
		nestedView->setAutoResize(false);
	nestedPanel = std::make_shared<Lotte::Gui::GroupBox>();
	nestedPanel->setTheme(theme.get());
	nestedPanel->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(true);
	nestedPanel->setAbsoluteLayout();
	nestedPanel->addChild(nestedView);
	nestedView->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(true);

	Sandbox::CanvasRect panel;
	panel.origin = glm::fvec2(420.0f, 296.0f);
	panel.size = glm::fvec2(320.0f, 216.0f);
	guiScene->setCanvasRect(*nestedPanel, panel);
	Sandbox::CanvasRect inner;
	inner.origin = panel.origin + glm::fvec2(8.0f, 8.0f);
	inner.size = panel.size - glm::fvec2(16.0f, 16.0f);
	guiScene->setCanvasRect(*nestedView, inner);
	guiScene->addWidget(nestedPanel);
	nestedPanel->setHidden(true);
	Sandbox::log("Nested surface ready: F3 shows the %s panel",
		iconCompute ? "GPU icon compute" : "offscreen floor");
}

void GameSystem::toggleNestedPreview()
{
	if (sceneState == SceneState::Playing) {
		return;
	}
	ensureNestedPreview();
	if (!nestedPanel) {
		return;
	}
	const bool show = nestedPanel->hidden();
	nestedPanel->setHidden(!show);
	if (show) {
		Sandbox::log("Nested surface shown: its target follows the panel rectangle");
	}
}

void GameSystem::renderNestedSurface()
{
	if (!nestedPanel || nestedPanel->hidden() || !nestedView) {
		return;
	}
	// This is a prepass: the panel's TextureView only samples the image during the GUI batch.
	if (nestedView->prepare()) {
		restoreInterfaceState();
	}
}

void GameSystem::renderRootSurface()
{
	if (!sceneView || !sceneView->isValid() || !guiRenderer || !kaldi) {
		return;
	}
	Lotte::Gfx::RenderSurface& surface = *sceneView;
	const glm::uvec2 wanted(windowPixels.x, windowPixels.y);
	if (surface.size() != wanted) {
		surface.resize(wanted);
	}
	// The level renders into its own colour and depth target; the root stage is a full-window
	// presentation of that image. It is not a widget: there is no layout, z-index or hit-testing
	// relationship between the scene and the HUD.
	surface.render();
	// A render pass in Kaldi is a state change, not a stack. Rebinding the window and switching
	// depth off here is the host's side of the RenderSurface contract; a nested SurfaceView's
	// prepass has the same requirement.
	restoreInterfaceState();

	Lotte::Gui::TexturedQuad screen;
	screen.topLeft = glm::fvec2(0.0f);
	screen.bottomRight = glm::fvec2(float(windowPixels.x), float(windowPixels.y));
	// V is flipped: the target's row 0 is its bottom edge in the HAL's clip space, while the quad's
	// top-left corner is where the window's row 0 lands.
	screen.uv[0] = glm::fvec2(0.0f, 1.0f);
	screen.uv[1] = glm::fvec2(1.0f, 0.0f);
	screen.binding.texture = surface.presentImage();
	guiRenderer->render(screen);
	// Keep the root image before every queued widget/text command; the GUI pass follows.
	guiRenderer->flush();
}

bool GameSystem::startScene(const std::string& sceneName)
{
	if (sceneState == SceneState::Loading || sceneState == SceneState::Playing)
		return false;
	if (!kaldi) {
		sceneStatus = "No graphics context; the 3D scene cannot be created.";
		showSceneStatus();
		return false;
	}
	const auto chosen = std::find_if(scenes_.begin(), scenes_.end(),
		[&sceneName](const Sandbox::GltfSceneView::SceneDescription& scene) {
			return scene.name == sceneName;
		});
	if (chosen == scenes_.end()) {
		Sandbox::log("Scene: unknown scene '%s'", sceneName.c_str());
		return false;
	}
	const Sandbox::GltfSceneView::SceneDescription scene = *chosen;
	// Starting another scene from the paused menu replaces the parked one.
	if (sceneState == SceneState::Paused)
		stopScene();
	sceneTitle_ = scene.name;
	sceneVoice_ = scene.voice;
	try {
		const std::string renderer { config.getString("Graphics", "sRenderer", "forward") };
		if (renderer != "forward") {
			Sandbox::log("Renderer '%s' requested; deferred shading is not implemented yet, using forward",
				renderer.c_str());
		}
		const std::uint32_t textureLimit = config.getUInteger("Graphics", "uTextureSize", 1024);
		Lotte::Gfx::AntialiasMode antialias = Lotte::Gfx::AntialiasMode::None;
		const std::string antialiasName { config.getString("Graphics", "sAntiAliasing", "off") };
		bool taa = false;
		if (antialiasName == "fxaa")
			antialias = Lotte::Gfx::AntialiasMode::Fxaa;
		else if (antialiasName == "smaa")
			antialias = Lotte::Gfx::AntialiasMode::Smaa;
		else if (antialiasName == "taa") {
			taa = true;
			antialias = Lotte::Gfx::AntialiasMode::None;
		} else if (antialiasName != "off" && antialiasName != "none")
			Sandbox::log("Unknown [Graphics] sAntiAliasing '%s'; using off", antialiasName.c_str());
		const bool hashedAlpha = config.getBool("Graphics", "bHashedAlpha", false);
		const bool proceduralEnabled = config.getBool("Graphics", "bProceduralMaterial", false);
		const std::uint32_t proceduralSize = config.getUInteger("Graphics", "uProceduralSize", 128);
		const std::string proceduralRecipe { config.getString("Graphics", "sProceduralRecipe",
			"wood") };
		const bool proceduralTerrain = proceduralEnabled && proceduralRecipe == "terrain";
		const bool proceduralMaterial = proceduralEnabled || proceduralTerrain;
		const bool wboit = config.getBool("Graphics", "bWboit", false);
		// `uWboitLayers`: 1 plain WBOIT, 2..3 stochastic layered WBOIT (`kWboitMaxLayers`).
		const std::uint32_t wboitLayersValue = config.getUInteger("Graphics", "uWboitLayers", 1);
		const std::uint8_t wboitLayers = static_cast<std::uint8_t>(
			std::clamp<std::uint32_t>(wboitLayersValue, 1u, Lotte::Material::kWboitMaxLayers));
		const bool dof = config.getBool("Graphics", "bDof", false);
		const bool grass = config.getBool("Graphics", "bGrass", false);
		const bool water = config.getBool("Graphics", "bWater", false) || scene.waterViewer;
		const bool motionBlur = config.getBool("Graphics", "bMotionBlur", false);
		const bool probes = config.getBool("Graphics", "bProbes", false);
		const bool fog = config.getBool("Graphics", "bFog", false);
		// `bAutoExposure`: histogram auto exposure in the HDR chain; the 1x1 state is read
		// back each frame and shown in the HUD readout (`hud_exposure`).
		const bool autoExposure = config.getBool("Graphics", "bAutoExposure", false);
		// `EXT_mesh_gpu_instancing` is honoured by default; `bInstanced=0` draws a node once at
		// its own transform, which is the A/B for a capture.
		const bool instanced = config.getBool("Graphics", "bInstanced", true);
		// `uSsaoVariant`: 0 the default spiral, 1 HBAO, 2 SAO, 3 GTAO (`SsaoVariant`).
		const std::uint32_t ssaoVariantValue = config.getUInteger("Graphics", "uSsaoVariant", 0);
		const Lotte::Gfx::SsaoVariant ssaoVariant =
			ssaoVariantValue == 1 ? Lotte::Gfx::SsaoVariant::Hbao
			: ssaoVariantValue == 2 ? Lotte::Gfx::SsaoVariant::Sao
			: ssaoVariantValue == 3 ? Lotte::Gfx::SsaoVariant::Gtao
			: Lotte::Gfx::SsaoVariant::DepthDifference;
		// `uShadowQuality`: 0 Low (512/2x2), 1 Medium (1024/3x3), 2 High (2048/5x5).
		// Medium is the default because Sponza's three long cascades need more than 512 texels each.
		const std::uint32_t shadowQualityValue = config.getUInteger("Graphics", "uShadowQuality", 1);
		const Lotte::Gfx::ShadowQualityTier shadowQuality =
			shadowQualityValue == 1 ? Lotte::Gfx::ShadowQualityTier::Medium
			: shadowQualityValue == 2 ? Lotte::Gfx::ShadowQualityTier::High
			: Lotte::Gfx::ShadowQualityTier::Low;
		// `uShadowFilter`: 0 PCF, 1 PCSS, 2 VSM.
		const std::uint32_t shadowFilterValue = config.getUInteger("Graphics", "uShadowFilter", 0);
		const Lotte::Gfx::ShadowFilterMode shadowFilter =
			shadowFilterValue == 1 ? Lotte::Gfx::ShadowFilterMode::Pcss
			: shadowFilterValue == 2 ? Lotte::Gfx::ShadowFilterMode::Vsm
			: Lotte::Gfx::ShadowFilterMode::Pcf;
		// `uProbeBounces`: diffuse probe-grid bounces; the update clamps to its ceiling.
		const std::uint32_t probeBounces = config.getUInteger("Graphics", "uProbeBounces", 2u);
		const bool lensFlare = config.getBool("Graphics", "bLensFlare", false);
		const bool hiZOcclusion = config.getBool("Graphics", "bHiZOcclusion", false);
		const bool profileEnabled = headless.profile || config.getBool("Graphics", "bProfile", false);
		Lotte::Procedural::ProceduralMaterialParams proceduralParams;
		if (proceduralRecipe == "brick")
			proceduralParams = Lotte::Procedural::proceduralParams(
				Lotte::Procedural::brickStyle(7u));
		else if (proceduralRecipe == "marble")
			proceduralParams = Lotte::Procedural::proceduralParams(
				Lotte::Procedural::marbleStyle(Lotte::Procedural::MarbleKind::White, 11u));
		else if (proceduralRecipe == "granite")
			proceduralParams = Lotte::Procedural::proceduralParams(
				Lotte::Procedural::graniteStyle(Lotte::Procedural::GraniteKind::Grey, 5u));
		else if (proceduralRecipe == "sand")
			proceduralParams = Lotte::Procedural::proceduralParamsForSand(3u);
		else if (proceduralRecipe == "snow")
			proceduralParams = Lotte::Procedural::proceduralParamsForSnow(4u);
		else if (proceduralRecipe == "water")
			proceduralParams = Lotte::Procedural::proceduralParamsForWater(6u);
		else
			proceduralParams = Lotte::Procedural::proceduralParams(
				Lotte::Procedural::woodStyle(Lotte::Procedural::WoodSpecies::Oak, 7u));
		if (scene.bsp) {
			// A BSP level (`Plugins/Bsp`): the plugin parses and culls it, `Sandbox::BspScene`
			// draws it. None of the glTF-side settings apply - there is no glTF document to read,
			// and the level loads synchronously, so the loading cover is gone on the next frame.
			sceneView = Sandbox::BspScene::create(*kaldi, iosys, scene.bspPath, scene.bspRoot,
				std::uint16_t(windowPixels.x), std::uint16_t(windowPixels.y));
		} else if (scene.jkl) {
			// A Sith-engine 3D sector-portal level (`Plugins/Jkl`, `Sandbox/JklScene`).
			sceneView = Sandbox::JklScene::create(*kaldi, iosys, scene.jklArchive, scene.jklEntry,
				scene.jklResourceArchives,
				std::uint16_t(windowPixels.x), std::uint16_t(windowPixels.y));
		} else if (scene.build) {
			// A Build Engine 2.5D sector-portal level (`Plugins/Build`, `Sandbox/BuildScene`).
			sceneView = Sandbox::BuildScene::create(*kaldi, iosys, scene.buildPath, scene.buildRoot,
				std::uint16_t(windowPixels.x), std::uint16_t(windowPixels.y));
		} else if (scene.daggerfall) {
			// Daggerfall `WOODS.WLD` streaming 2D cell-grid world (`Plugins/Daggerfall`).
			sceneView = Sandbox::DaggerfallScene::create(*kaldi, iosys, scene.daggerfallRoot,
				std::uint16_t(windowPixels.x), std::uint16_t(windowPixels.y));
		} else {
			sceneView = Sandbox::GltfSceneView::create(*kaldi, iosys,
				std::uint16_t(windowPixels.x), std::uint16_t(windowPixels.y), textureLimit, scene,
				antialias, hashedAlpha, taa, proceduralMaterial, proceduralSize, proceduralParams,
				proceduralTerrain, wboit, dof, grass, water, motionBlur, probes, fog, instanced,
				ssaoVariant, wboitLayers, shadowQuality, shadowFilter, probeBounces, lensFlare,
				autoExposure, hiZOcclusion, profileEnabled);
		}
	} catch (const std::exception& error) {
		Sandbox::log("Scene creation threw: %s", error.what());
		sceneStatus = std::string("Cannot create the 3D scene: ") + error.what();
		showSceneStatus();
		return false;
	}
	if (!sceneView || !sceneView->isValid()) {
		const std::string reason = sceneView ? sceneView->error() : "the scene view is null";
		sceneStatus = "Cannot create the 3D scene: " + reason;
		showSceneStatus();
		Sandbox::log("Scene: %s", reason.c_str());
		sceneView.reset();
		return false;
	}
	{
		Lotte::Gfx::ScreenSpaceDisplacementSettings ssd;
		ssd.enabled = config.getBool("Graphics", "bScreenSpaceDisplacement", false)
			|| headless.screenSpaceDisplacement;
		const float configScale = static_cast<float>(
			config.getFloat("Graphics", "fScreenSpaceDisplacementScale", 0.015f));
		ssd.scale = headless.screenSpaceDisplacementScale > 0.0f
			? headless.screenSpaceDisplacementScale
			: std::max(configScale, 0.0f);
		sceneView->setScreenSpaceDisplacement(ssd);
	}
	sceneState = SceneState::Loading;
	if (window)
		window->setCursorVisible(false);
	showLoadingScreen();
	if (nestedPanel)
		nestedPanel->setHidden(true);
	Sandbox::log("Scene: loading '%s'%s", sceneTitle_.c_str(),
		scene.bsp ? " (BSP level)"
		: (scene.jkl ? " (JKL sector/portal level)"
		: (scene.build ? " (Build 2.5D sector/portal level)"
		: (scene.daggerfall ? " (Daggerfall 2D cell-grid world)" : " through the asset runtime"))));
	return true;
}

void GameSystem::pauseScene()
{
	if (sceneState != SceneState::Playing || !sceneView)
		return;
	sceneState = SceneState::Paused;
	if (window) {
		window->setRelativePointerMode(false);
		window->setCursorVisible(true);
	}
	levelForward = levelBack = levelLeft = levelRight = levelUp = levelDown = levelFast = false;
	// The status line belongs to the game view; hide it while the menu is up.
	sampleLayout.clear();
	textRendered = false;
	Sandbox::log("Scene: paused (Esc)");
}

bool GameSystem::resumeScene()
{
	if (sceneState == SceneState::Playing && sceneView)
		return true;
	if (sceneState != SceneState::Paused || !sceneView || !sceneView->isValid())
		return false;
	sceneState = SceneState::Playing;
	if (window) {
		window->setRelativePointerMode(true);
		window->setCursorVisible(false);
	}
	if (nestedPanel)
		nestedPanel->setHidden(true);
	sceneStatus = sceneTitle_ + " - WASD move, Q/E down/up, mouse looks, Esc menu";
	showSceneStatus();
	Sandbox::log("Scene: resumed '%s'", sceneTitle_.c_str());
	return true;
}

void GameSystem::showLoadingScreen()
{
	if (!guiScene || loadingScreen)
		return;
	loadingScreen = std::make_shared<Lotte::Gui::LoadingScreen>();
	loadingScreen->setTitle(sceneTitle_);
	loadingScreen->setStatus("Opening asset archives...");
	loadingScreen->setDetail("CPU and GPU budgets are being accounted");
	loadingScreen->setTheme(theme.get());
	loadingScreen->setPosition(glm::fvec2(0.0f),
		glm::fvec2(float(windowPixels.x), float(windowPixels.y)));
	guiScene->addWidget(loadingScreen);
	loadingScreen->setTextPainter(guiScene->textPainter());
	loadingScreen->setTextMeasurer(guiScene->textMeasurer());
	guiScene->setLoadingOverlay(loadingScreen.get(), true);
}

void GameSystem::hideLoadingScreen()
{
	if (loadingScreen && guiScene) {
		guiScene->setLoadingOverlay(loadingScreen.get(), false);
		guiScene->removeWidget(loadingScreen.get());
	}
	loadingScreen.reset();
}

void GameSystem::updateLoadingScreen()
{
	if (!loadingScreen || !sceneView)
		return;
	const Sandbox::GltfSceneView::Progress& progress = sceneView->progress();
	loadingScreen->setProgress(progress.fraction);
	loadingScreen->setStatus(progress.stage);
	loadingScreen->setDetail(progress.detail);
}

void GameSystem::stopScene()
{
	if (window) {
		window->setRelativePointerMode(false);
		window->setCursorVisible(true);
	}
	hideLoadingScreen();
	sceneView.reset();
	sceneState = SceneState::None;
	sceneStatus.clear();
	levelForward = levelBack = levelLeft = levelRight = levelUp = levelDown = levelFast = false;
	// The rich text block the status line used is the shell's, so clearing it is too.
	sampleLayout.clear();
	fpsLayout_.clear();
	textRendered = false;
}

void GameSystem::rebuildFpsLayout()
{
	fpsLayoutPixels_ = windowPixels;
	fpsLayoutDirty_ = false;
	if (!textRenderer || !fontRepository || !fontReady)
		return;
	const std::string number = std::to_string(
		static_cast<int>(std::lround(std::max(fpsDisplay_, 0.0f))));
	std::string text = localization.contains("hud_fps")
		? localization.format("hud_fps", { { "fps", number } })
		: number + " FPS";
	// The auto-exposure readout (bAutoExposure): the 1x1 state the chain read back through
	// `HdrChain::recordExposureReadback`, decoded by `decodeExposureReadback` - EV100 and the
	// exposure multiplier a camera would report.
	if (sceneView) {
		const Lotte::Gfx::ExposureState state = sceneView->exposureState();
		if (state.valid) {
			char evBuffer[32] = {};
			char exposureBuffer[32] = {};
			std::snprintf(evBuffer, sizeof(evBuffer), "%.2f", state.ev100);
			std::snprintf(exposureBuffer, sizeof(exposureBuffer), "%.3f", state.exposure);
			text += '\n';
			text += localization.contains("hud_exposure")
				? localization.format("hud_exposure", { { "ev", evBuffer },
					{ "exposure", exposureBuffer } })
				: std::string("EV100 ") + evBuffer + "  exposure " + exposureBuffer;
		}
	}
	Lotte::Text::TextRun run;
	run.text = Lotte::Text::decodeUtf8(text);
	run.attributes.familyName = "Vinque";
	run.attributes.size = 18.0f;
	run.attributes.colour = Lotte::Text::Colour(1.0f, 0.86f, 0.42f, 1.0f);
	Lotte::Text::TextLayoutOptions options;
	fpsLayout_ = Lotte::Text::layoutRuns({ run },
		[this](const std::string& family, Lotte::Text::FontWeight weight) {
			return fontRepository->faceFor(family, weight);
		},
		options);
	const Lotte::Text::TextBounds bounds = fpsLayout_.bounds();
	if (bounds.empty)
		return;
	const float margin = 16.0f;
	fpsLayout_.translate(glm::fvec2(float(windowPixels.x) - margin - bounds.max.x,
		margin - bounds.min.y));
}

void GameSystem::showSceneStatus()
{
	if (sceneStatus.empty() || !fontReady)
		return;
	Sandbox::RichTextRequest request;
	request.mml = sceneStatus;
	request.origin = glm::fvec2(24.0f, 44.0f);
	request.scale = 1.0f;
	try {
		setRichText(request);
	} catch (const std::exception& error) {
		// A machine without a font still flies the scene; the status line is the only casualty.
		Sandbox::log("Scene status text disabled: %s", error.what());
	}
}
