#include "ThemeDemo.hpp"
#include <Lotte/Gui/Core/LteThemeCss.hpp>
#include "GuiAtlasJson.hpp"
#include "ThemeJson.hpp"
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <Lotte/Procedural/LteSurfaceCanvas.hpp>
#include <Euphemy/Io/EuphFile.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace Sandbox {

/// @brief Reads a whole virtual file, or returns an empty string.
std::string readVirtualFile(Elv::Io::System& io, const std::string& path)
{
	try {
		Elv::Io::uDevice device = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!device || !device->isValid()) return {};
		return device->readAllAsString<char>();
	} catch (const std::exception& error) {
		std::printf("could not read '%s': %s\n", path.c_str(), error.what());
		return {};
	}
}

/// @brief Turns a definition's procedural entry into builder settings.
Lotte::Procedural::GuiAtlasSettings atlasSettingsFor(const Lotte::Gui::ThemeAtlasDefinition& atlas)
{
	Lotte::Procedural::GuiAtlasSettings settings;
	settings.seed = atlas.proceduralSeed;
	switch (atlas.recipe) {
	case Lotte::Gui::ThemeAtlasRecipe::Parchment:
		settings.stylePreset = Lotte::Procedural::GuiAtlasStylePreset::Parchment;
		break;
	case Lotte::Gui::ThemeAtlasRecipe::TacticalMilitary:
		settings.stylePreset = Lotte::Procedural::GuiAtlasStylePreset::TacticalMilitary;
		break;
	case Lotte::Gui::ThemeAtlasRecipe::SciFiHolo:
		settings.stylePreset = Lotte::Procedural::GuiAtlasStylePreset::SciFiHolo;
		break;
	case Lotte::Gui::ThemeAtlasRecipe::CrpgStone:
	case Lotte::Gui::ThemeAtlasRecipe::Count:
		settings.stylePreset = Lotte::Procedural::GuiAtlasStylePreset::CrpgStone;
		break;
	}
	const std::uint32_t scale = atlas.proceduralScalePercent == 0 ? 100u : atlas.proceduralScalePercent;
	settings.atlasWidth = 1024u * scale / 100u;
	settings.panelWidth = 256u * scale / 100u;
	settings.panelHeight = 128u * scale / 100u;
	settings.buttonWidth = 128u * scale / 100u;
	settings.buttonHeight = 48u * scale / 100u;
	settings.slotSize = 64u * scale / 100u;
	settings.titleWidth = 256u * scale / 100u;
	settings.titleHeight = 48u * scale / 100u;
	if (!atlas.css.empty()) {
		// The same CSS vocabulary the text uses decides the generator's bevel and face
		// tint: libcss computes `border-width` and `background-color`, the builder obeys.
		const Lotte::Gui::ThemeCssStyle css = Lotte::Gui::resolveThemeCss(atlas.css);
		if (css.valid) {
			if (css.atlas.hasBorderWidth) settings.bevelWidth = css.atlas.borderWidth;
			if (css.atlas.hasBackground) settings.faceTint = css.atlas.background;
		}
	}
	return settings;
}

ThemeAtlasLoad loadThemeAtlas(Elv::Io::System& io, const std::string& themePath,
							  std::vector<std::string>* problems)
{
	ThemeAtlasLoad load;
	const std::string text = readVirtualFile(io, themePath);
	if (text.empty()) {
		if (problems != nullptr)
			problems->push_back("'" + themePath + "' is empty or could not be read");
		return load;
	}
	const ThemeParseResult parsed = parseThemeJson(text);
	if (problems != nullptr)
		problems->insert(problems->end(), parsed.problems.begin(), parsed.problems.end());
	if (!parsed.ok) return load;

	// The first procedural entry is the theme's own face: a document may also name file
	// atlases (an artist's sheet), and those are not painted by this generator.
	for (const Lotte::Gui::ThemeAtlasDefinition& entry : parsed.definition.atlases) {
		if (entry.source != Lotte::Gui::ThemeAtlasSource::Procedural) continue;
		Lotte::Procedural::GuiAtlasSettings settings = atlasSettingsFor(entry);
		if (!entry.cachePath.empty()) {
			LoadedGuiAtlas cached = loadGuiAtlasFiles(io, entry.cachePath + ".png",
				entry.cachePath + ".json");
			if (cached.ok && cached.manifestLoaded) {
				load.atlas = std::make_shared<Lotte::Procedural::GuiAtlas>(
					std::move(cached.atlas));
				load.borderWidth = settings.bevelWidth;
				return load;
			}
			if (problems != nullptr) {
				problems->push_back("atlas '" + entry.alias + "' cache miss at '" +
					entry.cachePath + "'");
				problems->insert(problems->end(), cached.problems.begin(), cached.problems.end());
			}
		}
		auto built = std::make_shared<Lotte::Procedural::GuiAtlas>(
			Lotte::Procedural::buildGuiAtlas(settings));
		if (built->image.getDimensions().width == 0 ||
			built->image.getDimensions().height == 0) {
			if (problems != nullptr)
				problems->push_back("the atlas '" + entry.alias + "' generated no image");
			continue;
		}
		load.atlas = std::move(built);
		load.borderWidth = settings.bevelWidth;
		return load;
	}
	if (problems != nullptr) problems->push_back("the document has no generated atlas");
	return load;
}

int runThemeDemo(Elv::Io::System& io, const std::string& themePath,
const std::string& outputDirectory, const Lotte::Gui::ThemeAppearance& appearance)
{
	std::error_code directoryError;
	std::filesystem::create_directories(outputDirectory, directoryError);
	if (directoryError) {
		std::printf("theme demo: could not create '%s': %s\n", outputDirectory.c_str(),
					directoryError.message().c_str());
		return 1;
	}
	const std::string text = readVirtualFile(io, themePath);
	if (text.empty()) {
		std::printf("theme demo: '%s' is empty or could not be read\n", themePath.c_str());
		return 1;
	}
	ThemeParseResult parsed = parseThemeJson(text);
	std::size_t elementCount = 0;
	for (const auto& element : parsed.definition.elements) {
		if (element.has_value()) ++elementCount;
	}
	std::printf("theme '%s': %zu atlas(es), %zu element(s)\n", parsed.definition.name.c_str(),
	parsed.definition.atlases.size(), elementCount);
	for (const std::string& problem : parsed.problems) {
		std::printf("  problem: %s\n", problem.c_str());
	}
	if (!parsed.ok) return 1;

	// The appearance wraps the built theme below, so the styles CSS resolved are what gets
	// repaired; the contrast table printed at the end is the headless acceptance check.
	const Lotte::Gui::ThemeAppearance resolvedAppearance =
		Lotte::Gui::resolveThemeAppearance(appearance, Lotte::Gui::SystemThemePreference {});
	std::printf("appearance: %s%s\n", Lotte::Gui::themeColorModeName(resolvedAppearance.mode),
		resolvedAppearance.highContrast ? ", high contrast" : "");

	// Generate every procedural atlas and remember what was produced, so the resolver
	// below can answer alias queries with a size even without a GPU.
	std::map<std::string, std::unique_ptr<Lotte::Procedural::GuiAtlas>> generated;
	for (const Lotte::Gui::ThemeAtlasDefinition& atlas : parsed.definition.atlases) {
		if (atlas.source != Lotte::Gui::ThemeAtlasSource::Procedural) {
			std::printf("atlas '%s': file source '%s' (not uploaded by this demo)\n",
			atlas.alias.c_str(), atlas.path.c_str());
			continue;
		}
		auto built = std::make_unique<Lotte::Procedural::GuiAtlas>(
		Lotte::Procedural::buildGuiAtlas(atlasSettingsFor(atlas)));
		if (built->image.getDimensions().width == 0 || built->image.getDimensions().height == 0) {
			std::printf("atlas '%s': the generator produced no image\n", atlas.alias.c_str());
			continue;
		}
		const std::string outputPath = outputDirectory + "/" + atlas.alias + ".png";
		Euph::Io::File file(outputPath.c_str(), Elv::Io::Mode::WRITE);
		if (file.isValid()) {
			Euph::Media::Image::PNG::encode(
			file, Lotte::Procedural::toDecodeTarget(built->image), 6.0f);
			std::printf("atlas '%s': %ux%u, %zu part(s) -> %s\n", atlas.alias.c_str(),
			built->image.getDimensions().width, built->image.getDimensions().height,
			built->parts.size(), outputPath.c_str());
		} else {
			std::printf("atlas '%s': could not open '%s' for writing\n", atlas.alias.c_str(),
			outputPath.c_str());
		}
		std::vector<std::string> manifestProblems;
		const std::string manifestJson = guiAtlasManifestJson(*built, atlas, &manifestProblems,
			parsed.hasRecipe ? &parsed.recipe : nullptr);
		const std::string manifestPath = outputDirectory + "/" + atlas.alias + ".json";
		std::string manifestError;
		if (writeGuiAtlasManifestFile(manifestPath, manifestJson, manifestError)) {
			std::printf("  manifest -> %s\n", manifestPath.c_str());
		} else {
			std::printf("  manifest: %s\n", manifestError.c_str());
		}
		for (const std::string& problem : manifestProblems) {
			std::printf("  manifest problem: %s\n", problem.c_str());
		}
		const GuiAtlasManifestParseResult roundTrip = parseGuiAtlasManifest(manifestJson);
		bool roundTripOk = roundTrip.ok && roundTrip.parts.size() == built->parts.size();
		for (std::size_t index = 0; roundTripOk && index < built->parts.size(); ++index) {
			const Lotte::Procedural::GuiAtlasRect& before = built->parts[index];
			const Lotte::Procedural::GuiAtlasRect& after = roundTrip.parts[index];
			roundTripOk = after.part == before.part && after.x == before.x && after.y == before.y
				&& after.width == before.width && after.height == before.height
				&& after.slice.left == before.slice.left && after.slice.top == before.slice.top
				&& after.slice.right == before.slice.right && after.slice.bottom == before.slice.bottom;
		}
		if (!roundTripOk) {
			std::printf("  manifest round-trip failed (%zu/%zu part(s))\n",
				roundTrip.parts.size(), built->parts.size());
		}
		for (const Lotte::Procedural::GuiAtlasRect& rect : built->parts) {
			std::printf("  %-16s %4u %4u %4u %4u\n",
			Lotte::Procedural::guiAtlasPartName(rect.part), rect.x, rect.y,
			rect.width, rect.height);
		}
		generated.emplace(atlas.alias, std::move(built));
	}

	// Hand the theme a resolver over the generated atlases. The texture handle is a
	// stand-in (1): this demo has no Kaldi device, it only proves the data path.
	Lotte::Gui::DefinitionTheme baseTheme(
	parsed.definition, [&generated](std::string_view alias) -> std::optional<Lotte::Gui::ThemeAtlasBinding> {
		const auto found = generated.find(std::string(alias));
		if (found == generated.end()) return std::nullopt;
		Lotte::Gui::ThemeAtlasBinding binding;
		binding.binding.texture = Kld::HandleId(1);
		const Euph::Media::Image::ImageDimensions& atlasDimensions =
			found->second->image.getDimensions();
		binding.pixelSize = glm::fvec2(static_cast<float>(atlasDimensions.width),
									   static_cast<float>(atlasDimensions.height));
		// The generated manifest answers "where did this part land?", which is what a
		// part-based skin in the theme document needs.
		const Lotte::Procedural::GuiAtlas* manifest = found->second.get();
		binding.partRect = [manifest](Lotte::Procedural::GuiAtlasPart part)
			-> std::optional<Lotte::Gui::ThemeRect> {
			const Lotte::Procedural::GuiAtlasRect* rect = manifest->find(part);
			if (rect == nullptr) return std::nullopt;
			Lotte::Gui::ThemeRect result;
			result.x = static_cast<std::int32_t>(rect->x);
			result.y = static_cast<std::int32_t>(rect->y);
			result.width = rect->width;
			result.height = rect->height;
			return result;
		};
		binding.partTransform = [manifest](Lotte::Procedural::GuiAtlasPart part)
			-> std::optional<Lotte::Gui::ThemePartTransform> {
			const Lotte::Procedural::GuiAtlasRect* rect = manifest->find(part);
			if (rect == nullptr) return std::nullopt;
			Lotte::Gui::ThemePartTransform transform;
			transform.flipHorizontal = rect->flipHorizontal;
			transform.flipVertical = rect->flipVertical;
			transform.tileHorizontal = rect->tileHorizontal;
			transform.tileVertical = rect->tileVertical;
			transform.sliceMirrorHorizontal = rect->sliceMirrorHorizontal;
			transform.sliceMirrorVertical = rect->sliceMirrorVertical;
			return transform;
		};
		return binding;
	});
	// The appearance is applied on top of the finished theme, so the repaired colours are the ones
	// the queries below (and any widget) see.
	Lotte::Gui::AppearanceTheme theme(baseTheme, resolvedAppearance);

	// Prove the definition answers the interface questions the renderer will ask.
	const Lotte::Gui::WidgetState states[2] = { 0, 0x7u };
	std::size_t resolved = 0;
	for (std::size_t index = 0; index < Lotte::Gui::ThemeElementCount; ++index) {
		const auto element = static_cast<Lotte::Gui::ThemeElement>(index);
		for (const Lotte::Gui::WidgetState state : states) {
			if (theme.skin(element, state).has_value()) ++resolved;
		}
	}
	std::printf("DefinitionTheme '%s': %zu skin query(s) resolved\n",
	std::string(theme.name()).c_str(), resolved);
	// Text styles are the other half of the contract, and the ones the document states in
	// CSS are resolved through libcss at construction: print what the cascade produced, so
	// a broken block shows up here rather than on screen.
	const auto channel = [](float value) {
		return unsigned(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
	};
	const Lotte::Gui::ThemeTextRole roles[] = { Lotte::Gui::ThemeTextRole::Heading,
											   Lotte::Gui::ThemeTextRole::Label };
	const Lotte::Gui::ThemeColourTokens tokens = theme.colourTokens();
	// Classic asserts no surface, so the ratios against the scheme tokens are only meaningful in
	// the modes that measure against them.
	const bool assertedSurface = resolvedAppearance.highContrast
		|| resolvedAppearance.mode == Lotte::Gui::ThemeColorMode::Dark;
	for (const Lotte::Gui::ThemeTextRole role : roles) {
		const Lotte::Text::TextAttributes style = theme.textStyle(role, 0u);
		std::printf("  text role %-10s: %5.1f px  weight %4u  #%02x%02x%02x%s%s\n",
					Lotte::Gui::themeTextRoleName(role), double(style.size),
					unsigned(style.effectiveWeight()), channel(style.colour.r),
					channel(style.colour.g), channel(style.colour.b),
					style.italic ? " italic" : "", style.underline ? " underlined" : "");
		if (assertedSurface) {
			std::printf("    contrast: %.2f:1 on background, %.2f:1 on surface\n",
						double(Lotte::Gui::contrastRatio(style.colour, tokens.background)),
						double(Lotte::Gui::contrastRatio(style.colour, tokens.surface)));
		} else {
			std::printf("    contrast: not measured (classic keeps the theme as authored)\n");
		}
	}

	// The icon catalogue can wear this same theme: the palette is read out of the atlas the
	// widgets are about to wear, so the two never drift apart.
	std::printf("hint: `--icons <dir> %s` renders the icon catalogue in this theme\n",
				themePath.c_str());

	return 0;
}

} // namespace Sandbox
