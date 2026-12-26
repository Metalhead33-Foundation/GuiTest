#ifndef LTEPROBEGRID_HPP
#define LTEPROBEGRID_HPP
/**
 * @file LteProbeGrid.hpp
 * @brief A trilinearly sampled, L2 spherical-harmonic irradiance probe grid implementing the
 *        existing `IrradianceField` seam.
 *
 * This is the non-baked probe storage §5.5 describes: a caller fills probes from any source
 * (runtime lights, a future radiance-cascade pass, or a small test fixture) and `shadeIrradiance`
 * samples it without knowing where the values came from. Each probe holds a `ShIrradiance` - its
 * irradiance as a function of the normal - so `irradiance(position, normal)` answers a
 * *direction*: a bent, normal-mapped normal reads the band that matches its tilt instead of the
 * one number every normal used to get. `setProbe(index, irradiance)` is the direction-independent
 * case (the L0 band alone), which keeps a caller that only knows one number exact: its
 * `irradiance()` returns that number for every normal.
 *
 * It is not a path tracer and does not write level files; the grid is deliberately a bounded data
 * structure with a constant fallback.
 *
 * @section lte_probe_grid_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the irradiance a probe holds | `ShIrradiance`, `shBasis` (`LteSphericalHarmonics.hpp`) | a per-probe direction table |
 * | the trilinear form | `trilinearCell` below (shared by `sampleTrilinearGrid` and the grid) | a second interpolation |
 * | the irradiance contract | `IrradianceField` (`LteLighting.hpp`) | a probe-only query |
 *
 * `IrradianceProbeGrid` stays the one probe grid; spherical harmonics extend the value it stores.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <Lotte/Material/LteSphericalHarmonics.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Material {

/**
 * @brief The eight probes and their weights for one trilinear query.
 *
 * `corners` are flat probe indices in the grid's own order (`x + y*counts.x +
 * z*counts.x*counts.y`), ordered `(low/high x) x (low/high y) x (low/high z)`: 0 = (low, low,
 * low), 1 = (high, low, low), 2 = (low, high, low), 3 = (high, high, low), then 4..7 with high z.
 * A zero count on any axis yields zero weights.
 */
struct TrilinearCell {
	std::array<std::size_t, 8> corners { }; ///< Flat probe indices, in the order above.
	std::array<float, 8> weights { };       ///< The matching trilinear weights (sum to one).
};

/**
 * @brief The cell and weights a trilinear query at @p position uses.
 * @param minimum World-space minimum corner.
 * @param maximum World-space maximum corner.
 * @param counts Probe counts along x/y/z; each must be at least one.
 * @param position Query position; clamped to the grid bounds.
 * @return The eight corners and weights; zero weights when any count is zero.
 *
 * The one trilinear coordinate computation in the tree: @ref sampleTrilinearGrid (the baked
 * lightgrid, `Lotte/GFX/LteWorldData.hpp`) and @ref IrradianceProbeGrid both call it, and
 * `lambert.frag.hlsl`'s `sampleProbeIrradiance` transcribes it.
 */
[[nodiscard]] MH_LOTTE_API TrilinearCell trilinearCell(const glm::vec3& minimum,
		const glm::vec3& maximum, glm::uvec3 counts, const glm::vec3& position) noexcept;

/**
 * @brief Trilinear sample of a row-major world-aligned probe grid of colours.
 * @param minimum World-space minimum corner.
 * @param maximum World-space maximum corner.
 * @param counts Probe counts along x/y/z; zero on any axis yields `glm::vec3(0)`.
 * @param values Probe values, flat row-major (`x + y*counts.x + z*counts.x*counts.y`).
 * @param position Query position; clamped to the grid bounds.
 * @return The interpolated value; `glm::vec3(0)` when the grid is empty or @p values is short.
 *
 * `trilinearCell`'s weights applied to one colour per probe - the baked lightgrid's lookup
 * (`Lotte/GFX/LteWorldData.hpp`).
 */
[[nodiscard]] MH_LOTTE_API glm::vec3 sampleTrilinearGrid(const glm::vec3& minimum,
		const glm::vec3& maximum, glm::uvec3 counts, std::span<const glm::vec3> values,
		const glm::vec3& position) noexcept;

class MH_LOTTE_API IrradianceProbeGrid final : public IrradianceField {
public:
	IrradianceProbeGrid() = default;
	/**
	 * @brief Builds an empty grid over the inclusive world-space bounds.
	 * @param minimum World-space minimum corner.
	 * @param maximum World-space maximum corner.
	 * @param counts Probe counts along x/y/z; each must be at least one.
	 * @param fallback Value returned when the grid is empty or invalid.
	 */
	IrradianceProbeGrid(const glm::vec3& minimum, const glm::vec3& maximum,
			glm::uvec3 counts, const glm::vec3& fallback = glm::vec3(0.0f));

	/** @brief True when the grid has at least one probe and finite bounds. */
	[[nodiscard]] bool isValid() const noexcept;

	[[nodiscard]] const glm::vec3& minimum() const noexcept { return minimum_; }
	[[nodiscard]] const glm::vec3& maximum() const noexcept { return maximum_; }
	[[nodiscard]] const glm::vec3& fallback() const noexcept { return fallback_; }
	[[nodiscard]] const glm::uvec3& counts() const noexcept { return counts_; }
	[[nodiscard]] std::size_t probeCount() const noexcept { return probes_.size(); }

	/// @brief Sets one probe to the irradiance @p irradiance in every direction (the L0 band);
	///        out-of-range indices are ignored and return false.
	[[nodiscard]] bool setProbe(glm::uvec3 index, const glm::vec3& irradiance) noexcept;
	/// @brief Sets one probe's L2 spherical-harmonic irradiance; out-of-range returns false.
	[[nodiscard]] bool setProbeSh(glm::uvec3 index, const ShIrradiance& irradiance) noexcept;
	/// @brief Reads one probe's spherical harmonics; out-of-range returns the fallback as a
	///        constant.
	[[nodiscard]] ShIrradiance probeSh(glm::uvec3 index) const noexcept;
	/// @brief Reads one probe's mean (L0) irradiance; out-of-range returns the fallback.
	[[nodiscard]] glm::vec3 probe(glm::uvec3 index) const noexcept;

	/// @brief Trilinearly interpolated irradiance at @p position along @p normal, clamped to the
	///        grid bounds: the eight corner probes' bands are blended and evaluated at the normal
	///        (`ShIrradiance::evaluate`), so a bent normal reads the matching band.
	[[nodiscard]] glm::vec3 irradiance(const glm::vec3& position,
			const glm::vec3& normal) const override;

private:
	glm::vec3 minimum_ { 0.0f };
	glm::vec3 maximum_ { 0.0f };
	glm::vec3 fallback_ { 0.0f };
	glm::uvec3 counts_ { 0u };
	std::vector<ShIrradiance> probes_;
};

} // namespace Material
} // namespace Lotte

#endif // LTEPROBEGRID_HPP
