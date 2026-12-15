#ifndef SANDBOX_GUIATLASJSON_HPP
#define SANDBOX_GUIATLASJSON_HPP
/**
 * @file GuiAtlasJson.hpp
 * @brief Reads/writes the versioned GUI-atlas manifest and loads PNG+JSON pairs.
 *
 * JSON stays in the Sandbox on purpose (the same rule as `ThemeJson`). The manifest is
 * the bridge between the procedural builder, a cached export and a human artist's sheet:
 *
 * @code{.json}
 * {
 *   "format": "lotte.gui-atlas",
 *   "version": 1,
 *   "alias": "PROC",
 *   "width": 1024,
 *   "height": 592,
 *   "recipe": "crpg_stone",
 *   "seed": 4242,
 *   "scale": 100,
 *   "css": "border-width: 5px; background-color: #dfe4ff",
 *   "parts": [
 *     { "part": "panel", "rect": [0, 274, 272, 144], "slice": [22, 22, 22, 22] }
 *   ]
 * }
 * @endcode
 *
 * Unknown top-level keys and unknown part names are tolerated: an artist can add future
 * elements without making an older runtime reject the whole sheet. Structural errors
 * (bad JSON, malformed rect/slice, duplicate known part, out-of-bounds rect or
 * slice bands larger than the part's rectangle) are reported.
 */
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Gui/Core/LteThemeRecipe.hpp>
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Elv {
namespace Io {
class System;
}
} // namespace Elv

namespace Sandbox {

/** @brief Result of parsing one GUI-atlas manifest document. */
struct GuiAtlasManifestParseResult {
	/** @brief True when the manifest is structurally usable. */
	bool ok = false;
	/** @brief Optional alias recorded by the exporter. */
	std::string alias;
	/** @brief Optional procedural recipe name recorded by the exporter. */
	std::string recipe;
	/** @brief Optional CSS declaration block recorded by the exporter. */
	std::string css;
	/** @brief Optional image size metadata; zero when the manifest omits it. */
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	/** @brief Optional seed metadata. */
	std::uint32_t seed = 0;
	/** @brief Optional scale metadata. */
	std::uint32_t scale = 100;
	/** @brief Known parts in document order, including their nine-slice metadata. */
	std::vector<Lotte::Procedural::GuiAtlasRect> parts;
	/** @brief Warnings and errors in document order; `ok` already reflects fatal ones. */
	std::vector<std::string> problems;
};

/**
 * @brief Serialises an atlas manifest for a generated atlas.
 * @param atlas Image+parts to describe.
 * @param definition Theme atlas definition supplying alias/recipe/seed/scale/css metadata.
 * @param problems Optional validation problems from Lotte::Procedural::validateGuiAtlas.
 * @param recipe Optional merged recipe; when given, parts it never references are marked
 *        `exportOnly` and missing recipe parts are reported as problems.
 * @return JSON text (pretty-printed, trailing newline).
 */
[[nodiscard]] std::string guiAtlasManifestJson(const Lotte::Procedural::GuiAtlas& atlas,
		const Lotte::Gui::ThemeAtlasDefinition& definition,
		std::vector<std::string>* problems = nullptr,
		const Lotte::Gui::GuiThemeRecipe* recipe = nullptr);

/** @brief Parses a manifest document. */
[[nodiscard]] GuiAtlasManifestParseResult parseGuiAtlasManifest(std::string_view json);

/** @brief Host-path helper used by the `--theme` exporter. */
bool writeGuiAtlasManifestFile(const std::string& hostPath, const std::string& json,
		std::string& error);

/** @brief Returns the `.json` sibling path for an atlas image path. */
[[nodiscard]] std::string guiAtlasSidecarManifestPath(std::string_view imagePath);

/** @brief Reads a virtual text file without logging a missing-file diagnostic. */
bool readVirtualTextQuiet(Elv::Io::System& io, const std::string& path, std::string& text);

/** @brief Outcome of loading a PNG+manifest atlas pair from the mounted filesystem. */
struct LoadedGuiAtlas {
	/** @brief True when the image decoded and has pixels. */
	bool ok = false;
	/** @brief True when a manifest was supplied and parsed successfully. */
	bool manifestLoaded = false;
	/** @brief The decoded image and parsed parts. */
	Lotte::Procedural::GuiAtlas atlas;
	/** @brief Missing-file, decode and manifest problems. */
	std::vector<std::string> problems;
};

/**
 * @brief Loads an atlas image and optional manifest from virtual paths.
 * @param io Mounted filesystem.
 * @param imagePath Virtual path of the PNG (or other Euphemy-decodable image).
 * @param manifestPath Virtual path of the JSON manifest; empty skips manifest loading.
 */
[[nodiscard]] LoadedGuiAtlas loadGuiAtlasFiles(Elv::Io::System& io,
		const std::string& imagePath, const std::string& manifestPath);

} // namespace Sandbox

#endif // SANDBOX_GUIATLASJSON_HPP
