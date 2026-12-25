#ifndef LTEDECALS_HPP
#define LTEDECALS_HPP
/**
 * @file LteDecals.hpp
 * @brief Projected decal seam: CPU local-space projection, material bindings and the bounded
 *        decal pass.
 *
 * @section lte_decal_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | a decal material's texture slot and sampler | `Material::TextureSlot::BaseColour`, `Material::samplerFor`, `Material::MaterialDescription` (`Material/LteMaterialModel.hpp`) | a second decal material record |
 * | ordering overlapping decals | `Material::RenderState::queue` / `queueOffset` | a second priority enum |
 * | GPU texture/sampler lifetime | `ResourceFactory::createSampler`, `Kld::HandleId` | a second sampler cache in the CPU resolver |
 * | the projected clip and batch representation | `DecalSurfaceTriangle`, `DecalFragment`, `DecalBatch`, `clipDecalToSurface`, `batchDecalFragments` | a second decal geometry path |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief A projected decal's local-space frame. */
struct DecalProjection {
	bool valid = false;
	glm::mat4 worldToDecal { 1.0f };
	glm::vec3 centre { 0.0f };
	glm::vec3 normal { 0.0f, 1.0f, 0.0f };
	glm::vec2 halfExtent { 0.5f };
	float depth = 0.5f;
};

/** @brief Builds a bounded box projection oriented to @p normal. */
[[nodiscard]] MH_LOTTE_API DecalProjection projectDecal(const glm::vec3& centre,
		const glm::vec3& normal, glm::vec2 halfExtent, float depth = 0.5f) noexcept;

/** @brief World point to decal local coordinates; valid decals return `[-1, 1]` inside the box. */
[[nodiscard]] MH_LOTTE_API glm::vec3 decalLocal(const DecalProjection& projection,
		const glm::vec3& world) noexcept;

/**
 * @brief One vertex's skinning, as the joint palette reads it: four joint indices and weights.
 *
 * The same four-influence record the mesh pipeline's `JOINTS_0`/`WEIGHTS_0` channels carry; an
 * unskinned vertex is all zeros (`skinned()` false).
 */
struct DecalSkin {
	glm::uvec4 joints { 0u, 0u, 0u, 0u };
	glm::vec4 weights { 0.0f, 0.0f, 0.0f, 0.0f };

	/// @brief True when at least one influence has weight.
	[[nodiscard]] bool skinned() const noexcept
	{
		return weights.x + weights.y + weights.z + weights.w > 0.0f;
	}
};

/** @brief One world-space triangle of a surface a decal may be projected onto. */
struct DecalSurfaceTriangle {
	/** @brief The three corner positions. */
	std::array<glm::vec3, 3> positions {};
	/** @brief The triangle's world normal; faces away from the decal are rejected. */
	glm::vec3 normal { 0.0f, 1.0f, 0.0f };
	/** @brief True when the surface refuses decals (`SurfaceFlag::NoMarks`). */
	bool noMarks = false;
	/** @brief Material name the fragment is batched under. */
	std::string material;
	/** @brief Per-corner skinning copied from a skinned mesh's `JOINTS_0`/`WEIGHTS_0`; all zeros
	 *         for a static surface, which is what leaves the clipped triangles unskinned. */
	std::array<DecalSkin, 3> skin {};
};

/** @brief One clipped, world-space decal triangle with its decal-local UVs. */
struct DecalTriangle {
	glm::vec3 a { 0.0f };
	glm::vec3 b { 0.0f };
	glm::vec3 c { 0.0f };
	glm::vec2 uvA { 0.0f };
	glm::vec2 uvB { 0.0f };
	glm::vec2 uvC { 0.0f };
	/** @brief Per-corner skinning carried through the clip (a, b, c order); all zeros when the
	 *         source surface was unskinned. */
	std::array<DecalSkin, 3> skin {};
};

/**
 * @brief The skinning of a point inside a surface triangle: the barycentric blend of its corners.
 * @param surface The source triangle, with its corners' @ref DecalSkin records.
 * @param barycentric Weights of the three corners; normalised here (a negative weight is clamped
 *        to zero).
 * @return The four strongest combined influences with renormalised weights, or an all-zero
 *         (unskinned) record when the triangle has no skinning.
 *
 * A clipped decal vertex is a convex combination of the source triangle's corners, so its
 * skinning is the same combination of theirs: each corner contributes `weight * barycentric` to
 * its four joints, the sums are gathered per joint and the four largest kept - the four-influence
 * limit the palette and the vertex shader work in. A source triangle with 8..12 distinct joints
 * across its corners therefore loses its weakest influences, never its strongest.
 */
[[nodiscard]] MH_LOTTE_API DecalSkin decalSkinAt(const DecalSurfaceTriangle& surface,
		const glm::vec3& barycentric) noexcept;

/** @brief The clipped triangles one surface contributes to a decal, with its material. */
struct DecalFragment {
	/** @brief Material name carried from the surface. */
	std::string material;
	/** @brief Clipped triangles; empty when the surface was rejected or outside the box. */
	std::vector<DecalTriangle> triangles;
};

/** @brief A run of fragments sharing one material, in first-seen order. */
struct DecalBatch {
	/** @brief The material name, or empty for an unmerged fragment. */
	std::string material;
	/** @brief Concatenated triangles in fragment order. */
	std::vector<DecalTriangle> triangles;
};

/**
 * @brief GPU material binding resolved for one decal material.
 *
 * The texture is the material's `TextureSlot::BaseColour` GPU handle (the decal atlas/albedo),
 * the sampler is resolved by `Material::samplerFor`, and the queue fields come from the
 * material's `RenderState`. The mesh-decal pass uses the queue and offset to order overlapping
 * batches; equal entries keep first-seen order.
 */
struct DecalMaterialBinding {
	/** @brief Material name matching @ref DecalBatch::material. */
	std::string material;
	/** @brief Base-colour texture handle; zero selects the pass's white fallback. */
	Kld::HandleId texture = 0;
	/** @brief Sampler resolved from the material's base-colour binding. */
	Material::SamplerDescription sampler = Material::defaultSampler;
	/** @brief Material render queue (decals normally use `Overlay`). */
	Material::RenderQueue queue = Material::RenderQueue::Overlay;
	/** @brief Signed ordering bias inside @ref queue, from `RenderState::queueOffset`. */
	std::int16_t queueOffset = 0;
};

/**
 * @brief Resolves decal material bindings from material descriptions and GPU texture handles.
 * @param materials Material descriptions in scene order.
 * @param baseColourTextures Parallel GPU handles for each material's `BaseColour` slot; a
 *        missing entry resolves to zero (the pass fallback).
 * @return One binding per material, in input order.
 */
[[nodiscard]] MH_LOTTE_API std::vector<DecalMaterialBinding> bindDecalMaterials(
		std::span<const Material::MaterialDescription> materials,
		std::span<const Kld::HandleId> baseColourTextures);

/**
 * @brief Clips one surface triangle against the decal box and fans the result.
 * @param projection Bounded decal volume from @ref projectDecal.
 * @param surface Triangle to clip, with its normal, no-marks flag and material.
 * @return The clipped triangles; empty for an invalid projection, a `noMarks` surface, a surface
 *         facing away from the decal, or a triangle completely outside the box.
 *
 * Clipping happens in decal-local space against `[-1, 1]^3` with a convex polygon clip, then the
 * polygon is returned to world space and fanned into triangles. UVs are the decal-local x/y mapped
 * to `[0, 1]^2` (`0.5 * local + 0.5`).
 */
[[nodiscard]] MH_LOTTE_API DecalFragment clipDecalToSurface(const DecalProjection& projection,
		const DecalSurfaceTriangle& surface);

/**
 * @brief Merges fragments into batches, one per non-empty material.
 * @param fragments Fragments in source order.
 * @return Batches in first-seen order; an empty-material fragment becomes its own batch.
 */
[[nodiscard]] MH_LOTTE_API std::vector<DecalBatch> batchDecalFragments(
		std::span<const DecalFragment> fragments);

/** @brief Records one fullscreen projected decal resolve into an `RGBA16F` target. */
class MH_LOTTE_API DecalPass {
public:
	DecalPass();
	~DecalPass();
	DecalPass(const DecalPass&) = delete;
	DecalPass& operator=(const DecalPass&) = delete;
	DecalPass(DecalPass&&) noexcept;
	DecalPass& operator=(DecalPass&&) noexcept;

	[[nodiscard]] static DecalPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && result_.isValid(); }
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.colorImage().id(); }

	/** @brief Records one projected decal over the scene colour into @ref resultImage. */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
			Kld::HandleId decalTexture, const glm::mat4& inverseViewProjection,
			const DecalProjection& projection, float opacity = 1.0f, float fade = 0.1f);

	/**
	 * @brief Records one projected decal using a resolved decal material binding.
	 * @param sceneColor Scene radiance image.
	 * @param sceneDepth Scene depth attachment.
	 * @param material Binding from @ref bindDecalMaterials; its base-colour handle selects the
	 *        decal texture and its sampler selects `decalMaterialSampler`.
	 * @param inverseViewProjection Inverse frame view-projection.
	 * @param projection Bounded decal volume.
	 * @param opacity, fade Blend opacity and edge fade as in the texture overload.
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
			const DecalMaterialBinding& material, const glm::mat4& inverseViewProjection,
			const DecalProjection& projection, float opacity = 1.0f, float fade = 0.1f);

private:
	void recordInternal(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
			Kld::HandleId decalTexture, Kld::HandleId decalSampler,
			const glm::mat4& inverseViewProjection, const DecalProjection& projection,
			float opacity, float fade);
	Kld::HandleId samplerHandle(const Material::SamplerDescription& description);
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::mat4 worldToDecal { 1.0f };
		glm::fvec4 parameters { 1.0f, 0.1f, 0.0f, 0.0f };
		/// @brief x/y one destination texel, z/w destination size.
		glm::fvec4 targetRect { 1.0f, 1.0f, 1.0f, 1.0f };
	};
	static_assert(sizeof(Uniforms) == 160,
			"the decal block must stay one 160-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	Texture fallbackTexture_;
	std::vector<std::pair<Material::SamplerDescription, Sampler>> materialSamplers_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEDECALS_HPP
