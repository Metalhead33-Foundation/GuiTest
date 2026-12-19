#include <Lotte/GFX/LteSkybox.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

struct Layout {
	std::array<Kld::SampledTextureBindingLayout, 2> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::TextureCube, 1,
						   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
						   Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 2> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Fragment },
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
	pass.atmosphereSampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
					      Kld::SamplerWrapping::CLAMP_TO_EDGE);
	static const std::array<std::uint8_t, 4> black { 0u, 0u, 0u, 255u };
	pass.atmosphereFallback_.emplace(factory.createTexture2D(Kld::TextureFormat::RGBA8U,
		1, 1, black.data()));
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
	// The y-up flag the fragment shader uses to turn the fullscreen triangle's attribute uv into
	// a top-left uv: 1 on OpenGL, 0 on Vulkan, where the attribute counts up from the bottom.
	uniformData_->skyParameters.y = conventions_.yDown() ? 0.0f : 1.0f;
	uniformData_->atmosphereParameters = atmosphereState;
	if (uniforms_.id() == 0) {
		uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
						   Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(),
						   uniformData_);
	} else {
		uniforms_.update(0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
				 uniformData_.get());
	}
}

void SkyboxPass::prepareAtmosphere(const glm::vec3& sunDirection, bool enabled) noexcept
{
	const glm::vec3 sun = glm::length(sunDirection) > 1e-6f
		? glm::normalize(sunDirection) : glm::vec3(0.0f, 1.0f, 0.0f);
	atmosphereState = glm::fvec4(enabled ? 1.0f : 0.0f, sun.x, sun.y, sun.z);
	if (!uniformData_) {
		return;
	}
	uniformData_->atmosphereParameters = atmosphereState;
	if (uniforms_.id() != 0 && factory_ != nullptr) {
		uniforms_.update(0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
			uniformData_.get());
	}
}

void SkyboxPass::record(const RenderTarget& target, Kld::HandleId cube)
{
	record(target, cube, 0);
}

void SkyboxPass::record(const RenderTarget& target, Kld::HandleId cube, Kld::HandleId atmosphereLut)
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
	const Kld::HandleId atmosphere = atmosphereLut != 0
		? atmosphereLut : atmosphereFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 1, atmosphere, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler,
			{ .opBindSampler = { 1, atmosphereSampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
						   static_cast<std::uint32_t>(sizeof(SkyboxUniforms)) } } });
	commands.push({ Kld::Opcode::DrawTriangles, { .opDrawTriangles = { 0, 3 } } });
}

} // namespace Gfx
} // namespace Lotte
