/**
 * @file MaterialLibraryTests.cpp
 * @brief Checks the natural-material recipes: range, determinism and their defining feature.
 *
 * Each material is one per-pixel function, so the checks are cheap: sample a grid, assert the
 * sample is finite and inside the displayable range, and then assert the *one property that
 * makes the recipe that material* - a brick has junctions, a wood has rings, a galaxy has
 * stars. A recipe that loses that property is not "slightly different"; it is the wrong
 * material.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Procedural/LteMaterialLibrary.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

using Lotte::Procedural::MaterialSample;
using Lotte::Procedural::SurfaceMaterial;

/// @brief Aggregated statistics of one material over a grid.
struct Scan {
	float minimumLuminance = 1.0e9f;  ///< Darkest albedo seen.
	float maximumLuminance = -1.0e9f; ///< Brightest albedo seen.
	float minimumMicro = 1.0e9f;      ///< Lowest grain height seen.
	float maximumMicro = -1.0e9f;     ///< Highest grain height seen.
	std::size_t nonFinite = 0;        ///< Samples with a NaN or infinite component.
	std::size_t outOfRange = 0;       ///< Samples whose albedo left `[0, 1]`.
	std::size_t brightStars = 0;      ///< Samples brighter than 0.95 on every channel.
};

/// @brief Samples a material on a `size x size` grid and accumulates the statistics.
Scan scan(const SurfaceMaterial& material, int size = 64, float distance = -20.0f)
{
	Scan result;
	for (int y = 0; y < size; ++y) {
		for (int x = 0; x < size; ++x) {
			const MaterialSample sample =
				material(glm::fvec2(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f),
						 distance);
			const float luminance = 0.2126f * sample.albedo.r + 0.7152f * sample.albedo.g +
									0.0722f * sample.albedo.b;
			if (!std::isfinite(luminance) || !std::isfinite(sample.micro) ||
				!std::isfinite(sample.metal) || !std::isfinite(sample.gloss)) {
				++result.nonFinite;
				continue;
			}
			if (sample.albedo.r < 0.0f || sample.albedo.r > 1.0f || sample.albedo.g < 0.0f ||
				sample.albedo.g > 1.0f || sample.albedo.b < 0.0f || sample.albedo.b > 1.0f) {
				++result.outOfRange;
			}
			result.minimumLuminance = std::min(result.minimumLuminance, luminance);
			result.maximumLuminance = std::max(result.maximumLuminance, luminance);
			result.minimumMicro = std::min(result.minimumMicro, sample.micro);
			result.maximumMicro = std::max(result.maximumMicro, sample.micro);
			if (sample.albedo.r > 0.95f && sample.albedo.g > 0.95f && sample.albedo.b > 0.95f) {
				++result.brightStars;
			}
		}
	}
	return result;
}

} // namespace

TEST_CASE("materials: a seed reproduces a material exactly", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	const SurfaceMaterial first = woodMaterial(woodStyle(WoodSpecies::Oak, 42u));
	const SurfaceMaterial second = woodMaterial(woodStyle(WoodSpecies::Oak, 42u));
	const SurfaceMaterial other = woodMaterial(woodStyle(WoodSpecies::Oak, 43u));
	for (int index = 0; index < 16; ++index) {
		const glm::fvec2 position(3.5f + static_cast<float>(index) * 7.0f, 11.25f);
		const MaterialSample a = first(position, -4.0f);
		const MaterialSample b = second(position, -4.0f);
		const MaterialSample c = other(position, -4.0f);
		REQUIRE(a.albedo == b.albedo);
		REQUIRE(a.micro == b.micro);
		REQUIRE_FALSE(a.albedo == c.albedo);
	}
}

TEST_CASE("materials: wood has rings across the grain", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	const SurfaceMaterial material = woodMaterial(woodStyle(WoodSpecies::Oak, 3u));
	// A line across the grain must show the ring contrast, not a flat tint.
	float minimum = 1.0e9f;
	float maximum = -1.0e9f;
	for (int index = 0; index < 400; ++index) {
		const MaterialSample sample = material(glm::fvec2(64.0f, static_cast<float>(index)), -8.0f);
		minimum = std::min(minimum, sample.albedo.r);
		maximum = std::max(maximum, sample.albedo.r);
	}
	REQUIRE(maximum - minimum > 0.05f);
	// The ring phase advances across the grain, so two samples far apart differ.
	const MaterialSample near = material(glm::fvec2(64.0f, 0.0f), -8.0f);
	const MaterialSample far = material(glm::fvec2(64.0f, 240.0f), -8.0f);
	REQUIRE_FALSE(near.albedo == far.albedo);
}

TEST_CASE("materials: the brick face and the mortar joint are different materials", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	const SurfaceMaterial material = brickMaterial(brickStyle(9u));
	const auto luminance = [](const MaterialSample& sample) {
		return 0.2126f * sample.albedo.r + 0.7152f * sample.albedo.g + 0.0722f * sample.albedo.b;
	};
	// Style defaults: 64 x 26 px bricks, a 3 px joint, no rotation. The middle of the first
	// brick is at (32, 13); the joint runs along x = 0.
	const MaterialSample face = material(glm::fvec2(32.5f, 13.0f), -40.0f);
	const MaterialSample joint = material(glm::fvec2(0.5f, 13.0f), -40.0f);
	REQUIRE(luminance(joint) > luminance(face));
	REQUIRE(joint.micro < face.micro);

	// Two bricks in the same course get different hashes, so the wall is not one colour.
	const MaterialSample left = material(glm::fvec2(30.0f, 13.0f), -40.0f);
	const MaterialSample right = material(glm::fvec2(95.0f, 13.0f), -40.0f);
	REQUIRE_FALSE(left.albedo == right.albedo);

	// A degenerate brick size must not divide by zero; it answers with the joint colour.
	BrickStyle degenerate = brickStyle(9u);
	degenerate.brickWidth = 0.0f;
	const MaterialSample flat = brickMaterial(degenerate)(glm::fvec2(1.0f, 1.0f), 0.0f);
	REQUIRE(std::isfinite(flat.albedo.r));
}

TEST_CASE("materials: marble has veins darker than its field", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	const MarbleStyle style = marbleStyle(MarbleKind::White, 13u);
	const SurfaceMaterial material = marbleMaterial(style);
	const float baseLuminance = 0.2126f * style.base.r + 0.7152f * style.base.g +
								0.0722f * style.base.b;
	std::size_t veinPixels = 0;
	std::size_t basePixels = 0;
	for (int y = 0; y < 128; ++y) {
		for (int x = 0; x < 128; ++x) {
			const MaterialSample sample =
				material(glm::fvec2(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f), 0.0f);
			const float luminance = 0.2126f * sample.albedo.r + 0.7152f * sample.albedo.g +
									0.0722f * sample.albedo.b;
			if (luminance < baseLuminance - 0.25f) ++veinPixels;
			if (luminance > baseLuminance - 0.05f) ++basePixels;
		}
	}
	// Both are needed: all-vein and no-vein are equally wrong.
	REQUIRE(veinPixels > 32);
	REQUIRE(basePixels > 1024);
}

TEST_CASE("materials: brushed metal is metallic, and corrodes only near an edge", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	MetalStyle style = brushedSteelStyle(21u);
	style.rustStrength = 0.8f;
	style.rustWidth = 12.0f;
	const SurfaceMaterial material = brushedMetalMaterial(style);

	// Away from any edge the recipe is metal with no corrosion at all.
	for (int index = 0; index < 32; ++index) {
		const MaterialSample sample =
			material(glm::fvec2(static_cast<float>(index) * 5.0f, 8.0f), -200.0f);
		REQUIRE(sample.metal == Catch::Approx(1.0f));
	}

	// Right at the edge the corrosion mask can fire, which lowers metalness.
	float lowestMetal = 1.0f;
	for (int index = 0; index < 512; ++index) {
		const MaterialSample sample =
			material(glm::fvec2(static_cast<float>(index) * 1.5f, 3.0f), -1.0f);
		lowestMetal = std::min(lowestMetal, sample.metal);
	}
	REQUIRE(lowestMetal < 0.9f);
}

TEST_CASE("materials: every recipe stays finite and inside the displayable range", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	std::vector<SurfaceMaterial> materials;
	for (const WoodSpecies wood : { WoodSpecies::Oak, WoodSpecies::Walnut, WoodSpecies::Cherry,
									WoodSpecies::Ebony, WoodSpecies::Pine }) {
		materials.push_back(woodMaterial(woodStyle(wood, 5u)));
	}
	for (const MarbleKind marble : { MarbleKind::White, MarbleKind::Green, MarbleKind::Black,
									 MarbleKind::Rose }) {
		materials.push_back(marbleMaterial(marbleStyle(marble, 5u)));
	}
	for (const GraniteKind granite : { GraniteKind::Grey, GraniteKind::Red, GraniteKind::Dark,
									   GraniteKind::Beige }) {
		materials.push_back(graniteMaterial(graniteStyle(granite, 5u)));
	}
	MetalStyle metal = brushedSteelStyle(5u);
	metal.rustStrength = 0.8f;
	materials.push_back(brushedMetalMaterial(metal));
	materials.push_back(brickMaterial(brickStyle(5u)));
	materials.push_back(sandMaterial(5u));
	materials.push_back(snowMaterial(5u));
	materials.push_back(dirtMaterial(5u));
	materials.push_back(waterMaterial(5u));
	materials.push_back(cloudMaterial(5u));
	materials.push_back(galaxyMaterial(5u));

	// The recipes are per-pixel functions; a NaN here becomes a black or white pixel in a
	// finished texture, which is exactly the defect nobody sees until it ships.
	for (const SurfaceMaterial& material : materials) {
		const Scan statistics = scan(material);
		CAPTURE(statistics.minimumLuminance, statistics.maximumLuminance, statistics.minimumMicro,
				statistics.maximumMicro);
		REQUIRE(statistics.nonFinite == 0);
		REQUIRE(statistics.outOfRange == 0);
		REQUIRE(statistics.maximumLuminance > statistics.minimumLuminance);
		// Grain heights are small by construction; a huge value would mean a term is unbounded.
		REQUIRE(statistics.minimumMicro >= -2.0f);
		REQUIRE(statistics.maximumMicro <= 2.0f);
	}
}

TEST_CASE("materials: the galaxy has a band, a nebula and single-pixel stars", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	const SurfaceMaterial material = galaxyMaterial(17u);
	const Scan statistics = scan(material, 128);
	// A star is a cell hash above the threshold: sampling must actually find some.
	REQUIRE(statistics.brightStars > 0);
	// And the space between them is near-black, not a uniform grey.
	REQUIRE(statistics.minimumLuminance < 0.10f);
	REQUIRE(statistics.maximumLuminance > 0.50f);

	// The band angle is a real parameter: two bands cross different pixel sets.
	const SurfaceMaterial other = galaxyMaterial(17u, 2.1f);
	REQUIRE_FALSE(material(glm::fvec2(40.5f, 70.5f), 0.0f).albedo ==
  other(glm::fvec2(40.5f, 70.5f), 0.0f).albedo);
}

TEST_CASE("materials: water has a shading ramp and clouds thicken with density", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	const SurfaceMaterial water = waterMaterial(6u);
	const Scan waves = scan(water);
	// Deep troughs and bright foam crests: the ramp is the material.
	REQUIRE(waves.maximumLuminance - waves.minimumLuminance > 0.10f);
	const MaterialSample crest = water(glm::fvec2(10.0f, 10.0f), 0.0f);
	REQUIRE(crest.shine >= 0.9f);
	REQUIRE(crest.gloss > 30.0f);

	// Density slides the coverage threshold, so a thick bank is brighter on average.
	const SurfaceMaterial thin = cloudMaterial(8u, 0.15f);
	const SurfaceMaterial thick = cloudMaterial(8u, 0.9f);
	float thinSum = 0.0f;
	float thickSum = 0.0f;
	for (int y = 0; y < 32; ++y) {
		for (int x = 0; x < 32; ++x) {
			const glm::fvec2 position(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
			thinSum += thin(position, 0.0f).albedo.r;
			thickSum += thick(position, 0.0f).albedo.r;
		}
	}
	REQUIRE(thickSum > thinSum);
}

TEST_CASE("materials: a terrain blend cross-fades at the band edges", "[procedural][materials]")
{
	using namespace Lotte::Procedural;
	const SurfaceMaterial sand = sandMaterial(1u);
	const SurfaceMaterial dirt = dirtMaterial(2u);
	const SurfaceMaterial snow = snowMaterial(3u);
	std::vector<TerrainLayer> layers {
		{ 1.0f, sand },
		{ 10.0f, dirt },
		{ 100.0f, snow },
	};

	// A flat height field makes the expected band exact.
	float height = 0.5f;
	const TerrainHeight elevation = [&height](glm::fvec2) { return height; };
	const SurfaceMaterial terrain = terrainMaterial(elevation, layers, 0.5f);
	const glm::fvec2 probe(12.5f, 7.5f);

	// Below the first edge: the first band, untouched.
	REQUIRE(terrain(probe, 0.0f).albedo == sand(probe, 0.0f).albedo);
	// Well inside a band: that band, untouched.
	height = 5.0f;
	REQUIRE(terrain(probe, 0.0f).albedo == dirt(probe, 0.0f).albedo);
	height = 50.0f;
	REQUIRE(terrain(probe, 0.0f).albedo == snow(probe, 0.0f).albedo);
	// Above the last edge the final band still covers, so the texture does not go blank.
	height = 1000.0f;
	REQUIRE(terrain(probe, 0.0f).albedo == snow(probe, 0.0f).albedo);

	// Inside the fade the result is between the two bands, not one of them.
	height = 1.25f;
	const glm::fvec3 blended = terrain(probe, 0.0f).albedo;
	REQUIRE_FALSE(blended == sand(probe, 0.0f).albedo);
	REQUIRE_FALSE(blended == dirt(probe, 0.0f).albedo);

	// An empty band list paints nothing rather than reading past the end.
	const SurfaceMaterial empty = terrainMaterial(elevation, {}, 0.5f);
	REQUIRE(empty(probe, 0.0f).albedo == glm::fvec3(1.0f));
}
