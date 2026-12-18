#include <Lotte/GFX/LteOccluderPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Kaldi/KldCommandBuffer.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

struct Layout {
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 64, Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::AttributeDescriptor, 1> attributes { {
		Kld::AttributeDescriptor { "POSITION", 0, Kld::F32x3, 0 },
	} };
	Kld::VertexDescriptor vertexInput { sizeof(OccluderVertex), attributes };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

OccluderDepthPass::OccluderDepthPass() = default;
OccluderDepthPass::~OccluderDepthPass() = default;
OccluderDepthPass::OccluderDepthPass(OccluderDepthPass&&) noexcept = default;
OccluderDepthPass& OccluderDepthPass::operator=(OccluderDepthPass&&) noexcept = default;

OccluderDepthPass OccluderDepthPass::create(ResourceFactory& factory)
{
	OccluderDepthPass pass;
	pass.factory_ = &factory;
	auto layout = std::make_shared<Layout>();
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1u;
	const EmbeddedShader& vertex = embeddedShader("occluder.vert");
	const EmbeddedShader& fragment = embeddedShader("occluder.frag");
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {
		Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount },
		Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words, fragment.wordCount },
	};
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteOccluderDepth", binaries.data(), 2,
		&layout->vertexInput, &layout->binding);
	pass.vertexBuffer_ = factory.createBuffer(kMaxVertices * std::uint32_t(sizeof(OccluderVertex)),
Kld::BUFFER_USAGE_VERTEX);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	pass.vertices_.reserve(kMaxVertices);
	return pass;
}

std::uint32_t OccluderDepthPass::record(RenderTarget& target, const glm::mat4& viewProjection,
		std::span<const OccluderTriangle> triangles, const RenderPassOptions& options)
{
	if (!isValid() || factory_ == nullptr || triangles.empty())
		return 0;
	vertices_.clear();
	for (const OccluderTriangle& triangle : triangles) {
		if (vertices_.size() + 3u > kMaxVertices)
			break;
		vertices_.push_back(OccluderVertex { triangle.a });
		vertices_.push_back(OccluderVertex { triangle.b });
		vertices_.push_back(OccluderVertex { triangle.c });
	}
	if (vertices_.empty())
		return 0;
	uniformData_->viewProjection = viewProjection;
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	vertexBuffer_.update(0, static_cast<std::uint32_t>(vertices_.size() * sizeof(OccluderVertex)),
		vertices_.data());
	CommandBuffer& commands = factory_->commands();
	RenderPassScope scope = target.beginPass(commands, options);
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = factory_->conventions().halRect(
PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
  0.0f, 1.0f);
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindVertexBuffer, { .opBindVertexBuffer = {
0u, vertexBuffer_.id(), 0u, std::uint32_t(sizeof(OccluderVertex)), 0u } } });
	commands.push({ Kld::Opcode::BindUniformBuffer, { .opBindUniformBuffer = {
0u, uniforms_.id(), 0u, std::uint32_t(sizeof(Uniforms)) } } });
	KldOopDetail::drawTriangles(commands, 0u, static_cast<std::uint32_t>(vertices_.size()));
	return static_cast<std::uint32_t>(vertices_.size() / 3u);
}

void OccluderDepthPass::recordReadback(CommandBuffer& commands, Kld::HandleId depthImage,
		std::uint16_t width, std::uint16_t height, Kld::ImageReadbackCallback callback,
		void* userData) const
{
	if (callback == nullptr || width == 0 || height == 0)
		return;
	commands.push({ Kld::Opcode::ReadImage2D, { .opReadImage2D = {
depthImage, 0u, 0u, 0u, 0u, width, height, callback, userData } } });
}

} // namespace Gfx
} // namespace Lotte
