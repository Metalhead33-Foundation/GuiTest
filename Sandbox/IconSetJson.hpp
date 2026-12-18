#ifndef SANDBOX_ICONSETJSON_HPP
#define SANDBOX_ICONSETJSON_HPP
/**
 * @file IconSetJson.hpp
 * @brief JSON loader/serialiser for icon-set manifests and their catalogue adapter.
 *
 * The reference catalogue in `IconDemo.cpp` is C++ data. An application can ship the
 * same data as a JSON document instead:
 *
 * @code{.json}
 * {
 *   "format": "lotte.icon-set",
 *   "version": 1,
 *   "name": "example",
 *   "icons": [
 *     { "name": "bolt", "style": "glyph", "size": 64, "palette": "cobalt",
 *       "layers": [ { "glyph": "bolt", "role": "glyph" } ] }
 *   ]
 * }
 * @endcode
 *
 * This follows the policy used by `ThemeJson` and `GuiAtlasJson`: the parser lives in
 * the Sandbox, never in Lotte, and unknown keys are tolerated.
 */
#include "IconDemo.hpp"
#include <Lotte/Procedural/LteIconGlyphs.hpp>
#include <Lotte/Procedural/LteIconRenderer.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Sandbox {

/** @brief One layer description in an icon-set document. */
struct IconSetLayer {
	std::string glyph;      ///< Glyph name, for example `bolt` or `none`.
	std::string role = "glyph";
	std::string fill = "verticalGradient";
	std::string blend = "normal";
	std::string pattern = "none";
	glm::fvec2 offset { 0.0f };
	float scale = 1.0f;
	float rotation = 0.0f;
	float grow = 0.0f;
	float opacity = 1.0f;
	bool flipX = false;
	bool flipY = false;
};

/** @brief One icon description in an icon-set document. */
struct IconSetIcon {
	std::string name;
	std::string reference = "custom";
	Lotte::Procedural::IconStyle style = Lotte::Procedural::IconStyle::Flat;
	std::uint32_t size = 128;
	Lotte::Procedural::IconPaletteName palette = Lotte::Procedural::IconPaletteName::Slate;
	std::vector<IconSetLayer> layers;
};

/** @brief Parsed icon-set document. */
struct IconSetManifest {
	std::string name;
	std::vector<IconSetIcon> icons;
};

/** @brief Result of parsing one icon-set document, with any diagnostics. */
struct IconSetParseResult {
	bool ok = false;
	IconSetManifest manifest;
	std::vector<std::string> problems;
};

/** @brief Parses an icon-set JSON document. */
[[nodiscard]] IconSetParseResult parseIconSetJson(std::string_view json);

/** @brief Serialises an icon-set manifest in canonical form. */
[[nodiscard]] std::string iconSetJson(const IconSetManifest& manifest);

/**
 * @brief Turns a parsed manifest into catalogue entries ready for @ref renderEntry.
 * @param manifest Document to adapt.
 * @param payloads Payload cache that must outlive the returned entries.
 * @param theme Optional GUI theme dressing, applied to every entry.
 */
[[nodiscard]] std::vector<IconDemoEntry> buildIconSetEntries(
		const IconSetManifest& manifest, IconPayloads& payloads,
		const IconCatalogueTheme& theme = {});

} // namespace Sandbox

#endif // SANDBOX_ICONSETJSON_HPP
