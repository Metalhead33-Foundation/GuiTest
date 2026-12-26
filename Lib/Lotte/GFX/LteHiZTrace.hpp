#ifndef LTEHIZTRACE_HPP
#define LTEHIZTRACE_HPP
/**
 * @file LteHiZTrace.hpp
 * @brief GPU Hi-Z trace: conservative mip-level box occlusion, plus its CPU reference.
 *
 * Two compute modules share the same conservative test as `traceHiZ`:
 *
 * - `hiz_trace.comp` samples a packed farthest-depth mip chain uploaded from a
 *   `HierarchicalDepthBuffer` (falling back to level 0 when only level 0 fits in the buffer);
 * - `hiz_trace_mip.comp` samples the coarsest fitting mip directly from the GPU `Texture2D`
 *   produced by `DepthHierarchyPass::farthestImageHandle()`, with zero CPU depth upload.
 *
 * Both `HiZTracePass` and `HiZOcclusionConsumer` support an optional multi-frame ring
 * (`framesInFlight >= 1`) so back-to-back submissions do not overwrite in-flight verdict
 * readbacks, and `HiZOcclusionConsumer` retains the last `framesInFlight` resolved verdict sets.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

class DepthHierarchyPass;

/**
 * @brief CPU reference of the mip-level Hi-Z trace compute shaders.
 * @param depth The built pyramid whose coarsest fitting mip level is tested.
 * @param viewProjection The projection that produced the depth image.
 * @param bounds Candidate boxes.
 * @return One verdict per box: 1 = occluded, 0 = visible or no answer (unbuilt pyramid, empty
 *         box, corner on/behind the eye plane, empty pixel rectangle).
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::uint8_t> traceHiZ(const HierarchicalDepthBuffer& depth,
		const glm::mat4& viewProjection, std::span<const Elv::Util::Aabb> bounds);

/** @brief Records packed-buffer or direct-Texture2D mip-level Hi-Z trace dispatches and readbacks. */
class MH_LOTTE_API HiZTracePass {
public:
	HiZTracePass();
	~HiZTracePass();
	HiZTracePass(const HiZTracePass&) = delete;
	HiZTracePass& operator=(const HiZTracePass&) = delete;
	HiZTracePass(HiZTracePass&&) noexcept;
	HiZTracePass& operator=(HiZTracePass&&) noexcept;
	/**
	 * @brief Creates buffers and pipelines for packed-buffer and direct-Texture2D Hi-Z tracing.
	 * @param factory Resource factory recording pipeline/buffer creation.
	 * @param maxCandidates Maximum number of candidate AABBs per dispatch.
	 * @param maxDepthPixels Capacity (in floats) of the packed CPU-upload depth buffer.
	 * @param framesInFlight Number of ring slots for verdict readbacks (clamped to at least 1).
	 * @return The created pass.
	 */
	[[nodiscard]] static HiZTracePass create(ResourceFactory& factory,
			std::uint32_t maxCandidates = 256, std::uint32_t maxDepthPixels = 1024u * 1024u,
			std::uint32_t framesInFlight = 1u);
	/// @brief True when both compute pipelines exist.
	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && mipPipeline_.id() != 0;
	}
	/// @brief Maximum candidate count per dispatch.
	[[nodiscard]] std::uint32_t maxCandidates() const noexcept { return maxCandidates_; }
	/// @brief Capacity of the packed depth storage buffer in floats.
	[[nodiscard]] std::uint32_t maxDepthPixels() const noexcept { return maxDepthPixels_; }
	/// @brief Number of ring slots allocated for verdict buffers.
	[[nodiscard]] std::uint32_t frameRingSize() const noexcept { return frameRingSize_; }
	/// @brief Active ring slot index (`0 .. frameRingSize() - 1`).
	[[nodiscard]] std::uint32_t currentSlot() const noexcept { return currentSlot_; }
	/**
	 * @brief Uploads a packed farthest-depth mip chain, boxes and settings and records one dispatch.
	 * @param commands Command buffer receiving the dispatch.
	 * @param viewProjection View-projection that produced @p depth.
	 * @param depth Built CPU depth pyramid.
	 * @param bounds Candidate AABBs to test.
	 * @return Number of candidates dispatched (0 when invalid, empty, unbuilt or too large).
	 */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			const HierarchicalDepthBuffer& depth,
			std::span<const Elv::Util::Aabb> bounds);
	/**
	 * @brief Dispatches the direct-Texture2D mip-level trace against a GPU farthest-depth chain.
	 * @param commands Command buffer receiving the dispatch.
	 * @param viewProjection Canonical view-projection that produced @p farthestHierarchyImage.
	 * @param farthestHierarchyImage Sampleable `R32F` mip-chained farthest-depth image handle.
	 * @param baseWidth Level-0 width in texels.
	 * @param baseHeight Level-0 height in texels.
	 * @param levelCount Number of mip levels in @p farthestHierarchyImage.
	 * @param bounds Candidate AABBs to test.
	 * @param polarity Depth polarity of @p farthestHierarchyImage.
	 * @param clipDepth Clip-space depth range of @p viewProjection.
	 * @param flipV True when row 0 of @p farthestHierarchyImage is the bottom of the screen.
	 * @return Number of candidates dispatched (0 when invalid or empty).
	 */
	std::uint32_t recordHierarchy(CommandBuffer& commands, const glm::mat4& viewProjection,
			Kld::HandleId farthestHierarchyImage, std::uint32_t baseWidth,
			std::uint32_t baseHeight, std::uint32_t levelCount,
			std::span<const Elv::Util::Aabb> bounds,
			DepthPolarity polarity = DepthPolarity::ZeroIsNear,
			Elv::Util::ClipDepthRange clipDepth = Elv::Util::ClipDepthRange::ZeroToOne,
			bool flipV = false);
	/**
	 * @brief Records a `ReadBuffer` of the active ring slot's verdict array (`uint32_t` per box).
	 * @param commands Command buffer receiving `ReadBuffer`.
	 * @param callback Host callback receiving verdict words.
	 * @param userData Opaque caller pointer forwarded to @p callback.
	 */
	void recordReadback(CommandBuffer& commands, Kld::BufferReadbackCallback callback,
			void* userData);
	/// @brief Advances the active ring slot modulo @ref frameRingSize.
	void advanceSlot() noexcept;

private:
	struct Settings {
		glm::mat4 viewProjection { 1.0f };
		glm::uvec4 parameters { 0u };
		glm::uvec4 flags { 0u };
	};
	static_assert(sizeof(Settings) == 96, "the Hi-Z settings block must stay 96 bytes");
	ResourceFactory* factory_ = nullptr;
	std::uint32_t maxCandidates_ = 0;
	std::uint32_t maxDepthPixels_ = 0;
	std::uint32_t frameRingSize_ = 1u;
	std::uint32_t currentSlot_ = 0u;
	std::uint32_t lastCount_ = 0;
	Lotte::ComputePipeline pipeline_;
	Lotte::ComputePipeline mipPipeline_;
	Buffer depthBuffer_;
	Buffer boundsBuffer_;
	Buffer settingsBuffer_;
	std::vector<Buffer> verdictsBuffers_;
	Settings settingsData_ {};
	std::vector<float> depthData_;
	std::vector<glm::fvec4> boundsData_;
};

/**
 * @brief The consumer half of the Hi-Z trace: verdict readback ring to a cull list.
 *
 * `HiZTracePass` records the trace and its `ReadBuffer`; this object owns that pass, catches the
 * readback into a per-candidate verdict table (plus a ring of previous resolved frames) and
 * filters the candidate list through the per-candidate `cullBoxes` overload.
 *
 * @section lte_hiz_consumer_latency One frame of latency, and why that is safe
 *
 * A readback arrives after the GPU has executed the frame that recorded it, so the verdicts a
 * frame's cull runs on were produced by the previous frame's depth image. That is the accepted
 * Hi-Z latency: the verdicts are conservative (a box is only `Occluded` when it is behind every
 * covered tile of the pyramid) and a candidate without a verdict - a new index, a cleared table,
 * or a trace that could not run - stays visible. `cullBoxes` still runs the frustum test first.
 *
 * `record` and `recordHierarchy` install `onSlotReadback` with a `ReadbackTag` pointing to `this`
 * (rebound on move); the consumer must outlive any submitted command buffer carrying its tag.
 */
class MH_LOTTE_API HiZOcclusionConsumer {
public:
	HiZOcclusionConsumer();
	~HiZOcclusionConsumer();
	HiZOcclusionConsumer(const HiZOcclusionConsumer&) = delete;
	HiZOcclusionConsumer& operator=(const HiZOcclusionConsumer&) = delete;
	HiZOcclusionConsumer(HiZOcclusionConsumer&& other) noexcept;
	HiZOcclusionConsumer& operator=(HiZOcclusionConsumer&& other) noexcept;

	/**
	 * @brief Creates the owned `HiZTracePass` and its verdict/history ring.
	 * @param factory Resource factory recording pipeline/buffer creation.
	 * @param maxCandidates Maximum number of candidates per dispatch.
	 * @param maxDepthPixels Capacity (in floats) of the packed depth buffer.
	 * @param framesInFlight Number of ring slots and resolved-history frames (clamped to >= 1).
	 * @return The created consumer.
	 */
	[[nodiscard]] static HiZOcclusionConsumer create(ResourceFactory& factory,
			std::uint32_t maxCandidates = 256, std::uint32_t maxDepthPixels = 1024u * 1024u,
			std::uint32_t framesInFlight = 1u);
	/// @brief True when the owned trace pass exists.
	[[nodiscard]] bool isValid() const noexcept { return trace_.isValid(); }
	/// @brief Maximum candidate count per dispatch.
	[[nodiscard]] std::uint32_t maxCandidates() const noexcept { return trace_.maxCandidates(); }
	/// @brief Capacity of the packed depth storage buffer in floats.
	[[nodiscard]] std::uint32_t maxDepthPixels() const noexcept { return trace_.maxDepthPixels(); }
	/// @brief Number of ring slots and history entries retained.
	[[nodiscard]] std::uint32_t frameRingSize() const noexcept { return trace_.frameRingSize(); }
	/// @brief Number of resolved frames currently stored in the history ring.
	[[nodiscard]] std::size_t frameHistoryCount() const noexcept { return historyCount_; }

	/**
	 * @brief Records @p bounds from a CPU `HierarchicalDepthBuffer` and appends its readback.
	 * @param commands Command buffer to append the dispatch and readback to.
	 * @param viewProjection The projection that produced @p depth.
	 * @param depth The built pyramid whose farthest mip chain is traced.
	 * @param bounds Candidate boxes, in the order the cull will index them.
	 * @return Number of candidates dispatched; `0` clears the verdict table.
	 */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			const HierarchicalDepthBuffer& depth,
			std::span<const Elv::Util::Aabb> bounds);

	/**
	 * @brief Records @p bounds directly against a GPU farthest-depth mip chain and appends its
	 *        readback.
	 * @param commands Command buffer to append the dispatch and readback to.
	 * @param viewProjection Canonical view-projection that produced @p farthestHierarchyImage.
	 * @param farthestHierarchyImage Sampleable `R32F` farthest-depth mip chain.
	 * @param baseWidth Level-0 width in texels.
	 * @param baseHeight Level-0 height in texels.
	 * @param levelCount Number of mip levels in @p farthestHierarchyImage.
	 * @param bounds Candidate boxes, in the order the cull will index them.
	 * @param polarity Depth polarity of @p farthestHierarchyImage.
	 * @param clipDepth Clip-space depth range of @p viewProjection.
	 * @param flipV True when row 0 of @p farthestHierarchyImage is the bottom of the screen.
	 * @return Number of candidates dispatched; `0` clears the verdict table.
	 */
	std::uint32_t recordHierarchy(CommandBuffer& commands, const glm::mat4& viewProjection,
			Kld::HandleId farthestHierarchyImage, std::uint32_t baseWidth,
			std::uint32_t baseHeight, std::uint32_t levelCount,
			std::span<const Elv::Util::Aabb> bounds,
			DepthPolarity polarity = DepthPolarity::ZeroIsNear,
			Elv::Util::ClipDepthRange clipDepth = Elv::Util::ClipDepthRange::ZeroToOne,
			bool flipV = false);

	/**
	 * @brief Convenience overload sampling @p hierarchy's farthest channel directly.
	 * @param commands Command buffer to append the dispatch and readback to.
	 * @param viewProjection Canonical view-projection that produced @p hierarchy.
	 * @param hierarchy Built GPU `DepthHierarchyPass`.
	 * @param bounds Candidate boxes, in the order the cull will index them.
	 * @param flipV True when row 0 of the chain is the bottom of the screen.
	 * @return Number of candidates dispatched; `0` clears the verdict table.
	 */
	std::uint32_t recordHierarchy(CommandBuffer& commands, const glm::mat4& viewProjection,
			const DepthHierarchyPass& hierarchy,
			std::span<const Elv::Util::Aabb> bounds, bool flipV = false);

	/**
	 * @brief Applies a `ReadBuffer` payload to the verdict table and history ring.
	 * @param data Readback bytes: one `uint32_t` per candidate, non-zero = occluded.
	 * @param size Payload size in bytes; a trailing partial word is ignored.
	 * @return Number of candidate verdicts applied.
	 */
	std::size_t applyReadback(const void* data, std::uint32_t size) noexcept;

	/**
	 * @brief Applies one verdict byte per candidate (the `traceHiZ` CPU reference's form).
	 * @param verdicts One entry per candidate; non-zero = occluded.
	 * @return Number of candidate verdicts applied.
	 */
	std::size_t applyVerdicts(std::span<const std::uint8_t> verdicts) noexcept;

	/** @brief Clears every verdict and the history ring; every candidate reads `Unknown`. */
	void clearVerdicts() noexcept;

	/**
	 * @brief Reports one candidate's verdict from the last applied readback.
	 * @param candidate Candidate index, in the order passed to @ref record.
	 * @return `Occluded` or `Visible` for a resolved candidate, `Unknown` past the resolved
	 *         prefix (or before any readback).
	 */
	[[nodiscard]] OcclusionVerdict verdict(std::size_t candidate) const noexcept;

	/**
	 * @brief Reports one candidate's verdict from a historical resolved frame.
	 * @param age `0` for the latest resolved frame, `1` for the previous one, etc.
	 * @param candidate Candidate index.
	 * @return `Occluded`, `Visible`, or `Unknown` when @p age or @p candidate is unavailable.
	 */
	[[nodiscard]] OcclusionVerdict verdictAtHistory(std::size_t age,
			std::size_t candidate) const noexcept;

	/** @brief Number of candidates covered by the last applied readback. */
	[[nodiscard]] std::size_t resolvedCandidates() const noexcept { return resolved_; }
	/** @brief True once at least one candidate has a verdict. */
	[[nodiscard]] bool hasVerdicts() const noexcept { return resolved_ != 0; }

	/**
	 * @brief Culls @p boxes: frustum first, then the last applied Hi-Z verdicts.
	 * @param frustum Frustum to reject against.
	 * @param boxes Candidate boxes in the order passed to @ref record.
	 * @param visible Destination for surviving indices; its length caps the result.
	 * @return The number of indices written.
	 */
	std::size_t cull(const Elv::Util::Frustum& frustum,
			std::span<const Elv::Util::Aabb> boxes,
			std::span<std::uint32_t> visible) const noexcept;

	/** @brief Kaldi `BufferReadbackCallback`; @p userData is the consumer. */
	static void onReadback(const void* data, std::uint32_t size, void* userData);
	/** @brief Kaldi `BufferReadbackCallback` for ring slots; @p userData is a `ReadbackTag`. */
	static void onSlotReadback(const void* data, std::uint32_t size, void* userData);

	/** @brief The owned trace pass, for capacity queries or a direct recorder. */
	[[nodiscard]] HiZTracePass& tracePass() noexcept { return trace_; }
	/** @brief Const accessor for the owned trace pass. */
	[[nodiscard]] const HiZTracePass& tracePass() const noexcept { return trace_; }

private:
	struct VerdictFrame {
		std::vector<std::uint8_t> verdicts;
		std::size_t resolved = 0;
		std::uint64_t stamp = 0;
	};
	struct ReadbackTag {
		HiZOcclusionConsumer* consumer = nullptr;
		std::uint32_t slot = 0u;
	};
	void rebindTags() noexcept;
	void pushHistory(std::size_t count) noexcept;
	HiZTracePass trace_;
	/// @brief Latest resolved verdict bytes: 1 = occluded, 0 = not occluded.
	std::vector<std::uint8_t> verdicts_;
	std::size_t resolved_ = 0;
	std::vector<VerdictFrame> history_;
	std::size_t historyHead_ = 0;
	std::size_t historyCount_ = 0;
	std::uint64_t historyStamp_ = 0;
	std::vector<std::unique_ptr<ReadbackTag>> readbackTags_;
};

} // namespace Gfx
} // namespace Lotte
#endif // LTEHIZTRACE_HPP
