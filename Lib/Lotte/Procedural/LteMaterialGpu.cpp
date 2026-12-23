#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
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

std::string_view proceduralRecipeName(ProceduralRecipe recipe) noexcept
{
	switch (recipe) {
	case ProceduralRecipe::Wood: return "wood";
	case ProceduralRecipe::Marble: return "marble";
	case ProceduralRecipe::Granite: return "granite";
	case ProceduralRecipe::BrushedMetal: return "brushedMetal";
	case ProceduralRecipe::Brick: return "brick";
	case ProceduralRecipe::Sand: return "sand";
	case ProceduralRecipe::Snow: return "snow";
	case ProceduralRecipe::Dirt: return "dirt";
	case ProceduralRecipe::Water: return "water";
	case ProceduralRecipe::Cloud: return "cloud";
	case ProceduralRecipe::Galaxy: return "galaxy";
	default: return "unknown";
	}
}

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 2> storage { {
		Kld::StorageBufferBindingLayout { 0, 32, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 144, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

ProceduralMaterialPass::ProceduralMaterialPass() = default;
ProceduralMaterialPass::~ProceduralMaterialPass() = default;
ProceduralMaterialPass::ProceduralMaterialPass(ProceduralMaterialPass&&) noexcept = default;
ProceduralMaterialPass& ProceduralMaterialPass::operator=(ProceduralMaterialPass&&) noexcept = default;

ProceduralMaterialPass ProceduralMaterialPass::create(Lotte::Gfx::ResourceFactory& factory,
		std::uint32_t width, std::uint32_t height)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("ProceduralMaterialPass: the output extent is zero");
	ProceduralMaterialPass pass;
	pass.factory_ = &factory;
	pass.width_ = width;
	pass.height_ = height;
	pass.outputBytes_ = width * height * static_cast<std::uint32_t>(sizeof(ProceduralSample));
	auto layout = std::make_shared<Layout>();
	const Lotte::Gfx::EmbeddedShader& compute = Lotte::Gfx::embeddedShader("procedural_material.comp");
	layout->shader = compute.descriptor();
	layout->storage[0].size = pass.outputBytes_;
	layout->storage[1].size = static_cast<std::uint32_t>(sizeof(ProceduralMaterialParams));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount =
		static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteProceduralMaterial", &layout->shader,
		&layout->binding);
	pass.output_ = factory.createBuffer(pass.outputBytes_, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(layout->storage[1].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settingsData_ = withExtent(ProceduralMaterialParams {}, width, height);
	return pass;
}

void ProceduralMaterialPass::record(CommandBuffer& commands, ProceduralMaterialParams params)
{
	if (!isValid())
		return;
	params.recipeAndSize.y = width_;
	params.recipeAndSize.z = height_;
	settingsData_ = params;
	const std::uint32_t settingsBytes = static_cast<std::uint32_t>(
		sizeof(ProceduralMaterialParams));
	settings_.update(0, settingsBytes, &settingsData_);
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, output_.id(), 0, outputBytes_,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, settings_.id(), 0, settingsBytes,
			Kld::StorageAccess::ReadOnly } } });
	const std::uint32_t groupsX = (width_ + 7u) / 8u;
	const std::uint32_t groupsY = (height_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groupsX, groupsY, 1u } } });
}

namespace {

struct TerrainLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 5> storage { {
		Kld::StorageBufferBindingLayout { 0, 32, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 4, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 144, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 3, 4, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 4, 32, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

TerrainMaterialPass::TerrainMaterialPass() = default;
TerrainMaterialPass::~TerrainMaterialPass() = default;
TerrainMaterialPass::TerrainMaterialPass(TerrainMaterialPass&&) noexcept = default;
TerrainMaterialPass& TerrainMaterialPass::operator=(TerrainMaterialPass&&) noexcept = default;

TerrainMaterialPass TerrainMaterialPass::create(Lotte::Gfx::ResourceFactory& factory,
		std::uint32_t width, std::uint32_t height, std::uint32_t maxLayers)
{
	if (width == 0 || height == 0 || maxLayers == 0)
		throw std::invalid_argument("TerrainMaterialPass: invalid extent or layer capacity");
	TerrainMaterialPass pass;
	pass.factory_ = &factory;
	pass.width_ = width;
	pass.height_ = height;
	pass.maxLayers_ = maxLayers;
	pass.outputBytes_ = width * height * static_cast<std::uint32_t>(sizeof(ProceduralSample));
	auto layout = std::make_shared<TerrainLayout>();
	const Lotte::Gfx::EmbeddedShader& compute = Lotte::Gfx::embeddedShader("terrain_material.comp");
	layout->shader = compute.descriptor();
	layout->storage[0].size = pass.outputBytes_;
	layout->storage[1].size = width * height * static_cast<std::uint32_t>(sizeof(float));
	layout->storage[2].size = maxLayers
		* static_cast<std::uint32_t>(sizeof(ProceduralMaterialParams));
	layout->storage[3].size = maxLayers * static_cast<std::uint32_t>(sizeof(float));
	layout->storage[4].size = static_cast<std::uint32_t>(sizeof(TerrainSettings));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteTerrainMaterial", &layout->shader,
		&layout->binding);
	pass.output_ = factory.createBuffer(layout->storage[0].size, Kld::BUFFER_USAGE_STORAGE);
	pass.elevation_ = factory.createBuffer(layout->storage[1].size, Kld::BUFFER_USAGE_STORAGE);
	pass.layerBlocks_ = factory.createBuffer(layout->storage[2].size, Kld::BUFFER_USAGE_STORAGE);
	pass.layerEdges_ = factory.createBuffer(layout->storage[3].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(layout->storage[4].size, Kld::BUFFER_USAGE_STORAGE);
	pass.layerData_.assign(maxLayers, ProceduralMaterialParams {});
	pass.edgeData_.assign(maxLayers, 0.0f);
	pass.elevationData_.assign(std::size_t(width) * height, 0.0f);
	return pass;
}

void TerrainMaterialPass::record(CommandBuffer& commands, const TerrainGpuParams& params,
		std::span<const float> elevation)
{
	if (!isValid())
		return;
	if (elevation.size() < std::size_t(width_) * height_)
		throw std::invalid_argument("TerrainMaterialPass: elevation buffer is too small");
	const std::uint32_t layerCount = std::min<std::uint32_t>(
		static_cast<std::uint32_t>(params.layers.size()), maxLayers_);
	layerData_.assign(maxLayers_, ProceduralMaterialParams {});
	edgeData_.assign(maxLayers_, 0.0f);
	for (std::uint32_t index = 0; index < layerCount; ++index) {
		layerData_[index] = params.layers[index].material;
		edgeData_[index] = params.layers[index].maximumElevation;
	}
	std::copy_n(elevation.begin(), std::size_t(width_) * height_, elevationData_.begin());
	settingsData_.parameters = glm::uvec4(width_, height_, layerCount, maxLayers_);
	settingsData_.blend = glm::fvec4(params.blendWidth, params.signedDistance, 0.0f, 0.0f);
	const std::uint32_t elevationBytes = width_ * height_
		* static_cast<std::uint32_t>(sizeof(float));
	const std::uint32_t layerBytes = maxLayers_
		* static_cast<std::uint32_t>(sizeof(ProceduralMaterialParams));
	const std::uint32_t edgeBytes = maxLayers_ * static_cast<std::uint32_t>(sizeof(float));
	elevation_.update(0, elevationBytes, elevationData_.data());
	layerBlocks_.update(0, layerBytes, layerData_.data());
	layerEdges_.update(0, edgeBytes, edgeData_.data());
	settings_.update(0, static_cast<std::uint32_t>(sizeof(TerrainSettings)), &settingsData_);
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, output_.id(), 0, outputBytes_,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, elevation_.id(), 0, elevationBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2, layerBlocks_.id(), 0, layerBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 3, layerEdges_.id(), 0, edgeBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 4, settings_.id(), 0,
			static_cast<std::uint32_t>(sizeof(TerrainSettings)), Kld::StorageAccess::ReadOnly } } });
	const std::uint32_t groupsX = (width_ + 7u) / 8u;
	const std::uint32_t groupsY = (height_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groupsX, groupsY, 1u } } });
}

} // namespace Procedural
} // namespace Lotte
