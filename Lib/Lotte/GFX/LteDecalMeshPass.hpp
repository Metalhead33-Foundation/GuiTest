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
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <array>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Vertex layout of one clipped decal triangle corner.
 *
 * `joints`/`weights` are the source surface's skinning, copied through the clip
 * (`DecalTriangle::skin`, `decalSkinAt`); an unskinned triangle carries four zero weights. They
 * use the mesh pipeline's own `JOINTS_0`/`WEIGHTS_0` formats (ubyte4 and unorm8x4), so the
 * skinned vertex stage reads them through the same `skinMatrix` as the forward pass.
 */
struct DecalMeshVertex {
	glm::vec3 position { 0.0f };
	glm::vec2 uv { 0.0f };
	/// `JOINTS_0`: four joint indices.
	std::array<std::uint8_t, 4> joints { { 0u, 0u, 0u, 0u } };
	/// `WEIGHTS_0`: four unorm8 influence weights.
	std::array<std::uint8_t, 4> weights { { 0u, 0u, 0u, 0u } };
};
static_assert(sizeof(DecalMeshVertex) == 28, "DecalMeshVertex must stay 28 bytes");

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
	/// @brief Builds the unskinned pipeline, sampler, uniform block and dynamic buffers.
	[[nodiscard]] static DecalMeshPass create(ResourceFactory& factory);
	/**
	 * @brief Builds the pass with the skinned pipeline pair: draws clipped triangles that follow a
	 *        skinned mesh.
	 *
	 * The vertex stage is `decal_mesh_skinned[_tex|_dq|_dq_tex].vert` + `decal_mesh.frag`: each
	 * vertex is skinned by `skinMatrix(joints, weights)` (`skin_common.hlsl`) before the
	 * view-projection, so a decal clipped to a skinned mesh follows its pose. @p form and
	 * @p binding select the palette payload and device binding exactly as
	 * `Gfx::ForwardPass::createSkinned` does; the unskinned pipeline stays usable on the same pass,
	 * and which one a @ref record call uses is the argument it is given.
	 */
	[[nodiscard]] static DecalMeshPass createSkinned(ResourceFactory& factory,
			SkinPaletteForm form = SkinPaletteForm::Matrix,
			SkinPaletteBinding binding = SkinPaletteBinding::StorageBuffer);
	/// @brief True when a pipeline exists: the unskinned one (`create`) or the skinned pair
	///        (`createSkinned`).
	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 || pipelineSkinned_.id() != 0;
	}
	/// @brief True when the skinned pipeline exists.
	[[nodiscard]] bool isSkinnedValid() const noexcept { return pipelineSkinned_.id() != 0; }
	/// @brief Palette payload form the skinned pipeline was created with.
	[[nodiscard]] SkinPaletteForm paletteForm() const noexcept { return paletteForm_; }
	/// @brief Palette device binding the skinned pipeline was created with.
	[[nodiscard]] SkinPaletteBinding paletteBinding() const noexcept { return paletteBinding_; }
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

	/**
	 * @brief Records one draw per batch with the skinned pipeline and a palette storage buffer.
	 * @throws std::logic_error When the pass has no skinned pipeline, reads a palette texture, or
	 *         the palette's form does not match the pipeline's.
	 */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const DecalBatch> batches, Kld::HandleId decalTexture,
			UploadedSkinPalette& palette, float opacity = 1.0f,
			const DecalDepthState& depth = {});
	/** @brief Materials overload of the palette-buffer skinned record. */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const DecalBatch> batches,
			std::span<const DecalMaterialBinding> materials, UploadedSkinPalette& palette,
			float opacity = 1.0f, const DecalDepthState& depth = {});
	/**
	 * @brief Records one draw per batch with the skinned pipeline and an `RGBA32F` palette.
	 * @throws std::logic_error When the pass has no skinned pipeline, reads a palette buffer, or
	 *         the palette's form does not match the pipeline's.
	 */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const DecalBatch> batches, Kld::HandleId decalTexture,
			UploadedSkinPaletteTexture& palette, float opacity = 1.0f,
			const DecalDepthState& depth = {});
	/** @brief Materials overload of the palette-texture skinned record. */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const DecalBatch> batches,
			std::span<const DecalMaterialBinding> materials,
			UploadedSkinPaletteTexture& palette, float opacity = 1.0f,
			const DecalDepthState& depth = {});

private:
	std::uint32_t recordInternal(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const DecalBatch> batches,
			std::span<const DecalMaterialBinding> materials, Kld::HandleId fallbackTexture,
			Kld::HandleId fallbackSampler, float opacity, const DecalDepthState& depth,
			UploadedSkinPalette* palette = nullptr,
			UploadedSkinPaletteTexture* paletteTexture = nullptr);
	Kld::HandleId samplerHandle(const Material::SamplerDescription& description);

	struct Uniforms {
		glm::mat4 viewProjection { 1.0f };
		glm::fvec4 parameters { 1.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 80, "the decal mesh block must stay 80 bytes");
	ResourceFactory* factory_ = nullptr;
	Lotte::Pipeline pipeline_;
	Lotte::Pipeline pipelineSkinned_;
	SkinPaletteForm paletteForm_ = SkinPaletteForm::Matrix;
	SkinPaletteBinding paletteBinding_ = SkinPaletteBinding::StorageBuffer;
	Buffer paletteFallback_;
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
