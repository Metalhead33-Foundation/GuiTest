#ifndef LTEDECALMESHPASS_HPP
#define LTEDECALMESHPASS_HPP
/**
 * @file LteDecalMeshPass.hpp
 * @brief GPU mesh-decal pass: draws clipped `DecalBatch` triangles with `decal_mesh.*`.
 *
 * Vertices and indices come from `DecalTriangle` lists (the output of
 * `batchDecalFragments`); the pass owns fixed-capacity vertex/index buffers updated once per
 * record, a 80-byte uniform block (view-projection + opacity) and the decal texture sampler.
 * The material-aware overload binds each batch's resolved decal texture and sampler and sorts
 * overlapping batches by the material's `RenderState::queue` / `queueOffset` (stable for ties).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteDecals.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Vertex layout of one clipped decal triangle corner. */
struct DecalMeshVertex {
	glm::vec3 position { 0.0f };
	glm::vec2 uv { 0.0f };
};
static_assert(sizeof(DecalMeshVertex) == 20, "DecalMeshVertex must stay 20 bytes");

/** @brief Depth state requested for mesh-decal draws (test on, write off by default). */
struct DecalDepthState {
	bool testEnabled = true;                         ///< Depth test enabled.
	bool writeEnabled = false;                       ///< Depth write enabled (off for decals).
	Kld::CompareOp compare = Kld::CompareOp::LessOrEqual; ///< Depth comparison.
	/// @brief Field-wise equality.
	bool operator==(const DecalDepthState&) const noexcept = default;
};

/** @brief Records clipped mesh-decal draws with a depth-test state and restores it after. */
class MH_LOTTE_API DecalMeshPass {
public:
	/// @brief Vertex capacity of the dynamic vertex buffer.
	static constexpr std::uint32_t kMaxVertices = 1536;
	/// @brief Index capacity of the dynamic index buffer.
	static constexpr std::uint32_t kMaxIndices = 4608;
	DecalMeshPass();
	~DecalMeshPass();
	DecalMeshPass(const DecalMeshPass&) = delete;
	DecalMeshPass& operator=(const DecalMeshPass&) = delete;
	DecalMeshPass(DecalMeshPass&&) noexcept;
	DecalMeshPass& operator=(DecalMeshPass&&) noexcept;
	/// @brief Builds the pipeline, sampler, uniform block and dynamic buffers.
	[[nodiscard]] static DecalMeshPass create(ResourceFactory& factory);
	/// @brief True when the pipeline exists.
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	/**
	 * @brief Uploads and records one draw per non-empty batch.
	 * @param commands Command buffer to append to.
	 * @param viewProjection View-projection of the current frame.
	 * @param batches Clipped batches from `batchDecalFragments`.
	 * @param decalTexture Decal atlas/albedo texture bound at slot 0.
	 * @param opacity Uniform opacity multiplier in `[0, 1]`.
	 * @param depth Depth state set before the draws and restored to opaque defaults after.
	 * @return Number of indexed draws recorded (triangles beyond the capacity are dropped).
	 */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const DecalBatch> batches, Kld::HandleId decalTexture, float opacity = 1.0f,
			const DecalDepthState& depth = {});

	/**
	 * @brief Uploads and records one draw per batch using resolved decal material bindings.
	 * @param commands Command buffer to append to.
	 * @param viewProjection View-projection of the current frame.
	 * @param batches Clipped batches from `batchDecalFragments`.
	 * @param materials Material bindings resolved by @ref bindDecalMaterials; a batch matches
	 *        by material name, then an empty-name fallback, else the pass's white fallback.
	 * @param opacity Uniform opacity multiplier in `[0, 1]`.
	 * @param depth Depth state set before the draws and restored to opaque defaults after.
	 * @return Number of indexed draws recorded.
	 */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const DecalBatch> batches,
			std::span<const DecalMaterialBinding> materials, float opacity = 1.0f,
			const DecalDepthState& depth = {});

private:
	std::uint32_t recordInternal(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const DecalBatch> batches,
			std::span<const DecalMaterialBinding> materials, Kld::HandleId fallbackTexture,
			Kld::HandleId fallbackSampler, float opacity, const DecalDepthState& depth);
	Kld::HandleId samplerHandle(const Material::SamplerDescription& description);

	struct Uniforms {
		glm::mat4 viewProjection { 1.0f };
		glm::fvec4 parameters { 1.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 80, "the decal mesh block must stay 80 bytes");
	ResourceFactory* factory_ = nullptr;
	Lotte::Pipeline pipeline_;
	Sampler sampler_;
	Texture fallbackTexture_;
	std::vector<std::pair<Material::SamplerDescription, Sampler>> materialSamplers_;
	Buffer uniforms_;
	Buffer vertexBuffer_;
	Buffer indexBuffer_;
	std::shared_ptr<Uniforms> uniformData_;
	std::vector<DecalMeshVertex> vertices_;
	std::vector<std::uint32_t> indices_;
};

} // namespace Gfx
} // namespace Lotte
#endif // LTEDECALMESHPASS_HPP
