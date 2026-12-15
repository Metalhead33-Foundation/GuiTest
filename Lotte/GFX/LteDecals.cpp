#include <Lotte/GFX/LteDecals.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

void setTargetViewport(CommandBuffer& commands, const RenderTarget& target,
		const ClipSpaceConventions& conventions)
{
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = conventions.halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
		0.0f, 1.0f);
}

struct Layout {
	std::array<Kld::SampledTextureBindingLayout, 3> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 144, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
};

} // namespace

DecalProjection projectDecal(const glm::vec3& centre, const glm::vec3& normal,
		glm::vec2 halfExtent, float depth) noexcept
{
	DecalProjection projection;
	if (glm::length(normal) <= 1e-6f || halfExtent.x <= 1e-5f || halfExtent.y <= 1e-5f
		|| depth <= 1e-5f)
		return projection;
	const glm::vec3 n = glm::normalize(normal);
	const glm::vec3 helper = std::abs(n.y) < 0.999f
		? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
	const glm::vec3 tangent = glm::normalize(glm::cross(helper, n));
	const glm::vec3 bitangent = glm::cross(n, tangent);
	projection.valid = true;
	projection.centre = centre;
	projection.normal = n;
	projection.halfExtent = halfExtent;
	projection.depth = depth;
	glm::mat4 rotation(1.0f);
	rotation[0] = glm::fvec4(tangent, 0.0f);
	rotation[1] = glm::fvec4(bitangent, 0.0f);
	rotation[2] = glm::fvec4(n, 0.0f);
	rotation[3] = glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f);
	const glm::mat4 scale(1.0f / halfExtent.x, 0.0f, 0.0f, 0.0f,
		0.0f, 1.0f / halfExtent.y, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f / depth, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f);
	projection.worldToDecal = scale * glm::transpose(rotation)
		* glm::translate(glm::mat4(1.0f), -centre);
	return projection;
}

glm::vec3 decalLocal(const DecalProjection& projection, const glm::vec3& world) noexcept
{
	if (!projection.valid)
		return glm::vec3(2.0f);
	return glm::vec3(projection.worldToDecal * glm::fvec4(world, 1.0f));
}

DecalPass::DecalPass() = default;
DecalPass::~DecalPass() = default;
DecalPass::DecalPass(DecalPass&&) noexcept = default;
DecalPass& DecalPass::operator=(DecalPass&&) noexcept = default;

DecalPass DecalPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
		ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("DecalPass: the target extent is zero");
	DecalPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	const EmbeddedShader& vertex = embeddedShader("grade.fullscreen");
	const EmbeddedShader& fragment = embeddedShader("decal.frag");
	layout->binaries[0] = Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words,
		vertex.wordCount };
	layout->binaries[1] = Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words,
		fragment.wordCount };
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteDecal", layout->binaries.data(), 2, nullptr,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.depth = false;
	description.mipLevels = 1;
	description.sampleable = true;
	pass.result_ = RenderTarget::create(factory, description);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void DecalPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		Kld::HandleId decalTexture, const glm::mat4& inverseViewProjection,
		const DecalProjection& projection, float opacity, float fade)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("DecalPass: the pass is invalid");
	if (!projection.valid)
		return;
	CommandBuffer& commands = factory_->commands();
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->worldToDecal = projection.worldToDecal;
	uniformData_->parameters = glm::fvec4(opacity, fade, 0.0f, 0.0f);
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	RenderPassScope scope = result_.beginPass(commands);
	setTargetViewport(commands, result_, conventions_);
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, decalTexture, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	commands.push({ Kld::Opcode::DrawTriangles, { .opDrawTriangles = { 0, 3 } } });
}

} // namespace Gfx
} // namespace Lotte

