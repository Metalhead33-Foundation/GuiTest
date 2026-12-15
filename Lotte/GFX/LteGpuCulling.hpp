#ifndef LTEGPUCULLING_HPP
#define LTEGPUCULLING_HPP
/**
 * @file LteGpuCulling.hpp
 * @brief GPU-driven culling seam: CPU reference, compute pass and indirect draw recorder.
 *
 * The CPU reference is the existing `Elv::Util::cullByFrustum`, extended to carry the per-instance
 * draw fields into `DrawIndexedIndirectCommand` layout. The GPU module is `gpu_cull.comp.hlsl`
 * (HLSL, compiled by ShaderGen) and writes one indirect command per bounded instance.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One cullable instance's world AABB and indexed draw parameters. */
struct CullInstance {
	glm::fvec4 minimum { 0.0f, 0.0f, 0.0f, 0.0f }; ///< xyz low corner.
	glm::fvec4 maximum { 0.0f, 0.0f, 0.0f, 0.0f }; ///< xyz high corner.
	glm::uvec4 draw { 0u }; ///< indexCount, instanceCount, firstIndex, baseVertex.
};
static_assert(sizeof(CullInstance) == 48, "CullInstance must match the HLSL CullBounds layout");

/// @brief ADL hook for `Elv::Util::cullByFrustum`; the box is the first three components.
[[nodiscard]] inline Elv::Util::Visibility classify(const Elv::Util::Frustum& frustum,
		const CullInstance& instance) noexcept
{
	Elv::Util::Aabb box;
	box.minimum = glm::vec3(instance.minimum);
	box.maximum = glm::vec3(instance.maximum);
	return frustum.classify(box);
}

/** @brief A `DrawIndexedIndirectCommand` in Kaldi's five-word layout. */
struct CullIndirectCommand {
	std::uint32_t indexCount = 0;
	std::uint32_t instanceCount = 0;
	std::uint32_t firstIndex = 0;
	std::int32_t baseVertex = 0;
	std::uint32_t firstInstance = 0;
};
static_assert(sizeof(CullIndirectCommand) == 20,
		"CullIndirectCommand must stay one five-word indirect command");

/** @brief The CPU culler's surviving indices and indirect commands. */
struct GpuCullResult {
	std::vector<std::uint32_t> visible;
	std::vector<CullIndirectCommand> commands;
};

/**
 * @brief CPU reference for the compute culler.
 * @param frustum World-space frustum.
 * @param instances Candidate instances.
 * @return Compact visible indices and one command per surviving instance.
 */
[[nodiscard]] MH_LOTTE_API GpuCullResult cullInstances(
		const Elv::Util::Frustum& frustum, std::span<const CullInstance> instances);

/** @brief Records the cull compute and the indirect draw that consumes its command buffer. */
class MH_LOTTE_API GpuCullPass {
public:
	GpuCullPass();
	~GpuCullPass();
	GpuCullPass(const GpuCullPass&) = delete;
	GpuCullPass& operator=(const GpuCullPass&) = delete;
	GpuCullPass(GpuCullPass&&) noexcept;
	GpuCullPass& operator=(GpuCullPass&&) noexcept;

	[[nodiscard]] static GpuCullPass create(ResourceFactory& factory,
			std::uint32_t maxInstances = 1024);
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	[[nodiscard]] std::uint32_t maxInstances() const noexcept { return maxInstances_; }
	[[nodiscard]] Kld::HandleId visibleBuffer() const noexcept { return visible_.id(); }
	[[nodiscard]] Kld::HandleId commandBuffer() const noexcept { return commands_.id(); }

	/** @brief Uploads instances/settings and records one compute dispatch. */
	void record(CommandBuffer& commands, const glm::mat4& viewProjection,
			std::span<const CullInstance> instances);
	/** @brief Records the indexed-indirect draw reading the compute-written commands. */
	void recordDraw(CommandBuffer& commands);

private:
	struct Settings {
		glm::mat4 viewProjection { 1.0f };
		glm::uvec4 parameters { 0u, 1u, 0u, 0u };
	};
	static_assert(sizeof(Settings) == 80,
			"the cull settings block must stay one 80-byte storage block");

	ResourceFactory* factory_ = nullptr;
	std::uint32_t maxInstances_ = 0;
	Lotte::ComputePipeline pipeline_;
	Buffer instances_;
	Buffer settings_;
	Buffer visible_;
	Buffer commands_;
	std::vector<CullInstance> instanceData_;
	Settings settingsData_ {};
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEGPUCULLING_HPP
