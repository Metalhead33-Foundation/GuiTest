#include <Lotte/GFX/LteDecals.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 3> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 2> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 160, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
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

namespace {

/// @brief One polygon vertex of the clip: its local position and its barycentric in the source
///        triangle (what the clipped corner's skinning is blended from).
struct ClipVertex {
	glm::vec3 local { 0.0f };
	glm::vec3 barycentric { 0.0f };
};

/// @brief Clips a decal-local polygon against one box plane (`local[axis] * sign <= 1`).
///        The barycentric rides along, linearly interpolated at every cut.
std::vector<ClipVertex> clipAgainstAxis(const std::vector<ClipVertex>& polygon, int axis, float sign)
{
	std::vector<ClipVertex> out;
	if (polygon.empty())
		return out;
	out.reserve(polygon.size() + 1);
	const std::size_t count = polygon.size();
	for (std::size_t index = 0; index < count; ++index) {
		const ClipVertex& current = polygon[index];
		const ClipVertex& next = polygon[(index + 1) % count];
		const float dc = current.local[axis] * sign - 1.0f;
		const float dn = next.local[axis] * sign - 1.0f;
		const bool insideCurrent = dc <= 0.0f;
		const bool insideNext = dn <= 0.0f;
		if (insideCurrent)
			out.push_back(current);
		if (insideCurrent != insideNext) {
			const float t = dc / (dc - dn);
			ClipVertex cut;
			cut.local = current.local + (next.local - current.local) * t;
			cut.barycentric = current.barycentric + (next.barycentric - current.barycentric) * t;
			out.push_back(cut);
		}
	}
	return out;
}

} // namespace

DecalFragment clipDecalToSurface(const DecalProjection& projection,
		const DecalSurfaceTriangle& surface)
{
	DecalFragment fragment;
	fragment.material = surface.material;
	if (!projection.valid || surface.noMarks)
		return fragment;
	const float normalLength = glm::length(surface.normal);
	if (normalLength <= 1e-6f)
		return fragment;
	if (glm::dot(surface.normal / normalLength, projection.normal) < 0.0f)
		return fragment;
	std::vector<ClipVertex> local;
	local.reserve(3);
	for (std::size_t corner = 0; corner < 3; ++corner) {
		ClipVertex vertex;
		vertex.local = decalLocal(projection, surface.positions[corner]);
		vertex.barycentric = glm::vec3(corner == 0 ? 1.0f : 0.0f, corner == 1 ? 1.0f : 0.0f,
			corner == 2 ? 1.0f : 0.0f);
		local.push_back(vertex);
	}
	for (int axis = 0; axis < 3 && !local.empty(); ++axis) {
		local = clipAgainstAxis(local, axis, 1.0f);
		if (!local.empty())
			local = clipAgainstAxis(local, axis, -1.0f);
		// A vertex lying exactly on a plane is emitted once as the edge's end and again as the
		// next edge's start: drop consecutive duplicates so the fan has no degenerate triangles.
		std::vector<ClipVertex> unique;
		unique.reserve(local.size());
		for (const ClipVertex& vertex : local) {
			if (unique.empty() || glm::length(unique.back().local - vertex.local) > 1e-6f)
				unique.push_back(vertex);
		}
		if (unique.size() > 1
			&& glm::length(unique.front().local - unique.back().local) <= 1e-6f)
			unique.pop_back();
		local = std::move(unique);
	}
	if (local.size() < 3)
		return fragment;
	const glm::mat4 decalToWorld = glm::inverse(projection.worldToDecal);
	std::vector<glm::vec3> world;
	world.reserve(local.size());
	std::vector<glm::vec2> uvs;
	uvs.reserve(local.size());
	// The skin is blended once per clipped polygon vertex from its barycentric (§5.10: the decal
	// is clipped to a skinned mesh and copies the skinning of the surface it came from).
	std::vector<DecalSkin> skins;
	skins.reserve(local.size());
	for (const ClipVertex& vertex : local) {
		world.push_back(glm::vec3(decalToWorld * glm::fvec4(vertex.local, 1.0f)));
		uvs.emplace_back(vertex.local.x * 0.5f + 0.5f, vertex.local.y * 0.5f + 0.5f);
		skins.push_back(decalSkinAt(surface, vertex.barycentric));
	}
	for (std::size_t index = 1; index + 1 < local.size(); ++index) {
		DecalTriangle triangle;
		triangle.a = world[0];
		triangle.b = world[index];
		triangle.c = world[index + 1];
		triangle.uvA = uvs[0];
		triangle.uvB = uvs[index];
		triangle.uvC = uvs[index + 1];
		triangle.skin[0] = skins[0];
		triangle.skin[1] = skins[index];
		triangle.skin[2] = skins[index + 1];
		fragment.triangles.push_back(triangle);
	}
	return fragment;
}

DecalSkin decalSkinAt(const DecalSurfaceTriangle& surface, const glm::vec3& barycentric) noexcept
{
	DecalSkin skin;
	const glm::vec3 weights = glm::clamp(barycentric, glm::vec3(0.0f), glm::vec3(1.0f));
	const float total = weights.x + weights.y + weights.z;
	if (!(total > 1e-6f))
		return skin;
	// Gather the contributions per joint: at most twelve distinct joints across the three corners.
	std::array<std::uint32_t, 12> joints { };
	std::array<float, 12> summed { };
	std::size_t count = 0;
	for (std::size_t corner = 0; corner < 3; ++corner) {
		const float cornerWeight = weights[corner] / total;
		if (!(cornerWeight > 0.0f))
			continue;
		const DecalSkin& source = surface.skin[corner];
		for (std::size_t influence = 0; influence < 4; ++influence) {
			const float weight = source.weights[influence];
			if (!(weight > 0.0f))
				continue;
			const std::uint32_t joint = source.joints[influence];
			std::size_t found = count;
			for (std::size_t index = 0; index < count; ++index) {
				if (joints[index] == joint) {
					found = index;
					break;
				}
			}
			if (found == count && count < joints.size()) {
				joints[count] = joint;
				summed[count] = 0.0f;
				++count;
			}
			if (found < count)
				summed[found] += weight * cornerWeight;
		}
	}
	float sum = 0.0f;
	for (std::size_t index = 0; index < count; ++index)
		sum += summed[index];
	if (!(sum > 1e-6f))
		return skin;
	// Keep the four strongest influences, largest first, and renormalise over what was kept.
	for (std::size_t slot = 0; slot < 4 && slot < count; ++slot) {
		std::size_t best = slot;
		for (std::size_t index = slot + 1; index < count; ++index) {
			if (summed[index] > summed[best])
				best = index;
		}
		std::swap(summed[slot], summed[best]);
		std::swap(joints[slot], joints[best]);
	}
	const std::size_t kept = std::min<std::size_t>(4, count);
	float keptSum = 0.0f;
	for (std::size_t slot = 0; slot < kept; ++slot)
		keptSum += summed[slot];
	if (!(keptSum > 1e-6f))
		return skin;
	for (std::size_t slot = 0; slot < kept; ++slot) {
		skin.joints[slot] = joints[slot];
		skin.weights[slot] = summed[slot] / keptSum;
	}
	return skin;
}

std::vector<DecalBatch> batchDecalFragments(std::span<const DecalFragment> fragments)
{
	std::vector<DecalBatch> batches;
	for (const DecalFragment& fragment : fragments) {
		if (fragment.triangles.empty())
			continue;
		if (fragment.material.empty()) {
			batches.push_back(DecalBatch { fragment.material, fragment.triangles });
			continue;
		}
		auto found = std::find_if(batches.begin(), batches.end(),
			[&fragment](const DecalBatch& batch) { return batch.material == fragment.material; });
		if (found == batches.end())
			batches.push_back(DecalBatch { fragment.material, fragment.triangles });
		else
			found->triangles.insert(found->triangles.end(), fragment.triangles.begin(),
				fragment.triangles.end());
	}
	return batches;
}

std::vector<DecalMaterialBinding> bindDecalMaterials(
		std::span<const Material::MaterialDescription> materials,
		std::span<const Kld::HandleId> baseColourTextures)
{
	std::vector<DecalMaterialBinding> bindings;
	bindings.reserve(materials.size());
	for (std::size_t index = 0; index < materials.size(); ++index) {
		const Material::MaterialDescription& material = materials[index];
		DecalMaterialBinding binding;
		binding.material = material.name;
		binding.texture = index < baseColourTextures.size() ? baseColourTextures[index] : 0u;
		binding.sampler = Material::samplerFor(material, Material::TextureSlot::BaseColour);
		binding.queue = material.state.queue;
		binding.queueOffset = material.state.queueOffset;
		bindings.push_back(std::move(binding));
	}
	return bindings;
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
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	const EmbeddedShader& compute = embeddedShader("decal.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteDecal", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	static const std::array<std::uint8_t, 4> white { 255u, 255u, 255u, 255u };
	pass.fallbackTexture_ = factory.createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
		white.data());
	RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.depth = false;
	description.mipLevels = 1;
	description.sampleable = true;
	pass.result_ = RenderTarget::create(factory, description);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->targetRect = glm::fvec4(1.0f / static_cast<float>(width),
		1.0f / static_cast<float>(height), static_cast<float>(width),
		static_cast<float>(height));
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

Kld::HandleId DecalPass::samplerHandle(const Material::SamplerDescription& description)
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

void DecalPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		Kld::HandleId decalTexture, const glm::mat4& inverseViewProjection,
		const DecalProjection& projection, float opacity, float fade)
{
	recordInternal(sceneColor, sceneDepth, decalTexture, sampler_.id(), inverseViewProjection,
		projection, opacity, fade);
}

void DecalPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		const DecalMaterialBinding& material, const glm::mat4& inverseViewProjection,
		const DecalProjection& projection, float opacity, float fade)
{
	const Kld::HandleId texture = material.texture != 0u ? material.texture
		: fallbackTexture_.id();
	recordInternal(sceneColor, sceneDepth, texture, samplerHandle(material.sampler),
		inverseViewProjection, projection, opacity, fade);
}

void DecalPass::recordInternal(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		Kld::HandleId decalTexture, Kld::HandleId decalSampler,
		const glm::mat4& inverseViewProjection, const DecalProjection& projection,
		float opacity, float fade)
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
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, decalTexture, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 1, decalSampler } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	result_.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(result_.width()) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(result_.height()) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, result_.colorImage().id(), Kld::ResourceState::ShaderWrite,
		Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

} // namespace Gfx
} // namespace Lotte

