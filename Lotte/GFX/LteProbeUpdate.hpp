#ifndef LTEPROBEUPDATE_HPP
#define LTEPROBEUPDATE_HPP
/**
 * @file LteProbeUpdate.hpp
 * @brief CPU probe fill reference and compute dispatch seam for `IrradianceProbeGrid`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Ambient plus one bounded point light for a probe update. */
struct ProbeUpdateSettings {
	glm::vec3 ambient { 0.05f, 0.05f, 0.05f };
	glm::vec3 lightPosition { 0.0f, 1.0f, 0.0f };
	glm::vec3 lightColour { 1.0f, 1.0f, 1.0f };
	float lightRange = 10.0f;
};

/** @brief Fills every probe of @p grid from @p settings; returns the number written. */
[[nodiscard]] MH_LOTTE_API std::uint32_t updateProbeGrid(
		Lotte::Material::IrradianceProbeGrid& grid, const ProbeUpdateSettings& settings) noexcept;

/** @brief Records the probe compute update into a flat `float4` storage buffer. */
class MH_LOTTE_API ProbeUpdatePass {
public:
	ProbeUpdatePass();
	~ProbeUpdatePass();
	ProbeUpdatePass(const ProbeUpdatePass&) = delete;
	ProbeUpdatePass& operator=(const ProbeUpdatePass&) = delete;
	ProbeUpdatePass(ProbeUpdatePass&&) noexcept;
	ProbeUpdatePass& operator=(ProbeUpdatePass&&) noexcept;

	[[nodiscard]] static ProbeUpdatePass create(ResourceFactory& factory,
			const Lotte::Material::IrradianceProbeGrid& grid);
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	[[nodiscard]] Kld::HandleId probeBuffer() const noexcept { return probes_.id(); }
	[[nodiscard]] std::uint32_t probeCount() const noexcept { return probeCount_; }

	/** @brief Uploads the update settings and records one compute dispatch. */
	void record(CommandBuffer& commands, const ProbeUpdateSettings& settings);

private:
	struct Settings {
		glm::fvec4 boundsMin { 0.0f };
		glm::fvec4 boundsMax { 0.0f };
		glm::uvec4 counts { 0u };
		glm::fvec4 ambient { 0.0f };
		glm::fvec4 lightPositionRange { 0.0f };
		glm::fvec4 lightColour { 0.0f };
	};
	static_assert(sizeof(Settings) == 96,
			"the probe update block must stay one 96-byte storage block");

	ResourceFactory* factory_ = nullptr;
	std::uint32_t probeCount_ = 0;
	Lotte::ComputePipeline pipeline_;
	Buffer probes_;
	Buffer settings_;
	Settings settingsData_ {};
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEPROBEUPDATE_HPP
