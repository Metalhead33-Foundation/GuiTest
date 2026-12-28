#ifndef LTESCENERENDER_HPP
#define LTESCENERENDER_HPP
/**
 * @file LteSceneRender.hpp
 * @brief Lotte/Kaldi render adapter for a CPU `SceneDrawList`.
 *
 * @section lte_scene_render_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | GPU mesh upload/cache | `Gfx::UploadedMesh`, `Gfx::uploadMesh`, `Gfx::ResourceFactory` | a scene-owned GPU buffer |
 * | instanced GPU buffer | `Gfx::InstanceBuffer`, `Gfx::InstanceRecord`, `instanceTexels` | a second instance upload |
 * | forward/shadow recording | `Gfx::ForwardPass`, `Gfx::ShadowPass` | a second draw record path |
 * | material state coalescing | `Gfx::RenderStateCache`, `Gfx::applyMaterialState` | a scene `StateSet` |
 * | material surface block | `Material::SurfaceConstants`, `Gfx::materialSurfaceUniforms` | a second material descriptor |
 * | object transform | `Gfx::ObjectUniforms` (`LteForwardPass.hpp`) | a shader-side scene graph convention |
 * | large-world conversion | `Gfx::FloatingOrigin` (`GFX/LteInstancing.hpp`) | a second origin-subtract rule |
 * | scene light nodes | `Gfx::GpuPunctualLight`, `Gfx::PunctualLightBlock`, `FrameUniforms` | a second light block |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteShaderLibrary.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Per-material renderer-side binding resolved by @ref SceneRenderCache. */
struct SceneMaterialBinding {
	Gfx::MaterialTextureHandles textures {};
	Gfx::MaterialSamplerDescriptions samplers {};
};

/**
 * @brief Scene light nodes resolved into the existing frame/punctual light vocabulary.
 *
 * Directional light nodes populate the frame's directional fields; point/spot lights fill the
 * bounded `PunctualLightBlock` exactly as `GltfSceneView::collectLights` does (local `-Z` is the
 * emission direction, `FrameUniforms::lightDirection` points from the surface towards the light,
 * spot cones are stored as cosines). `worldOrigin` is subtracted from light positions when the
 * caller renders a floating-origin frame.
 */
struct SceneLightFrame {
	glm::fvec4 lightDirection { 0.0f, 1.0f, 0.0f, 0.0f };
	glm::fvec4 lightColour { 1.0f, 1.0f, 1.0f, 0.0f };
	Gfx::PunctualLightBlock punctual {};

	/** @brief Copies the directional fields into an existing frame block. */
	void applyTo(Gfx::FrameUniforms& frame) const noexcept
	{
		frame.lightDirection = lightDirection;
		frame.lightColour = lightColour;
	}
};

/** @brief Collects `SceneLight` nodes into a frame-ready light block. */
[[nodiscard]] MH_LOTTE_API SceneLightFrame collectSceneLights(const SceneGraph& scene,
		const glm::fvec3& worldOrigin = glm::fvec3(0.0f));

/** @brief Caches CPU scene resource -> GPU uploads for the render adapter. */
class MH_LOTTE_API SceneRenderCache {
public:
	SceneRenderCache() = default;
	~SceneRenderCache() = default;
	SceneRenderCache(const SceneRenderCache&) = delete;
	SceneRenderCache& operator=(const SceneRenderCache&) = delete;

	/** @brief Returns (and uploads on first use) the GPU mesh for @p resource. */
	[[nodiscard]] const Gfx::UploadedMesh* acquireMesh(Gfx::ResourceFactory& factory,
			const SceneMeshResource& resource);
	/** @brief Returns (and uploads when the instance revision changed) the GPU instance buffer. */
	[[nodiscard]] const Gfx::InstanceBuffer* acquireInstances(Gfx::ResourceFactory& factory,
			const SceneInstancedMesh& node);
	/** @brief Returns (and uploads on first use) the GPU morph-target buffer for @p set. */
	[[nodiscard]] const Gfx::UploadedMorphTargets* acquireMorphTargets(
			Gfx::ResourceFactory& factory, const Gfx::MorphTargetSet& set);

	/** @brief Stores the texture/sampler binding for @p material. */
	void setMaterialBinding(const SceneMaterial* material, Gfx::MaterialTextureHandles textures,
			Gfx::MaterialSamplerDescriptions samplers = {});
	/** @brief Resolves texture/sampler binding, or null when none was registered. */
	[[nodiscard]] const SceneMaterialBinding* materialBinding(const SceneMaterial* material) const;
	/** @brief Sets the @ref Gfx::ShaderLibrary used to resolve material custom shaders. */
	void setShaderLibrary(const Gfx::ShaderLibrary* library) noexcept { shaderLibrary_ = library; }
	/** @brief Returns the configured @ref Gfx::ShaderLibrary, or null when unset. */
	[[nodiscard]] const Gfx::ShaderLibrary* shaderLibrary() const noexcept { return shaderLibrary_; }
	/**
	 * @brief Resolves and caches a custom graphics @ref Gfx::Pipeline for @p spec.
	 *
	 * Reuses the vertex attribute layout of @p basePipeline and resolves omitted stages
	 * against @p fallbackVertex / @p fallbackFragment via the configured shader library.
	 */
	[[nodiscard]] const Gfx::Pipeline* acquireCustomPipeline(
		const Material::CustomShaderSpec& spec,
		const Gfx::Pipeline& basePipeline,
		std::string_view fallbackVertex = "lambert.vert",
		std::string_view fallbackFragment = "lambert.frag");
	/** @brief Returns the cache's internal @ref Gfx::MaterialPipelineCache. */
	[[nodiscard]] Gfx::MaterialPipelineCache& materialPipelineCache() noexcept
	{
		return materialPipelineCache_;
	}
	/** @brief Drops all cached GPU resources/bindings. */
	void clear() noexcept;

private:
	struct InstanceEntry {
		std::uint64_t revision = 0;
		std::unique_ptr<Gfx::InstanceBuffer> buffer;
	};
	std::unordered_map<const SceneMeshResource*, std::unique_ptr<Gfx::UploadedMesh>> meshes_;
	std::unordered_map<const SceneInstancedMesh*, InstanceEntry> instances_;
	std::unordered_map<const Gfx::MorphTargetSet*, Gfx::UploadedMorphTargets> morphs_;
	std::unordered_map<const SceneMaterial*, SceneMaterialBinding> materials_;
	const Gfx::ShaderLibrary* shaderLibrary_ = nullptr;
	std::unordered_map<std::string, std::unique_ptr<Gfx::Pipeline>> customPipelines_;
	Gfx::MaterialPipelineCache materialPipelineCache_;
};

/** @brief Records a culled scene into existing forward/shadow passes. */
class MH_LOTTE_API SceneRenderAdapter {
public:
	explicit SceneRenderAdapter(Gfx::ResourceFactory& factory, SceneRenderCache& cache);
	~SceneRenderAdapter() = default;

	/** @brief Resets the coalesced fixed-function state (call at frame/pass boundaries). */
	void resetState() noexcept { stateCache_.reset(); }
	/**
	 * @brief Selects the floating origin subtracted from object translations.
	 *
	 * `FrameUniforms::worldOrigin`/`ShadowPass::setWorldOrigin` must carry the same origin; the
	 * adapter only subtracts it from the double-precision scene transform before converting to
	 * the float `ObjectUniforms::model` translation.
	 */
	void setFloatingOrigin(const Gfx::FloatingOrigin& origin) noexcept { origin_ = origin; }
	[[nodiscard]] const Gfx::FloatingOrigin& floatingOrigin() const noexcept { return origin_; }

	/** @brief Records every draw in @p draws into @p pass; unsupported draws are skipped. */
	void recordForward(Gfx::ForwardPass& pass, const Gfx::RenderTarget& target,
			const Gfx::FrameUniforms& frame, std::span<const SceneDraw> draws,
			const std::array<Kld::HandleId, 3>& shadowDepthMaps = {},
			const Gfx::RenderPassOptions& options = {},
			Kld::FrontFace frontFace = Kld::FrontFace::CounterClockwise);

	/** @brief Records every caster in @p draws into @p pass at @p lightViewProjection. */
	void recordShadow(Gfx::ShadowPass& pass, const Gfx::RenderTarget& target,
			const glm::mat4& lightViewProjection, std::span<const SceneDraw> draws,
			const Gfx::RenderPassOptions& options = {});

private:
	Gfx::ResourceFactory* factory_ = nullptr;
	SceneRenderCache& cache_;
	Gfx::FloatingOrigin origin_ {};
	Gfx::RenderStateCache stateCache_;
	Material::MaterialDescription defaultMaterial_ {};
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENERENDER_HPP
