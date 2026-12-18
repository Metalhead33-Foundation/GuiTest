#include <Lotte/GFX/LteDecalMeshPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <array>
#include <stdexcept>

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

std::uint32_t DecalMeshPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		std::span<const DecalBatch> batches, Kld::HandleId decalTexture, float opacity,
		const DecalDepthState& depth)
{
	if (!isValid())
		return 0;
	vertices_.clear();
	indices_.clear();
	struct Range {
		std::uint32_t firstIndex = 0;
		std::uint32_t indexCount = 0;
	};
	std::vector<Range> ranges;
	for (const DecalBatch& batch : batches) {
		if (batch.triangles.empty())
			continue;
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
		if (count > 0u)
			ranges.push_back(Range { firstIndex, count });
	}
	if (ranges.empty())
		return 0;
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
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = {
0, decalTexture, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer, { .opBindUniformBuffer = {
0, uniforms_.id(), 0, static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	for (const Range& range : ranges)
		KldOopDetail::drawIndexedTriangles(commands,
range.firstIndex * std::uint32_t(sizeof(std::uint32_t)), range.indexCount, 0u);
	commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = {
		true, true, Kld::CompareOp::LessOrEqual, false, {}, {} } } });
	return static_cast<std::uint32_t>(ranges.size());
}

} // namespace Gfx
} // namespace Lotte
