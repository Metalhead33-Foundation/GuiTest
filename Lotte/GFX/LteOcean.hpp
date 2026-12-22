#ifndef LTEOCEAN_HPP
#define LTEOCEAN_HPP
/**
 * @file LteOcean.hpp
 * @brief The FFT ocean seam: deterministic spectra, CPU references and the compute passes.
 *
 * Two generations of the seam live here, deliberately kept apart:
 *
 * - the **reference pair** (`buildOceanSpectrum`, `inverseDftHeights`, `forwardDft`,
	 *   `OceanComputePass`): the small direct-DFT model whose forward transform is the parity oracle;
 * - the **FFT ocean** (Tessendorf's model, as Acerola's `FFTWater.compute` lays it out:
	 *   <https://github.com/GarrettGunnell/Water>, MIT): the JONSWAP + TMA spectrum with a
	 *   Donelan-Banner / cos² spread (`OceanSpectrumSettings`), the initial spectrum `h0(k)` from two
	 *   Box-Muller Gaussians, the conjugate-pair time evolution with a quantised dispersion, the
	 *   radix-2 inverse FFT (`Elv::Util::fft2D`, GPU twin `ocean_fft.comp.hlsl`), the
	 *   Jacobian/foam/buoyancy assemble step and `OceanFftPass`, which records the four kernels into
	 *   per-cascade `StorageTextureArray`s.
	 *
	 * @section lte_ocean_reuse What this is built from
	 *
	 * | Need | Existing type used | Not invented here |
	 * |---|---|---|
	 * | the radix-2 FFT | `Elv::Util::fft1D`/`fft2D`, `Elv::Util::FftDirection` (`Elvavena/Util/Math/ElvFft.hpp`) | a private FFT or a direct DFT for the FFT path |
	 * | complex arithmetic | `glm::fvec2` `(real, imaginary)` pairs, HLSL `float2` twins | a complex-number class |
	 * | the integer hash behind Box-Muller | `Euph::Util::Noise::cellRandom2D` (CPU), `procCellRandom2D` (`procedural_noise.hlsl`, GPU) | a second hash |
	 * | clamps | `Elv::Util::clamp01` (`ElvMathUtil.hpp`) | a private clamp |
	 * | the compute targets | `Gfx::StorageTextureArray`, `Gfx::StorageTarget`, `recordImageBarrier` (`GFX/LteRenderTarget.hpp`) | a second compute-target wrapper |
	 * | the GPU pipeline/buffers | `Lotte::ComputePipeline`, `Buffer`, `ResourceFactory`, `EmbeddedShader` | a second compute pass framework |
	 *
	 * @section lte_ocean_units Units and conventions
	 *
	 * - `patchSize` is in world units; cascade `c` covers `patchSize / 2^c` (each finer cascade halves
	 *   the extent), with `Δk = 2π / patch_c` - `oceanCascadePatchSize` is the one place that rule
	 *   lives.
	 * - The inverse FFT is **unnormalised** (`Σ`, not `1/N² Σ`): `h0`'s `Δk²` carries the discrete
	 *   scale and the parity oracle (`inverseDftHeights`) is unnormalised too. `forwardDft`'s `1/N²`
	 *   is the reference pair's forward convention only.
	 * - `choppiness` (A-WA's `_Lambda`) scales both horizontal axes.
	 * - `frameTime` is the phase clock: the dispersion is quantised to `2π / repeatTime`, so
	 *   `frameTime == repeatTime` reproduces `frameTime == 0` exactly.
	 * - Spectrum terms are zero outside `[lowCutoff, highCutoff]` and at `k == 0`.
	 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Per-cascade spectral shape: the JONSWAP scale plus the directional spread. */
struct OceanSpectrumSettings {
	float scale = 1.0f;           ///< JONSWAP scale (0 disables a cascade or a swell term).
	float angle = 0.0f;           ///< Spread centre in radians.
	float spreadBlend = 1.0f;     ///< 0 = `cos²` spread, 1 = Donelan-Banner.
	float swell = 0.0f;           ///< Swell weighting of the spread power.
	float alpha = 0.0081f;        ///< JONSWAP `alpha`.
	float peakOmega = 0.8f;       ///< Peak angular frequency.
	float gamma = 3.3f;           ///< JONSWAP peak enhancement (`>= 1`).
	float shortWavesFade = 0.01f; ///< Short-wave fade length, in `1/world units`.
};

/**
 * @brief One wind sea, partitioned across the cascades by @ref oceanCascadeSpectra.
 *
 * The JONSWAP shape (`alpha`, `gamma`), the directional spread (`spreadBlend`, `swell`,
 * `windDirection`) and the two cascade-relative picks: `peakFactor` puts each cascade's spectral
 * peak at a multiple of its own lowest band frequency `omega(2 pi / patch_c)`, and
 * `shortWavesFade` scales the short-wave fade as a multiple of `1 / k_nyquist` so every cascade
 * tapers out before the finest wavenumber its grid can carry.
 */
struct OceanWindSea {
	float alpha = 0.0032f;       ///< JONSWAP `alpha`; 0.0081 is a fully developed gale.
	float gamma = 3.3f;          ///< JONSWAP peak enhancement (`>= 1`).
	float spreadBlend = 0.5f;    ///< 0 = `cos²` spread, 1 = Donelan-Banner.
	float swell = 0.5f;          ///< Swell weighting of the spread power.
	float windDirection = 0.0f;  ///< Spread centre `atan2(kz, kx)`, radians.
	float peakFactor = 1.5f;     ///< Peak `omega` as a multiple of the cascade's lowest band `omega`.
	float shortWavesFade = 1.5f; ///< Short-wave fade as a multiple of `1 / k_nyquist`.
};

/** @brief Wind, patch, spectrum and assemble parameters for the deterministic spectra. */
struct OceanSettings {
	// The reference pair's fields; unchanged.
	std::uint32_t size = 16;                 ///< Grid side length.
	float patchSize = 100.0f;                ///< World size of cascade 0's patch.
	float amplitude = 1.0f;                  ///< `buildOceanSpectrum` amplitude scale.
	float time = 0.0f;                       ///< `buildOceanSpectrum` time.
	float windSpeed = 8.0f;                  ///< `buildOceanSpectrum` wind speed.
	glm::fvec2 windDirection { 1.0f, 0.0f }; ///< `buildOceanSpectrum` wind direction.
	float gravity = 9.81f;                   ///< Gravitational acceleration.

	// The FFT ocean (card 6).
	float depth = 20.0f;                     ///< Water depth for dispersion and the TMA correction.
	float lowCutoff = 0.0f;                  ///< Lower `|k|` bound of the spectrum.
	float highCutoff = 1.0e6f;               ///< Upper `|k|` bound of the spectrum.
	std::uint32_t cascades = 4;              ///< Cascades in use, `1..4`.
	std::array<OceanSpectrumSettings, 4> spectrum {}; ///< One spectral shape per cascade.
	float choppiness = 1.0f;                 ///< Horizontal displacement `lambda`.
	float foamBias = 0.0f;                   ///< Jacobian bias before the foam term.
	float foamDecay = 0.01f;                 ///< Per-frame foam decay (`exp(-decay)`).
	float foamAdd = 0.5f;                    ///< Foam added per unit of biased Jacobian.
	float foamThreshold = 0.5f;              ///< Biased Jacobian above which foam is added.
	float foamDiffusion = 0.5f;              ///< 4-neighbour diffusion rate of the foam field, `[0, 1]`.
	float frameTime = 0.0f;                  ///< Phase clock (period `repeatTime`).
	float repeatTime = 200.0f;               ///< Loop period of the quantised dispersion.
	std::uint32_t seed = 0u;                 ///< Seed of the initial-spectrum hash.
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

/** @brief World-space patch size of cascade @p cascade: `patchSize / 2^cascade`. */
[[nodiscard]] MH_LOTTE_API float oceanCascadePatchSize(std::uint32_t cascade,
const OceanSettings& settings) noexcept;
/** @brief TMA depth correction: `0.5 (ωh)²` below one, `1 - 0.5 (2 - ωh)²` in `(1, 2)`, 1 above. */
[[nodiscard]] MH_LOTTE_API float tmaCorrection(float omega, const OceanSettings& settings) noexcept;
/** @brief JONSWAP spectrum `S(ω)` for one cascade, including the TMA correction. */
[[nodiscard]] MH_LOTTE_API float jonswapSpectrum(float omega,
const OceanSpectrumSettings& spectrum, const OceanSettings& settings) noexcept;
/** @brief Directional spread at @p theta, blended between `cos²` and Donelan-Banner. */
[[nodiscard]] MH_LOTTE_API float directionalSpread(float theta, float omega,
const OceanSpectrumSettings& spectrum) noexcept;
/** @brief Short-wave fade `exp(-(shortWavesFade * k)²)`. */
[[nodiscard]] MH_LOTTE_API float shortWavesFade(float kLength,
const OceanSpectrumSettings& spectrum) noexcept;
/** @brief Dispersion `ω(k) = sqrt(g k tanh(min(k d, 20)))`. */
[[nodiscard]] MH_LOTTE_API float dispersion(float kLength, const OceanSettings& settings) noexcept;
/** @brief `dω/dk` of @ref dispersion. */
[[nodiscard]] MH_LOTTE_API float dispersionDerivative(float kLength,
const OceanSettings& settings) noexcept;
/** @brief The loop-quantised frequency `floor(sqrt(g k) / w0) * w0`, `w0 = 2π / repeatTime`. */
[[nodiscard]] MH_LOTTE_API float quantisedDispersion(float kLength,
const OceanSettings& settings) noexcept;
/**
 * @brief `h0(k)` of the initial spectrum at wave index `(u, v)` of @p cascade.
 *
 * Two Box-Muller Gaussians from `Euph::Util::Noise::cellRandom2D` (the twin of the shader's
 * `procCellRandom2D`), scaled by `sqrt(2 S(ω, θ) |dω/dk| / k * Δk²)`; zero at `k == 0` and outside
 * `[lowCutoff, highCutoff]`. `u`/`v` are texel indices, so the wave vector is
 * `(vec2(u, v) - size / 2) * 2π / patch_cascade`.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec2 initialSpectrumCoefficient(std::uint32_t u, std::uint32_t v,
std::uint32_t cascade, const OceanSettings& settings);

/**
 * @brief Builds one spectrum per cascade so the four cascades partition one wind sea.
 *
 * Cascade `c` covers wavenumbers `[2 pi / patch_c, N / 2 * 2 pi / patch_c]` (`N` =
 * `settings.size`). Its JONSWAP peak sits at `sea.peakFactor * omega(2 pi / patch_c)` - the
 * cascade's lowest band frequency, so its band lies mostly on the `omega^-5` tail and adjacent
 * cascades overlap without any one of them dominating - and `sea.shortWavesFade` becomes
 * `sea.shortWavesFade / k_nyquist` with `k_nyquist = N / 2 * 2 pi / patch_c`, so the cascade tapers
 * out toward its own Nyquist wavenumber instead of ringing on the grid.
 * @param settings Gravity, depth, patch size, grid size and cascade count.
 * @param sea Wind sea, spread and the two cascade-relative picks.
 * @return The four cascade spectra; entry `c` is for `settings.spectrum[c]`.
 */
[[nodiscard]] MH_LOTTE_API std::array<OceanSpectrumSettings, 4> oceanCascadeSpectra(
		const OceanSettings& settings, const OceanWindSea& sea = {}) noexcept;

/** @brief The four complex fields of one evolved texel, packed as `ocean_evolve.comp` writes them. */
struct OceanSpectrumTexel {
	glm::fvec4 displacementPair { 0.0f }; ///< `(Dx + i Dz, Dy + i dDz/dx)` before the FFT.
	glm::fvec4 slopePair { 0.0f };        ///< `(dDy/dx + i dDy/dz, dDx/dx + i dDz/dz)` before the FFT.
};

/**
 * @brief `htilde` and the six derived complex fields of one wave vector at @p time.
 * @param h0,h0Conjugate The initial spectrum at `k` and at `-k` (its conjugate partner).
 * @param k Wave vector in `1/world units`.
 * @param time Phase clock (`OceanSettings::frameTime`).
 * @param settings Gravity, depth, `repeatTime` and `choppiness`.
 * @return The packed displacement and slope pairs, ready for the inverse FFT.
 */
[[nodiscard]] MH_LOTTE_API OceanSpectrumTexel evolveSpectrum(glm::fvec2 h0, glm::fvec2 h0Conjugate,
glm::fvec2 k, float time, const OceanSettings& settings) noexcept;

/** @brief The assembled spatial maps of one cascade. */
struct OceanCascadeMaps {
	std::uint32_t size = 0;
	/// @brief `xyz` displacement (choppiness applied), `w` foam in `[0, 1]`.
	std::vector<glm::fvec4> displacement;
	/// @brief `(dDy/dx, dDy/dz)` divided by `1 + |lambda dD/dx|`.
	std::vector<glm::fvec2> slopes;
	/// @brief The `y` displacement; cascade 0's copy is the buoyancy field.
	std::vector<float> buoyancy;
};

/**
 * @brief The assemble step: parity flip, Jacobian, displacement, slopes, foam, buoyancy.
 * @param displacementPair,slopePair The FFT'd complex planes (`size * size` texels each).
 * @param previousFoam Previous frame's foam, or an empty span for "no foam yet".
 * @param size Grid side length.
 * @param settings Choppiness, foam bias/decay/add/threshold.
 * @return The maps; empty when the inputs do not cover `size * size` texels.
 */
[[nodiscard]] MH_LOTTE_API OceanCascadeMaps assembleOceanMaps(
std::span<const glm::fvec4> displacementPair, std::span<const glm::fvec4> slopePair,
std::span<const float> previousFoam, std::uint32_t size, const OceanSettings& settings);

/** @brief The inverse-DFT height at fractional grid coordinates `(x, z)` in texel units. */
[[nodiscard]] MH_LOTTE_API float oceanHeightAt(const OceanSpectrum& spectrum, float x, float z);

/**
 * @brief The CPU reference for `ocean_foam.comp`: a conservative periodic 4-neighbour diffusion.
 * @param foam Foam field, row-major `size * size` values in `[0, 1]`.
 * @param size Grid side length.
 * @param rate Blend toward the neighbour mean, clamped to `[0, 1]`; `0` leaves the field as is.
 * @return The diffused field (`size * size` values); empty when @p size is zero or @p foam is
 *         shorter than `size * size`.
 *
 * `out = lerp(centre, mean(left, right, up, down), rate)`, clamped to `[0, 1]`, with the
 * neighbours wrapped modulo @p size because the FFT field is periodic. This pass is an extension
 * beyond the reference: Acerola's `CS_AccumulateFoam` is a stub in the reference commit, the
 * temporal foam carry-over stays in @ref assembleOceanMaps.
 */
[[nodiscard]] MH_LOTTE_API std::vector<float> diffuseOceanFoam(std::span<const float> foam,
		std::uint32_t size, float rate);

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

/** @brief One cascade's spectral shape in the layout `ocean_common.hlsl` declares (32 bytes). */
struct OceanSpectrumBlock {
	glm::fvec4 shape { 1.0f, 0.0f, 1.0f, 0.0f };     ///< x scale, y angle, z spreadBlend, w swell
	glm::fvec4 waves { 0.0081f, 0.8f, 3.3f, 0.01f }; ///< x alpha, y peakOmega, z gamma, w shortWavesFade
};
static_assert(sizeof(OceanSpectrumBlock) == 32, "the spectrum block must match ocean_common.hlsl");

/** @brief The uniform block the four ocean FFT kernels share, member for member (208 bytes). */
struct OceanFftBlock {
	glm::fvec4 ocean { 9.81f, 20.0f, 0.0f, 1.0e6f }; ///< x gravity, y depth, z lowCutoff, w highCutoff
	glm::fvec4 timing { 0.0f, 200.0f, 1.0f, 0.0f };  ///< x frameTime, y repeatTime, z choppiness, w foam carry flag
	glm::fvec4 foam { 0.01f, 0.5f, 0.5f, 0.0f };     ///< x foamDecay, y foamAdd, z foamThreshold, w foamBias
	glm::uvec4 layout { 64u, 4u, 0u, 0u };           ///< x size N, y cascades, z seed, w fft direction (0 rows, 1 columns)
	glm::fvec4 patch { 100.0f, 0.5f, 0.0f, 0.0f };   ///< x patchSize of cascade 0, y foamDiffusion, z/w reserved
	std::array<OceanSpectrumBlock, 4> spectrum {};   ///< Per cascade.
};
static_assert(sizeof(OceanFftBlock) == 208, "the ocean block must match ocean_common.hlsl");

/**
 * @brief The FFT-ocean compute recorder: spectrum, evolution, radix-2 FFT and assemble.
 *
 * Owns the intermediate storage buffers (`h0` and the 8 complex channels), the uniform blocks
 * (one copy per distinct block, see @ref kBlockCount) and the outputs: a `RGBA32F` displacement
 * array (xyz displacement, w foam), an `RG32F` slope array (one layer per cascade), the `R32F`
 * buoyancy target (cascade 0's `displacement.y`) and the `R32F` foam array the diffusion writes.
 * One @ref record call records six dispatches - `ocean_spectrum.comp`, `ocean_evolve.comp`,
 * `ocean_fft.comp` twice (rows, then columns), `ocean_assemble.comp` (all cascades in one
 * dispatch, layered storage images) and `ocean_foam.comp` (the 4-neighbour diffusion into the
 * foam array) - generates the arrays' mip chains and ends with one `recordImageBarrier` per
 * output.
 *
 * The FFT transforms `2 * cascades * N` lines of `N` texels; its group is `256` threads with a
 * `float4[2][256]` groupshared buffer (8 KiB, inside the 32 KiB Direct3D 11 SM 5 budget), so
 * @p size is a power of two in `[4, 256]`. `N` is a runtime value: threads past `N` take part in
 * every barrier and write nothing.
 */
class MH_LOTTE_API OceanFftPass {
public:
	OceanFftPass();
	~OceanFftPass();
	OceanFftPass(const OceanFftPass&) = delete;
	OceanFftPass& operator=(const OceanFftPass&) = delete;
	OceanFftPass(OceanFftPass&&) noexcept;
	OceanFftPass& operator=(OceanFftPass&&) noexcept;

	/**
	 * @brief Creates the four pipelines, the intermediate buffers and the output arrays.
	 * @param factory Factory that records every create/destroy command.
	 * @param size Grid side length; a power of two in `[4, 256]`.
	 * @param cascades Cascade layers; `1..4`.
	 * @throws std::invalid_argument When @p size or @p cascades is outside its range.
	 */
	[[nodiscard]] static OceanFftPass create(ResourceFactory& factory,
	std::uint32_t size = 64u, std::uint32_t cascades = 4u);

	/** @brief True when the pipelines and the outputs exist. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief Grid side length. */
	[[nodiscard]] std::uint32_t size() const noexcept { return size_; }
	/** @brief Cascade layers. */
	[[nodiscard]] std::uint32_t cascadeCount() const noexcept { return cascades_; }
	/** @brief The `RGBA32F` displacement array (`cascadeCount()` layers, sampled as `Texture2DArray`). */
	[[nodiscard]] Kld::HandleId displacementTexture() const noexcept
	{
		return displacement_.imageHandle();
	}
	/** @brief The `RG32F` slope array (`cascadeCount()` layers, sampled as `Texture2DArray`). */
	[[nodiscard]] Kld::HandleId slopeTexture() const noexcept { return slopes_.imageHandle(); }
	/** @brief The `R32F` buoyancy target (cascade 0's `displacement.y`). */
	[[nodiscard]] Kld::HandleId buoyancyTarget() const noexcept
	{
		return buoyancy_.imageHandle();
	}
	/** @brief The `R32F` foam array `ocean_foam.comp` diffuses into (`cascadeCount()` layers). */
	[[nodiscard]] Kld::HandleId foamTexture() const noexcept { return foam_.imageHandle(); }
	/**
	 * @brief The complex planes after the two FFT passes, as `ocean_evolve.comp` laid them out.
	 *
	 * `(cascade * 2 + plane) * N * N` `float4` texels, two complex pairs each: the real parts are
	 * the spatial fields `ocean_assemble.comp` reads. Exposed for diagnostics (a readback that
	 * compares the GPU transform against `Elv::Util::fft2D`); the water passes sample the arrays,
	 * not this buffer.
	 */
	[[nodiscard]] Kld::HandleId spectrumBuffer() const noexcept { return spectrum_.id(); }

	/**
	 * @brief Records the six dispatches and the barriers that publish their outputs.
	 * @param commands Command buffer that receives the dispatches (outside any render pass).
	 * @param settings Field settings; `size` and `cascades` must match the pass.
	 * @throws std::logic_error When the pass is invalid.
	 * @throws std::invalid_argument When `settings.size` or `settings.cascades` does not match.
	 */
	void record(CommandBuffer& commands, const OceanSettings& settings);

private:
	/**
	 * @brief One uniform buffer per distinct `OceanFftBlock` a dispatch reads.
	 *
	 * A recorded `UpdateBufferObject` carries the pointer to the uploaded bytes and the backend
	 * reads it at submit time, not at record time. One block mutated before each dispatch would
	 * therefore upload the last dispatch's values to every one of them: the FFT's column pass
	 * would run as a second row pass (and that is exactly what happened before the copies
	 * existed - the cascade arrays held a spectrum transformed along one axis only). Each copy
	 * has its own buffer bound at offset 0: `glBindBufferRange` needs the offset to be a multiple
	 * of `GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT` (16 on llvmpipe, 64 on Mesa hardware, 256 on
	 * NVIDIA), so packing the copies into one buffer would fail on most real drivers.
	 */
	static constexpr std::uint32_t kBlockCount = 5u;
	ResourceFactory* factory_ = nullptr;
	std::uint32_t size_ = 0;
	std::uint32_t cascades_ = 0;
	bool foamPrimed_ = false;
	Lotte::ComputePipeline spectrumPipeline_;
	Lotte::ComputePipeline evolvePipeline_;
	Lotte::ComputePipeline fftPipeline_;
	Lotte::ComputePipeline assemblePipeline_;
	Lotte::ComputePipeline foamPipeline_;
	Buffer initialSpectrum_;
	Buffer spectrum_;
	std::array<Buffer, kBlockCount> blocks_;
	StorageTextureArray displacement_;
	StorageTextureArray slopes_;
	StorageTextureArray foam_;
	StorageTarget buoyancy_;
	std::array<std::shared_ptr<OceanFftBlock>, kBlockCount> blockData_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEOCEAN_HPP
