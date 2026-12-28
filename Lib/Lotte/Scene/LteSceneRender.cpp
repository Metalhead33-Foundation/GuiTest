#include <Lotte/Scene/LteSceneRender.hpp>
#include <algorithm>
#include <stdexcept>

namespace Lotte {
namespace Scene {
namespace {

Material::SurfaceConstants surfaceConstantsFor(const Material::MaterialDescription& material)
{
	Material::SurfaceConstants surface;
	surface.baseColour = material.baseColourFactor;
	surface.surfaceParameters = glm::fvec4(material.metallicFactor, material.roughnessFactor,
		material.normalScale, material.alphaCutoff);
	surface.emissive = glm::fvec4(material.emissiveFactor, material.emissiveStrength);
	if (material.unlit)
		surface.flags.x |= Material::SurfaceConstants::UnlitFlag;
	if (material.alphaMode == Material::AlphaMode::Mask)
		surface.flags.y |= Material::SurfaceConstants::AlphaTestFlag;
	if (Material::textureAt(material, Material::TextureSlot::Occlusion).isBound())
		surface.flags.z = 1u;
	surface.flags.w = Material::SurfaceConstants::HdrOutputFlag;
	return surface;
}

class LightCollector : public SceneVisitor {
public:
	LightCollector(SceneLightFrame& frame, const glm::fvec3& origin)
		: frame_(frame)
		, origin_(origin)
	{
	}

	void visit(SceneGroup& node) override
	{
		if (node.visible())
			SceneVisitor::visit(node);
	}

	void visit(SceneLight& node) override
	{
		if (!node.visible() || node.intensity() <= 0.0f)
			return;
		const glm::mat4 world = glm::mat4(node.worldMatrix());
		const glm::vec3 axis = glm::mat3(world) * glm::vec3(0.0f, 0.0f, -1.0f);
		const float axisLength = glm::length(axis);
		const glm::vec3 emit = axisLength > 1e-12f ? axis / axisLength
			: glm::vec3(0.0f, 0.0f, -1.0f);
		if (node.kind() == SceneLight::Kind::Directional) {
			frame_.lightDirection = glm::fvec4(-emit, 0.0f);
			frame_.lightColour = glm::fvec4(node.colour() * node.intensity(), 0.0f);
			return;
		}
		if (count_ >= Gfx::MaxPunctualLights)
			return;
		const glm::vec3 position = glm::vec3(
			glm::dvec3(node.worldMatrix()[3]) - glm::dvec3(origin_));
		Gfx::GpuPunctualLight light;
		light.positionRange = glm::fvec4(position, node.intensity());
		light.colourIntensity = glm::fvec4(node.colour(),
			node.range() > 0.0f ? node.range() : 8.0f);
		light.directionKind = glm::fvec4(emit,
			node.kind() == SceneLight::Kind::Spot ? 1.0f : 0.0f);
		light.cone.x = std::cos(node.innerCone());
		const float outer = node.outerCone() > 0.0f ? node.outerCone() : 0.7853981634f;
		light.cone.y = std::cos(outer);
		frame_.punctual.positionRange[count_] = light.positionRange;
		frame_.punctual.colourIntensity[count_] = light.colourIntensity;
		frame_.punctual.directionKind[count_] = light.directionKind;
		frame_.punctual.cone[count_] = light.cone;
		++count_;
	}

	[[nodiscard]] std::uint32_t count() const noexcept { return count_; }

private:
	SceneLightFrame& frame_;
	glm::fvec3 origin_ {};
	std::uint32_t count_ = 0;
};

glm::mat4 objectModel(const glm::dmat4& world, const Gfx::FloatingOrigin& origin) noexcept
{
	glm::mat4 model = glm::mat4(world);
	model[3].x -= origin.origin.x;
	model[3].y -= origin.origin.y;
	model[3].z -= origin.origin.z;
	return model;
}

} // namespace

SceneLightFrame collectSceneLights(const SceneGraph& scene, const glm::fvec3& worldOrigin)
{
	SceneLightFrame frame;
	LightCollector collector(frame, worldOrigin);
	const_cast<SceneGraph&>(scene).accept(collector);
	frame.punctual.count.x = collector.count();
	return frame;
}

const Gfx::UploadedMesh* SceneRenderCache::acquireMesh(Gfx::ResourceFactory& factory,
		const SceneMeshResource& resource)
{
	if (!resource.isValid())
		return nullptr;
	const auto found = meshes_.find(&resource);
	if (found != meshes_.end())
		return found->second.get();
	auto uploaded = std::make_unique<Gfx::UploadedMesh>(Gfx::uploadMesh(factory.commands(),
		*resource.mesh));
	if (!uploaded->isValid())
		return nullptr;
	const Gfx::UploadedMesh* result = uploaded.get();
	meshes_.emplace(&resource, std::move(uploaded));
	return result;
}

const Gfx::InstanceBuffer* SceneRenderCache::acquireInstances(Gfx::ResourceFactory& factory,
		const SceneInstancedMesh& node)
{
	if (node.instances().empty())
		return nullptr;
	InstanceEntry& entry = instances_[&node];
	if (!entry.buffer || entry.revision != node.instancesRevision()) {
		entry.buffer = std::make_unique<Gfx::InstanceBuffer>(
			Gfx::InstanceBuffer::create(factory, node.instances()));
		entry.revision = node.instancesRevision();
	}
	return entry.buffer && entry.buffer->isValid() ? entry.buffer.get() : nullptr;
}

const Gfx::UploadedMorphTargets* SceneRenderCache::acquireMorphTargets(
		Gfx::ResourceFactory& factory, const Gfx::MorphTargetSet& set)
{
	if (set.targetCount() == 0u || set.vertexCount() == 0u)
		return nullptr;
	const auto found = morphs_.find(&set);
	if (found != morphs_.end())
		return found->second.isValid() ? &found->second : nullptr;
	auto uploaded = Gfx::UploadedMorphTargets::create(factory, set);
	if (!uploaded.isValid())
		return nullptr;
	auto [inserted, ok] = morphs_.emplace(&set, std::move(uploaded));
	return ok && inserted->second.isValid() ? &inserted->second : nullptr;
}

void SceneRenderCache::setMaterialBinding(const SceneMaterial* material,
		Gfx::MaterialTextureHandles textures, Gfx::MaterialSamplerDescriptions samplers)
{
	if (material == nullptr)
		return;
	materials_[material] = SceneMaterialBinding { std::move(textures), std::move(samplers) };
}

const SceneMaterialBinding* SceneRenderCache::materialBinding(const SceneMaterial* material) const
{
	if (material == nullptr)
		return nullptr;
	const auto found = materials_.find(material);
	return found == materials_.end() ? nullptr : &found->second;
}

const Gfx::Pipeline* SceneRenderCache::acquireCustomPipeline(
	const Material::CustomShaderSpec& spec,
	const Gfx::Pipeline& basePipeline,
	std::string_view fallbackVertex,
	std::string_view fallbackFragment)
{
	if (shaderLibrary_ == nullptr || !spec.hasCustomStages()) {
		return nullptr;
	}
	std::string key;
	key.reserve(spec.vertex.size() + spec.fragment.size() + spec.geometry.size()
				+ spec.tessControl.size() + spec.tessEval.size() + fallbackVertex.size()
				+ fallbackFragment.size() + 16u);
	key.append(spec.vertex).push_back('|');
	key.append(spec.tessControl).push_back('|');
	key.append(spec.tessEval).push_back('|');
	key.append(spec.geometry).push_back('|');
	key.append(spec.fragment).push_back('|');
	key.append(fallbackVertex).push_back('|');
	key.append(fallbackFragment);

	if (const auto found = customPipelines_.find(key); found != customPipelines_.end()) {
		return found->second.get();
	}
	const Kld::VertexDescriptor vd = basePipeline.vertexInput();
	std::vector<Kld::AttributeDescriptor> attrs(vd.descriptors.begin(), vd.descriptors.end());
	auto built = std::make_unique<Gfx::Pipeline>(shaderLibrary_->buildGraphicsPipeline(
		spec, std::move(attrs), vd.stride, vd.instanceStride, fallbackVertex, fallbackFragment));
	const Gfx::Pipeline* ptr = built.get();
	customPipelines_.emplace(std::move(key), std::move(built));
	return ptr;
}

void SceneRenderCache::clear() noexcept
{
	meshes_.clear();
	instances_.clear();
	morphs_.clear();
	materials_.clear();
	customPipelines_.clear();
	materialPipelineCache_.clear();
}

SceneRenderAdapter::SceneRenderAdapter(Gfx::ResourceFactory& factory, SceneRenderCache& cache)
	: factory_(&factory)
	, cache_(cache)
{
}

void SceneRenderAdapter::recordForward(Gfx::ForwardPass& pass, const Gfx::RenderTarget& target,
		const Gfx::FrameUniforms& frame, std::span<const SceneDraw> draws,
		const std::array<Kld::HandleId, 3>& shadowDepthMaps,
		const Gfx::RenderPassOptions& options, Kld::FrontFace frontFace)
{
	for (const SceneDraw& draw : draws) {
		if (draw.mesh == nullptr || draw.mesh->mesh == nullptr || !draw.mesh->isValid())
			continue;
		Gfx::MeshDrawRange range = draw.range;
		if (draw.instanced) {
			if (!pass.instanced() || draw.instancedMesh == nullptr)
				continue;
			const Gfx::InstanceBuffer* instances =
				cache_.acquireInstances(*factory_, *draw.instancedMesh);
			if (instances == nullptr)
				continue;
			pass.setInstanceBuffer(instances->handle(), instances->count());
			range.instanceCount = instances->count();
		} else if (pass.instanced()) {
			continue;
		}
		const Gfx::UploadedMesh* uploaded = cache_.acquireMesh(*factory_, *draw.mesh);
		if (uploaded == nullptr || !uploaded->isValid())
			continue;
		const Material::MaterialDescription& description = draw.material != nullptr
				&& draw.material->description != nullptr
			? *draw.material->description : defaultMaterial_;
		Gfx::MaterialTextureHandles textures {};
		Gfx::MaterialSamplerDescriptions samplers = Gfx::materialSamplerDescriptions(description);
		if (const SceneMaterialBinding* binding = cache_.materialBinding(draw.material)) {
			textures = binding->textures;
			samplers = binding->samplers;
		}
		Gfx::ObjectUniforms object;
		object.model = objectModel(draw.world, origin_);
		pass.setObjectUniforms(object);
		if (draw.morphTargets != nullptr) {
			if (!pass.morphing())
				throw std::logic_error(
					"SceneRenderAdapter: morph draw requires a morphing ForwardPass");
			const Gfx::UploadedMorphTargets* morph =
				cache_.acquireMorphTargets(*factory_, *draw.morphTargets);
			if (morph == nullptr) {
				pass.clearMorphTargets();
			} else {
				morph->recordUpdateWeights(factory_->commands(), *draw.morphTargets);
				pass.setMorphTargets(morph, draw.morphVertexBase);
			}
		} else if (pass.morphing()) {
			pass.clearMorphTargets();
		}
		pass.setMaterialSurface(Gfx::materialSurfaceUniforms(description));
		bool usedCustomPipeline = false;
		if (description.customShader.hasCustomStages() && cache_.shaderLibrary() != nullptr) {
			const Kld::VertexDescriptor* vd = uploaded->view(*draw.mesh->mesh).layout;
			if (vd != nullptr) {
				std::vector<Kld::AttributeDescriptor> attrs(
					vd->descriptors.begin(), vd->descriptors.end());
				const Gfx::Pipeline layoutTemplate({}, std::move(attrs), vd->stride,
					vd->instanceStride);
				if (const Gfx::Pipeline* customPipeline =
						cache_.acquireCustomPipeline(description.customShader, layoutTemplate)) {
					(void)pass.setCustomPipeline(
						customPipeline, cache_.materialPipelineCache(), description.state,
						frontFace);
					usedCustomPipeline = true;
				}
			}
		}
		if (!usedCustomPipeline) {
			pass.clearRenderState();
			stateCache_.record(factory_->commands(), description.state, frontFace);
		}
		pass.record(target, frame, surfaceConstantsFor(description),
			uploaded->view(*draw.mesh->mesh), range, shadowDepthMaps, textures, samplers,
			options);
		if (usedCustomPipeline) {
			pass.clearRenderState();
		}
	}
}

void SceneRenderAdapter::recordShadow(Gfx::ShadowPass& pass, const Gfx::RenderTarget& target,
		const glm::mat4& lightViewProjection, std::span<const SceneDraw> draws,
		const Gfx::RenderPassOptions& options)
{
	for (const SceneDraw& draw : draws) {
		if (!draw.castsShadow)
			continue;
		if (draw.mesh == nullptr || draw.mesh->mesh == nullptr || !draw.mesh->isValid())
			continue;
		Gfx::MeshDrawRange range = draw.range;
		if (draw.instanced) {
			if (!pass.instanced() || draw.instancedMesh == nullptr)
				continue;
			const Gfx::InstanceBuffer* instances =
				cache_.acquireInstances(*factory_, *draw.instancedMesh);
			if (instances == nullptr)
				continue;
			const Gfx::UploadedMesh* uploaded = cache_.acquireMesh(*factory_, *draw.mesh);
			if (uploaded == nullptr || !uploaded->isValid())
				continue;
			range.instanceCount = instances->count();
			Gfx::ObjectUniforms object;
			object.model = objectModel(draw.world, origin_);
			pass.setObjectUniforms(object);
			pass.record(target, lightViewProjection, uploaded->view(*draw.mesh->mesh), range,
				*instances, options);
		} else {
			if (pass.instanced())
				continue;
			const Gfx::UploadedMesh* uploaded = cache_.acquireMesh(*factory_, *draw.mesh);
			if (uploaded == nullptr || !uploaded->isValid())
				continue;
			Gfx::ObjectUniforms object;
			object.model = objectModel(draw.world, origin_);
			pass.setObjectUniforms(object);
			if (draw.morphTargets != nullptr) {
				if (!pass.morphing())
					throw std::logic_error(
						"SceneRenderAdapter: morph caster requires a morphing ShadowPass");
				const Gfx::UploadedMorphTargets* morph =
					cache_.acquireMorphTargets(*factory_, *draw.morphTargets);
				if (morph == nullptr) {
					pass.clearMorphTargets();
				} else {
					morph->recordUpdateWeights(factory_->commands(), *draw.morphTargets);
					pass.setMorphTargets(morph, draw.morphVertexBase);
				}
			} else if (pass.morphing()) {
				pass.clearMorphTargets();
			}
			pass.record(target, lightViewProjection, uploaded->view(*draw.mesh->mesh), range,
				options);
		}
	}
}

} // namespace Scene
} // namespace Lotte

