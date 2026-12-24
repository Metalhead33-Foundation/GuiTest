#ifndef LTEPROBEGRID_HPP
#define LTEPROBEGRID_HPP
/**
 * @file LteProbeGrid.hpp
 * @brief A trilinearly sampled irradiance probe grid implementing the existing `IrradianceField`
 *        seam.
 *
 * This is the non-baked probe storage §5.5 describes: a caller fills probes from any source
 * (runtime lights, a future radiance-cascade pass, or a small test fixture) and `shadeIrradiance`
 * samples it without knowing where the values came from. It is not a path tracer and does not
 * write level files; the grid is deliberately a bounded data structure with a constant fallback.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Material {

/**
 * @brief Trilinear sample of a row-major world-aligned probe grid.
 * @param minimum World-space minimum corner.
 * @param maximum World-space maximum corner.
 * @param counts Probe counts along x/y/z; zero on any axis yields `glm::vec3(0)`.
 * @param values Probe values, flat row-major (`x + y*counts.x + z*counts.x*counts.y`).
 * @param position Query position; clamped to the grid bounds.
 * @return The interpolated value; `glm::vec3(0)` when the grid is empty or @p values is short.
 *
 * The one trilinear formula shared by @ref IrradianceProbeGrid and the baked lightgrid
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
	[[nodiscard]] const glm::uvec3& counts() const noexcept { return counts_; }
	[[nodiscard]] std::size_t probeCount() const noexcept { return probes_.size(); }

	/// @brief Sets one probe; out-of-range indices are ignored and return false.
	[[nodiscard]] bool setProbe(glm::uvec3 index, const glm::vec3& irradiance) noexcept;
	/// @brief Reads one probe; out-of-range returns the fallback.
	[[nodiscard]] glm::vec3 probe(glm::uvec3 index) const noexcept;

	/// @brief Trilinearly interpolated irradiance at @p position, clamped to the grid bounds.
	[[nodiscard]] glm::vec3 irradiance(const glm::vec3& position,
			const glm::vec3& normal) const override;

private:
	glm::vec3 minimum_ { 0.0f };
	glm::vec3 maximum_ { 0.0f };
	glm::vec3 fallback_ { 0.0f };
	glm::uvec3 counts_ { 0u };
	std::vector<glm::vec3> probes_;
};

} // namespace Material
} // namespace Lotte

#endif // LTEPROBEGRID_HPP
