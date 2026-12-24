#ifndef LTEHIZTRACE_HPP
#define LTEHIZTRACE_HPP
/**
 * @file LteHiZTrace.hpp
 * @brief GPU Hi-Z trace: conservative box occlusion against a depth image, plus its CPU reference.
 *
 * The compute shader `hiz_trace.comp` mirrors `traceHiZ`: it projects the eight box corners,
 * builds the pixel rectangle, takes the farthest stored depth over that rectangle (orientation
 * from `DepthPolarity`) and marks the candidate occluded when its nearest depth is behind it.
 * The pass uploads the level-0 depth image, bounds and settings, dispatches one thread per
 * candidate and can record a `ReadBuffer` for the verdict array.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief CPU reference of the Hi-Z trace compute shader.
 * @param depth The built pyramid whose level 0 is read.
 * @param viewProjection The projection that produced the depth image.
 * @param bounds Candidate boxes.
 * @return One verdict per box: 1 = occluded, 0 = visible or no answer (unbuilt pyramid, empty
 *         box, corner on/behind the eye plane, empty pixel rectangle).
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::uint8_t> traceHiZ(const HierarchicalDepthBuffer& depth,
		const glm::mat4& viewProjection, std::span<const Elv::Util::Aabb> bounds);

/** @brief Records the Hi-Z trace compute dispatch and its optional readback. */
class MH_LOTTE_API HiZTracePass {
public:
	HiZTracePass();
	~HiZTracePass();
	HiZTracePass(const HiZTracePass&) = delete;
	HiZTracePass& operator=(const HiZTracePass&) = delete;
	HiZTracePass(HiZTracePass&&) noexcept;
	HiZTracePass& operator=(HiZTracePass&&) noexcept;
	/// @brief Creates buffers sized for @p maxCandidates boxes and @p maxDepthPixels depth texels.
	[[nodiscard]] static HiZTracePass create(ResourceFactory& factory,
			std::uint32_t maxCandidates = 256, std::uint32_t maxDepthPixels = 1024u * 1024u);
	/// @brief True when the compute pipeline exists.
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	[[nodiscard]] std::uint32_t maxCandidates() const noexcept { return maxCandidates_; }
	[[nodiscard]] std::uint32_t maxDepthPixels() const noexcept { return maxDepthPixels_; }
	/**
	 * @brief Uploads the depth image, boxes and settings and records one dispatch.
	 * @return Number of candidates dispatched (0 when invalid, empty, unbuilt or too large).
	 */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			const HierarchicalDepthBuffer& depth,
			std::span<const Elv::Util::Aabb> bounds);
	/// @brief Records a `ReadBuffer` of the verdict array (bytes: one `uint32_t` per candidate).
	void recordReadback(CommandBuffer& commands, Kld::BufferReadbackCallback callback,
			void* userData);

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
	std::uint32_t lastCount_ = 0;
	Lotte::ComputePipeline pipeline_;
	Buffer depthBuffer_;
	Buffer boundsBuffer_;
	Buffer settingsBuffer_;
	Buffer verdictsBuffer_;
	Settings settingsData_ {};
	std::vector<float> depthData_;
	std::vector<glm::fvec4> boundsData_;
};

/**
 * @brief The consumer half of the Hi-Z trace: verdict readback to a cull list.
 *
 * `HiZTracePass` records the trace and its `ReadBuffer`; this object owns that pass, catches the
 * readback into a CPU verdict table and filters the candidate list through the per-candidate
 * `cullBoxes` overload, so occluded candidates are dropped before their draws are recorded.
 *
 * @section lte_hiz_consumer_latency One frame of latency, and why that is safe
 *
 * A readback arrives after the GPU has executed the frame that recorded it, so the verdicts a
 * frame's cull runs on were produced by the previous frame's depth image. That is the accepted
 * Hi-Z latency: the verdicts are conservative (a box is only `Occluded` when it is behind every
 * covered tile of the pyramid) and a candidate without a verdict - a new index, a cleared table,
 * or a trace that could not run - stays visible. `cullBoxes` still runs the frustum test first.
 *
 * `record` installs `onReadback` with `this` as the callback payload; the consumer must outlive
 * the submission that executes the recorded `ReadBuffer`, exactly like any Kaldi readback.
 */
class MH_LOTTE_API HiZOcclusionConsumer {
public:
	HiZOcclusionConsumer();
	~HiZOcclusionConsumer();
	HiZOcclusionConsumer(const HiZOcclusionConsumer&) = delete;
	HiZOcclusionConsumer& operator=(const HiZOcclusionConsumer&) = delete;
	HiZOcclusionConsumer(HiZOcclusionConsumer&&) noexcept;
	HiZOcclusionConsumer& operator=(HiZOcclusionConsumer&&) noexcept;

	/// @brief Creates the owned `HiZTracePass` and its verdict table.
	[[nodiscard]] static HiZOcclusionConsumer create(ResourceFactory& factory,
			std::uint32_t maxCandidates = 256, std::uint32_t maxDepthPixels = 1024u * 1024u);
	/// @brief True when the owned trace pass exists.
	[[nodiscard]] bool isValid() const noexcept { return trace_.isValid(); }
	[[nodiscard]] std::uint32_t maxCandidates() const noexcept { return trace_.maxCandidates(); }
	[[nodiscard]] std::uint32_t maxDepthPixels() const noexcept { return trace_.maxDepthPixels(); }

	/**
	 * @brief Records @p bounds into the owned trace pass and appends its verdict readback.
	 * @param commands Command buffer to append the dispatch and readback to.
	 * @param viewProjection The projection that produced @p depth.
	 * @param depth The built pyramid whose level 0 is the occluder depth image.
	 * @param bounds Candidate boxes, in the order the cull will index them.
	 * @return Number of candidates dispatched; `0` clears the verdict table (a trace that could
	 *         not run must not leave the previous frame's verdicts behind to hide a candidate).
	 *
	 * The installed callback (`onReadback`) fills the verdict table when the readback executes.
	 * The previous frame's verdicts stay readable until then, so a caller may cull with them
	 * before this call or before the callback fires.
	 */
	std::uint32_t record(CommandBuffer& commands, const glm::mat4& viewProjection,
			const HierarchicalDepthBuffer& depth,
			std::span<const Elv::Util::Aabb> bounds);

	/**
	 * @brief Applies a `ReadBuffer` payload to the verdict table.
	 * @param data Readback bytes: one `uint32_t` per candidate, non-zero = occluded.
	 * @param size Payload size in bytes; a trailing partial word is ignored.
	 * @return Number of candidate verdicts applied.
	 *
	 * Candidates beyond the payload become `Unknown` again, so a shorter frame cannot inherit
	 * stale verdicts from a longer one. Null data or fewer than four bytes clears the table.
	 */
	std::size_t applyReadback(const void* data, std::uint32_t size) noexcept;

	/**
	 * @brief Applies one verdict byte per candidate (the `traceHiZ` CPU reference's form).
	 * @param verdicts One entry per candidate; non-zero = occluded.
	 * @return Number of candidate verdicts applied.
	 */
	std::size_t applyVerdicts(std::span<const std::uint8_t> verdicts) noexcept;

	/** @brief Clears every verdict; every candidate reads `Unknown` (draw) again. */
	void clearVerdicts() noexcept;

	/**
	 * @brief Reports one candidate's verdict from the last applied readback.
	 * @param candidate Candidate index, in the order passed to @ref record.
	 * @return `Occluded` or `Visible` for a resolved candidate, `Unknown` past the resolved
	 *         prefix (or before any readback).
	 */
	[[nodiscard]] OcclusionVerdict verdict(std::size_t candidate) const noexcept;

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

	/** @brief The owned trace pass, for capacity queries or a direct recorder. */
	[[nodiscard]] HiZTracePass& tracePass() noexcept { return trace_; }
	[[nodiscard]] const HiZTracePass& tracePass() const noexcept { return trace_; }

private:
	HiZTracePass trace_;
	/// @brief One byte per candidate: 1 = occluded, 0 = not occluded (Unknown past `resolved_`).
	std::vector<std::uint8_t> verdicts_;
	std::size_t resolved_ = 0;
};

} // namespace Gfx
} // namespace Lotte
#endif // LTEHIZTRACE_HPP
