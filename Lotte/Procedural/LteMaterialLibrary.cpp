/**
 * @file LteMaterialLibrary.cpp
 * @brief The natural-material recipes: composition of the noise and pattern primitives.
 *
 * Every recipe below is the same three steps, which is what keeps them comparable:
 *
 * 1. a **structure** - rings, veins, joints, cells, bands - from a waveform, a grid or a cell
 *    hash, usually in a rotated frame;
 * 2. a **warp** of that structure's coordinate by a low-frequency fbm, so it is not a
 *    mathematical pattern;
 * 3. a **surface** - albedo tint, a grain height, and the metal/gloss answer - from the
 *    structure plus one-octave detail.
 *
 * The rule from `docs/PROCEDURAL.md` holds throughout: no local noise, no hand-rolled
 * smoothstep, no private hash. Everything comes from `EuphNoise.hpp` and Elvavena, because a
 * second implementation is a second thing to keep in sync.
 */
#include "LteMaterialLibrary.hpp"
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace Lotte {
namespace Procedural {

namespace {

using Elv::Util::clamp01;
using Elv::Util::lerp;

/// @brief Octave-summed gradient noise: the base drift of every recipe.
float fbm(glm::fvec2 position, std::uint32_t seed, std::uint32_t octaves = 4)
{
	return Euph::Util::Noise::latticeGradientFbm2D(position.x, position.y, seed, octaves);
}

/// @brief One-octave gradient noise: the fine detail, deliberately not summed.
float detail(glm::fvec2 position, std::uint32_t seed)
{
	return Euph::Util::Noise::latticeGradient2D(position.x, position.y, seed);
}

/// @brief Rotates a position into a frame whose `y` axis points along @p angle.
glm::fvec2 rotated(glm::fvec2 position, float angle)
{
	const float cosine = std::cos(angle);
	const float sine = std::sin(angle);
	return glm::fvec2(position.x * cosine + position.y * sine,
					  -position.x * sine + position.y * cosine);
}

/// @brief One random value per `1 / scale`-sized cell, at a pixel position.
float cellHash(glm::fvec2 position, float scale, std::uint32_t seed)
{
	const auto cellX = static_cast<std::int32_t>(std::floor(position.x * scale));
	const auto cellY = static_cast<std::int32_t>(std::floor(position.y * scale));
	return Euph::Util::Noise::cellRandom2D(cellX, cellY, seed);
}

/// @brief Clamps a colour into the displayable range after a tint or a lerp.
glm::fvec3 clamped(glm::fvec3 colour)
{
	return glm::clamp(colour, 0.0f, 1.0f);
}

} // namespace

WoodStyle woodStyle(WoodSpecies species, std::uint32_t seed)
{
	WoodStyle style;
	style.seed = seed;
	switch (species) {
		case WoodSpecies::Oak:
			style.earlyWood = glm::fvec3(0.66f, 0.47f, 0.28f);
			style.lateWood = glm::fvec3(0.38f, 0.24f, 0.12f);
			style.ringsPerPixel = 0.055f;
			style.warp = 1.6f;
			style.poreStrength = 0.35f;
			break;
		case WoodSpecies::Walnut:
			style.earlyWood = glm::fvec3(0.44f, 0.29f, 0.18f);
			style.lateWood = glm::fvec3(0.20f, 0.12f, 0.07f);
			style.ringsPerPixel = 0.042f;
			style.warp = 1.2f;
			style.poreStrength = 0.22f;
			break;
		case WoodSpecies::Cherry:
			style.earlyWood = glm::fvec3(0.74f, 0.40f, 0.26f);
			style.lateWood = glm::fvec3(0.45f, 0.20f, 0.12f);
			style.ringsPerPixel = 0.05f;
			style.warp = 1.4f;
			style.poreStrength = 0.16f;
			break;
		case WoodSpecies::Ebony:
			style.earlyWood = glm::fvec3(0.16f, 0.13f, 0.12f);
			style.lateWood = glm::fvec3(0.05f, 0.04f, 0.04f);
			style.ringsPerPixel = 0.09f;
			style.warp = 0.9f;
			style.poreStrength = 0.10f;
			break;
		case WoodSpecies::Pine:
		default:
			style.earlyWood = glm::fvec3(0.90f, 0.78f, 0.52f);
			style.lateWood = glm::fvec3(0.70f, 0.52f, 0.28f);
			style.ringsPerPixel = 0.03f;
			style.warp = 1.8f;
			style.poreStrength = 0.25f;
			break;
	}
	return style;
}

SurfaceMaterial woodMaterial(const WoodStyle& style)
{
	return [style](glm::fvec2 position, float) -> MaterialSample {
		const glm::fvec2 local = rotated(position, style.grainAngle);
		// Step 1: the rings, measured across the grain.
		const float warp =
			fbm(glm::fvec2(local.x * 0.004f, local.y * 0.004f), style.seed + 3u, 4) - 0.5f;
		const float ringPhase = local.y * style.ringsPerPixel + warp * style.warp;
		// Step 2: the late-wood band is the last part of each ring, not half of a sine.
		const float band =
			Elv::Util::smoothStep(0.55f, 0.95f, Euph::Util::Noise::sineWave(ringPhase));
		// Step 3: albedo, fibre and pores.
		glm::fvec3 colour = lerp(style.earlyWood, style.lateWood, band);
		const float fibre =
			detail(glm::fvec2(local.x * 0.02f, local.y * style.fibreScale), style.seed + 7u);
		// Pores are cells above a threshold: sparse by construction, and one octave lighter
		// than the grain around them.
		const float pore =
			Elv::Util::smoothStep(0.82f, 0.96f, cellHash(position, 0.6f, style.seed + 11u)) *
			style.poreStrength;
		colour *= 0.93f + 0.14f * fibre;
		colour *= 1.0f - 0.35f * pore;

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.micro = (band - 0.5f) * 0.35f + (fibre - 0.5f) * 0.25f - pore * 0.5f;
		sample.gloss = 18.0f;
		return sample;
	};
}

MarbleStyle marbleStyle(MarbleKind kind, std::uint32_t seed)
{
	MarbleStyle style;
	style.seed = seed;
	switch (kind) {
		case MarbleKind::White:
			style.base = glm::fvec3(0.90f, 0.89f, 0.86f);
			style.vein = glm::fvec3(0.42f, 0.42f, 0.44f);
			break;
		case MarbleKind::Green:
			style.base = glm::fvec3(0.18f, 0.32f, 0.26f);
			style.vein = glm::fvec3(0.62f, 0.74f, 0.66f);
			style.turbulence = 3.6f;
			break;
		case MarbleKind::Black:
			style.base = glm::fvec3(0.07f, 0.07f, 0.08f);
			style.vein = glm::fvec3(0.86f, 0.86f, 0.84f);
			style.turbulence = 2.8f;
			style.sharpness = 0.22f;
			break;
		case MarbleKind::Rose:
		default:
			style.base = glm::fvec3(0.84f, 0.68f, 0.64f);
			style.vein = glm::fvec3(0.56f, 0.26f, 0.22f);
			style.turbulence = 3.0f;
			break;
	}
	return style;
}

SurfaceMaterial marbleMaterial(const MarbleStyle& style)
{
	return [style](glm::fvec2 position, float) -> MaterialSample {
		const glm::fvec2 local = rotated(position, style.angle);
		// Two independent warps of the vein phase: one only slides the veins, two bend them.
		const float warpA = fbm(position * 0.003f, style.seed + 1u, 4) - 0.5f;
		const float warpB = fbm(position * 0.004f, style.seed + 2u, 5) - 0.5f;
		const float phase = (local.x + local.y * 0.35f) * style.veinFrequency +
							style.turbulence * (warpA + warpB);
		// Zero at a vein centre and one between veins: the ridge of the warped sine.
		const float ridge = std::abs(Euph::Util::Noise::sineWave(phase) * 2.0f - 1.0f);
		const float vein = 1.0f - Elv::Util::smoothStep(0.0f, style.sharpness, ridge);
		const float cloud = fbm(position * 0.01f, style.seed + 5u, 3);

		glm::fvec3 colour = lerp(style.base, style.vein, vein * 0.9f);
		colour = lerp(colour, colour * 1.10f, cloud * 0.30f);

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.micro = vein * 0.12f - (cloud - 0.5f) * 0.18f;
		sample.shine = 0.25f;
		sample.gloss = 34.0f;
		return sample;
	};
}

GraniteStyle graniteStyle(GraniteKind kind, std::uint32_t seed)
{
	GraniteStyle style;
	style.seed = seed;
	switch (kind) {
		case GraniteKind::Grey:
			style.base = glm::fvec3(0.55f, 0.55f, 0.57f);
			style.dark = glm::fvec3(0.28f, 0.28f, 0.31f);
			style.light = glm::fvec3(0.78f, 0.77f, 0.74f);
			break;
		case GraniteKind::Red:
			style.base = glm::fvec3(0.52f, 0.30f, 0.26f);
			style.dark = glm::fvec3(0.26f, 0.14f, 0.12f);
			style.light = glm::fvec3(0.74f, 0.52f, 0.44f);
			break;
		case GraniteKind::Dark:
			style.base = glm::fvec3(0.22f, 0.22f, 0.24f);
			style.dark = glm::fvec3(0.10f, 0.10f, 0.12f);
			style.light = glm::fvec3(0.62f, 0.62f, 0.64f);
			style.speckleDensity = 0.35f;
			break;
		case GraniteKind::Beige:
		default:
			style.base = glm::fvec3(0.70f, 0.62f, 0.52f);
			style.dark = glm::fvec3(0.44f, 0.36f, 0.28f);
			style.light = glm::fvec3(0.88f, 0.82f, 0.72f);
			break;
	}
	return style;
}

SurfaceMaterial graniteMaterial(const GraniteStyle& style)
{
	return [style](glm::fvec2 position, float) -> MaterialSample {
		const float mottle = fbm(position * style.mottleScale, style.seed + 1u, 4);
		glm::fvec3 colour = lerp(style.base * 0.86f, style.base * 1.12f, mottle);
		// Two independent hash channels so a cell can be dark, light or neither.
		const float density = clamp01(style.speckleDensity);
		const float darkSpeck = cellHash(position, style.speckleScale, style.seed + 2u);
		const float lightSpeck = cellHash(position, style.speckleScale, style.seed + 3u);
		if (darkSpeck > 1.0f - density * 0.5f) colour = lerp(colour, style.dark, 0.75f);
		if (lightSpeck > 1.0f - density * 0.3f) colour = lerp(colour, style.light, 0.60f);

		MaterialSample sample;
		sample.albedo = clamped(colour);
		const float speck = Elv::Util::smoothStep(0.55f, 0.75f, std::max(darkSpeck, lightSpeck));
		sample.micro = (mottle - 0.5f) * 0.16f + speck * 0.10f;
		sample.gloss = 14.0f;
		return sample;
	};
}

MetalStyle brushedSteelStyle(std::uint32_t seed)
{
	MetalStyle style;
	style.seed = seed;
	return style;
}

SurfaceMaterial brushedMetalMaterial(const MetalStyle& style)
{
	return [style](glm::fvec2 position, float distance) -> MaterialSample {
		const glm::fvec2 local = rotated(position, style.brushAngle);
		// Stretched one octave: fine across the brush, very slow along it. That ratio is the
		// anisotropy; a second octave would just add another grating.
		const float streak =
			detail(glm::fvec2(local.x * 0.02f, local.y * style.brushScale), style.seed + 1u);
		const float fine = detail(glm::fvec2(local.x * 0.4f, local.y * 3.0f), style.seed + 2u);
		// Scratches are a hash of the across coordinate only, so each line runs along the brush.
		const float scratchLine = Euph::Util::Noise::cellRandom2D(
			static_cast<std::int32_t>(std::floor(local.y * 0.55f)), 0, style.seed + 3u);
		const float scratch =
			Elv::Util::smoothStep(0.90f, 0.99f, scratchLine) * clamp01(style.scratchDensity);

		glm::fvec3 colour = style.base * (0.88f + 0.18f * streak);
		colour = lerp(colour, style.base * 1.22f, fine * 0.25f);
		colour = lerp(colour, colour * 0.55f, scratch);

		float corrosion = 0.0f;
		if (style.rustStrength > 0.0f) {
			// Corrosion lives near an edge: the signed distance is the only cue a material has
			// about where the layer ends.
			const float edge = 1.0f - Elv::Util::smoothStep(0.0f, style.rustWidth, -distance);
			const float patch =
				Elv::Util::smoothStep(0.45f, 0.75f, fbm(position * 0.05f, style.seed + 5u, 4));
			corrosion = clamp01(edge * patch * style.rustStrength);
			colour = lerp(colour, style.rust, corrosion);
		}

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.metal = 1.0f - corrosion;
		sample.shine = 0.55f * (1.0f - corrosion);
		sample.gloss = lerp(style.polish * 60.0f, 6.0f, corrosion);
		sample.micro = (streak - 0.5f) * 0.16f + (fine - 0.5f) * 0.10f - scratch * 0.35f;
		return sample;
	};
}

BrickStyle brickStyle(std::uint32_t seed)
{
	BrickStyle style;
	style.seed = seed;
	return style;
}

SurfaceMaterial brickMaterial(const BrickStyle& style)
{
	return [style](glm::fvec2 position, float) -> MaterialSample {
		const float rough = fbm(position * 0.08f, style.seed + 2u, 3);
		if (!(style.brickWidth > 0.0f) || !(style.brickHeight > 0.0f)) {
			// A degenerate bond has no bricks to paint; the joint colour is the honest answer.
			MaterialSample flat;
			flat.albedo = clamped(style.mortar * (0.84f + 0.22f * rough));
			return flat;
		}

		const glm::fvec2 local = rotated(position, style.angle);
		const float row = std::floor(local.y / style.brickHeight);
		// Running bond: every other course is offset by half a brick.
		const float offset =
			(static_cast<std::int32_t>(row) & 1) != 0 ? style.brickWidth * 0.5f : 0.0f;
		const float shiftedX = local.x + offset;
		const float column = std::floor(shiftedX / style.brickWidth);
		const float inX = shiftedX - column * style.brickWidth;
		const float inY = local.y - row * style.brickHeight;
		const float edge = std::min(std::min(inX, style.brickWidth - inX),
									std::min(inY, style.brickHeight - inY));
		const float mortar = 1.0f - Elv::Util::smoothStep(style.mortarWidth * 0.5f,
														  style.mortarWidth, edge);
		// One colour per brick: the hash is of the cell index, not of the pixel.
		const float variation = Euph::Util::Noise::cellRandom2D(
			static_cast<std::int32_t>(column), static_cast<std::int32_t>(row), style.seed + 1u);
		const float tone =
			clamp01(0.30f + 0.55f * variation + (rough - 0.5f) * 0.5f * clamp01(style.variation));
		glm::fvec3 brick = lerp(style.brickDark, style.brickLight, tone);
		brick *= 0.94f + 0.12f * rough;
		const glm::fvec3 joint = style.mortar * (0.84f + 0.22f * rough);

		MaterialSample sample;
		sample.albedo = clamped(lerp(brick, joint, mortar));
		sample.micro = (1.0f - mortar) * style.relief * 0.35f + (rough - 0.5f) * 0.22f -
					   mortar * 0.30f;
		sample.gloss = 4.0f;
		return sample;
	};
}

SurfaceMaterial sandMaterial(std::uint32_t seed, float rippleScale)
{
	return [seed, rippleScale](glm::fvec2 position, float) -> MaterialSample {
		const glm::fvec2 local = rotated(position, 0.3f);
		// Wind ripples: a triangle wave has a sharp crest and a long lee face, which is what a
		// dune profile looks like; a sine reads as a quilt.
		const float warp = fbm(local * 0.01f, seed + 1u, 3) * 3.0f;
		const float ripple =
			Euph::Util::Noise::triangleWave(local.x * 0.05f * rippleScale + warp);
		const float grain = cellHash(position, 1.2f, seed + 2u);
		const glm::fvec3 dark(0.62f, 0.51f, 0.33f);
		const glm::fvec3 light(0.86f, 0.76f, 0.55f);
		glm::fvec3 colour = lerp(dark, light, clamp01(0.30f + 0.45f * ripple + 0.25f * grain));
		const float speck =
			Elv::Util::smoothStep(0.90f, 1.0f, cellHash(position, 0.8f, seed + 3u));
		colour = lerp(colour, glm::fvec3(0.45f, 0.38f, 0.28f), speck * 0.35f);

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.micro = (ripple - 0.5f) * 0.22f + (grain - 0.5f) * 0.12f;
		sample.gloss = 2.0f;
		return sample;
	};
}

SurfaceMaterial snowMaterial(std::uint32_t seed)
{
	return [seed](glm::fvec2 position, float) -> MaterialSample {
		const float drift = fbm(position * 0.02f, seed + 1u, 4);
		// A sparkle is one cell above a high threshold: rare, single-pixel and brighter than
		// the snow around it. A smooth highlight would read as a wet patch instead.
		const float sparkle =
			Elv::Util::smoothStep(0.965f, 1.0f, cellHash(position, 0.9f, seed + 2u));
		glm::fvec3 colour =
			lerp(glm::fvec3(0.78f, 0.84f, 0.94f), glm::fvec3(0.98f, 0.99f, 1.0f), drift);
		colour += glm::fvec3(sparkle * 0.25f);

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.micro = (drift - 0.5f) * 0.30f + sparkle * 0.10f;
		sample.shine = 0.15f;
		sample.gloss = 12.0f;
		return sample;
	};
}

SurfaceMaterial dirtMaterial(std::uint32_t seed)
{
	return [seed](glm::fvec2 position, float) -> MaterialSample {
		const float clump = fbm(position * 0.03f, seed + 1u, 4);
		const float pebble =
			Elv::Util::smoothStep(0.93f, 1.0f, cellHash(position, 0.7f, seed + 2u));
		// Cracks are the ridge of an fbm: `|noise - 0.5|` is zero on the ridge line, so one
		// smoothStep turns it into a narrow dark seam instead of a blotch.
		const float ridge =
			std::abs(fbm(position * 0.02f, seed + 3u, 3) - 0.5f) * 2.0f;
		const float crack = 1.0f - Elv::Util::smoothStep(0.0f, 0.09f, ridge);
		glm::fvec3 colour =
			lerp(glm::fvec3(0.30f, 0.23f, 0.16f), glm::fvec3(0.48f, 0.38f, 0.26f), clump);
		colour = lerp(colour, glm::fvec3(0.55f, 0.52f, 0.48f), pebble);
		colour *= 1.0f - crack * 0.55f;

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.micro = (clump - 0.5f) * 0.28f + pebble * 0.18f - crack * 0.35f;
		sample.gloss = 3.0f;
		return sample;
	};
}

SurfaceMaterial waterMaterial(std::uint32_t seed, float rippleScale)
{
	return [seed, rippleScale](glm::fvec2 position, float) -> MaterialSample {
		// Two crossing wave trains with different directions: one train is a corduroy pattern,
		// two interfere into the irregular chop a water surface has.
		const float rippleA = Euph::Util::Noise::sineWave(
			(position.x * 0.8f + position.y * 0.35f) * 0.05f * rippleScale +
			fbm(position * 0.01f, seed + 1u, 3) * 4.0f);
		const float rippleB = Euph::Util::Noise::sineWave(
			(position.x * -0.4f + position.y * 0.9f) * 0.07f * rippleScale +
			fbm(position * 0.013f, seed + 2u, 3) * 3.0f);
		const float waves = clamp01((rippleA + rippleB) * 0.5f);
		// Foam only on the crests, and only where a crest meets a large patch, so the whole
		// surface does not froth uniformly.
		const float foam = Elv::Util::smoothStep(0.86f, 1.0f, waves) *
						   Elv::Util::smoothStep(0.5f, 0.8f, fbm(position * 0.02f, seed + 3u, 3));
		glm::fvec3 colour =
			lerp(glm::fvec3(0.03f, 0.14f, 0.20f), glm::fvec3(0.16f, 0.42f, 0.48f), waves);
		colour = lerp(colour, glm::fvec3(0.95f, 0.97f, 1.0f), foam);

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.micro = (waves - 0.5f) * 0.18f;
		sample.metal = 0.10f;
		sample.shine = 1.0f;
		sample.gloss = 70.0f;
		return sample;
	};
}

SurfaceMaterial cloudMaterial(std::uint32_t seed, float density)
{
	const float coverageBias = clamp01(density);
	return [seed, coverageBias](glm::fvec2 position, float) -> MaterialSample {
		const float base = fbm(position * 0.006f, seed + 1u, 6);
		const float texture = fbm(position * 0.03f, seed + 2u, 4);
		// `density` slides the threshold; the sum of a broad and a fine field is what gives a
		// cloud a soft body with a ragged edge.
		const float coverage =
			clamp01((base * 0.72f + texture * 0.28f - (1.0f - coverageBias)) * 1.8f);
		glm::fvec3 colour =
			lerp(glm::fvec3(0.52f, 0.55f, 0.63f), glm::fvec3(1.0f), coverage);

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.micro = (texture - 0.5f) * 0.20f;
		sample.gloss = 6.0f;
		return sample;
	};
}

SurfaceMaterial terrainMaterial(const TerrainHeight& elevation,
std::span<const TerrainLayer> layers, float blendWidth)
{
// The layers are copied into the closure: a material outlives the description that built it,
// and a `std::span` of a temporary would dangle the moment the atlas builder moved on.
const std::vector<TerrainLayer> bands(layers.begin(), layers.end());
return [elevation, bands, blendWidth](glm::fvec2 position, float distance) -> MaterialSample {
if (bands.empty()) return MaterialSample {};
const float height = elevation ? elevation(position) : 0.0f;
std::size_t upper = 0;
while (upper < bands.size() && height > bands[upper].maximumElevation) ++upper;
// Below the first edge and above the last one the extreme band covers everything; only
// the interior edges are a blend.
if (upper == 0) return bands.front().material(position, distance);
if (upper >= bands.size()) return bands.back().material(position, distance);

const MaterialSample lower = bands[upper - 1].material(position, distance);
const MaterialSample higher = bands[upper].material(position, distance);
const float edge = bands[upper - 1].maximumElevation;
const float t = blendWidth > 0.0f
? Elv::Util::smoothStep(edge, edge + blendWidth, height)
: 1.0f;

MaterialSample blended;
blended.albedo = clamped(lerp(lower.albedo, higher.albedo, t));
blended.micro = lerp(lower.micro, higher.micro, t);
blended.metal = lerp(lower.metal, higher.metal, t);
blended.shine = lerp(lower.shine, higher.shine, t);
blended.gloss = lerp(lower.gloss, higher.gloss, t);
return blended;
};
}

SurfaceMaterial galaxyMaterial(std::uint32_t seed, float bandAngle)
{
	return [seed, bandAngle](glm::fvec2 position, float) -> MaterialSample {
		const glm::fvec2 local = rotated(position, bandAngle);
		const float warp = fbm(position * 0.003f, seed + 1u, 4) - 0.5f;
		const float bandPhase = local.y * 0.004f + warp * 1.6f;
		const float band =
			Elv::Util::smoothStep(0.25f, 0.75f, Euph::Util::Noise::sineWave(bandPhase));
		const float nebula = fbm(position * 0.006f, seed + 2u, 5);
		glm::fvec3 colour = lerp(glm::fvec3(0.02f, 0.02f, 0.05f),
								 glm::fvec3(0.16f, 0.11f, 0.28f), band * nebula);
		colour = lerp(colour, glm::fvec3(0.45f, 0.25f, 0.50f), band * band * nebula * 0.6f);
		// A star is one cell above a high threshold: single-pixel points, not noise blobs.
		const float star = cellHash(position, 1.5f, seed + 3u);
		if (star > 0.993f) {
			const float brightness = clamp01((star - 0.993f) / 0.007f);
			colour = lerp(colour, glm::fvec3(1.0f), brightness);
		}

		MaterialSample sample;
		sample.albedo = clamped(colour);
		sample.micro = (nebula - 0.5f) * 0.08f;
		sample.gloss = 8.0f;
		return sample;
	};
}

} // namespace Procedural
} // namespace Lotte
