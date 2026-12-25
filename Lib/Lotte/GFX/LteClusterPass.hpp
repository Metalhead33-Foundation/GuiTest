#ifndef LTECLUSTERPASS_HPP
#define LTECLUSTERPASS_HPP
/**
 * @file LteClusterPass.hpp
 * @brief GPU cluster-light assignment: the compute half of `GFX/LteLightClusters.hpp`.
 *
 * The CPU pass remains the reference. This class owns the same 16 x 8 x 24 grid as a compute
 * pipeline over five storage buffers (light boxes, settings, counts, dropped counts and packed
 * indices) and exposes the count/index buffers to `ForwardPass` for fragment-stage lookup.
 *
 * The shader is embedded from `Lotte/Shaders/light_cluster.comp.wgsl`; there is no shader compiler
 * in the library, exactly like the graphics modules. `UnitTests '[lotte][clusters]'` keeps the CPU
 * reference in step with the algorithm this pipeline transcribes.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteLightClusters.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One light AABB as the compute shader's std430 `LightBox` block. */
struct ClusterLightBox {
	glm::fvec4 minimum { 0.0f, 0.0f, 0.0f, 0.0f };
	glm::fvec4 maximum { 0.0f, 0.0f, 0.0f, 0.0f };
};
static_assert(sizeof(ClusterLightBox) == 32, "ClusterLightBox must stay std430-compatible");

/** @brief The compute shader's `ClusterSettings` block. */
struct ClusterComputeSettings {
	glm::mat4 viewProjection { 1.0f };
	/// x/y/z grid, w max lights per cluster.
	glm::uvec4 grid { 0u };
	std::uint32_t lightCount = 0;
	std::uint32_t depthZeroToOne = 1;
	/// 1 for the logarithmic (log-view-depth) slice distribution, 0 for linear in unit depth.
	std::uint32_t logarithmicSlices = 0;
	std::uint32_t padding0 = 0;
	/// x near plane, y far plane, z/w unused; read only when @ref logarithmicSlices is 1.
	glm::fvec4 slicePlanes { 0.0f, 0.0f, 0.0f, 0.0f };
};
static_assert(sizeof(ClusterComputeSettings) == 112,
			  "ClusterComputeSettings must stay one 112-byte std430 block");

/**
 * @brief The compute pipeline and its five storage buffers.
 *
 * Move-only. The buffers live with the pass, so the scene can keep one instance for its lifetime;
 * @ref record only updates contents and dispatches one workgroup per 64 lights.
 */
class MH_LOTTE_API ClusterPass {
public:
	/// @brief Grid dimensions used by the sandbox and the CPU reference.
	static constexpr std::uint32_t GridX = 16;
	static constexpr std::uint32_t GridY = 8;
	static constexpr std::uint32_t GridZ = 24;
	/// @brief The bounded light array the forward pass already supports.
	static constexpr std::uint32_t MaxLights = 32;
	/// @brief Indices packed into one cluster list.
	///
	/// This equals @ref MaxLights so a cluster can never drop a light: there are at most 32
	/// punctual lights, and culling must be conservative. A three-entry list overflowed in a
	/// dense cell and the near light could lose the race for a slot, which read as a light
	/// switching off when the camera approached it.
	static constexpr std::uint32_t Capacity = MaxLights;
	static constexpr std::uint32_t ClusterCount = GridX * GridY * GridZ;

	ClusterPass();
	~ClusterPass();
	ClusterPass(const ClusterPass&) = delete;
	ClusterPass& operator=(const ClusterPass&) = delete;
	ClusterPass(ClusterPass&&) noexcept;
	ClusterPass& operator=(ClusterPass&&) noexcept;

	/**
	 * @brief Creates the shader pipeline and its storage buffers.
	 * @param factory Factory that records every create command.
	 */
	[[nodiscard]] static ClusterPass create(ResourceFactory& factory);

	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	[[nodiscard]] Kld::HandleId countsBuffer() const noexcept { return counts_.id(); }
	[[nodiscard]] Kld::HandleId indicesBuffer() const noexcept { return indices_.id(); }
	[[nodiscard]] std::uint32_t capacity() const noexcept { return Capacity; }

	/**
	 * @brief Clears the per-cluster counters, uploads the light boxes and dispatches the compute.
	 * @param commands Command buffer to record into; must be outside a render pass.
	 * @param settings View projection, grid and light count.
	 * @param lights Light AABBs, at most @ref MaxLights.
	 *
	 * The caller then binds @ref countsBuffer and @ref indicesBuffer through
	 * `ForwardPass::setClusterBuffers` and sets `clusterGrid.w` to `2`, the shader's GPU-list mode.
	 */
	void record(CommandBuffer& commands, const ClusterComputeSettings& settings,
				std::span<const ClusterLightBox> lights);

private:
	struct Layout;
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Buffer lights_;
	Buffer settings_;
	Buffer counts_;
	Buffer dropped_;
	Buffer indices_;
	std::vector<ClusterLightBox> lightData_;
	ClusterComputeSettings settingsData_ {};
	std::vector<std::uint32_t> countsData_;
	std::vector<std::uint32_t> droppedData_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTECLUSTERPASS_HPP
