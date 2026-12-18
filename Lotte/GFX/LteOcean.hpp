#ifndef LTEOCEAN_HPP
#define LTEOCEAN_HPP
/**
 * @file LteOcean.hpp
 * @brief FFT-ocean seam: deterministic spectrum, inverse-DFT height field and compute recorder.
 *
 * The CPU reference uses a small direct DFT (not a production radix FFT) so a compute module's
 * arithmetic can be compared term for term; the compute pass records the spectrum-to-height
 * inverse transform with `OpDispatchCompute`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Wind, patch and time parameters for the deterministic spectrum. */
struct OceanSettings {
	std::uint32_t size = 16;
	float patchSize = 100.0f;
	float amplitude = 1.0f;
	float time = 0.0f;
	float windSpeed = 8.0f;
	glm::fvec2 windDirection { 1.0f, 0.0f };
	float gravity = 9.81f;
};

/** @brief Complex spectral coefficients, row-major `size * size` `(real, imag)` pairs. */
struct OceanSpectrum {
	std::uint32_t size = 0;
	std::vector<glm::fvec2> coefficients;
	/// @brief Coefficient at integer wave index `(u, v)`.
	[[nodiscard]] glm::fvec2 at(std::uint32_t u, std::uint32_t v) const noexcept;
};

/** @brief Builds a deterministic wind-driven spectrum at @ref OceanSettings::time. */
[[nodiscard]] MH_LOTTE_API OceanSpectrum buildOceanSpectrum(const OceanSettings& settings);

/** @brief Inverse DFT `sum H(u,v) exp(+i 2pi (ux + vy)/N)` returning the real heights. */
[[nodiscard]] MH_LOTTE_API std::vector<float> inverseDftHeights(const OceanSpectrum& spectrum);

/** @brief Forward DFT reference `(1/N^2) sum h(x,y) exp(-i 2pi (ux + vy)/N)`. */
[[nodiscard]] MH_LOTTE_API glm::fvec2 forwardDft(const std::vector<float>& heights,
		std::uint32_t size, std::uint32_t u, std::uint32_t v);

/** @brief Records the spectrum upload and inverse-DFT compute dispatch. */
class MH_LOTTE_API OceanComputePass {
public:
	OceanComputePass();
	~OceanComputePass();
	OceanComputePass(const OceanComputePass&) = delete;
	OceanComputePass& operator=(const OceanComputePass&) = delete;
	OceanComputePass(OceanComputePass&&) noexcept;
	OceanComputePass& operator=(OceanComputePass&&) noexcept;

	[[nodiscard]] static OceanComputePass create(ResourceFactory& factory,
			std::uint32_t size = 16);
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	[[nodiscard]] std::uint32_t size() const noexcept { return size_; }
	[[nodiscard]] Kld::HandleId heightBuffer() const noexcept { return heights_.id(); }
	[[nodiscard]] Kld::HandleId spectrumBuffer() const noexcept { return spectrum_.id(); }

	/** @brief Uploads a spectrum and records one inverse-DFT compute dispatch. */
	void record(CommandBuffer& commands, const OceanSpectrum& spectrum);

private:
	ResourceFactory* factory_ = nullptr;
	std::uint32_t size_ = 0;
	Lotte::ComputePipeline pipeline_;
	Buffer spectrum_;
	Buffer settings_;
	Buffer heights_;
	std::vector<glm::fvec2> spectrumData_;
	std::vector<float> heightData_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEOCEAN_HPP
