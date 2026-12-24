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
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 2> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 80, Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, 80, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::AttributeDescriptor, 2> attributes { {
		Kld::AttributeDescriptor { "POSITION", 0, Kld::F32x3, 0 },
		Kld::AttributeDescriptor { "TEXCOORD", 0, Kld::F32x2, 12 },
	} };
	Kld::VertexDescriptor vertexInput { sizeof(DecalMeshVertex), attributes };
	Kld::PipelineBindingLayout binding {};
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
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 1u;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1u;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 2u;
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

std::uint32_t DecalMeshPass::recordInternal(CommandBuffer& commands,
		const glm::mat4& viewProjection, std::span<const DecalBatch> batches,
		std::span<const DecalMaterialBinding> materials, Kld::HandleId fallbackTexture,
		Kld::HandleId fallbackSampler, float opacity, const DecalDepthState& depth)
{
	if (!isValid())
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
			vertices_.push_back(DecalMeshVertex { triangle.a, triangle.uvA });
			vertices_.push_back(DecalMeshVertex { triangle.b, triangle.uvB });
			vertices_.push_back(DecalMeshVertex { triangle.c, triangle.uvC });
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
	uniformData_->viewProjection = viewProjection;
	uniformData_->parameters = glm::fvec4(opacity, 0.0f, 0.0f, 0.0f);
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	vertexBuffer_.update(0, static_cast<std::uint32_t>(vertices_.size() * sizeof(DecalMeshVertex)),
		vertices_.data());
	indexBuffer_.update(0, static_cast<std::uint32_t>(indices_.size() * sizeof(std::uint32_t)),
		indices_.data());
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = {
		depth.testEnabled, depth.writeEnabled, depth.compare, false, {}, {} } } });
	commands.push({ Kld::Opcode::BindVertexBuffer, { .opBindVertexBuffer = {
		0, vertexBuffer_.id(), 0, std::uint32_t(sizeof(DecalMeshVertex)), 0 } } });
	commands.push({ Kld::Opcode::BindIndexBuffer, { .opBindIndexBuffer = {
		indexBuffer_.id(), 0, Kld::IndexType::Uint32 } } });
	commands.push({ Kld::Opcode::BindUniformBuffer, { .opBindUniformBuffer = {
		0, uniforms_.id(), 0, static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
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
