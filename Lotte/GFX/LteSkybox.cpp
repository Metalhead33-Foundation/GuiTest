#include <Lotte/GFX/LteSkybox.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

struct Layout {
	std::array<Kld::SampledTextureBindingLayout, 1> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::TextureCube, 1,
						   Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
						  Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
	Kld::PipelineBindingLayout binding {};
};

} // namespace

SkyboxPass::SkyboxPass() = default;
SkyboxPass::~SkyboxPass() = default;
SkyboxPass::SkyboxPass(SkyboxPass&&) noexcept = default;
SkyboxPass& SkyboxPass::operator=(SkyboxPass&&) noexcept = default;

SkyboxPass SkyboxPass::create(ResourceFactory& factory, ClipSpaceConventions conventions)
{
	SkyboxPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;

	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& vertex = embeddedShader("grade.fullscreen");
	const EmbeddedShader& fragment = embeddedShader("skybox.frag");
	layout->binaries[0] = Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount };
	layout->binaries[1] = Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words, fragment.wordCount };
	layout->binding.sampledTextures = layout->sampled.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->sampled.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layout->uniformBuffers.size());
	factory.retain(layout);

	pass.pipeline_ = factory.createPipeline("LotteSkybox", layout->binaries.data(),
						2, nullptr, &layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
					      Kld::SamplerWrapping::CLAMP_TO_EDGE);
	return pass;
}

void SkyboxPass::prepare(const glm::mat4& inverseViewProjection, float intensity)
{
	if (!isValid() || factory_ == nullptr) {
		return;
	}
	uniformData_ = std::make_shared<SkyboxUniforms>();
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->skyParameters.x = intensity;
	if (uniforms_.id() == 0) {
		uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
						   Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(),
						   uniformData_);
	} else {
		uniforms_.update(0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
				 uniformData_.get());
	}
}

void SkyboxPass::record(const RenderTarget& target, Kld::HandleId cube)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("SkyboxPass: the pass is invalid");
	}
	if (cube == 0 || uniforms_.id() == 0) {
		return;
	}
	CommandBuffer& commands = factory_->commands();
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = conventions_.halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
				  0.0f, 1.0f);

	// The scene pass left a material cull state behind; the fullscreen triangle is not a
	// material and must draw with culling, depth and blending off.
	Kld::OpSetRasterizerState raster {};
	raster.cullMode = Kld::CullMode::NoCulling;
	raster.frontFace = conventions_.frontFace(Kld::FrontFace::CounterClockwise);
	raster.polygonMode = Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState, { .opSetRasterizerState = raster } });
	Kld::OpSetDepthStencilState depthOff {};
	depthOff.depthTestEnabled = false;
	depthOff.depthWriteEnabled = false;
	depthOff.depthCompare = Kld::CompareOp::AlwaysPass;
	depthOff.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState, { .opSetDepthStencilState = depthOff } });
	Kld::OpSetBlendState blendOff {};
	blendOff.enabled = false;
	blendOff.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blendOff } });

	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, cube, Kld::TextureBindingType::TextureCube } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
						   static_cast<std::uint32_t>(sizeof(SkyboxUniforms)) } } });
	commands.push({ Kld::Opcode::DrawTriangles, { .opDrawTriangles = { 0, 3 } } });
}

} // namespace Gfx
} // namespace Lotte
