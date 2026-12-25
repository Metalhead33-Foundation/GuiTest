/**
 * @file LteMaterialGpu.cpp
 * @brief The packed procedural-material block and the compute passes that upload it.
 *
 * The recipes and their CPU evaluation (`proceduralParams`, `makeProceduralMaterial`,
 * `evaluateProceduralMaterial`, `evaluateTerrainPixel`, ...) live in the procedural-material
 * plugin (`Plugins/Procedural/LteProceduralMaterialEval.hpp`); this file keeps the block the
 * compute shaders read, the recipe *ids* and the two passes. Nothing here depends on a recipe.
 */
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <string_view>

namespace Lotte {
namespace Procedural {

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
	pass.settingsData_ = ProceduralMaterialParams {};
	pass.settingsData_.recipeAndSize.y = width;
	pass.settingsData_.recipeAndSize.z = height;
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
