#ifndef SANDBOX_ICONDEMO_HPP
#define SANDBOX_ICONDEMO_HPP
/**
 * @file IconDemo.hpp
 * @brief The `--icons` CLI: render the icon catalogues of the two reference generators.
 *
 * `forceicons2/claude` and `forceicons2/grok` each shipped a demo that produced a set of
 * sheets, and those sheets are what "the type of icon we were given" means: claude's four
 * looks (glow cube, flat badge, 32 px mini, and the atlas that stacks the three) and grok's
 * three (a stone plate with a glowing symbol, a flat glyph and a tech glyph). This demo
 * rebuilds both catalogues with the Lotte pipeline and writes the same sheets as PNG, so the
 * port can be compared against the originals by eye and its data path can be exercised
 * without a GPU - the same role `--theme` plays for the procedural GUI atlas.
 *
 * The *catalogue* is data, not screen code, which is why it lives in this header: the
 * automated suite renders it too (`[procedural][icon][catalogue]`), so a broken glyph, style
 * or palette shows up as a failing test rather than as a blank sheet somebody has to notice.
 */
#include <Lotte/GFX/LteImageConvert.hpp>
#include <Lotte/Procedural/LteIconGlyphs.hpp>
#include <Lotte/Procedural/LteIconRenderer.hpp>
#include <Lotte/Procedural/LteIconSdf.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace Sandbox {

/**
 * @brief The payloads one demonstration owns.
 *
 * `IconLayerSpec::field` is a *view*, so whatever it points at has to outlive the catalogue.
 * The storage is a `std::deque` on purpose: the views must stay valid while more payloads are
 * added, which a growing `std::vector` cannot promise.
 */
class IconPayloads {
public:
	/**
	 * @brief Creates the cache.
	 * @param size Payload square size in texels.
	 * @param format Encoded layout every stock glyph is rasterised into.
	 * @param supersample Supersampling factor of the rasteriser.
	 */
	explicit IconPayloads(std::uint32_t size = 64,
						  Lotte::Procedural::IconSdfFormat format =
							  Lotte::Procedural::IconSdfFormat::MsdfaRgba8,
						  std::uint32_t supersample = 2);

	/**
	 * @brief The payload of one stock glyph, rasterised on first use.
	 * @param glyph Glyph to rasterise.
	 * @return The cached payload.
	 */
	const Lotte::Procedural::IconSdfImage& glyph(Lotte::Procedural::IconGlyph glyph);

	/**
	 * @brief The payload of an analytic field, rasterised on first use.
	 * @param name Cache key; the same name always returns the first payload.
	 * @param shape Distance field in content-box coordinates.
	 * @return The cached payload.
	 */
	const Lotte::Procedural::IconSdfImage& analytic(const std::string& name,
													const Lotte::Procedural::SdfFunction& shape);

	/**
	 * @brief The payload of a hand-built contour shape, rasterised on first use.
	 * @param name Cache key.
	 * @param shape Contours in content-box coordinates.
	 * @return The cached payload.
	 */
	const Lotte::Procedural::IconSdfImage& contours(const std::string& name,
													const Lotte::Procedural::IconShape& shape);

	/**
	 * @brief Adopts an already-built payload under a name.
	 * @param name Cache key.
	 * @param image Payload to keep.
	 * @return The stored payload.
	 */
	const Lotte::Procedural::IconSdfImage& adopt(const std::string& name,
												Lotte::Procedural::IconSdfImage image);

	/** @brief Payload square size in texels. */
	std::uint32_t size() const noexcept { return rasterSettings.size; }

private:
	/// @brief Raster settings every payload of this cache shares.
	Lotte::Procedural::IconSdfRasterSettings rasterSettings;
	/// @brief Stable-address storage the views point into.
	std::deque<Lotte::Procedural::IconSdfImage> storage;
	/// @brief Stock glyph payloads by enumerator.
	std::map<unsigned, const Lotte::Procedural::IconSdfImage*> glyphs;
	/// @brief Named payloads (analytic, contour and adopted).
	std::map<std::string, const Lotte::Procedural::IconSdfImage*> named;
};


/** @brief One icon the demonstration renders: a name, its reference and the look. */
struct IconDemoEntry {
	/** @brief Stable name, printed in the report and used for the entry's identity. */
	std::string name;
	/** @brief Which reference set the look comes from (`"claude"` or `"grok"`). */
	std::string reference;
	/** @brief The layer stack and palette. */
	Lotte::Procedural::IconSpec spec;
	/** @brief Style, canvas and proportions; this entry's `size` is its icon size. */
	Lotte::Procedural::IconRenderSettings settings;
};

/**
 * @brief Builds claude's catalogue: the sixteen glyph kinds on a themed plate.
 * @param payloads Payload cache that must outlive the returned entries.
 * @param style Which of claude's looks to dress the entries for (`Flat`, `Mini` or `Cube`).
 * @param size Icon side in pixels; the styles are scaled for it.
 * @return One entry per theme-and-kind combination of that look.
 *
 * The glyph kinds are claude's own enumeration. Three of them need something the stock library
 * does not carry one to one, and each uses the payload API instead of a new glyph: the pinwheel
 * is the stock flower, the striped wedge is a stock wedge with a contour-built `Cut` layer, and
 * the bust is an analytic `LteSdf` union rasterised through `rasteriseIconSdf`.
 */
std::vector<IconDemoEntry> claudeCatalogue(IconPayloads& payloads,
										   Lotte::Procedural::IconStyle style,
										   std::uint32_t size);

/**
 * @brief Builds grok's catalogue: the plate-with-glowing-symbol, flat and tech looks.
 * @param payloads Payload cache that must outlive the returned entries.
 * @return The five variations grok's demo rendered, plus its two single-layer looks.
 *
 * grok's layers were a `baseColor`, a `glowColor`, `glowStrength`, `glowRadius`, `bevelAmount`,
 * `metalness`, `emission` and a `uvScale`; here the plate is a
 * `Lotte::Procedural::IconFillMode::MetallicBevel` layer and the symbol an
 * `IconFillMode::EmissiveCore` one, at the same scales.
 */
std::vector<IconDemoEntry> grokCatalogue(IconPayloads& payloads);

/**
 * @brief Renders one catalogue entry at its own settings.
 * @param entry Entry to render.
 * @return The icon; empty when the entry has no layers.
 */
Lotte::Gfx::Rgba8Image renderEntry(const IconDemoEntry& entry);

/**
 * @brief Composes entries into a grid sheet, one cell per icon.
 * @param entries Entries to place, in order.
 * @param columns Grid width in cells.
 * @param cellSize Cell side in pixels; an icon smaller than it is centred.
 * @param background Fill colour for the whole sheet; alpha `0` keeps it transparent.
 * @return The sheet; empty when @p entries is empty or the grid cannot be laid out.
 */
Lotte::Gfx::Rgba8Image composeSheet(std::span<const IconDemoEntry> entries, std::uint32_t columns,
									std::uint32_t cellSize, glm::fvec4 background);

/**
 * @brief Nearest-neighbour upscale, the reference's `mini_x3` sheet.
 * @param image Sheet to enlarge.
 * @param factor Integer scale; `1` returns a copy.
 * @return The enlarged sheet.
 */
Lotte::Gfx::Rgba8Image upscaleNearest(const Lotte::Gfx::Rgba8Image& image, std::uint32_t factor);

/**
 * @brief Runs the icon demonstration and writes its sheets.
 * @param outputDirectory Physical directory the PNGs are written to, created if needed.
 * @return `0` on success, non-zero when a sheet could not be generated or written.
 */
int runIconDemo(const std::string& outputDirectory);

} // namespace Sandbox

#endif // SANDBOX_ICONDEMO_HPP
