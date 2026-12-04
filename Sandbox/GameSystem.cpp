#include "GameSystem.hpp"
#include "Headless.hpp"
#include <Elvavena/Io/ElvStreamBuffer.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteScrollBar.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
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
#include <Lotte/Text/LteMml.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <Lotte/Text/LteRichText.hpp>
#include <Lotte/Text/LteUtf.hpp>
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
#include "JS/JsCore.hpp"
#include "JS/Wrappers/Audio/JsAudioPlayer.hpp"
#include "JS/Wrappers/Audio/JsSound.hpp"
#include "JS/Wrappers/GUI/JsGuiCheckBox.hpp"
#include "JS/Wrappers/GUI/JsGuiComboBox.hpp"
#include "JS/Wrappers/GUI/JsGuiMenuBar.hpp"
#include "JS/Wrappers/GUI/JsGuiSplitter.hpp"
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include "JS/Wrappers/GUI/JsGuiLabel.hpp"
#include "JS/Wrappers/GUI/JsGuiLayout.hpp"
#include "JS/Wrappers/GUI/JsGuiSlider.hpp"
#include "JS/Wrappers/GUI/JsGuiTextInput.hpp"
#include "JS/Wrappers/GUI/JsGuiWrappers.hpp"
#include "JS/Wrappers/Io/JsIO.hpp"
#include "JS/Wrappers/Localization/JsLocalization.hpp"
#include "JS/Wrappers/System/JsSystem.hpp"

namespace {

/**
 * @brief Maps an SDL key symbol to the GUI's editing vocabulary.
 * @param symbol SDL keycode.
 * @return The matching key, or `std::nullopt` for a key the GUI does not name.
 *
 * Only the editing subset is translated; a printable character never arrives through a key
 * code, because a key code cannot carry a composed character (that is what `SDL_TEXTINPUT`
 * and @ref Lotte::Gui::TextInput::insertText are for).
 */
std::optional<Lotte::Gui::KeyCode> guiKeyCodeOf(SDL_Keycode symbol)
{
	switch (symbol) {
	case SDLK_BACKSPACE: return Lotte::Gui::KeyCode::Backspace;
	case SDLK_DELETE: return Lotte::Gui::KeyCode::Delete;
	case SDLK_LEFT: return Lotte::Gui::KeyCode::Left;
	case SDLK_RIGHT: return Lotte::Gui::KeyCode::Right;
	case SDLK_UP: return Lotte::Gui::KeyCode::Up;
	case SDLK_DOWN: return Lotte::Gui::KeyCode::Down;
	case SDLK_HOME: return Lotte::Gui::KeyCode::Home;
	case SDLK_END: return Lotte::Gui::KeyCode::End;
	case SDLK_PAGEUP: return Lotte::Gui::KeyCode::PageUp;
	case SDLK_PAGEDOWN: return Lotte::Gui::KeyCode::PageDown;
	case SDLK_RETURN:
	case SDLK_KP_ENTER: return Lotte::Gui::KeyCode::Enter;
	case SDLK_TAB: return Lotte::Gui::KeyCode::Tab;
	case SDLK_ESCAPE: return Lotte::Gui::KeyCode::Escape;
	case SDLK_F10: return Lotte::Gui::KeyCode::F10;
	default: return std::nullopt;
	}
}

/**
 * @brief The printable key a chord used, as a code point; `0` for keys a chord does not need.
 *
 * A text field owns Control+A/C/X/V, and a Control chord produces no `SDL_TEXTINPUT`, so the
 * letter has to come from the key event. SDL's symbols for letters and digits are their ASCII
 * values, and SDL reports a letter unshifted, so `Control+Shift+C` is the same chord as
 * `Control+C`.
 */
char32_t guiCharacterOf(SDL_Keycode symbol)
{
	// SDL reports a letter as its unshifted symbol, so `Control+Shift+C` still arrives as `SDLK_c`.
	if (symbol >= SDLK_a && symbol <= SDLK_z) {
		return char32_t(symbol);
	}
	if (symbol >= SDLK_0 && symbol <= SDLK_9) {
		return char32_t(symbol);
	}
	return 0;
}

/**
 * @brief Translates SDL's modifier mask into the GUI's bitmask.
 * @param modifiers `SDL_Keymod` value of the event.
 */
Lotte::Gui::KeyModifiers guiKeyModifiersOf(Uint16 modifiers)
{
	Lotte::Gui::KeyModifiers result = 0;
	if ((modifiers & KMOD_SHIFT) != 0) {
		result |= static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Shift);
	}
	if ((modifiers & KMOD_CTRL) != 0) {
		result |= static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Control);
	}
	if ((modifiers & KMOD_ALT) != 0) {
		result |= static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Alt);
	}
	if ((modifiers & KMOD_GUI) != 0) {
		result |= static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Super);
	}
	return result;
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

/** @brief Maps SDLK_1..SDLK_9 to an anchor, or @c std::nullopt for any other key. */
std::optional<Lotte::Gui::CursorAnchor> anchorForNumberKey(SDL_Keycode key)
{
	if (key < SDLK_1 || key > SDLK_9) {
		return std::nullopt;
	}
	return numberKeyAnchors[key - SDLK_1];
}

/**
 * @brief Asks the main loop to stop without tearing SDL down first.
 *
 * `SDL_Quit()` destroys the event subsystem while `AppSystem::run()` is still polling
 * it: the loop would never see a quit event and would keep spinning on a dead SDL (and
 * the configuration would never be written). Posting `SDL_QUIT` is what the window
 * manager's close button does, and the loop already treats it as "stop".
 */
void postQuitEvent()
{
	SDL_Event quitEvent {};
	quitEvent.type = SDL_QUIT;
	SDL_PushEvent(&quitEvent);
}

/** @brief Routes a backend's shader-cache diagnostics into the SDL log. */
void logShaderCacheMessage(void*, const char* message)
{
	SDL_Log("[shadercache] %s", message != nullptr ? message : "");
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
				config.getBool("Video","bFullscreen", false) ? SDL_WINDOW_FULLSCREEN : 0), iosys(iosys), config(config),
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
				SDL_Log("Headless: no steps (%s)", error.c_str());
			} else {
				SDL_Log("Headless: %zu step(s) from %s", headlessSteps.size(),
						headless.stepsPath.c_str());
			}
		}
		// A run with no steps still has to end: an empty list makes the first tick quit, which is
		// exactly "load the script, prove it booted, exit".
	}
	auto samplerate = config.getUInteger("Audio","uSamplerate",48000);
	auto channels = config.getUInteger("Audio","uChannels",2);
	auto bufferSize = config.getUInteger("Audio","uBufferSize",4096);
	sdlDriver = std::make_unique<Haruka_SDL_Driver>(
		samplerate,
		channels,
		bufferSize
		);
	mixer = Elv::Util::pmr_make_shared<Hrk::Mixer>(std::pmr::get_default_resource(),
		Hrk::ChannelCount(channels), Hrk::InterleavingType::INTERLEAVED, Hrk::SampleRate(samplerate), Hrk::FrameCount(bufferSize)
		);
	soundPlayer = Elv::Util::pmr_make_shared<Hrk::SoundPlayer>(std::pmr::get_default_resource(),
		*mixer);
	sdlDriver->setPlayable(mixer);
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
		options.scale = guiScene->viewport()->scale();
		const Lotte::Text::TextLayout layout = Lotte::Text::layoutRuns(runs,
			[this](const std::string& family, Lotte::Text::FontWeight weight) {
				return fontRepository->faceFor(family, weight);
			},
			options);
		const Lotte::Text::TextBounds bounds = layout.bounds();
		return glm::fvec2(bounds.width(), bounds.height());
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
				SDL_Log("Localization '%s' unreadable: %s", fullpath, error.what());
				return;
			}
			if (!device || !device->isValid()) {
				return;
			}
			const Sandbox::LocalizationParseResult parsed =
				Sandbox::parseLocalizationYaml(device->readAllAsString<char>());
			for (const std::string& problem : parsed.problems) {
				SDL_Log("Localization '%s': %s", fullpath, problem.c_str());
			}
			if (parsed.ok) {
				localization.merge(parsed.table);
				++files;
			}
		});
	SDL_Log("Localization '%s': %zu key(s) from %zu file(s)", language.c_str(),
			localization.size(), files);
}

void GameSystem::startGraphics()
{
	Lotte::Gfx::KaldiContextSettings settings;
	settings.backendLibrary =
		// The default is the GL backend rather than Vulkan: it is the one that runs on Mesa's
		// software rasteriser without a driver-specific setup, which is what a playground (and a
		// headless capture) wants first. A config.ini can still name any backend soname.
		std::string(config.getString("Graphics", "sBackendLibrary", "libKaldiGL.so"));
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
		SDL_Log("Kaldi HAL %s via %s (%s), clip-space y %s, clearing to 0x%08X every frame",
			kaldi->halVersionName().c_str(), kaldi->rendererName().data(),
			kaldi->backendVersion().data(),
			clipSpaceAxisName(kaldi->resources().conventions().yAxis()),
			static_cast<unsigned>(packedColor));
		SDL_Log("[shadercache] backend artefact store: %s",
			kaldi->hasShaderCache() ? "attached" : "not available");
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
			guiScene->setViewport(std::make_shared<Lotte::Gui::GuiViewport>(
				viewportSettings, glm::fvec2(float(width), float(height))));
		}
		loadFont();
		logEmbeddedShaders();
		loadCursors();
		// Pipeline creation, texture creation and the initial texture uploads are
		// all recorded; hand them to the backend before the first frame.
		const Kld::HalStatus status = kaldi->submit();
		if (!status.ok()) {
			SDL_Log("Graphics upload failed (%d): %s", static_cast<int>(status.code),
				status.message != nullptr ? status.message : "(no message)");
		}
		// The engine draws its own cursor now, so the window system's pointer must
		// not overlap it. It comes back when the window loses focus (see
		// handleWindowEvent) and when the system shuts down.
		SDL_ShowCursor(SDL_DISABLE);
		// Text events are what a focused `Lotte::Gui::TextInput` inserts: SDL only delivers
		// `SDL_TEXTINPUT` while this is on (and it composes for dead keys and IMEs).
		SDL_StartTextInput();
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
		SDL_Log("Graphics disabled: %s", error.what());
		// A missing backend is the one failure that produces a blank window while the audio half
		// keeps working, so the line names the two things that actually fix it rather than leaving
		// a user staring at a clear colour.
		SDL_Log("Graphics disabled: the window will stay blank; check [Graphics] sBackendLibrary "
				"and that its soname is on LD_LIBRARY_PATH (the backend is dlopen'ed by name)");
	}
}

GameSystem::~GameSystem()
{
	SDL_ShowCursor(SDL_ENABLE);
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
		AudioLock lock(sdlDriver.get());
		soundPlayer->stopAll();
	}
	guiScene.reset();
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
	SDL_Log("[shaders] %zu module(s) embedded at build time by %s", shaders.size(),
			Lotte::Gfx::embeddedShaderToolchainTag().data());
	for (const Lotte::Gfx::EmbeddedShader& shader : shaders) {
		SDL_Log("[shaders]   %-18s %-9s %5zu bytes (%s)", shader.name,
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
		SDL_Log("Font '%s': %zu stored glyphs, %u px tiles", face->familyName.c_str(),
				face->glyphs.size(), face->storedBitmapSize());
	} catch (const std::exception& error) {
		textRenderer.reset();
		fontRepository.reset();
		fontReady = false;
		SDL_Log("Text disabled: %s", error.what());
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
	SDL_Log("Text: %zu glyphs from %zu runs", sampleLayout.glyphs.size(),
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
			SDL_Log("Could not open cursor image '%s': %s", path.c_str(), error.what());
			continue;
		}
		if (!file || !file->isValid()) {
			SDL_Log("Could not open cursor image: %s", path.c_str());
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
			SDL_Log("Cursor '%s' %ux%u, anchor %s, hotspot (%.1f, %.1f)", path.c_str(),
				unsigned(entry.texture->width()), unsigned(entry.texture->height()),
				Lotte::Gui::cursorAnchorName(metadata.anchor), hotspot.x, hotspot.y);
			cursors.push_back(std::move(entry));
		} catch (const std::exception& error) {
			SDL_Log("Could not load cursor '%s': %s", path.c_str(), error.what());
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
	SDL_Log("Cursor '%s': anchor %s, hotspot (%.1f, %.1f)", entry.path.c_str(),
		Lotte::Gui::cursorAnchorName(anchor), hotspot.x, hotspot.y);
}

void GameSystem::initialize()
{
	// SDL audio devices start paused: without this the callback never runs, so a
	// module the script inserts into the mixer is never pulled.
	sdlDriver->pause(false);
	// The captions come first: the script reads them the moment it runs, and they need
	// neither a GPU nor a font.
	loadLocalization();
	// The theme comes next: the script's `GUI.Button`s are dressed through it, and the
	// scene has to know the atlases before the first widget asks for a skin.
	startTheme();
	startScript();
}

void GameSystem::startTheme()
{
	if (!guiScene) {
		SDL_Log("Theme skipped: graphics is disabled");
		return;
	}
	const std::string text = Sandbox::readVirtualFile(iosys, "gfx/theme_000.json");
	if (text.empty()) {
		SDL_Log("Theme skipped: gfx/theme_000.json is not readable");
		return;
	}
	const Sandbox::ThemeParseResult parsed = Sandbox::parseThemeJson(text);
	for (const std::string& problem : parsed.problems) {
		SDL_Log("Theme: %s", problem.c_str());
	}
	if (!parsed.ok) {
		return;
	}
	std::size_t uploaded = 0;
	for (const Lotte::Gui::ThemeAtlasDefinition& atlas : parsed.definition.atlases) {
		if (atlas.source != Lotte::Gui::ThemeAtlasSource::Procedural) {
			// File atlases need an upload path of their own; the demo document only uses
			// the generated one, so this is a log line rather than a failure.
			SDL_Log("Theme atlas '%s': file source '%s' is not uploaded yet",
					atlas.alias.c_str(), atlas.path.c_str());
			continue;
		}
		const Lotte::Procedural::GuiAtlas built =
			Lotte::Procedural::buildGuiAtlas(Sandbox::atlasSettingsFor(atlas));
		if (built.image.getDimensions().width == 0 || built.image.getDimensions().height == 0) {
			SDL_Log("Theme atlas '%s': the generator produced no image", atlas.alias.c_str());
			continue;
		}
		if (guiScene->addAtlas(atlas.alias, built.image, &built)) ++uploaded;
		SDL_Log("Theme atlas '%s': %ux%u", atlas.alias.c_str(),
				built.image.getDimensions().width, built.image.getDimensions().height);
	}
	// The scene owns the atlases and answers the alias/part questions; the theme is a
	// thin layer over the parsed document that resolves those answers into skins.
	theme = std::make_unique<Lotte::Gui::DefinitionTheme>(
		parsed.definition, [this](std::string_view alias) { return guiScene->resolveAtlas(alias); });
	guiScene->setTheme(theme.get());
	SDL_Log("Theme '%s': %zu atlas(es) uploaded", std::string(theme->name()).c_str(), uploaded);
}

void GameSystem::startScript()
{
	scriptHost = std::make_unique<Sandbox::ScriptHost>(iosys, mixer);
	scriptHost->audio = sdlDriver.get();
	scriptHost->gui = guiScene.get();
	scriptHost->theme = theme.get();
	scriptHost->viewport = glm::uvec2(std::uint32_t(width), std::uint32_t(height));
	scriptHost->localization = &localization;
	scriptHost->soundPlayer = soundPlayer.get();
	scriptHost->config = &config;
	scriptHost->requestQuit = [] { postQuitEvent(); };
	// The window is the application's, not the script's: the host gets the one operation a
	// settings screen needs and nothing else. SDL delivers a size-changed event afterwards, which
	// `handleWindowEvent()` turns into a new GUI resolution - the canvas viewport then re-fits.
	scriptHost->setFullscreen = [](bool fullscreen) {
		// Stored, not applied: a live mode switch changes the window's swapchain, and the backend's
		// rebuilt one still renders into the old extent - the picture is a quarter of the UI in the
		// corner. The setting is read when the window is created, which is what the settings screen
		// tells the player. The swapchain-recovery code below stays: a real resize from the window
		// manager reports `SwapchainLost` and has to be answered the same way.
		SDL_Log("Fullscreen %s: applies the next time the game starts",
				fullscreen ? "on" : "off");
	};
	scriptHost->setRichText = [this](const Sandbox::RichTextRequest& request) {
		setRichText(request);
	};
	installLabelLayout();

	jsCore = std::make_unique<JS::Core>(iosys);
	jsCore->insertModule("CONFIG", [this](JSContext& ctx, JS::RootedObject& obj) {
	for( auto it = std::begin(config) ; it != std::end(config) ; ++it ) {
		JS::RootedObject section(&ctx, JS_NewPlainObject(&ctx));
		for( auto zt = std::begin(it->second) ; zt != std::end(it->second) ; ++zt ) {
			switch (zt->second.type) {
				case Euph::Conf::ConfigurationElementType::CONF_BOOL: {
					JS::RootedValue rootedBool(&ctx, zt->second.storage.b ? JS::TrueValue() : JS::FalseValue() );
					JS_DefineProperty(&ctx, section, zt->first.c_str(), rootedBool, JSPROP_READONLY | JSPROP_ENUMERATE);
					break; }
				case Euph::Conf::ConfigurationElementType::CONF_FLOAT: {
					JS::RootedValue rootedFloat(&ctx, JS_NumberValue(zt->second.storage.f) );
					JS_DefineProperty(&ctx, section, zt->first.c_str(), rootedFloat, JSPROP_READONLY | JSPROP_ENUMERATE );
					break;  }
				case Euph::Conf::ConfigurationElementType::CONF_INT: {
					JS::RootedValue rootedInt(&ctx, JS_NumberValue(zt->second.storage.i) );
					JS_DefineProperty(&ctx, section, zt->first.c_str(), rootedInt, JSPROP_READONLY | JSPROP_ENUMERATE );
					break; }
				case Euph::Conf::ConfigurationElementType::CONF_UINT: {
					JS::RootedValue rootedUint(&ctx, JS_NumberValue(zt->second.storage.u) );
					JS_DefineProperty(&ctx, section, zt->first.c_str(), rootedUint, JSPROP_READONLY  | JSPROP_ENUMERATE);
					break; }
				case Euph::Conf::ConfigurationElementType::CONF_STRING: {
					auto strview = zt->second.storage.s.asStringView();
					JS::UTF8Chars uChars( strview.data(), strview.size() );
					JS::RootedString rootedString(&ctx, JS_NewStringCopyUTF8N(&ctx, uChars) );
					JS_DefineProperty(&ctx, section, zt->first.c_str(), rootedString, JSPROP_READONLY | JSPROP_ENUMERATE );
					break; }
				default: break;
			}
		}
		JS_DefineProperty(&ctx,obj, it->first.c_str(), section, JSPROP_READONLY | JSPROP_ENUMERATE);
	}
	});
	jsCore->insertModule("System", [this](JSContext& ctx, JS::RootedObject& obj) {
		JS::RegisterSystemClasses(&ctx, obj, *scriptHost);
	});
	jsCore->insertModule("Audio", [this](JSContext& ctx, JS::RootedObject& obj) {
		JS::RegisterAudioPlayerClasses(&ctx, obj, *scriptHost);
		JS::RegisterAudioSoundClass(&ctx, obj, *scriptHost);
	});
	jsCore->insertModule("GUI", [this](JSContext& ctx, JS::RootedObject& obj) {
		JS::RegisterGuiClasses(&ctx, obj, *scriptHost);
		JS::RegisterGuiSliderClass(&ctx, obj, *scriptHost);
		JS::RegisterGuiLabelClass(&ctx, obj, *scriptHost);
		JS::RegisterGuiLayoutClass(&ctx, obj, *scriptHost);
		// The first script-visible Lotte control: it exercises the widget renderer, the
		// scene's TextPainter bridge and the SDL key/text routing at once.
		JS::RegisterGuiTextInputClass(&ctx, obj, *scriptHost);
		JS::RegisterGuiCheckBoxClass(&ctx, obj, *scriptHost);
		JS::RegisterGuiComboBoxClass(&ctx, obj, *scriptHost);
		JS::RegisterGuiMenuBarClass(&ctx, obj, *scriptHost);
		JS::RegisterGuiSplitterClass(&ctx, obj, *scriptHost);
	});
	jsCore->insertModule("IO", [this](JSContext& ctx, JS::RootedObject& obj) {
		JS::CreateIOClasses(&ctx, obj, *scriptHost);
	});
	jsCore->insertModule("Localization", [this](JSContext& ctx, JS::RootedObject& obj) {
		JS::RegisterLocalizationModule(&ctx, obj, *scriptHost);
	});

	try {
		// `run()` executes `main.js` once. The script declares the scene and
		// returns; its callbacks stay rooted in the context and are invoked from the
		// event handlers, so nothing has to poll JavaScript per frame.
		jsCore->run();
	} catch (const std::exception& error) {
		SDL_Log("Script failed: %s", error.what());
	}

	if (kaldi) {
		// Textures the script created recorded their create/upload commands; hand
		// them to the backend before the first frame opens a render pass.
		const Kld::HalStatus status = kaldi->submit();
		if (!status.ok()) {
			SDL_Log("Script upload failed (%d): %s", static_cast<int>(status.code),
				status.message != nullptr ? status.message : "(no message)");
		}
	}
	SDL_Log("Script ready: %zu button(s)", guiScene ? guiScene->buttonCount() : std::size_t(0));
}

void GameSystem::updateLogic()
{
	// A one-shot voice stops itself when its buffer runs out; somebody has to take it
	// out of the mixer, and that somebody is the frame thread.
	if (soundPlayer) {
		AudioLock lock(sdlDriver.get());
		soundPlayer->update();
	}
	// The sandbox runs its logic at a fixed 60 Hz tick; a text field's caret blink is the only
	// widget animation that consumes it today.
	if (guiScene) {
		guiScene->update(1.0f / 60.0f);
	}
	// One scripted step per tick: the scheduler is the frame clock, so a step can never overtake
	// the frame that is supposed to show its effect.
	if (headless.enabled) {
		advanceHeadless();
	}
}

void GameSystem::advanceHeadless()
{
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
	while (headlessCursor < headlessSteps.size()) {
		const Sandbox::HeadlessStep& step = headlessSteps[headlessCursor++];
		switch (step.kind) {
			case Sandbox::HeadlessStep::Kind::Move: {
				SDL_MouseMotionEvent motion{};
				motion.type = SDL_MOUSEMOTION;
				motion.x = int(step.point.x);
				motion.y = int(step.point.y);
				handleMouseMotionEvent(motion);
				return;
			}
			case Sandbox::HeadlessStep::Kind::Click: {
				SDL_MouseButtonEvent press{};
				press.type = SDL_MOUSEBUTTONDOWN;
				press.button = SDL_BUTTON_LEFT;
				press.clicks = 1;
				press.x = int(step.point.x);
				press.y = int(step.point.y);
				handleMouseButtonEvent(press);
				press.type = SDL_MOUSEBUTTONUP;
				handleMouseButtonEvent(press);
				return;
			}
			case Sandbox::HeadlessStep::Kind::Drag: {
				// A drag is a press, motion and a release. The motions are real events because a
				// divider or a slider updates on motion, not on the press: one jump to the end would
				// exercise the final state but never the gesture in between.
				SDL_MouseButtonEvent event{};
				event.type = SDL_MOUSEBUTTONDOWN;
				event.button = SDL_BUTTON_LEFT;
				event.clicks = 1;
				event.x = int(step.point.x);
				event.y = int(step.point.y);
				handleMouseButtonEvent(event);
				constexpr int Segments = 8;
				for (int segment = 1; segment <= Segments; ++segment) {
					SDL_MouseMotionEvent motion{};
					motion.type = SDL_MOUSEMOTION;
					const float t = float(segment) / float(Segments);
					motion.x = int(step.point.x + (step.endPoint.x - step.point.x) * t);
					motion.y = int(step.point.y + (step.endPoint.y - step.point.y) * t);
					handleMouseMotionEvent(motion);
				}
				event.type = SDL_MOUSEBUTTONUP;
				event.x = int(step.endPoint.x);
				event.y = int(step.endPoint.y);
				handleMouseButtonEvent(event);
				return;
			}
			case Sandbox::HeadlessStep::Kind::Key:
				if (guiScene && !step.text.empty()) {
					guiScene->handleTextInput(step.text);
				}
				return;
			case Sandbox::HeadlessStep::Kind::Press: {
				// A key *code*, for the things typed text cannot say: Tab moves the focus chain, Enter and
				// Space activate, and Escape closes. Same path a real keyboard event takes.
				const Lotte::Gui::KeyEvent event = Sandbox::keyEventFromName(step.text);
				if (guiScene && (event.code != Lotte::Gui::KeyCode::Unknown || event.character != 0)) {
					guiScene->handleKeyEvent(event);
				}
				return;
			}
			case Sandbox::HeadlessStep::Kind::Wait:
				headlessWait = step.frames;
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
		}
	}
	// Out of steps: the run is over. `_Exit` rather than `postQuitEvent()` because the teardown of
	// this application still trips a glibc arena check on some runs (`corrupted double-linked
	// list`) *after* every artefact has been written - and a harness that reports failure after
	// doing its job is worse than one that leaves the last destructor to the operating system.
	SDL_Log("Headless: %zu step(s) done", headlessSteps.size());
	std::cout.flush();
	std::_Exit(0);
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
					} else if (dynamic_cast<const Lotte::Gui::ToolTip*>(&node) != nullptr) {
						entry["type"] = "tooltip";
					} else if (dynamic_cast<const Lotte::Gui::ScrollBar*>(&node) != nullptr) {
						entry["type"] = "scrollbar";
					} else if (dynamic_cast<const Lotte::Gui::Slider*>(&node) != nullptr) {
						entry["type"] = "slider";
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
					}
					if (const auto* checkBox = dynamic_cast<const Lotte::Gui::CheckBox*>(&node)) {
						entry["checked"] = checkBox->isChecked();
						entry["text"] = checkBox->captionText();
					}
					if (const auto* input = dynamic_cast<const Lotte::Gui::TextInput*>(&node)) {
						entry["text"] = input->text();
						entry["focused"] = input->hasFocus();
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
	std::ofstream stream(path, std::ios::binary);
	if (!stream.is_open()) {
		SDL_Log("Headless: cannot write '%s'", path.c_str());
		return;
	}
	stream << describeGuiState() << std::endl;
	SDL_Log("Headless: wrote %s", path.c_str());
}

void GameSystem::captureFrame(const std::string& name)
{
	const std::string path = headless.outDir + "/" + name + ".png";
	std::string error;
	if (Sandbox::captureWindowPng(window.get(), path, error)) {
		SDL_Log("Headless: wrote %s", path.c_str());
	} else {
		SDL_Log("Headless: no frame '%s': %s", path.c_str(), error.c_str());
	}
}

void GameSystem::render()
{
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
			bool recorded = textRenderer->prepare(sampleLayout);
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
						SDL_Log("Text upload failed (%d): %s", static_cast<int>(upload.code),
								upload.message != nullptr ? upload.message : "(no message)");
					}
					textRenderer.reset();
					fontRepository.reset();
					fontReady = false;
					sampleLayout.clear();
				}
			}
		} catch (const std::exception& error) {
			SDL_Log("Text disabled: %s", error.what());
			textRenderer.reset();
			fontRepository.reset();
			fontReady = false;
			sampleLayout.clear();
		}
	}
	// A resize or a mode switch asked for a new swapchain; build it before this frame records into
	// the old one.
	if (swapchainResize.x > 0u && swapchainResize.y > 0u) {
		const Kld::HalStatus rebuilt = kaldi->resizeSwapchain(
			std::uint16_t(swapchainResize.x), std::uint16_t(swapchainResize.y));
		SDL_Log("Swapchain rebuilt for %ux%u: %s", swapchainResize.x, swapchainResize.y,
				rebuilt.ok() ? "ok" : (rebuilt.message != nullptr ? rebuilt.message : "failed"));
		swapchainResize = glm::uvec2(0u);
	}
	const Kld::HalStatus beginStatus = kaldi->beginFrame();
	if (!beginStatus.ok()) {
		if (!frameFailureLogged) {
			frameFailureLogged = true;
			SDL_Log("Kaldi beginFrame failed (%d): %s", static_cast<int>(beginStatus.code),
				beginStatus.message != nullptr ? beginStatus.message : "(no message)");
		}
		return;
	}
	guiRenderer->beginFrame();
	// The widgets first, then the text on top of them, then the cursor: the same
	// layering the hard-coded demo used, now driven by what the script created.
	if (guiScene) {
		guiScene->render(*guiRenderer);
	}
	// The GUI renderer batches geometry and emits it in `flush()`. The text pass records
	// into the *same* command buffer and binds its own pipeline, so the widget batch has
	// to be emitted here: without this flush every widget would be drawn after - and
	// therefore on top of - the text, which hides exactly the captions that sit on a
	// button. (`GuiRenderer::flush()` is documented to be callable at any time.)
	guiRenderer->flush();
	if (textRenderer && fontReady) {
		try {
			textRenderer->setViewportSize(std::uint16_t(windowPixels.x), std::uint16_t(windowPixels.y));
			textRenderer->beginFrame();
			// The scene's labels are ordinary text blocks from the text pipeline's point
			// of view: they were laid out and prepared before the frame opened, so this
			// pass only queues them and one flush covers all of them.
			if (guiScene) {
				guiScene->renderText(*textRenderer);
			}
			const std::size_t glyphs = textRenderer->render(sampleLayout);
			const std::size_t runs = textRenderer->queuedRunCount();
			textRenderer->flush();
			if (!textRendered && glyphs > 0) {
				textRendered = true;
				Lotte::Text::FontAtlas* atlas =
					fontRepository->atlasFor(fontRepository->defaultFaceId());
				SDL_Log("Text: %zu glyphs, %zu atlas glyphs in %zu pages, %zu draw runs",
						glyphs, atlas != nullptr ? atlas->glyphCount() : 0,
						atlas != nullptr ? atlas->pageCount() : 0, runs);
			}
		} catch (const std::exception& error) {
			SDL_Log("Text disabled: %s", error.what());
			textRenderer.reset();
			fontRepository.reset();
			fontReady = false;
			sampleLayout.clear();
		}
	}
	if (!cursors.empty()) {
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
	const Kld::HalStatus status = kaldi->endFrame();
	if (!status.ok()) {
		if (status.code == Kld::HalStatusCode::SwapchainLost) {
			// The window changed size or mode and the backend destroyed the images it can no longer
			// present. Rebuild for the window's current size; the next frame draws into a fresh
			// swapchain instead of failing forever on a dead one.
			int windowWidth = 0;
			int windowHeight = 0;
			SDL_GetWindowSize(window.get(), &windowWidth, &windowHeight);
			const Kld::HalStatus rebuilt = kaldi->resizeSwapchain(std::uint16_t(std::max(windowWidth, 1)),
																  std::uint16_t(std::max(windowHeight, 1)));
			SDL_Log("Swapchain rebuilt for %dx%d: %s", windowWidth, windowHeight,
					rebuilt.ok() ? "ok" : (rebuilt.message != nullptr ? rebuilt.message : "failed"));
			frameFailureLogged = false;
		} else if (!frameFailureLogged) {
			// `status.message` is backend storage: log it now instead of keeping it.
			frameFailureLogged = true;
			SDL_Log("Kaldi frame failed (%d): %s", static_cast<int>(status.code),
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

void GameSystem::handleAudioDeviceEvent(const SDL_AudioDeviceEvent& event)
{
}

void GameSystem::handleControllerAxisEvent(const SDL_ControllerAxisEvent& event)
{
}

void GameSystem::handleControllerButtonEvent(const SDL_ControllerButtonEvent& event)
{
}

void GameSystem::handleControllerDeviceEvent(const SDL_ControllerDeviceEvent& event)
{
}

void GameSystem::handleDollarGestureEvent(const SDL_DollarGestureEvent& event)
{
}

void GameSystem::handleDropEvent(const SDL_DropEvent& event)
{
}

void GameSystem::handleTouchFingerEvent(const SDL_TouchFingerEvent& event)
{
}

void GameSystem::handleKeyboardEvent(const SDL_KeyboardEvent& event)
{
	// The GUI sees the key first, and only when a text field has focus: everything else is the
	// playground's. `KeyEvent` is Lotte's backend-neutral vocabulary (`LteKeyEvent.hpp`), so
	// this mapping is the only place SDL key codes meet the GUI.
	if (guiScene != nullptr) {
		Lotte::Gui::KeyEvent key;
		key.pressed = event.type == SDL_KEYDOWN;
		key.repeat = event.repeat != 0;
		key.modifiers = guiKeyModifiersOf(event.keysym.mod);
		key.character = guiCharacterOf(event.keysym.sym);
		const std::optional<Lotte::Gui::KeyCode> code = guiKeyCodeOf(event.keysym.sym);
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
	}
	// Escape is the "abort" of a playground session; it goes through the same path as
	// the Exit menu entry so the configuration still gets written.
	if (event.keysym.sym == SDLK_ESCAPE) postQuitEvent();
	if (event.type != SDL_KEYDOWN || event.repeat != 0) return;
	if (event.keysym.sym == SDLK_TAB && !cursors.empty()) {
		activeCursor = (activeCursor + 1) % cursors.size();
		SDL_Log("Cursor switched to '%s'", cursors[activeCursor].path.c_str());
		return;
	}
	if (const std::optional<Lotte::Gui::CursorAnchor> anchor =
			anchorForNumberKey(event.keysym.sym)) {
		setActiveCursorAnchor(*anchor);
	}
}

void GameSystem::handleJoyAxisEvent(const SDL_JoyAxisEvent& event)
{
}

void GameSystem::handleJoyBallEvent(const SDL_JoyBallEvent& event)
{
}

void GameSystem::handleJoyHatEvent(const SDL_JoyHatEvent& event)
{
}

void GameSystem::handleJoyButtonEvent(const SDL_JoyButtonEvent& event)
{
}

void GameSystem::handleJoyDeviceEvent(const SDL_JoyDeviceEvent& event)
{
}

void GameSystem::handleMouseMotionEvent(const SDL_MouseMotionEvent& event)
{
	cursorPosition = glm::fvec2(float(event.x), float(event.y));
	if (guiScene) {
		guiScene->setMousePosition(cursorPosition);
	}
}

void GameSystem::handleMouseButtonEvent(const SDL_MouseButtonEvent& event)
{
	cursorPosition = glm::fvec2(float(event.x), float(event.y));
	// Only the primary button activates a widget; the scene stays backend-neutral and receives the
	// raw index for the widget that wants to know. Normalise SDL's button number to 0/1 so a field
	// can say "secondary" without including SDL.
	if (!guiScene) {
		return;
	}
	const std::uint8_t button = event.button == SDL_BUTTON_LEFT ? 0u
		: event.button == SDL_BUTTON_RIGHT ? 1u : event.button;
	const bool down = event.type == SDL_MOUSEBUTTONDOWN;
	guiScene->setMouseButton(cursorPosition, button, down, event.clicks,
							  guiKeyModifiersOf(SDL_GetModState()));
}

void GameSystem::handleMouseWheelEvent(const SDL_MouseWheelEvent& event)
{
	cursorPosition = glm::fvec2(float(event.mouseX), float(event.mouseY));
	if (!guiScene || event.y == 0) {
		return;
	}
	// One SDL notch is one unit; a high-resolution wheel reports fractions and they pass through.
	guiScene->setWheel(float(event.y), cursorPosition);
}

void GameSystem::handleMultiGestureEvent(const SDL_MultiGestureEvent& event)
{
}

void GameSystem::handleQuitEvent(const SDL_QuitEvent& event)
{
	// The window was closed (or `System.quit()` posted a quit event): leave the loop
	// without tearing SDL down, which is `AppSystem::run()`'s job once it returns.
	(void)event;
}

void GameSystem::handleTextEditingEvent(const SDL_TextEditingEvent& event)
{
}

void GameSystem::handleTextInputEvent(const SDL_TextInputEvent& event)
{
	// The backend's text event, not a key code: this is how a composed character, a dead key or
	// an IME result reaches a focused field. `insertText` filters what the field accepts.
	if (guiScene != nullptr && event.text != nullptr) {
		guiScene->handleTextInput(event.text);
	}
}

void GameSystem::handleUserEvent(const SDL_UserEvent& event)
{
}

void GameSystem::handleWindowEvent(const SDL_WindowEvent& event)
{
	// The engine cursor only replaces the system pointer while the window is
	// focused; losing focus must give the pointer back so the desktop stays usable.
	switch (event.event) {
		case SDL_WINDOWEVENT_SIZE_CHANGED:
			// The canvas viewport fits itself to the window, so the new size is all it needs. The
			// script's `viewport` stays put: a layout written against the designed canvas must not
			// move when the player toggles fullscreen.
			if (event.data1 > 0 && event.data2 > 0) {
				windowPixels = glm::uvec2(std::uint32_t(event.data1), std::uint32_t(event.data2));
				if (guiScene) {
					guiScene->setResolution(glm::fvec2(float(event.data1), float(event.data2)));
				}
				// Three renderers keep their own copy of the size, and each one clips or scales by it: the
				// GUI pass, the text pass and the swapchain. A fullscreen switch that updated only one of
				// them drew a 640x480 layout into a 1280x800 window.
				if (guiRenderer) {
					guiRenderer->setViewportSize(std::uint16_t(event.data1),
										std::uint16_t(event.data2));
				}
				// Deferred: the rebuild is submitted at the next frame boundary, not from inside the
				// event handler - a swapchain cannot be replaced between recorded commands.
				swapchainResize = glm::uvec2(std::uint32_t(event.data1), std::uint32_t(event.data2));
			}
			break;
		case SDL_WINDOWEVENT_FOCUS_GAINED:
			if (kaldi && guiRenderer) {
				SDL_ShowCursor(SDL_DISABLE);
			}
			break;
		case SDL_WINDOWEVENT_FOCUS_LOST:
			SDL_ShowCursor(SDL_ENABLE);
			break;
		default:
			break;
	}
}