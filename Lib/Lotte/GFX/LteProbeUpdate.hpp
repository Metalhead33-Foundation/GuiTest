#ifndef LTEPROBEUPDATE_HPP
#define LTEPROBEUPDATE_HPP
/**
 * @file LteProbeUpdate.hpp
 * @brief CPU probe fill reference and compute dispatch seam for `IrradianceProbeGrid`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @section lte_probe_update_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | probe storage and trilinear lookup | `Material::IrradianceProbeGrid`, `sampleTrilinearGrid` (`Material/LteProbeGrid.hpp`) | a second probe volume |
 * | punctual lights and attenuation | `Material::PunctualLight`, `Material::incidentLight` (`Material/LteLighting.hpp`) | a probe-only light/falloff model |
 * | GPU buffers and pipeline layout | `ResourceFactory`, `Buffer`, `Lotte::ComputePipeline`, `CommandBuffer` (`GFX/LteResourceFactory.hpp`) | a second storage-buffer wrapper |
 * | host-side light packing | `ProbeUpdateSettings`, `ProbeBudget`, `Settings` | a separate light upload path |
 * | what one probe holds | `Material::ShIrradiance`, `kShIrradianceProjection` (`Material/LteSphericalHarmonics.hpp`) | a second SH basis in the shader |
 *
 * The probe fill's direct term is the same inverse-square window and spot cone the forward
 * punctual loop uses; the multi-bounce pass is a bounded Jacobi diffusion over the six grid
 * neighbours, not a second radiance-cascade renderer. `ProbeBudget::maxProbes` mirrors the
 * forward pass's 1024-probe storage limit (and `ProbeUpdatePass` rejects a larger grid), while
 * `maxBounces` caps the ping-pong dispatch count.
 */

/** @brief Most punctual lights one probe update packs for the GPU. */
inline constexpr std::uint32_t ProbeUpdateMaxLights = 32;
/// @brief Most diffuse bounce iterations the update pass accepts; bounds GPU work.
inline constexpr std::uint32_t ProbeUpdateMaxBounces = 8;

/**
 * @brief Ambient, lights and multi-bounce settings for a probe update.
 *
 * `lights` reuses `Material::PunctualLight` and `Material::incidentLight` so the probe fill and
 * the forward punctual loop share one light/attenuation/cone definition. When `lights` is empty
 * the legacy single `lightPosition`/`lightColour`/`lightRange` point is used, which keeps old
 * callers and the `[gi][probes]` contract unchanged.
 *
 * `bounces` runs Jacobi diffuse propagation over the six grid neighbours after the direct fill:
 * `next = direct + bounceAlbedo * average(neighbour values)`. `0` is direct only; `1` adds one
 * indirect bounce, and so on. The pass clamps this to `ProbeBudget::maxBounces`.
 */
struct ProbeUpdateSettings {
	glm::vec3 ambient { 0.05f, 0.05f, 0.05f };
	/// @brief Legacy point light, used only when @ref lights is empty.
	glm::vec3 lightPosition { 0.0f, 1.0f, 0.0f };
	/// @brief Legacy point light colour, used only when @ref lights is empty.
	glm::vec3 lightColour { 1.0f, 1.0f, 1.0f };
	/// @brief Legacy point light range, used only when @ref lights is empty.
	float lightRange = 10.0f;
	/// @brief Punctual lights; when non-empty these replace the legacy point.
	std::vector<Lotte::Material::PunctualLight> lights;
	/// @brief Diffuse neighbour bounces after the direct fill (`0` = direct only).
	std::uint32_t bounces = 0;
	/// @brief Per-channel diffuse reflectance used by each bounce.
	glm::vec3 bounceAlbedo { 0.6f, 0.6f, 0.6f };
};

/// @brief GPU budget for a probe update: storage cap and bounce cap.
struct ProbeBudget {
	/** @brief Maximum probes the pass may allocate; the forward grid limit is 1024. */
	std::uint32_t maxProbes = 1024;
	/// @brief Maximum diffuse bounce iterations one record may dispatch.
	std::uint32_t maxBounces = 4;
};

/** @brief Fills every probe of @p grid with the L2 spherical-harmonic irradiance of @p settings;
 *         returns the number written. */
[[nodiscard]] MH_LOTTE_API std::uint32_t updateProbeGrid(
		Lotte::Material::IrradianceProbeGrid& grid, const ProbeUpdateSettings& settings) noexcept;

/**
 * @brief Records the probe compute update into the `float4` storage buffers.
 *
 * A probe is `Material::ShProbeFloat4s` `float4`s - one per spherical-harmonic coefficient of its
 * L2 irradiance, `rgb` used - so a buffer is `probeCount() * ShProbeFloat4s * sizeof(float4)`
 * bytes (@ref probeBufferBytes). Direct fill writes one buffer; each bounce ping-pongs through a
 * second buffer coefficient-wise, and @ref probeBuffer returns the final handle for that record.
 * A caller binding the buffer to the forward pass therefore re-reads @ref probeBuffer after
 * @ref record (Sandbox does this each frame).
 */
class MH_LOTTE_API ProbeUpdatePass {
public:
	ProbeUpdatePass();
	~ProbeUpdatePass();
	ProbeUpdatePass(const ProbeUpdatePass&) = delete;
	ProbeUpdatePass& operator=(const ProbeUpdatePass&) = delete;
	ProbeUpdatePass(ProbeUpdatePass&&) noexcept;
	ProbeUpdatePass& operator=(ProbeUpdatePass&&) noexcept;

	/**
	 * @brief Builds the pass and its ping-pong buffers.
	 * @throws std::invalid_argument when the grid is invalid or exceeds @p budget.
	 */
	[[nodiscard]] static ProbeUpdatePass create(ResourceFactory& factory,
			const Lotte::Material::IrradianceProbeGrid& grid,
			const ProbeBudget& budget = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	/** @brief Final probe storage buffer produced by the last @ref record. */
	[[nodiscard]] Kld::HandleId probeBuffer() const noexcept { return finalBuffer_; }
	[[nodiscard]] std::uint32_t probeCount() const noexcept { return probeCount_; }
	/// @brief Byte size of the @ref probeBuffer storage: `probeCount * ShProbeFloat4s * sizeof(float4)`.
	[[nodiscard]] std::uint32_t probeBufferBytes() const noexcept
	{
		return probeCount_ * Lotte::Material::ShProbeFloat4s
			* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	}
	/// @brief Budget this pass was created with.
	[[nodiscard]] const ProbeBudget& budget() const noexcept { return budget_; }
	/// @brief Bounce count the last @ref record actually dispatched (clamped to the budget).
	[[nodiscard]] std::uint32_t lastBounces() const noexcept { return lastBounces_; }

	/** @brief Uploads the update settings and records one compute dispatch. */
	void record(CommandBuffer& commands, const ProbeUpdateSettings& settings);

private:
	struct Settings {
		glm::fvec4 boundsMin { 0.0f };
		glm::fvec4 boundsMax { 0.0f };
		/// @brief `x/y/z` grid counts, `w` total probes in the storage buffer.
		glm::uvec4 counts { 0u };
		glm::fvec4 ambient { 0.0f };
		/// @brief `rgb` bounce reflectance; `w` reserved.
		glm::fvec4 bounceAlbedo { 0.0f };
		/// @brief `x` light count, `y` bounce iteration, `z` bounce count, `w` reserved.
		glm::uvec4 lightInfo { 0u };
	};
	static_assert(sizeof(Settings) == 96,
			"the probe update block must stay one 96-byte storage block");

	ResourceFactory* factory_ = nullptr;
	std::uint32_t probeCount_ = 0;
	ProbeBudget budget_ {};
	std::uint32_t lastBounces_ = 0;
	Kld::HandleId finalBuffer_ = 0;
	Lotte::ComputePipeline pipeline_;
	Buffer probesA_;
	Buffer probesB_;
	Buffer settings_;
	Buffer lights_;
	Settings settingsData_ {};
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEPROBEUPDATE_HPP
