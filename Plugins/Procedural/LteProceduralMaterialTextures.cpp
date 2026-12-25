#include <Procedural/LteProceduralMaterialTextures.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <array>
#include <cstring>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageImageBindingLayout, 5> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute, 1 },
		Kld::StorageImageBindingLayout { 1, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute, 1 },
		Kld::StorageImageBindingLayout { 2, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute, 1 },
		Kld::StorageImageBindingLayout { 3, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute, 1 },
		Kld::StorageImageBindingLayout { 4, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute, 1 },
	} };
	std::array<Kld::StorageBufferBindingLayout, 2> buffers { {
		Kld::StorageBufferBindingLayout { 5, 32, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 6, 16, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

ProceduralMaterialTextures::ProceduralMaterialTextures() = default;
ProceduralMaterialTextures::~ProceduralMaterialTextures() = default;
ProceduralMaterialTextures::ProceduralMaterialTextures(ProceduralMaterialTextures&&) noexcept = default;
ProceduralMaterialTextures& ProceduralMaterialTextures::operator=(
		ProceduralMaterialTextures&&) noexcept = default;

ProceduralMaterialTextures ProceduralMaterialTextures::create(ResourceFactory& factory,
		std::uint16_t width, std::uint16_t height)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("ProceduralMaterialTextures: the extent is zero");
	ProceduralMaterialTextures set;
	set.factory_ = &factory;
	set.width_ = width;
	set.height_ = height;
	auto layout = std::make_shared<Layout>();
	const Lotte::Gfx::EmbeddedShader& compute = embeddedShader("procedural_material_pack.comp");
	layout->shader = compute.descriptor();
	layout->buffers[0].size = std::uint32_t(width) * height * 32u;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	layout->binding.storageBuffers = layout->buffers.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->buffers.size());
	factory.retain(layout);
	set.pipeline_ = factory.createComputePipeline("LotteProceduralMaterialPack",
		&layout->shader, &layout->binding);
	const std::uint32_t usage = std::uint32_t(Kld::IMAGE_USAGE_STORAGE)
		| std::uint32_t(Kld::IMAGE_USAGE_SAMPLED);
	set.baseColour_ = factory.createImage2D(Kld::TextureFormat::RGBA16F, width, height, 1, usage);
	set.metallicRoughness_ = factory.createImage2D(Kld::TextureFormat::RGBA16F, width, height,
		1, usage);
	set.normal_ = factory.createImage2D(Kld::TextureFormat::RGBA16F, width, height, 1, usage);
	set.occlusion_ = factory.createImage2D(Kld::TextureFormat::RGBA16F, width, height, 1, usage);
	set.emissive_ = factory.createImage2D(Kld::TextureFormat::RGBA16F, width, height, 1, usage);
	set.settingsData_ = std::make_shared<glm::fvec4>(float(width), float(height), 1.0f, 0.0f);
	set.settings_ = factory.createBuffer(16u, Kld::BUFFER_USAGE_STORAGE,
		set.settingsData_.get(), set.settingsData_);
	return set;
}

MaterialTextureHandles ProceduralMaterialTextures::handles() const noexcept
{
	MaterialTextureHandles result;
	result.baseColour = baseColour_.id();
	result.metallicRoughness = metallicRoughness_.id();
	result.normal = normal_.id();
	result.occlusion = occlusion_.id();
	result.emissive = emissive_.id();
	return result;
}

ProceduralMaterialTextures& ProceduralMaterialCache::acquire(ResourceFactory& factory,
		const Lotte::Procedural::ProceduralMaterialParams& params)
{
	const std::uint32_t width = params.recipeAndSize.y;
	const std::uint32_t height = params.recipeAndSize.z;
	if (width == 0 || height == 0 || width > 0xFFFFu || height > 0xFFFFu)
		throw std::invalid_argument("ProceduralMaterialCache: invalid texture extent");
	for (std::unique_ptr<Entry>& entry : entries_) {
		if (std::memcmp(&entry->params, &params, sizeof(params)) == 0)
			return entry->textures;
	}
	auto entry = std::make_unique<Entry>();
	entry->params = params;
	entry->textures = ProceduralMaterialTextures::create(factory,
		static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height));
	ProceduralMaterialTextures& result = entry->textures;
	entries_.push_back(std::move(entry));
	return result;
}

void ProceduralMaterialTextures::recordPack(CommandBuffer& commands, Kld::HandleId sampleBuffer,
		float microScale)
{
	if (!isValid())
		return;
	*settingsData_ = glm::fvec4(float(width_), float(height_), microScale, 0.0f);
	const std::uint32_t sampleBytes = std::uint32_t(width_) * height_ * 32u;
	settings_.update(0, 16u, settingsData_.get());
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	baseColour_.bindStorage(0, 0, 0, Kld::StorageAccess::ReadWrite);
	metallicRoughness_.bindStorage(1, 0, 0, Kld::StorageAccess::ReadWrite);
	normal_.bindStorage(2, 0, 0, Kld::StorageAccess::ReadWrite);
	occlusion_.bindStorage(3, 0, 0, Kld::StorageAccess::ReadWrite);
	emissive_.bindStorage(4, 0, 0, Kld::StorageAccess::ReadWrite);
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 5, sampleBuffer, 0, sampleBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 6, settings_.id(), 0, 16u,
			Kld::StorageAccess::ReadOnly } } });
	const std::uint32_t groupsX = (std::uint32_t(width_) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(height_) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groupsX, groupsY, 1u } } });
}

} // namespace Gfx
} // namespace Lotte
