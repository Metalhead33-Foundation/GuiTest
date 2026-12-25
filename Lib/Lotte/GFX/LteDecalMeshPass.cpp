#include <Lotte/GFX/LteDecalMeshPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

struct Layout {
	/** @brief Slot 0 is the decal texture; slot 15 is the palette texture of a skinned pass. */
	std::array<Kld::SampledTextureBindingLayout, 2> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { SkinPaletteTextureSlot, Kld::TextureBindingType::Texture2D,
			1, Kld::ShaderStage::Vertex },
	} };
	std::uint32_t textureCount = 1;
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 2> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 80, Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, 80, Kld::ShaderStage::Fragment },
	} };
	/** @brief The joint-palette storage block (`skin_common.hlsl` slot 0) of a skinned pass. */
	std::array<Kld::StorageBufferBindingLayout, 1> storage { {
		Kld::StorageBufferBindingLayout { 0, 64, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
	} };
	std::uint32_t storageCount = 0;
	std::array<Kld::AttributeDescriptor, 4> attributes { {
		Kld::AttributeDescriptor { "POSITION", 0, Kld::F32x3, 0 },
		Kld::AttributeDescriptor { "TEXCOORD", 0, Kld::F32x2, 12 },
		Kld::AttributeDescriptor { "BLENDINDICES", 0, Kld::U8x4, 20 },
		Kld::AttributeDescriptor { "BLENDWEIGHT", 0, Kld::UN8x4, 24 },
	} };
	std::uint32_t attributeCount = 2;
	Kld::VertexDescriptor vertexInput { sizeof(DecalMeshVertex), {} };
	Kld::PipelineBindingLayout binding {};

	/// @brief Points `binding` and the vertex descriptor's span at this layout's own arrays.
	void finish()
	{
		vertexInput.descriptors =
			std::span<const Kld::AttributeDescriptor>(attributes.data(), attributeCount);
		binding.sampledTextures = textures.data();
		binding.sampledTextureCount = textureCount;
		binding.samplers = samplers.data();
		binding.samplerCount = 1u;
		binding.uniformBuffers = uniforms.data();
		binding.uniformBufferCount = 2u;
		binding.storageBuffers = storageCount > 0u ? storage.data() : nullptr;
		binding.storageBufferCount = storageCount;
	}
};

} // namespace

DecalMeshPass::DecalMeshPass() = default;
DecalMeshPass::~DecalMeshPass() = default;
DecalMeshPass::DecalMeshPass(DecalMeshPass&&) noexcept = default;
DecalMeshPass& DecalMeshPass::operator=(DecalMeshPass&&) noexcept = default;

DecalMeshPass DecalMeshPass::create(ResourceFactory& factory)
{
	DecalMeshPass pass;
	pass.factory_ = &factory;
	auto layout = std::make_shared<Layout>();
	layout->finish();
	const EmbeddedShader& vertex = embeddedShader("decal_mesh.vert");
	const EmbeddedShader& fragment = embeddedShader("decal_mesh.frag");
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {
		Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount },
		Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words, fragment.wordCount },
	};
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteDecalMesh", binaries.data(), 2,
		&layout->vertexInput, &layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	static const std::array<std::uint8_t, 4> white { 255u, 255u, 255u, 255u };
	pass.fallbackTexture_ = factory.createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
		white.data());
	pass.vertexBuffer_ = factory.createBuffer(kMaxVertices * std::uint32_t(sizeof(DecalMeshVertex)),
		Kld::BUFFER_USAGE_VERTEX);
	pass.indexBuffer_ = factory.createBuffer(kMaxIndices * std::uint32_t(sizeof(std::uint32_t)),
		Kld::BUFFER_USAGE_INDEX);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	pass.vertices_.reserve(kMaxVertices);
	pass.indices_.reserve(kMaxIndices);
	return pass;
}

DecalMeshPass DecalMeshPass::createSkinned(ResourceFactory& factory, SkinPaletteForm form,
		SkinPaletteBinding binding)
{
	DecalMeshPass pass;
	pass.factory_ = &factory;
	pass.paletteForm_ = form;
	pass.paletteBinding_ = binding;
	auto layout = std::make_shared<Layout>();
	layout->attributeCount = 4;
	if (binding == SkinPaletteBinding::Texture)
		layout->textureCount = 2;
	else
		layout->storageCount = 1;
	layout->finish();
	const char* module = "decal_mesh_skinned.vert";
	if (form == SkinPaletteForm::DualQuaternion && binding == SkinPaletteBinding::Texture)
		module = "decal_mesh_skinned_dq_tex.vert";
	else if (form == SkinPaletteForm::DualQuaternion)
		module = "decal_mesh_skinned_dq.vert";
	else if (binding == SkinPaletteBinding::Texture)
		module = "decal_mesh_skinned_tex.vert";
	const EmbeddedShader& vertex = embeddedShader(module);
	const EmbeddedShader& fragment = embeddedShader("decal_mesh.frag");
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {
		Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount },
		Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words, fragment.wordCount },
	};
	factory.retain(layout);
	pass.pipelineSkinned_ = factory.createPipeline("LotteDecalMeshSkinned", binaries.data(), 2,
		&layout->vertexInput, &layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	static const std::array<std::uint8_t, 4> white { 255u, 255u, 255u, 255u };
	pass.fallbackTexture_ = factory.createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
		white.data());
	pass.vertexBuffer_ = factory.createBuffer(kMaxVertices * std::uint32_t(sizeof(DecalMeshVertex)),
		Kld::BUFFER_USAGE_VERTEX);
	pass.indexBuffer_ = factory.createBuffer(kMaxIndices * std::uint32_t(sizeof(std::uint32_t)),
		Kld::BUFFER_USAGE_INDEX);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	// The one-word palette fallback the storage-buffer pipeline binds when a record passes no
	// palette: an identity matrix, so a stray draw stays where it is instead of collapsing.
	static const std::array<float, 16> identity { 1.0f, 0.0f, 0.0f, 0.0f,
		0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
	pass.paletteFallback_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(identity)),
		Kld::BUFFER_USAGE_STORAGE, identity.data());
	pass.vertices_.reserve(kMaxVertices);
	pass.indices_.reserve(kMaxIndices);
	return pass;
}

Kld::HandleId DecalMeshPass::samplerHandle(const Material::SamplerDescription& description)
{
	for (const auto& entry : materialSamplers_) {
		if (entry.first == description)
			return entry.second.id();
	}
	Sampler sampler = factory_->createSampler(description);
	const Kld::HandleId handle = sampler.id();
	materialSamplers_.emplace_back(description, std::move(sampler));
	return handle;
}

std::uint32_t DecalMeshPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		std::span<const DecalBatch> batches, Kld::HandleId decalTexture, float opacity,
		const DecalDepthState& depth)
{
	return recordInternal(commands, viewProjection, batches, {}, decalTexture, sampler_.id(),
		opacity, depth);
}

std::uint32_t DecalMeshPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		std::span<const DecalBatch> batches,
		std::span<const DecalMaterialBinding> materials, float opacity,
		const DecalDepthState& depth)
{
	return recordInternal(commands, viewProjection, batches, materials,
		fallbackTexture_.id(), sampler_.id(), opacity, depth);
}

std::uint32_t DecalMeshPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		std::span<const DecalBatch> batches, Kld::HandleId decalTexture,
		UploadedSkinPalette& palette, float opacity, const DecalDepthState& depth)
{
	return recordInternal(commands, viewProjection, batches, {}, decalTexture, sampler_.id(),
		opacity, depth, &palette, nullptr);
}

std::uint32_t DecalMeshPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		std::span<const DecalBatch> batches,
		std::span<const DecalMaterialBinding> materials, UploadedSkinPalette& palette,
		float opacity, const DecalDepthState& depth)
{
	return recordInternal(commands, viewProjection, batches, materials,
		fallbackTexture_.id(), sampler_.id(), opacity, depth, &palette, nullptr);
}

std::uint32_t DecalMeshPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		std::span<const DecalBatch> batches, Kld::HandleId decalTexture,
		UploadedSkinPaletteTexture& palette, float opacity, const DecalDepthState& depth)
{
	return recordInternal(commands, viewProjection, batches, {}, decalTexture, sampler_.id(),
		opacity, depth, nullptr, &palette);
}

std::uint32_t DecalMeshPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		std::span<const DecalBatch> batches,
		std::span<const DecalMaterialBinding> materials,
		UploadedSkinPaletteTexture& palette, float opacity, const DecalDepthState& depth)
{
	return recordInternal(commands, viewProjection, batches, materials,
		fallbackTexture_.id(), sampler_.id(), opacity, depth, nullptr, &palette);
}

std::uint32_t DecalMeshPass::recordInternal(CommandBuffer& commands,
		const glm::mat4& viewProjection, std::span<const DecalBatch> batches,
		std::span<const DecalMaterialBinding> materials, Kld::HandleId fallbackTexture,
		Kld::HandleId fallbackSampler, float opacity, const DecalDepthState& depth,
		UploadedSkinPalette* palette, UploadedSkinPaletteTexture* paletteTexture)
{
	const bool skinned = palette != nullptr || paletteTexture != nullptr;
	if (skinned && pipelineSkinned_.id() == 0)
		throw std::logic_error("DecalMeshPass: the pass has no skinned pipeline");
	if (palette != nullptr && paletteBinding_ != SkinPaletteBinding::StorageBuffer)
		throw std::logic_error("DecalMeshPass: the palette is a storage buffer but the pass "
							   "reads a palette texture");
	if (palette != nullptr && palette->form() != paletteForm_)
		throw std::logic_error("DecalMeshPass: the palette's form is not the one the pipeline "
							   "reads");
	if (palette != nullptr && !palette->isValid())
		throw std::logic_error("DecalMeshPass: the skin palette has no storage buffer");
	if (paletteTexture != nullptr && paletteBinding_ != SkinPaletteBinding::Texture)
		throw std::logic_error("DecalMeshPass: the palette is a texture but the pass reads a "
							   "palette storage buffer");
	if (paletteTexture != nullptr && paletteTexture->form() != paletteForm_)
		throw std::logic_error("DecalMeshPass: the palette's form is not the one the pipeline "
							   "reads");
	if (paletteTexture != nullptr && !paletteTexture->isValid())
		throw std::logic_error("DecalMeshPass: the skin palette has no texture");
	if (!skinned && pipeline_.id() == 0)
		return 0;
	vertices_.clear();
	indices_.clear();
	struct Draw {
		std::uint32_t firstIndex = 0;
		std::uint32_t indexCount = 0;
		Kld::HandleId texture = 0;
		Kld::HandleId sampler = 0;
		Material::RenderQueue queue = Material::RenderQueue::Overlay;
		std::int16_t queueOffset = 0;
	};
	std::vector<Draw> draws;
	for (const DecalBatch& batch : batches) {
		if (batch.triangles.empty())
			continue;
		const DecalMaterialBinding* binding = nullptr;
		for (const DecalMaterialBinding& candidate : materials) {
			if (candidate.material == batch.material) {
				binding = &candidate;
				break;
			}
		}
		if (binding == nullptr) {
			for (const DecalMaterialBinding& candidate : materials) {
				if (candidate.material.empty()) {
					binding = &candidate;
					break;
				}
			}
		}
		Kld::HandleId texture = binding != nullptr ? binding->texture : fallbackTexture;
		if (texture == 0u)
			texture = fallbackTexture_ != 0 ? fallbackTexture_.id() : fallbackTexture;
		const Kld::HandleId sampler = binding != nullptr
			? samplerHandle(binding->sampler) : fallbackSampler;
		const std::uint32_t firstIndex = static_cast<std::uint32_t>(indices_.size());
		for (const DecalTriangle& triangle : batch.triangles) {
			if (vertices_.size() + 3u > kMaxVertices || indices_.size() + 3u > kMaxIndices)
				break;
			const std::uint32_t base = static_cast<std::uint32_t>(vertices_.size());
			// The skin is the vertex's own (`DecalTriangle::skin`, blended by `decalSkinAt` at
			// clip time), quantised to the mesh pipeline's JOINTS_0/WEIGHTS_0 formats - ubyte4
			// indices, unorm8 weights - and left all zero for an unskinned triangle.
			const auto quantise = [](float weight) {
				return static_cast<std::uint8_t>(
					std::clamp(weight, 0.0f, 1.0f) * 255.0f + 0.5f);
			};
			const auto vertexOf = [&quantise](const glm::vec3& position, const glm::vec2& uv,
								   const DecalSkin& skin) {
				DecalMeshVertex vertex;
				vertex.position = position;
				vertex.uv = uv;
				for (std::size_t influence = 0; influence < 4; ++influence) {
					vertex.joints[influence] = static_cast<std::uint8_t>(
						std::min(skin.joints[influence], 255u));
					vertex.weights[influence] = quantise(skin.weights[influence]);
				}
				return vertex;
			};
			vertices_.push_back(vertexOf(triangle.a, triangle.uvA, triangle.skin[0]));
			vertices_.push_back(vertexOf(triangle.b, triangle.uvB, triangle.skin[1]));
			vertices_.push_back(vertexOf(triangle.c, triangle.uvC, triangle.skin[2]));
			indices_.push_back(base);
			indices_.push_back(base + 1u);
			indices_.push_back(base + 2u);
		}
		const std::uint32_t count = static_cast<std::uint32_t>(indices_.size()) - firstIndex;
		if (count > 0u) {
			Draw draw;
			draw.firstIndex = firstIndex;
			draw.indexCount = count;
			draw.texture = texture;
			draw.sampler = sampler;
			draw.queue = binding != nullptr ? binding->queue : Material::RenderQueue::Overlay;
			draw.queueOffset = binding != nullptr ? binding->queueOffset : 0;
			draws.push_back(draw);
		}
	}
	if (draws.empty())
		return 0;
	std::stable_sort(draws.begin(), draws.end(), [](const Draw& left, const Draw& right) {
		if (left.queue != right.queue)
			return static_cast<std::uint8_t>(left.queue) < static_cast<std::uint8_t>(right.queue);
		return left.queueOffset < right.queueOffset;
	});
	// The palette upload is a buffer update, not a draw: it goes in before the binds, exactly as
	// `ForwardPass::record` orders its palette.
	if (palette != nullptr)
		palette->recordUpdate(commands);
	if (paletteTexture != nullptr)
		paletteTexture->recordUpdate(commands);
	uniformData_->viewProjection = viewProjection;
	uniformData_->parameters = glm::fvec4(opacity, 0.0f, 0.0f, 0.0f);
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	vertexBuffer_.update(0, static_cast<std::uint32_t>(vertices_.size() * sizeof(DecalMeshVertex)),
		vertices_.data());
	indexBuffer_.update(0, static_cast<std::uint32_t>(indices_.size() * sizeof(std::uint32_t)),
		indices_.data());
	commands.push({ Kld::Opcode::BindPipeline,
		{ .opBindPipeline = { skinned ? pipelineSkinned_.id() : pipeline_.id() } } });
	commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = {
		depth.testEnabled, depth.writeEnabled, depth.compare, false, {}, {} } } });
	commands.push({ Kld::Opcode::BindVertexBuffer, { .opBindVertexBuffer = {
		0, vertexBuffer_.id(), 0, std::uint32_t(sizeof(DecalMeshVertex)), 0 } } });
	commands.push({ Kld::Opcode::BindIndexBuffer, { .opBindIndexBuffer = {
		indexBuffer_.id(), 0, Kld::IndexType::Uint32 } } });
	commands.push({ Kld::Opcode::BindUniformBuffer, { .opBindUniformBuffer = {
		0, uniforms_.id(), 0, static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	if (skinned) {
		if (paletteTexture != nullptr) {
			commands.push({ Kld::Opcode::BindTexture,
				{ .opBindTexture = { SkinPaletteTextureSlot, paletteTexture->textureHandle(),
					Kld::TextureBindingType::Texture2D } } });
		}
		if (paletteBinding_ == SkinPaletteBinding::StorageBuffer) {
			const bool hasPalette = palette != nullptr;
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 0,
					hasPalette ? palette->bufferHandle() : paletteFallback_.id(), 0,
					hasPalette ? palette->sizeBytes()
							   : static_cast<std::uint32_t>(sizeof(glm::mat4)),
					Kld::StorageAccess::ReadOnly } } });
		}
	}
	for (const Draw& draw : draws) {
		commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = {
			0, draw.texture, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, draw.sampler } } });
		KldOopDetail::drawIndexedTriangles(commands,
			draw.firstIndex * std::uint32_t(sizeof(std::uint32_t)), draw.indexCount, 0u);
	}
	commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = {
			true, true, Kld::CompareOp::LessOrEqual, false, {}, {} } } });
	return static_cast<std::uint32_t>(draws.size());
}

} // namespace Gfx
} // namespace Lotte
