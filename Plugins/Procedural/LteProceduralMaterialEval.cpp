/**
 * @file LteProceduralMaterialEval.cpp
 * @brief CPU evaluation of a packed procedural-material block - the recipe half of the block.
 *
 * These functions used to live in `Lib/Lotte/Procedural/LteMaterialGpu.cpp`. The block itself
 * (`ProceduralMaterialParams`, `ProceduralRecipe`, `ProceduralSample`) and the compute passes
 * that upload it stay in Lotte (`Lotte::Procedural`); reconstructing the recipe the block names
 * needs the recipe library, which is this plugin.
 */
#include <Procedural/LteProceduralMaterialEval.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <string_view>

namespace Lotte {
namespace Procedural {
namespace {

glm::fvec4 colour(const glm::fvec3& value) noexcept
{
	return glm::fvec4(value, 1.0f);
}

} // namespace


ProceduralMaterialParams proceduralParams(const WoodStyle& style)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Wood),
		256u, 256u, style.seed);
	params.colour0 = colour(style.earlyWood);
	params.colour1 = colour(style.lateWood);
	params.params0 = glm::fvec4(style.ringsPerPixel, style.warp, style.grainAngle,
		style.fibreScale);
	params.params1.x = style.poreStrength;
	return params;
}

ProceduralMaterialParams proceduralParams(const MarbleStyle& style)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Marble),
		256u, 256u, style.seed);
	params.colour0 = colour(style.base);
	params.colour1 = colour(style.vein);
	params.params0 = glm::fvec4(style.veinFrequency, style.turbulence, style.sharpness,
		style.angle);
	return params;
}

ProceduralMaterialParams proceduralParams(const GraniteStyle& style)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Granite),
		256u, 256u, style.seed);
	params.colour0 = colour(style.base);
	params.colour1 = colour(style.dark);
	params.colour2 = colour(style.light);
	params.params0 = glm::fvec4(style.speckleScale, style.speckleDensity, style.mottleScale, 0.0f);
	return params;
}

ProceduralMaterialParams proceduralParams(const MetalStyle& style)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(
		static_cast<std::uint32_t>(ProceduralRecipe::BrushedMetal), 256u, 256u, style.seed);
	params.colour0 = colour(style.base);
	params.colour1 = colour(style.rust);
	params.params0 = glm::fvec4(style.brushAngle, style.brushScale, style.scratchDensity,
		style.rustStrength);
	params.params1 = glm::fvec4(style.rustWidth, style.polish, 0.0f, 0.0f);
	return params;
}

ProceduralMaterialParams proceduralParams(const BrickStyle& style)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Brick),
		256u, 256u, style.seed);
	params.colour0 = colour(style.mortar);
	params.colour1 = colour(style.brickDark);
	params.colour2 = colour(style.brickLight);
	params.params0 = glm::fvec4(style.brickWidth, style.brickHeight, style.mortarWidth,
		style.relief);
	params.params1 = glm::fvec4(style.variation, style.angle, 0.0f, 0.0f);
	return params;
}

ProceduralMaterialParams proceduralParamsForSand(std::uint32_t seed, float rippleScale)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Sand),
		256u, 256u, seed);
	params.params0.x = rippleScale;
	return params;
}

ProceduralMaterialParams proceduralParamsForSnow(std::uint32_t seed)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Snow),
		256u, 256u, seed);
	return params;
}

ProceduralMaterialParams proceduralParamsForDirt(std::uint32_t seed)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Dirt),
		256u, 256u, seed);
	return params;
}

ProceduralMaterialParams proceduralParamsForWater(std::uint32_t seed, float rippleScale)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Water),
		256u, 256u, seed);
	params.params0.x = rippleScale;
	return params;
}

ProceduralMaterialParams proceduralParamsForCloud(std::uint32_t seed, float density)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Cloud),
		256u, 256u, seed);
	params.params0.x = density;
	return params;
}

ProceduralMaterialParams proceduralParamsForGalaxy(std::uint32_t seed, float bandAngle)
{
	ProceduralMaterialParams params;
	params.recipeAndSize = glm::uvec4(static_cast<std::uint32_t>(ProceduralRecipe::Galaxy),
		256u, 256u, seed);
	params.params0.x = bandAngle;
	return params;
}

ProceduralMaterialParams withExtent(ProceduralMaterialParams params, std::uint32_t width,
		std::uint32_t height) noexcept
{
	params.recipeAndSize.y = width;
	params.recipeAndSize.z = height;
	return params;
}

SurfaceMaterial makeProceduralMaterial(const ProceduralMaterialParams& params)
{
	const auto recipe = static_cast<ProceduralRecipe>(params.recipeAndSize.x);
	const std::uint32_t seed = params.recipeAndSize.w;
	switch (recipe) {
	case ProceduralRecipe::Wood: {
		WoodStyle style;
		style.seed = seed;
		style.earlyWood = glm::vec3(params.colour0);
		style.lateWood = glm::vec3(params.colour1);
		style.ringsPerPixel = params.params0.x;
		style.warp = params.params0.y;
		style.grainAngle = params.params0.z;
		style.fibreScale = params.params0.w;
		style.poreStrength = params.params1.x;
		return woodMaterial(style);
	}
	case ProceduralRecipe::Marble: {
		MarbleStyle style;
		style.seed = seed;
		style.base = glm::vec3(params.colour0);
		style.vein = glm::vec3(params.colour1);
		style.veinFrequency = params.params0.x;
		style.turbulence = params.params0.y;
		style.sharpness = params.params0.z;
		style.angle = params.params0.w;
		return marbleMaterial(style);
	}
	case ProceduralRecipe::Granite: {
		GraniteStyle style;
		style.seed = seed;
		style.base = glm::vec3(params.colour0);
		style.dark = glm::vec3(params.colour1);
		style.light = glm::vec3(params.colour2);
		style.speckleScale = params.params0.x;
		style.speckleDensity = params.params0.y;
		style.mottleScale = params.params0.z;
		return graniteMaterial(style);
	}
	case ProceduralRecipe::BrushedMetal: {
		MetalStyle style;
		style.seed = seed;
		style.base = glm::vec3(params.colour0);
		style.rust = glm::vec3(params.colour1);
		style.brushAngle = params.params0.x;
		style.brushScale = params.params0.y;
		style.scratchDensity = params.params0.z;
		style.rustStrength = params.params0.w;
		style.rustWidth = params.params1.x;
		style.polish = params.params1.y;
		return brushedMetalMaterial(style);
	}
	case ProceduralRecipe::Brick: {
		BrickStyle style;
		style.seed = seed;
		style.mortar = glm::vec3(params.colour0);
		style.brickDark = glm::vec3(params.colour1);
		style.brickLight = glm::vec3(params.colour2);
		style.brickWidth = params.params0.x;
		style.brickHeight = params.params0.y;
		style.mortarWidth = params.params0.z;
		style.relief = params.params0.w;
		style.variation = params.params1.x;
		style.angle = params.params1.y;
		return brickMaterial(style);
	}
	case ProceduralRecipe::Sand:
		return sandMaterial(seed, params.params0.x);
	case ProceduralRecipe::Snow:
		return snowMaterial(seed);
	case ProceduralRecipe::Dirt:
		return dirtMaterial(seed);
	case ProceduralRecipe::Water:
		return waterMaterial(seed, params.params0.x);
	case ProceduralRecipe::Cloud:
		return cloudMaterial(seed, params.params0.x);
	case ProceduralRecipe::Galaxy:
		return galaxyMaterial(seed, params.params0.x);
	default:
		return [](glm::fvec2, float) { return MaterialSample {}; };
	}
}

MaterialSample evaluateProceduralMaterial(const ProceduralMaterialParams& params,
		glm::fvec2 position, float signedDistance)
{
	const SurfaceMaterial material = makeProceduralMaterial(params);
	return material(position, signedDistance);
}

ProceduralSample packProceduralSample(const MaterialSample& sample) noexcept
{
	ProceduralSample packed;
	packed.albedoMicro = glm::fvec4(sample.albedo, sample.micro);
	packed.surface = glm::fvec4(sample.metal, sample.shine, sample.gloss, 0.0f);
	return packed;
}

MaterialSample unpackProceduralSample(const ProceduralSample& sample) noexcept
{
	MaterialSample unpacked;
	unpacked.albedo = glm::vec3(sample.albedoMicro);
	unpacked.micro = sample.albedoMicro.a;
	unpacked.metal = sample.surface.x;
	unpacked.shine = sample.surface.y;
	unpacked.gloss = sample.surface.z;
	return unpacked;
}

std::vector<ProceduralSample> generateProceduralSamples(const ProceduralMaterialParams& params)
{
	const std::uint32_t width = params.recipeAndSize.y;
	const std::uint32_t height = params.recipeAndSize.z;
	if (width == 0 || height == 0)
		return {};
	const SurfaceMaterial material = makeProceduralMaterial(params);
	const float signedDistance = params.params3.x;
	std::vector<ProceduralSample> samples(std::size_t(width) * height);
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			const glm::fvec2 position(float(x) + 0.5f, float(y) + 0.5f);
			samples[std::size_t(y) * width + x] =
				packProceduralSample(material(position, signedDistance));
		}
	}
	return samples;
}

std::vector<ProceduralSample> bakeSurfaceMaterial(const SurfaceMaterial& material,
		std::uint32_t width, std::uint32_t height, float signedDistance)
{
	if (width == 0 || height == 0 || !material) {
		return {};
	}
	std::vector<ProceduralSample> samples(std::size_t(width) * height);
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			const glm::fvec2 position(float(x) + 0.5f, float(y) + 0.5f);
			samples[std::size_t(y) * width + x] =
				packProceduralSample(material(position, signedDistance));
		}
	}
	return samples;
}

ProceduralSample evaluateTerrainPixel(const TerrainGpuParams& params, float height,
		glm::fvec2 position)
{
	if (params.layers.empty())
		return packProceduralSample(MaterialSample {});
	std::size_t upper = 0;
	while (upper < params.layers.size() && height > params.layers[upper].maximumElevation)
		++upper;
	if (upper == 0)
		return packProceduralSample(evaluateProceduralMaterial(params.layers.front().material,
			position, params.signedDistance));
	if (upper >= params.layers.size())
		return packProceduralSample(evaluateProceduralMaterial(params.layers.back().material,
			position, params.signedDistance));
	const MaterialSample lower = evaluateProceduralMaterial(params.layers[upper - 1].material,
		position, params.signedDistance);
	const MaterialSample higher = evaluateProceduralMaterial(params.layers[upper].material,
		position, params.signedDistance);
	const float edge = params.layers[upper - 1].maximumElevation;
	const float t = params.blendWidth > 0.0f
		? Elv::Util::smoothStep(edge, edge + params.blendWidth, height) : 1.0f;
	MaterialSample blended;
	blended.albedo = glm::clamp(glm::mix(lower.albedo, higher.albedo, t), 0.0f, 1.0f);
	blended.micro = glm::mix(lower.micro, higher.micro, t);
	blended.metal = glm::mix(lower.metal, higher.metal, t);
	blended.shine = glm::mix(lower.shine, higher.shine, t);
	blended.gloss = glm::mix(lower.gloss, higher.gloss, t);
	return packProceduralSample(blended);
}

std::vector<ProceduralSample> generateTerrainSamples(const TerrainGpuParams& params,
		std::span<const float> elevation, std::uint32_t width, std::uint32_t height)
{
	if (width == 0 || height == 0 || elevation.size() < std::size_t(width) * height)
		return {};
	std::vector<ProceduralSample> samples(std::size_t(width) * height);
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			const std::size_t index = std::size_t(y) * width + x;
			samples[index] = evaluateTerrainPixel(params, elevation[index],
				glm::fvec2(float(x) + 0.5f, float(y) + 0.5f));
		}
	}
	return samples;
}

} // namespace Procedural
} // namespace Lotte
