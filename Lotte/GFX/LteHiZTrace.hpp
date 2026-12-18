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

} // namespace Gfx
} // namespace Lotte
#endif // LTEHIZTRACE_HPP
