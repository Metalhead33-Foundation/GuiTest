#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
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

/// @brief The texel a top-left UV falls in, clamped to the image (`ReflectionFrame::depthAt`'s rule).
glm::uvec2 pixelOf(const glm::fvec2& uv, std::uint32_t width, std::uint32_t height) noexcept
{
	if (width == 0u || height == 0u)
		return glm::uvec2(0u);
	const std::uint32_t x = std::min(static_cast<std::uint32_t>(
		std::clamp(uv.x, 0.0f, 1.0f) * float(width)), width - 1u);
	const std::uint32_t y = std::min(static_cast<std::uint32_t>(
		std::clamp(uv.y, 0.0f, 1.0f) * float(height)), height - 1u);
	return glm::uvec2(x, y);
}

/**
 * @brief World distance at which the clipped ray leaves its current tile of one mip level.
 * @param origin Clip-space position of the entry (`viewProjection * (entryWorld, 1)`).
 * @param slope Clip-space direction per world unit (`viewProjection * (direction, 0)`).
 * @param distance Current world distance along the ray.
 * @param tilesX,tilesY Tile counts of the level (`HierarchicalDepthBuffer::width/height`).
 * @return The exit distance (strictly greater than @p distance), or a negative value when the
 *         projection does not leave the tile: a ray that does not move on screen, or one leaving
 *         the screen, has no tile to skip.
 *
 * `ndc = (origin.xy + slope.xy * d) / (origin.w + slope.w * d)`, so the boundary `k` an axis
 * crosses solves `origin + slope * d = k (origin.w + slope.w * d)`. The sign of
 * `slope.x * origin.w - origin.x * slope.w` is the sign of the projected ray's motion in that
 * axis (the numerator of the derivative is constant in @p distance).
 */
float cellExitDistance(const glm::fvec4& origin, const glm::fvec4& slope, float distance,
		std::uint32_t tilesX, std::uint32_t tilesY) noexcept
{
	const glm::fvec4 clip = origin + slope * distance;
	if (!(clip.w > 1.0e-5f) || tilesX == 0u || tilesY == 0u)
		return -1.0f;
	const glm::fvec2 uv = topLeftUvOf(clip);
	const float dNdcX = slope.x * origin.w - origin.x * slope.w;
	const float dNdcY = slope.y * origin.w - origin.y * slope.w;
	float exit = std::numeric_limits<float>::infinity();
	if (std::abs(dNdcX) > 1.0e-12f) {
		const float cell = std::min(std::floor(uv.x * float(tilesX)), float(tilesX - 1u));
		const float edge = (dNdcX > 0.0f ? cell + 1.0f : cell) / float(tilesX);
		const float ndc = edge * 2.0f - 1.0f;
		const float denominator = slope.x - ndc * slope.w;
		if (std::abs(denominator) > 1.0e-12f) {
			const float crossed = (ndc * origin.w - origin.x) / denominator;
			if (crossed > distance)
				exit = std::min(exit, crossed);
		}
	}
	if (std::abs(dNdcY) > 1.0e-12f) {
		const float cell = std::min(std::floor(uv.y * float(tilesY)), float(tilesY - 1u));
		// uv.y grows as ndc.y shrinks: a positive ndc.y derivative leaves through the top edge.
		const float edge = (dNdcY > 0.0f ? cell : cell + 1.0f) / float(tilesY);
		const float ndc = 1.0f - edge * 2.0f;
		const float denominator = slope.y - ndc * slope.w;
		if (std::abs(denominator) > 1.0e-12f) {
			const float crossed = (ndc * origin.w - origin.y) / denominator;
			if (crossed > distance)
				exit = std::min(exit, crossed);
		}
	}
	return std::isfinite(exit) ? exit : -1.0f;
}

/// @brief The Hi-Z traversal: the bounded march with the empty tiles skipped.
ReflectionResult marchHierarchy(const ReflectionFrame& frame, const glm::fvec2& entryUv,
		const glm::vec3& entryWorld, const glm::vec3& direction,
		const ReflectionSettings& settings, const HierarchicalDepthBuffer& hierarchy)
{
	ReflectionResult result;
	result.uv = glm::clamp(entryUv, glm::fvec2(0.0f), glm::fvec2(1.0f));
	result.colour = frame.colourAt(result.uv);
	const std::uint32_t steps = std::max<std::uint32_t>(settings.maxSteps, 1u);
	const float stepLength = std::max(settings.stepLength, 1.0e-4f);
	const float maxDistance = std::max(settings.maxDistance, stepLength);
	const float hitTolerance = std::max(settings.hitTolerance, 0.0f);
	const float thickness = std::max(settings.thickness, 0.0f);

	// A world-space segment is affine in clip space, so `origin + slope * distance` is the exact
	// projection of the point at `distance` along the reflected ray.
	const glm::fvec4 origin = frame.viewProjection * glm::fvec4(entryWorld, 1.0f);
	const glm::fvec4 slope = frame.viewProjection * glm::fvec4(direction, 0.0f);
	const std::uint32_t maxLevel = hierarchy.levelCount() > 0u ? hierarchy.levelCount() - 1u : 0u;

	float distance = std::min(stepLength, maxDistance);
	for (std::uint32_t step = 0u; step < steps; ++step) {
		const glm::fvec4 clip = origin + slope * distance;
		if (!(clip.w > 1.0e-5f))
			break;
		const glm::fvec2 uv = topLeftUvOf(clip);
		if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
			break;
		const float rayDepth = clip.z / clip.w;
		// Level 0 of the pyramid is the depth image, so the hit criterion is the bounded march's.
		const glm::uvec2 texel = pixelOf(uv, hierarchy.width(), hierarchy.height());
		const float sceneDepth = hierarchy.nearestDepth(0u, texel.x, texel.y);
		if (sceneDepth < 0.999999f && rayDepth >= sceneDepth - hitTolerance
			&& rayDepth <= sceneDepth + thickness) {
			result.hit = true;
			result.uv = uv;
			result.travelled = distance / maxDistance;
			result.colour = frame.colourAt(uv);
			return result;
		}
		if (distance >= maxDistance)
			break;
		// Skip the coarsest tile the ray passes in front of for the whole crossing. A hit needs the
		// ray to be within `hitTolerance` of some depth in the tile, and every depth in the tile
		// is at least the tile's nearest value, so a ray in front of `nearest - hitTolerance` at
		// both ends of the crossing is in front of everything inside it: the depth is monotone
		// along the segment, so the endpoints bracket it. No exit (a ray that does not move on
		// screen, or leaves it) means no skip and the bounded step is taken.
		float advance = stepLength;
		for (std::uint32_t level = maxLevel; level >= 1u; --level) {
			const glm::uvec2 tile = pixelOf(uv, hierarchy.width(level), hierarchy.height(level));
			const float tileNearest = hierarchy.nearestDepth(level, tile.x, tile.y);
			if (!(rayDepth < tileNearest - hitTolerance))
				continue;
			const float exit = cellExitDistance(origin, slope, distance, hierarchy.width(level),
					hierarchy.height(level));
			if (!(exit > distance))
				continue;
			const float clampedExit = std::min(exit, maxDistance);
			const glm::fvec4 exitClip = origin + slope * clampedExit;
			if (!(exitClip.w > 1.0e-5f))
				continue;
			if (exitClip.z / exitClip.w < tileNearest - hitTolerance) {
				advance = std::max(advance, clampedExit - distance);
				break;
			}
		}
		distance = std::min(distance + advance, maxDistance);
	}
	return result;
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
	if (frame.hierarchy != nullptr && frame.hierarchy->isBuilt())
		return marchHierarchy(frame, entryUv, entryWorld, direction, settings, *frame.hierarchy);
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
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 6> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 192, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};
	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 6;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = 1;
	const EmbeddedShader& compute = embeddedShader("ssr.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteScreenSpaceReflection",
		&layout->shader, &layout->binding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	// The "no surface" fallbacks: a depth of 1 never beats the opaque depth, so the entry stays
	// the opaque pixel when the caller has no surface prepass to pass in.
	pass.surfaceNormalFallback_ = factory.createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
		pass.neutralNormal_.data());
	pass.surfaceDepthFallback_ = factory.createTexture2D(Kld::TextureFormat::R32F, 1, 1,
		pass.whiteDepth_.data());
	// The "no Hi-Z chain" fallback: slot 5 is bound to a 1x1 depth-1 texture and `hierarchyInfo.y`
	// is 0, so the shader takes the bounded march.
	pass.hierarchyFallback_ = factory.createTexture2D(Kld::TextureFormat::R32F, 1, 1,
		pass.whiteDepth_.data());
	return pass;
}

void ScreenSpaceReflectionPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		Kld::HandleId sceneNormal, const glm::mat4& inverseViewProjection,
		const glm::vec3& cameraPosition, const ReflectionSettings& settings,
		std::uint16_t width, std::uint16_t height, Kld::HandleId destination,
		Kld::HandleId surfaceNormal, Kld::HandleId surfaceDepth, Kld::HandleId hierarchy,
		std::uint32_t hierarchyLevels)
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
	// The Hi-Z chain is opt-in per record call: no handle (or no levels) keeps the bounded march.
	uniformData_->hierarchyInfo = glm::fvec4(float(hierarchyLevels),
		hierarchy != 0u && hierarchyLevels > 0u ? 1.0f : 0.0f, 0.0f, 0.0f);
	uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(), uniformData_);
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, sceneNormal, Kld::TextureBindingType::Texture2D } } });
	const Kld::HandleId surfaceNormalTexture = surfaceNormal != 0u
		? surfaceNormal : surfaceNormalFallback_->id();
	const Kld::HandleId surfaceDepthTexture = surfaceDepth != 0u
		? surfaceDepth : surfaceDepthFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 3, surfaceNormalTexture, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 4, surfaceDepthTexture, Kld::TextureBindingType::Texture2D } } });
	const Kld::HandleId hierarchyTexture = hierarchy != 0u && hierarchyLevels > 0u
		? hierarchy : hierarchyFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 5, hierarchyTexture, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, destination, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(width) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(height) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, destination, Kld::ResourceState::ShaderWrite,
		Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

namespace {

/// @brief Reflection matrix across the plane `n·p + d = 0` (unit normal `n`).
glm::mat4 mirrorMatrix(const glm::vec4& plane) noexcept
{
	const glm::vec3 normal = glm::vec3(plane);
	glm::mat4 mirror(1.0f);
	for (int row = 0; row < 3; ++row)
		for (int column = 0; column < 3; ++column)
			mirror[column][row] -= 2.0f * normal[row] * normal[column];
	mirror[3] = glm::fvec4(-2.0f * plane.w * normal, 1.0f);
	return mirror;
}

/// @brief True when @p portal is front-facing and at least one of its sample points is in view.
bool portalVisible(const PortalSurface& portal, const glm::vec3& normal,
		const glm::mat4& viewProjection, const glm::vec3& eye) noexcept
{
	if (glm::dot(normal, eye - portal.centre) <= 0.0f)
		return false;
	const glm::vec3 helper = std::abs(normal.y) < 0.999f
		? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
	const glm::vec3 tangent = glm::normalize(glm::cross(helper, normal));
	const glm::vec3 bitangent = glm::cross(normal, tangent);
	std::array<glm::vec3, 5> samples {
		portal.centre,
		portal.centre + tangent * portal.halfExtent.x + bitangent * portal.halfExtent.y,
		portal.centre - tangent * portal.halfExtent.x + bitangent * portal.halfExtent.y,
		portal.centre + tangent * portal.halfExtent.x - bitangent * portal.halfExtent.y,
		portal.centre - tangent * portal.halfExtent.x - bitangent * portal.halfExtent.y,
	};
	for (const glm::vec3& point : samples) {
		const glm::vec4 clip = viewProjection * glm::fvec4(point, 1.0f);
		if (clip.w <= 1e-6f)
			continue;
		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		if (std::abs(ndc.x) <= 1.0f && std::abs(ndc.y) <= 1.0f && std::abs(ndc.z) <= 1.0f)
			return true;
	}
	return false;
}

} // namespace

glm::mat4 portalClipViewProjection(const PortalChildView& view) noexcept
{
	const float planeLength = glm::length(glm::vec3(view.clipPlane));
	if (planeLength <= 1e-6f)
		return view.viewProjection;
	const glm::mat4& projection = view.projection;
	if (std::abs(projection[0][0]) <= 1e-6f || std::abs(projection[1][1]) <= 1e-6f
	    || std::abs(projection[2][3]) <= 1e-6f) {
		return view.viewProjection;
	}
	glm::vec4 planeView = glm::transpose(glm::inverse(view.view)) * view.clipPlane;
	const float viewLength = glm::length(glm::vec3(planeView));
	if (viewLength <= 1e-6f)
		return view.viewProjection;
	planeView /= viewLength;
	// Pick the far-frustum corner with the largest positive plane distance and scale the
	// replacement depth row so that corner keeps depth 1. The x/y/w rows are unchanged, so the
	// image and the far clip stay put while the clip plane becomes the new near plane.
	const glm::mat4 inverseProjection = glm::inverse(projection);
	float bestDistance = 0.0f;
	glm::vec4 bestRow(0.0f);
	bool found = false;
	for (int x = -1; x <= 1; x += 2) {
		for (int y = -1; y <= 1; y += 2) {
			const glm::vec4 cornerClip(static_cast<float>(x), static_cast<float>(y), 1.0f, 1.0f);
			glm::vec4 cornerView = inverseProjection * cornerClip;
			if (std::abs(cornerView.w) <= 1e-6f)
				continue;
			cornerView /= cornerView.w;
			const float distance = glm::dot(planeView, cornerView);
			if (distance > bestDistance) {
				bestDistance = distance;
				bestRow = planeView / distance;
				found = true;
			}
		}
	}
	if (!found)
		return view.viewProjection;
	glm::mat4 clipped = projection;
	clipped[0][2] = bestRow.x;
	clipped[1][2] = bestRow.y;
	clipped[2][2] = bestRow.z;
	clipped[3][2] = bestRow.w;
	return clipped * view.view;
}

Elv::Util::Frustum portalViewFrustum(const PortalChildView& view) noexcept
{
	return Elv::Util::Frustum::fromViewProjection(portalClipViewProjection(view), view.depthRange);
}

bool portalBoundsVisible(const PortalChildView& view, const Elv::Util::Aabb& bounds) noexcept
{
	if (bounds.isEmpty())
		return false;
	if (portalViewFrustum(view).classify(bounds) == Elv::Util::Visibility::Outside)
		return false;
	const glm::vec3 normal(view.clipPlane);
	if (glm::length(normal) > 1e-6f) {
		const glm::vec3 centre = bounds.centre();
		const glm::vec3 extent = bounds.halfExtent();
		const float maxDistance = glm::dot(normal, centre)
			+ std::abs(normal.x) * extent.x + std::abs(normal.y) * extent.y
			+ std::abs(normal.z) * extent.z + view.clipPlane.w;
		if (maxDistance < 0.0f)
			return false;
	}
	return true;
}

std::vector<PortalChildView> buildPortalViews(const Camera& camera,
		std::span<const PortalSurface> portals, PortalViewSettings settings)
{
	std::vector<PortalChildView> views;
	if (settings.maxDepth == 0 || portals.empty())
		return views;
	struct Work {
		glm::mat4 view { 1.0f };
		glm::mat4 projection { 1.0f };
		Elv::Util::ClipDepthRange depthRange = Elv::Util::ClipDepthRange::ZeroToOne;
		glm::mat4 viewProjection { 1.0f };
		glm::vec3 eye { 0.0f };
		std::int32_t parent = -1;
		std::uint32_t depth = 0;
		std::vector<std::uint32_t> path;
	};
	std::deque<Work> queue;
	{
		Work root;
		root.view = camera.viewMatrix();
		root.projection = camera.projectionMatrix();
		root.depthRange = camera.depthRange();
		root.viewProjection = camera.viewProjection();
		root.eye = camera.position();
		queue.push_back(std::move(root));
	}
	while (!queue.empty()) {
		const Work work = std::move(queue.front());
		queue.pop_front();
		if (work.depth >= settings.maxDepth)
			continue;
		for (std::uint32_t index = 0; index < portals.size(); ++index) {
			if (std::find(work.path.begin(), work.path.end(), index) != work.path.end())
				continue;
			const PortalSurface& portal = portals[static_cast<std::size_t>(index)];
			if (glm::length(portal.normal) <= 1e-6f)
				continue;
			const glm::vec3 normal = glm::normalize(portal.normal);
			if (!portalVisible(portal, normal, work.viewProjection, work.eye))
				continue;
			const glm::vec4 plane = glm::fvec4(normal, -glm::dot(normal, portal.centre));
			PortalChildView child;
			child.depth = work.depth;
			child.parent = work.parent;
			child.portal = index;
			child.view = work.view * mirrorMatrix(plane);
			child.projection = work.projection;
			child.depthRange = work.depthRange;
			child.viewProjection = child.projection * child.view;
			child.clipPlane = (glm::dot(normal, work.eye) + plane.w) >= 0.0f ? plane : -plane;
			child.eye = reflectAcrossPlane(work.eye, plane);
			child.windingFlipped = (work.depth % 2u) == 0u;
			const std::int32_t childIndex = static_cast<std::int32_t>(views.size());
			views.push_back(child);
			Work next;
			next.view = child.view;
			next.projection = child.projection;
			next.depthRange = child.depthRange;
			next.viewProjection = child.viewProjection;
			next.eye = child.eye;
			next.parent = childIndex;
			next.depth = work.depth + 1;
			next.path = work.path;
			next.path.push_back(index);
			if (next.depth < settings.maxDepth)
				queue.push_back(std::move(next));
		}
	}
	return views;
}

namespace {

/// @brief Orthonormal tangent/bitangent of a unit normal.
void portalFrame(const glm::vec3& normal, glm::vec3& tangent, glm::vec3& bitangent) noexcept
{
	const glm::vec3 helper = std::abs(normal.y) < 0.999f
		? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
	tangent = glm::normalize(glm::cross(helper, normal));
	bitangent = glm::cross(normal, tangent);
}

} // namespace

glm::mat4 portalTransform(const PortalSurface& entry, const PortalSurface& exit) noexcept
{
	if (glm::length(entry.normal) <= 1e-6f || glm::length(exit.normal) <= 1e-6f)
		return glm::mat4(1.0f);
	const glm::vec3 entryNormal = glm::normalize(entry.normal);
	const glm::vec3 exitNormal = glm::normalize(exit.normal);
	glm::vec3 entryTangent(0.0f), entryBitangent(0.0f);
	glm::vec3 exitTangent(0.0f), exitBitangent(0.0f);
	portalFrame(entryNormal, entryTangent, entryBitangent);
	portalFrame(exitNormal, exitTangent, exitBitangent);
	glm::mat4 entryFrame(1.0f);
	entryFrame[0] = glm::fvec4(entryTangent, 0.0f);
	entryFrame[1] = glm::fvec4(entryBitangent, 0.0f);
	entryFrame[2] = glm::fvec4(entryNormal, 0.0f);
	entryFrame[3] = glm::fvec4(entry.centre, 1.0f);
	// Rotate 180 degrees around the exit bitangent (-exitTangent, exitBitangent, -exitNormal) so
	// det = +1: a proper rigid teleport that preserves left-right orientation and winding.
	glm::mat4 exitFrame(1.0f);
	exitFrame[0] = glm::fvec4(-exitTangent, 0.0f);
	exitFrame[1] = glm::fvec4(exitBitangent, 0.0f);
	exitFrame[2] = glm::fvec4(-exitNormal, 0.0f);
	exitFrame[3] = glm::fvec4(exit.centre, 1.0f);
	return exitFrame * glm::inverse(entryFrame);
}

std::vector<PortalChildView> buildPortalPairViews(const Camera& camera,
		std::span<const PortalPair> pairs, PortalViewSettings settings)
{
	std::vector<PortalChildView> views;
	if (settings.maxDepth == 0 || pairs.empty())
		return views;
	struct Work {
		glm::mat4 view { 1.0f };
		glm::mat4 projection { 1.0f };
		Elv::Util::ClipDepthRange depthRange = Elv::Util::ClipDepthRange::ZeroToOne;
		glm::mat4 viewProjection { 1.0f };
		glm::vec3 eye { 0.0f };
		std::int32_t parent = -1;
		std::uint32_t depth = 0;
		std::vector<std::uint32_t> path;
	};
	std::deque<Work> queue;
	{
		Work root;
		root.view = camera.viewMatrix();
		root.projection = camera.projectionMatrix();
		root.depthRange = camera.depthRange();
		root.viewProjection = camera.viewProjection();
		root.eye = camera.position();
		queue.push_back(std::move(root));
	}
	while (!queue.empty()) {
		const Work work = std::move(queue.front());
		queue.pop_front();
		if (work.depth >= settings.maxDepth)
			continue;
		for (std::uint32_t index = 0; index < pairs.size(); ++index) {
			if (std::find(work.path.begin(), work.path.end(), index) != work.path.end())
				continue;
			const PortalPair& pair = pairs[static_cast<std::size_t>(index)];
			if (glm::length(pair.entry.normal) <= 1e-6f || glm::length(pair.exit.normal) <= 1e-6f)
				continue;
			const glm::vec3 entryNormal = glm::normalize(pair.entry.normal);
			if (!portalVisible(pair.entry, entryNormal, work.viewProjection, work.eye))
				continue;
			const glm::mat4 transform = portalTransform(pair.entry, pair.exit);
			PortalChildView child;
			child.depth = work.depth;
			child.parent = work.parent;
			child.portal = index;
			child.view = work.view * glm::inverse(transform);
			child.projection = work.projection;
			child.depthRange = work.depthRange;
			child.viewProjection = child.projection * child.view;
			child.eye = glm::vec3(transform * glm::fvec4(work.eye, 1.0f));
			const glm::vec3 exitNormal = glm::normalize(pair.exit.normal);
			const glm::vec4 plane(exitNormal, -glm::dot(exitNormal, pair.exit.centre));
			// Keep the half-space beyond the exit portal (opposite the virtual eye).
			child.clipPlane = (glm::dot(exitNormal, child.eye) + plane.w) <= 0.0f ? plane : -plane;
			child.windingFlipped = false;
			const std::int32_t childIndex = static_cast<std::int32_t>(views.size());
			views.push_back(child);
			Work next;
			next.view = child.view;
			next.projection = child.projection;
			next.depthRange = child.depthRange;
			next.viewProjection = child.viewProjection;
			next.eye = child.eye;
			next.parent = childIndex;
			next.depth = work.depth + 1;
			next.path = work.path;
			next.path.push_back(index);
			if (next.depth < settings.maxDepth)
				queue.push_back(std::move(next));
		}
	}
	return views;
}

PortalViewTargets::PortalViewTargets() = default;
PortalViewTargets::~PortalViewTargets() = default;
PortalViewTargets::PortalViewTargets(PortalViewTargets&&) noexcept = default;
PortalViewTargets& PortalViewTargets::operator=(PortalViewTargets&&) noexcept = default;

PortalViewTargets PortalViewTargets::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, std::uint32_t levels, Kld::TextureFormat depthFormat)
{
	if (width == 0 || height == 0 || levels == 0)
		throw std::invalid_argument("PortalViewTargets: extents and levels must be non-zero");
	PortalViewTargets targets;
	targets.targets_.reserve(levels);
	for (std::uint32_t level = 0; level < levels; ++level) {
		RenderTargetDescription description;
		description.width = width;
		description.height = height;
		description.colorFormat = Kld::TextureFormat::RGBA16F;
		description.depth = true;
		description.depthFormat = depthFormat;
		description.mipLevels = 1;
		description.sampleable = true;
		targets.targets_.push_back(RenderTarget::create(factory, description));
	}
	return targets;
}

bool PortalViewTargets::isValid() const noexcept
{
	return !targets_.empty() && targets_.front().isValid();
}

const RenderTarget* PortalViewTargets::target(std::uint32_t level) const noexcept
{
	return level < targets_.size() ? &targets_[level] : nullptr;
}

Kld::HandleId PortalViewTargets::colorImage(std::uint32_t level) const noexcept
{
	const RenderTarget* found = target(level);
	return found == nullptr ? 0 : found->colorImage().id();
}

} // namespace Gfx
} // namespace Lotte
