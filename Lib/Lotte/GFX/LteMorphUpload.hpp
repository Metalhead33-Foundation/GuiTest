#ifndef LTEMORPHUPLOAD_HPP
#define LTEMORPHUPLOAD_HPP
/**
 * @file LteMorphUpload.hpp
 * @brief GPU upload for the existing CPU morph-target seam.
 *
 * @section lte_morph_upload_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | per-vertex target deltas + weights | `Gfx::MorphTargetSet`, `Gfx::MorphTarget` (`LteMorphTarget.hpp`) | a second morph model |
 * | storage-buffer upload/cache pattern | `Gfx::InstanceBuffer`, `UploadedSkinPalette` | a second GPU buffer owner |
 * | descriptor payload | `glm::uvec4` | a bespoke byte header |
 * | pipeline resource creation | `ResourceFactory::createBuffer` | a backend-specific upload path |
 *
 * The buffer holds the weight texels first (mutable, cheap to update) followed by the immutable
 * target deltas: three `float4` texels per target/vertex (position, normal, tangent). The shader
 * reads it through `StructuredBuffer<MorphTexel>` in a morph vertex variant; the base pipelines
 * never declare or bind it.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteMorphTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Texels one vertex/target pair occupies: position, normal, tangent deltas. */
inline constexpr std::uint32_t MorphTexelsPerVertex = 3;

/**
 * @brief The per-draw morph block (`b5`, vertex stage).
 *
 * `info = (targetCount, vertexCount, vertexBase, deltaTexelOffset)`. The shader derives the
 * weight texel count from `targetCount` and subtracts `vertexBase` from `SV_VertexID`, allowing a
 * morph set to describe a contiguous range inside a larger combined vertex buffer. A zero target
 * count makes the shader skip all morph reads, so an unmapped draw is identical to the base path.
 */
struct MorphUniforms {
	glm::uvec4 info { 0u, 0u, 0u, 0u };
};
static_assert(sizeof(MorphUniforms) == 16,
			  "MorphUniforms must stay one 16-byte uniform block");

/**
 * @brief Owns one mesh's morph-target storage buffer and its CPU weight mirror.
 *
 * Construct with @ref create from a @ref MorphTargetSet. The delta region is uploaded once;
 * @ref recordUpdateWeights rewrites only the weight texels when the set's weights change. The
 * class is move-only and keeps the CPU payload alive for the recorded command span, matching
 * `Gfx::InstanceBuffer`.
 */
class MH_LOTTE_API UploadedMorphTargets {
public:
	UploadedMorphTargets() = default;
	~UploadedMorphTargets();
	UploadedMorphTargets(const UploadedMorphTargets&) = delete;
	UploadedMorphTargets& operator=(const UploadedMorphTargets&) = delete;
	UploadedMorphTargets(UploadedMorphTargets&&) noexcept;
	UploadedMorphTargets& operator=(UploadedMorphTargets&&) noexcept;

	/** @brief Packs and uploads @p set into a storage buffer. */
	[[nodiscard]] static UploadedMorphTargets create(ResourceFactory& factory,
			const MorphTargetSet& set);

	[[nodiscard]] bool isValid() const noexcept
	{
		return buffer_.id() != 0 && targetCount_ != 0u && vertexCount_ != 0u;
	}
	[[nodiscard]] std::uint32_t targetCount() const noexcept { return targetCount_; }
	[[nodiscard]] std::uint32_t vertexCount() const noexcept { return vertexCount_; }
	[[nodiscard]] std::uint32_t weightTexelCount() const noexcept { return weightTexelCount_; }
	[[nodiscard]] std::uint32_t deltaTexelOffset() const noexcept { return weightTexelCount_; }
	[[nodiscard]] Kld::HandleId handle() const noexcept { return buffer_.id(); }
	[[nodiscard]] std::uint32_t byteSize() const noexcept
	{
		return texels_ == nullptr ? 0u
			: static_cast<std::uint32_t>(texels_->size() * sizeof(glm::fvec4));
	}
	[[nodiscard]] MorphUniforms uniforms(std::uint32_t vertexBase = 0u) const noexcept
	{
		MorphUniforms block;
		block.info = glm::uvec4(targetCount_, vertexCount_, vertexBase, deltaTexelOffset());
		return block;
	}

	/** @brief Records a weight-only update when the set's weights changed. */
	void recordUpdateWeights(CommandBuffer& commands, const MorphTargetSet& set) const;

	/** @brief Records a read-only storage buffer binding at @p slot. */
	void recordBind(CommandBuffer& commands, std::uint32_t slot = 6u) const;

private:
	Lotte::Buffer buffer_;
	std::shared_ptr<std::vector<glm::fvec4>> texels_;
	mutable std::vector<float> uploadedWeights_;
	std::uint32_t targetCount_ = 0;
	std::uint32_t vertexCount_ = 0;
	std::uint32_t weightTexelCount_ = 0;
};

/**
 * @brief The previous frame's morph weights as a storage buffer, for a motion-vector pass.
 *
 * Layout: `ceil(targetCount / 4)` `float4` texels - the same packing as the weight region of
 * @ref UploadedMorphTargets, written from `MorphTargetSet::previousWeights` (so the caller
 * calls `MorphTargetSet::rememberWeights` once per frame after sampling). A morph
 * motion-vector pass binds this buffer beside the morph deltas: where a vertex was
 * (`MorphTargetSet::previousDisplacement`) and where it is now (`displacement`) differ by
 * `MorphTargetSet::motionDelta`.
 */
class MH_LOTTE_API MorphPreviousWeights {
public:
	MorphPreviousWeights() = default;
	~MorphPreviousWeights();
	MorphPreviousWeights(const MorphPreviousWeights&) = delete;
	MorphPreviousWeights& operator=(const MorphPreviousWeights&) = delete;
	MorphPreviousWeights(MorphPreviousWeights&&) noexcept;
	MorphPreviousWeights& operator=(MorphPreviousWeights&&) noexcept;

	/** @brief Packs and uploads @p set's previous weights into a storage buffer. */
	[[nodiscard]] static MorphPreviousWeights create(ResourceFactory& factory,
			const MorphTargetSet& set);

	[[nodiscard]] bool isValid() const noexcept
	{
		return buffer_.id() != 0 && targetCount_ != 0u;
	}
	[[nodiscard]] std::uint32_t targetCount() const noexcept { return targetCount_; }
	[[nodiscard]] std::uint32_t texelCount() const noexcept { return texelCount_; }
	[[nodiscard]] std::uint32_t byteSize() const noexcept { return texelCount_ * 16u; }
	[[nodiscard]] Kld::HandleId handle() const noexcept { return buffer_.id(); }

	/** @brief Records a weight texel update when the set's previous weights changed. */
	void recordUpdate(CommandBuffer& commands, const MorphTargetSet& set) const;

	/** @brief Records a read-only storage buffer binding at @p slot. */
	void recordBind(CommandBuffer& commands, std::uint32_t slot) const;

private:
	Lotte::Buffer buffer_;
	std::shared_ptr<std::vector<glm::fvec4>> texels_;
	mutable std::vector<float> uploadedWeights_;
	std::uint32_t targetCount_ = 0;
	std::uint32_t texelCount_ = 0;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEMORPHUPLOAD_HPP
