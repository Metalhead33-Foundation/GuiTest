#ifndef LTEMATERIALLIBRARY_HPP
#define LTEMATERIALLIBRARY_HPP
/**
 * @file LteMaterialLibrary.hpp
 * @brief The natural-material recipes: wood, marble, granite, brushed metal, masonry, sand,
 *        snow, dirt, water, clouds and a galaxy.
 *
 * `LteGuiMaterials.hpp` paints the *furniture* of a fantasy interface - slate panels, gold
 * trim, gems, parchment. This header paints the *world* around it: the table the panel sits
 * on, the wall behind it, the armour on the portrait, the ground of a 3D scene. The two share
 * one contract, which is why they are separate files rather than one growing one:
 *
 *     `SurfaceMaterial = (position, signedDistance) -> MaterialSample`
 *
 * - **A material is a pure per-pixel function.** No allocation, no mutable state, no field
 *   built once per element unless the caller wants one. Two calls with the same arguments
 *   return the same sample, which is what makes a texture reproducible from its seed, a test
 *   possible without a GPU, and a future compute shader a direct translation of the loop.
 * - **Nothing is pre-lit.** A material answers albedo, grain height, metalness, shine and
 *   gloss; `SurfaceCanvas::shade` turns the accumulated height into normals and lights it.
 *   The same wood recipe therefore works under any light and at any resolution.
 * - **Colours are linear RGB in `[0, 1]`** and every albedo is clamped, because a recipe
 *   that overshoots produces fireflies the moment it is fed to a tone mapper.
 *
 * @section lte_material_composition How the recipes are built
 *
 * Every recipe composes the same five primitives from `EuphNoise.hpp` and Elvavena, in the
 * same order, so a reader can compare two materials line by line:
 *
 * | Primitive | Used for |
 * |---|---|
 * | `latticeGradientFbm2D` | the base colour drift and the warp that distorts a structured pattern |
 * | `latticeGradient2D` | one-octave stretched detail (fibres, brush streaks) without grating |
 * | `cellRandom2D` | one value per cell: brick hue, speckles, pores, stars |
 * | `waveform`/`sineWave`/`triangleWave` | rings, ripples, bands, veins |
 * | `gridMask2D` | mortar lines and tile seams |
 *
 * The structured patterns are deliberately *not* thresholds over fbm. A brick wall built from
 * `fbm > 0.5` has wobbly edges and reads as mud; a brick wall built from a cell grid with an
 * fbm-driven hue variation reads as a wall. `docs/PROCEDURAL.md` records the reasoning.
 *
 * @note GPU plan: the same as the GUI materials - each recipe is a per-pixel function, so a
 *       compute shader is the same code with the noise evaluated on the device. Nothing here
 *       is compiled at run time and nothing here needs one.
 */
#include <Lotte/LotteLib.hpp>
#include <Procedural/ProceduralLib.hpp>
#include <Lotte/Procedural/LteSurfaceCanvas.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <span>

namespace Lotte {
namespace Procedural {

/** @brief Wood species the library ships palettes for. */
enum class WoodSpecies : std::uint8_t {
	Oak,    ///< Golden, open grain, strong late-wood bands.
	Walnut, ///< Chocolate brown, calm rings, subtle pores.
	Cherry, ///< Reddish, fine grain, warm highlights.
	Ebony,  ///< Near-black, very tight rings.
	Pine    ///< Pale yellow, wide rings, resinous streaks.
};

/** @brief One wood recipe: the two tones plus the ring and fibre parameters. */
struct WoodStyle {
	/// @brief Colour of the light (early-wood) part of a ring.
	glm::fvec3 earlyWood { 0.66f, 0.47f, 0.28f };
	/// @brief Colour of the dark (late-wood) band.
	glm::fvec3 lateWood { 0.38f, 0.24f, 0.12f };
	/// @brief Rings per pixel measured across the grain.
	float ringsPerPixel = 0.055f;
	/// @brief Distortion of the ring phase, in ring widths.
	float warp = 1.6f;
	/// @brief Direction of the grain, in radians.
	float grainAngle = 0.35f;
	/// @brief Frequency of the fibre detail along the grain.
	float fibreScale = 0.9f;
	/// @brief Strength of the dark pores in `[0, 1]`.
	float poreStrength = 0.35f;
	/// @brief Noise seed; the ring pattern and the fibres both derive from it.
	std::uint32_t seed = 1;
};

/**
 * @brief Builds a wood style from a species palette.
 * @param species Palette to use.
 * @param seed Noise seed written into the style.
 * @return A style that paints that species.
 */
MH_PROCEDURAL_API WoodStyle woodStyle(WoodSpecies species, std::uint32_t seed);

/**
 * @brief Paints a planed wooden surface.
 * @param style Wood recipe.
 * @return The material function.
 *
 * Rings are a `sineWave` over the across-grain coordinate, warped by low-frequency fbm so
 * they drift the way real growth rings do, and gated by `smoothStep` so the late-wood band is
 * a band rather than half a sine. Fibres are a single stretched octave; a stack of octaves
 * would be a grating stack, which is the defect `docs/PROCEDURAL.md` records.
 */
MH_PROCEDURAL_API SurfaceMaterial woodMaterial(const WoodStyle& style);

/** @brief Marble colour families. */
enum class MarbleKind : std::uint8_t {
	White, ///< Carrara: warm white with grey veins.
	Green, ///< Verde: deep green with pale veins.
	Black, ///< Nero: near-black with white veins.
	Rose   ///< Pink-beige with rust veins.
};

/** @brief One marble recipe: base tone, vein tone and the warp that shapes the veins. */
struct MarbleStyle {
	/// @brief Background stone colour.
	glm::fvec3 base { 0.90f, 0.89f, 0.86f };
	/// @brief Vein colour.
	glm::fvec3 vein { 0.42f, 0.42f, 0.44f };
	/// @brief Vein cycles per pixel along the vein axis.
	float veinFrequency = 0.018f;
	/// @brief Vein distortion, in vein widths.
	float turbulence = 3.2f;
	/// @brief Half-width of a vein, in vein cycles; smaller is sharper.
	float sharpness = 0.32f;
	/// @brief Direction of the vein axis, in radians.
	float angle = 0.8f;
	/// @brief Noise seed for the turbulence.
	std::uint32_t seed = 1;
};

/**
 * @brief Builds a marble style from a family palette.
 * @param kind Palette to use.
 * @param seed Noise seed written into the style.
 * @return A style that paints that marble.
 */
MH_PROCEDURAL_API MarbleStyle marbleStyle(MarbleKind kind, std::uint32_t seed);

/**
 * @brief Paints veined marble.
 * @param style Marble recipe.
 * @return The material function.
 *
 * The vein is the ridge of a warped sine: `abs(sineWave(phase) * 2 - 1)` is zero at the vein
 * centre and one between veins, so one `smoothStep` turns it into a sharp line of controlled
 * width. Two fbm fields warp the phase in different directions, which is what keeps the veins
 * from looking like a single frequency grating.
 */
MH_PROCEDURAL_API SurfaceMaterial marbleMaterial(const MarbleStyle& style);

/** @brief Granite colour families. */
enum class GraniteKind : std::uint8_t {
	Grey, ///< Neutral speckled grey.
	Red,  ///< Warm red-brown with dark specks.
	Dark, ///< Charcoal with pale specks.
	Beige ///< Sandy beige with brown specks.
};

/** @brief One granite recipe: base tone, the two speckle tones and their density. */
struct GraniteStyle {
	/// @brief Base stone colour.
	glm::fvec3 base { 0.55f, 0.55f, 0.57f };
	/// @brief Dark speckle colour.
	glm::fvec3 dark { 0.28f, 0.28f, 0.31f };
	/// @brief Light speckle colour.
	glm::fvec3 light { 0.78f, 0.77f, 0.74f };
	/// @brief Speckle cells per pixel; higher is finer.
	float speckleScale = 0.55f;
	/// @brief Fraction of cells that become specks, in `[0, 1]`.
	float speckleDensity = 0.5f;
	/// @brief Frequency of the large mottle beneath the specks.
	float mottleScale = 0.02f;
	/// @brief Noise seed.
	std::uint32_t seed = 1;
};

/**
 * @brief Builds a granite style from a family palette.
 * @param kind Palette to use.
 * @param seed Noise seed written into the style.
 * @return A style that paints that granite.
 */
MH_PROCEDURAL_API GraniteStyle graniteStyle(GraniteKind kind, std::uint32_t seed);

/**
 * @brief Paints speckled granite.
 * @param style Granite recipe.
 * @return The material function.
 *
 * Granite is a *cell* texture, not a smooth field: the specks are per-cell hashes thresholded
 * at a density, which is why they stay crisp at any scale instead of blurring into mottle.
 */
MH_PROCEDURAL_API SurfaceMaterial graniteMaterial(const GraniteStyle& style);

/** @brief One brushed-metal recipe, including the wear it collects. */
struct MetalStyle {
	/// @brief Polished base colour.
	glm::fvec3 base { 0.62f, 0.64f, 0.68f };
	/// @brief Corrosion colour the wear mask fades towards.
	glm::fvec3 rust { 0.36f, 0.18f, 0.08f };
	/// @brief Direction of the brush marks, in radians.
	float brushAngle = 1.1f;
	/// @brief Stretch of the brush noise across the marks; larger is finer.
	float brushScale = 0.9f;
	/// @brief Strength of the scratch lines in `[0, 1]`.
	float scratchDensity = 0.45f;
	/// @brief Strength of the edge corrosion in `[0, 1]`; zero disables it.
	float rustStrength = 0.0f;
	/// @brief Distance from the edge, in pixels, over which corrosion fades in.
	float rustWidth = 12.0f;
	/// @brief Specular exponent multiplier of the polished areas.
	float polish = 0.85f;
	/// @brief Noise seed.
	std::uint32_t seed = 1;
};

/**
 * @brief Builds the default brushed-steel style.
 * @param seed Noise seed written into the style.
 * @return A neutral brushed steel.
 */
MH_PROCEDURAL_API MetalStyle brushedSteelStyle(std::uint32_t seed);

/**
 * @brief Paints brushed metal with optional edge corrosion.
 * @param style Metal recipe.
 * @return The material function.
 *
 * Brushing is anisotropy, not noise: the detail is a `latticeGradient2D` sampled in a frame
 * rotated to the brush direction and stretched ten-to-one along it. The scratch lines are
 * per-cell hashes of the *across* coordinate only, which is what makes them run along the
 * brush instead of being a second noise field. Corrosion is gated by the layer's signed
 * distance, so it only appears near an edge, and it lowers metalness and gloss where it does.
 */
MH_PROCEDURAL_API SurfaceMaterial brushedMetalMaterial(const MetalStyle& style);

/** @brief One masonry recipe: the brick palette and the layout on the wall. */
struct BrickStyle {
	/// @brief Mortar colour.
	glm::fvec3 mortar { 0.62f, 0.60f, 0.55f };
	/// @brief Dark end of the per-brick colour variation.
	glm::fvec3 brickDark { 0.42f, 0.18f, 0.12f };
	/// @brief Light end of the per-brick colour variation.
	glm::fvec3 brickLight { 0.66f, 0.33f, 0.22f };
	/// @brief Brick width in pixels.
	float brickWidth = 64.0f;
	/// @brief Brick height in pixels.
	float brickHeight = 26.0f;
	/// @brief Mortar joint width in pixels.
	float mortarWidth = 3.0f;
	/// @brief Height of a brick above the mortar, in grain units.
	float relief = 1.0f;
	/// @brief Per-brick colour variation in `[0, 1]`.
	float variation = 0.35f;
	/// @brief Rotation of the whole wall, in radians.
	float angle = 0.0f;
	/// @brief Noise seed for the per-brick hashes.
	std::uint32_t seed = 1;
};

/**
 * @brief Builds the default red-clay masonry style.
 * @param seed Noise seed written into the style.
 * @return A running-bond wall.
 */
MH_PROCEDURAL_API BrickStyle brickStyle(std::uint32_t seed);

/**
 * @brief Paints a running-bond brick wall.
 * @param style Masonry recipe.
 * @return The material function.
 *
 * The bond is the geometry: every other row is offset by half a brick, the joint is a
 * `smoothStep` over the distance to the nearest cell edge, and the brick colour is a hash of
 * the cell *index* so a brick is one colour across its whole face. An fbm-driven brick edge
 * would wobble with the noise; a cell grid holds the line and the noise only roughens the
 * face.
 */
MH_PROCEDURAL_API SurfaceMaterial brickMaterial(const BrickStyle& style);

/**
 * @brief Paints wind-rippled sand.
 * @param seed Noise seed.
 * @param rippleScale Multiplier on the ripple frequency; zero flattens them.
 * @return The material function.
 */
MH_PROCEDURAL_API SurfaceMaterial sandMaterial(std::uint32_t seed, float rippleScale = 1.0f);

/**
 * @brief Paints fresh snow with sparkle and soft drifts.
 * @param seed Noise seed.
 * @return The material function.
 */
MH_PROCEDURAL_API SurfaceMaterial snowMaterial(std::uint32_t seed);

/**
 * @brief Paints dry, cracked dirt with pebbles.
 * @param seed Noise seed.
 * @return The material function.
 */
MH_PROCEDURAL_API SurfaceMaterial dirtMaterial(std::uint32_t seed);

/**
 * @brief Paints rippling shallow water with foam on the crests.
 * @param seed Noise seed.
 * @param rippleScale Multiplier on the ripple frequency.
 * @return The material function.
 *
 * Water is a surface material like the others, not a shader: it answers a deep-to-shallow
 * albedo ramp, a foam mask on the wave crests, and a high gloss. What it cannot do is
 * refract, reflect or animate over time - those are shading and simulation, and both are
 * recorded as deferred in `docs/PROCEDURAL.md`.
 */
MH_PROCEDURAL_API SurfaceMaterial waterMaterial(std::uint32_t seed, float rippleScale = 1.0f);

/**
 * @brief Paints a cloud bank: grey in the thick parts, white where it thins.
 * @param seed Noise seed.
 * @param density Coverage in `[0, 1]`; larger closes the bank up.
 * @return The material function.
 */
MH_PROCEDURAL_API SurfaceMaterial cloudMaterial(std::uint32_t seed, float density = 0.5f);

/** @brief A height field a terrain blend samples, in the same units as the layer edges. */
using TerrainHeight = std::function<float(glm::fvec2)>;

/** @brief One ground material and the elevation up to which it covers the terrain. */
struct TerrainLayer {
/// @brief Upper edge of the band; layers are ordered by ascending value.
float maximumElevation = 0.0f;
/// @brief Material painted inside the band.
SurfaceMaterial material;
};

/**
 * @brief Blends ground materials by an elevation field.
 * @param elevation Height field sampled per pixel; the caller owns the noise that fills it.
 * @param layers Ground bands in ascending elevation order; an empty list paints nothing.
 * @param blendWidth Elevation range over which two neighbouring bands cross-fade.
 * @return The material function.
 *
 * Terrain is the one recipe that cannot be one per-pixel noise function: it is a *combination*
 * of surfaces chosen by a height field, and the height field is a world-generation decision
 * the caller owns. This wrapper takes that field and the bands, samples the two layers the
 * pixel sits between, and cross-fades them over @p blendWidth - so a beach of
 * `sandMaterial`, a slope of `dirtMaterial` and a peak of `snowMaterial` meet without a seam,
 * and the noise that made the elevation stays a noise call.
 *
 * @note The blend is a lerp of the two samples' albedo and grain terms. Metalness is blended
 *       too, which matters as soon as a band is water: a shoreline should not stay fully
 *       metallic half a pixel inland.
 */
MH_PROCEDURAL_API SurfaceMaterial terrainMaterial(const TerrainHeight& elevation,
											 std::span<const TerrainLayer> layers,
											 float blendWidth = 0.1f);

/**
 * @brief Paints a galaxy: a warped star band, nebula colours and a star field.
 * @param seed Noise seed.
 * @param bandAngle Rotation of the galactic band, in radians.
 * @return The material function.
 *
 * The stars are per-cell hashes above a threshold, which is what makes them points instead of
 * blobs; the band is a warped `sineWave`, and the nebula is two-colour fbm gated by the band
 * so the arms are denser than the void between them.
 */
MH_PROCEDURAL_API SurfaceMaterial galaxyMaterial(std::uint32_t seed, float bandAngle = 0.6f);

} // namespace Procedural
} // namespace Lotte

#endif // LTEMATERIALLIBRARY_HPP
