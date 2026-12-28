#include <Lotte/GFX/LteTessellationPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <array>

namespace Lotte {
namespace Gfx {

namespace {

struct Layout {
	std::array<Kld::UniformBufferBindingLayout, 2> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 80, Kld::ShaderStage::TessControl },
		Kld::UniformBufferBindingLayout { 0, 80, Kld::ShaderStage::TessEvaluation },
	} };
	std::array<Kld::AttributeDescriptor, 1> attributes { {
		Kld::AttributeDescriptor { "POSITION", 0, Kld::F32x3, 0 },
	} };
	Kld::VertexDescriptor vertexInput { 12, attributes };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

TessellationPass::TessellationPass() = default;
TessellationPass::~TessellationPass() = default;
TessellationPass::TessellationPass(TessellationPass&&) noexcept = default;
TessellationPass& TessellationPass::operator=(TessellationPass&&) noexcept = default;

TessellationPass TessellationPass::create(ResourceFactory& factory)
{
	TessellationPass pass;
	pass.factory_ = &factory;
	auto layout = std::make_shared<Layout>();
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 2u;
	const EmbeddedShader& vertex = embeddedShader("bezier.vert");
	const EmbeddedShader& hull = embeddedShader("bezier.hull");
	const EmbeddedShader& domain = embeddedShader("bezier.domain");
	const EmbeddedShader& fragment = embeddedShader("bezier.frag");
	std::array<Kld::ShaderBinaryDescriptor, 4> binaries {
		Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount },
		Kld::ShaderBinaryDescriptor { hull.stage, hull.words, hull.wordCount },
		Kld::ShaderBinaryDescriptor { domain.stage, domain.words, domain.wordCount },
		Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words, fragment.wordCount },
	};
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteBezierTessellation", binaries.data(), 4,
		&layout->vertexInput, &layout->binding, nullptr, 16u);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void TessellationPass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		float tessLevel, Kld::HandleId indexBuffer, std::uint32_t firstPatch,
		std::uint32_t patchCount, std::uint32_t firstIndex, std::int32_t baseVertex,
		Kld::HandleId vertexBuffer, std::uint32_t vertexStride)
{
	if (!isValid() || patchCount == 0u)
		return;
	uniformData_->viewProjection = viewProjection;
	uniformData_->tessellation = glm::fvec4(tessLevel, 0.0f, 0.0f, 0.0f);
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer, { .opBindUniformBuffer = {
0, uniforms_.id(), 0, static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	if (vertexBuffer != 0) {
		recordBindVertexStream(commands, vertexBuffer, vertexStride);
	}
	commands.push({ Kld::Opcode::DrawPatches, { .opDrawPatches = {
indexBuffer, firstIndex, baseVertex, firstPatch, patchCount, 16u } } });
}

float TessellationPass::tessellationLevelFor(const Material::MaterialDescription& material,
		float fallback) noexcept
{
	return Material::legacyTessellationLevel(material.legacy, fallback);
}

} // namespace Gfx
} // namespace Lotte
