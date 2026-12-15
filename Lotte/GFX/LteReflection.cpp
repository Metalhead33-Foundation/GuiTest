#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <vector>

namespace Lotte {
namespace Gfx {
namespace {

glm::fvec2 topLeftUvOf(const glm::vec4& clip) noexcept
{
	const glm::vec3 ndc = glm::vec3(clip) / clip.w;
	return glm::fvec2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
}

void recordFullscreenDraw(CommandBuffer& commands)
{
	commands.push({ Kld::Opcode::DrawTriangles, { .opDrawTriangles = { 0, 3 } } });
}

} // namespace

PlanarReflection planarReflection(const Camera& camera, const glm::vec3& planePoint,
								  const glm::vec3& planeNormal) noexcept
{
	PlanarReflection result;
	const float length = glm::length(planeNormal);
	if (!(length > 1e-6f))
		return result;
	const glm::vec3 normal = planeNormal / length;
	const float d = -glm::dot(normal, planePoint);
	result.valid = true;
	result.plane = glm::fvec4(normal, d);

	// R = I - 2 n n^T, t = -2 d n; column-major glm storage.
	glm::mat4 mirror(1.0f);
	for (int column = 0; column < 3; ++column) {
		for (int row = 0; row < 3; ++row) {
			const float identity = column == row ? 1.0f : 0.0f;
			mirror[column][row] = identity - 2.0f * normal[column] * normal[row];
		}
	}
	mirror[3] = glm::fvec4(-2.0f * d * normal, 1.0f);
	result.mirror = mirror;
	result.virtualView = camera.viewMatrix() * mirror;
	result.virtualProjection = camera.unjitteredProjectionMatrix();
	result.virtualViewProjection = result.virtualProjection * result.virtualView;
	result.virtualEye = reflectAcrossPlane(camera.position(), result.plane);
	result.virtualForward = glm::normalize(glm::mat3(mirror) * camera.forward());
	return result;
}

glm::vec3 reflectAcrossPlane(const glm::vec3& point, const glm::vec4& plane) noexcept
{
	const glm::vec3 normal = glm::vec3(plane);
	const float distance = glm::dot(normal, point) + plane.w;
	return point - 2.0f * distance * normal;
}

float ReflectionFrame::depthAt(glm::fvec2 uv) const noexcept
{
	if (width == 0 || height == 0 || depth.empty())
		return 1.0f;
	const std::uint32_t x = std::min(static_cast<std::uint32_t>(
		std::clamp(uv.x, 0.0f, 1.0f) * float(width)), width - 1u);
	const std::uint32_t y = std::min(static_cast<std::uint32_t>(
		std::clamp(uv.y, 0.0f, 1.0f) * float(height)), height - 1u);
	const std::size_t index = std::size_t(y) * width + x;
	return index < depth.size() ? depth[index] : 1.0f;
}

glm::fvec3 ReflectionFrame::colourAt(glm::fvec2 uv) const noexcept
{
	if (width == 0 || height == 0 || colour.empty())
		return glm::fvec3(0.0f);
	const std::uint32_t x = std::min(static_cast<std::uint32_t>(
		std::clamp(uv.x, 0.0f, 1.0f) * float(width)), width - 1u);
	const std::uint32_t y = std::min(static_cast<std::uint32_t>(
		std::clamp(uv.y, 0.0f, 1.0f) * float(height)), height - 1u);
	const std::size_t index = std::size_t(y) * width + x;
	return index < colour.size() ? colour[index] : glm::fvec3(0.0f);
}

ReflectionResult marchScreenSpaceReflection(const ReflectionFrame& frame, glm::fvec2 entryUv,
		const glm::vec3& entryWorld, const glm::vec3& direction,
		const ReflectionSettings& settings)
{
	ReflectionResult result;
	result.uv = glm::clamp(entryUv, glm::fvec2(0.0f), glm::fvec2(1.0f));
	result.colour = frame.colourAt(result.uv);
	const std::uint32_t steps = std::max<std::uint32_t>(settings.maxSteps, 1u);
	const float stepLength = std::max(settings.stepLength, 1e-4f);
	const float maxDistance = std::max(settings.maxDistance, stepLength);
	const float hitTolerance = std::max(settings.hitTolerance, 0.0f);
	const float thickness = std::max(settings.thickness, 0.0f);
	for (std::uint32_t step = 1; step <= steps; ++step) {
		const float distance = std::min(stepLength * float(step), maxDistance);
		if (step > 1 && stepLength * float(step - 1) >= maxDistance)
			break;
		const glm::vec3 world = entryWorld + direction * distance;
		const glm::vec4 clip = frame.viewProjection * glm::vec4(world, 1.0f);
		if (clip.w <= 1e-5f)
			break;
		const glm::fvec2 uv = topLeftUvOf(clip);
		if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
			break;
		const float rayDepth = clip.z / clip.w;
		const float sceneDepth = frame.depthAt(uv);
		if (sceneDepth < 0.999999f && rayDepth >= sceneDepth - hitTolerance
			&& rayDepth <= sceneDepth + thickness) {
			result.hit = true;
			result.uv = uv;
			result.travelled = distance / maxDistance;
			result.colour = frame.colourAt(uv);
			return result;
		}
	}
	return result;
}

ScreenSpaceReflectionPass::ScreenSpaceReflectionPass() = default;
ScreenSpaceReflectionPass::~ScreenSpaceReflectionPass() = default;
ScreenSpaceReflectionPass::ScreenSpaceReflectionPass(ScreenSpaceReflectionPass&&) noexcept =
	default;
ScreenSpaceReflectionPass& ScreenSpaceReflectionPass::operator=(
	ScreenSpaceReflectionPass&&) noexcept = default;

ScreenSpaceReflectionPass ScreenSpaceReflectionPass::create(ResourceFactory& factory,
		ClipSpaceConventions conventions)
{
	ScreenSpaceReflectionPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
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
			Kld::UniformBufferBindingLayout { 0, 176, Kld::ShaderStage::Fragment },
		} };
		Kld::VertexDescriptor vertexInput {};
		Kld::PipelineBindingLayout binding {};
	};
	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 3;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	const EmbeddedShader& vertex = embeddedShader("grade.fullscreen");
	const EmbeddedShader& fragment = embeddedShader("ssr.frag");
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {
		Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount },
		Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words, fragment.wordCount },
	};
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteScreenSpaceReflection",
		binaries.data(), 2, &layout->vertexInput, &layout->binding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void ScreenSpaceReflectionPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		Kld::HandleId sceneNormal, const glm::mat4& inverseViewProjection,
		const glm::vec3& cameraPosition, const ReflectionSettings& settings,
		std::uint16_t width, std::uint16_t height)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("ScreenSpaceReflectionPass: the pass is invalid");
	uniformData_ = std::make_shared<Uniforms>();
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->viewProjection = glm::inverse(inverseViewProjection);
	uniformData_->cameraPosition = glm::fvec4(cameraPosition, 0.0f);
	uniformData_->parameters = glm::fvec4(std::max(settings.stepLength, 1e-4f),
		std::max(settings.hitTolerance, 0.0f), std::max(settings.thickness, 0.0f),
		float(std::clamp<std::uint32_t>(settings.maxSteps, 1u, 64u)));
	uniformData_->texelSize = glm::fvec4(width > 0 ? 1.0f / float(width) : 0.0f,
		height > 0 ? 1.0f / float(height) : 0.0f,
		conventions_.yDown() ? 0.0f : 1.0f, std::max(settings.maxDistance, settings.stepLength));
	uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(), uniformData_);
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, sceneNormal, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordFullscreenDraw(commands);
}

} // namespace Gfx
} // namespace Lotte
