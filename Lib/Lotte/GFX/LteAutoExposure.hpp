#ifndef LTEAUTOEXPOSURE_HPP
#define LTEAUTOEXPOSURE_HPP
/**
 * @file LteAutoExposure.hpp
 * @brief Histogram auto exposure: CPU references and the two compute passes.
 *
 * The log-luminance histogram, the weighted log average and the exponential adaptation follow
 * AcerolaFX's `AcerolaFX_AutoExposure.fx` (MIT, <https://github.com/GarrettGunnell/AcerolaFX>),
 * which cites <https://bruop.github.io/exposure/> and
 * <https://alextardif.com/HistogramLuminance.html> for the method. The calibration is ours: the
 * camera-model `78/(q*S1)*(S2/K)` factors are replaced by one `targetLuminance`/`exposureScale`
 * pair in @ref Lotte::Gfx::exposureForLuminance.
 *
 * The same curve is metered in EV100 (§5.2): @ref Lotte::Gfx::ev100Luminance is `2^(EV100 - 3)`
 * (ISO 100, `K = 12.5`), @ref Lotte::Gfx::ev100ForLuminance inverts it and
 * @ref Lotte::Gfx::exposureForEv100 is the multiplier a camera set to that EV applies. The two
 * agree exactly - `exposureForEv100(ev100ForLuminance(L)) == exposureForLuminance(L)` - so the
 * scene's luminance is in physical units (one renderer radiance unit is one nit, see
 * `Material/LteLighting.hpp`) and the readback exposes the metered EV100 too.
 *
 * The chain contract: @ref Lotte::Gfx::AutoExposurePass::record measures the final pre-bloom HDR
 * colour and writes a 1x1 `RGBA32F` image whose `r` is the adapted luminance and whose `g` is the
 * derived exposure; `ColorGradingPass` multiplies `GradeSettings::exposure` by that derived
 * exposure when an exposure image is bound. The histogram never modifies the scene image.
 *
 * @section lte_auto_exposure_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Rec. 709 luminance | `Elv::Util::rec709Luminance` (`Elvavena/Util/Math/ElvLuminance.hpp`) | a second luma dot product |
 * | temporal adaptation | `Elv::Util::exponentialSmooth` (`Elvavena/Util/Math/ElvMathUtil.hpp`) | a per-frame lerp weight |
 * | grid and bin arithmetic | `Elv::Util::div_ceil` (`Elvavena/Util/Math/ElvMathUtil.hpp`) | a private ceiling division |
 * | previous/current 1x1 state | `PingPong<StorageTarget>` (`GFX/LtePingPong.hpp`) | a second swap flag |
 * | the 1x1 exposure image | `StorageTarget` (`GFX/LteRenderTarget.hpp`) | a second compute-target wrapper |
 * | write visibility | `recordImageBarrier` and `Buffer::barrier` (`OpImageBarrier`/`OpBufferBarrier`) | a private barrier path |
 * | pipelines, sampler, buffers | `ResourceFactory` (`GFX/LteResourceFactory.hpp`) | a second resource cache |
 * | reading the 1x1 state back | `OpReadImage2D` with the callback contract `LteOccluderPass::recordReadback` uses | a second download path |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LtePingPong.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Elvavena/Util/Math/ElvLuminance.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Histogram auto exposure's shape and calibration. */
struct ExposureSettings {
	/// @brief Enables the stage inside `HdrChain`; a standalone pass always records.
	bool enabled = false;
	/// @brief Bottom of the histogram's log2 luminance range: EV100 -4 (`2^-7` nit) by default.
	float minLogLuminance = -7.0f;
	/// @brief Top of the histogram's log2 luminance range: EV100 18 (`2^15` nit) by default.
	///
	/// With one radiance unit per nit (`Material/LteLighting.hpp`) the default range covers a
	/// moonlit interior up to a sunlit white surface; use @ref Lotte::Gfx::ev100HistogramRange to
	/// choose a range in EV instead of in log2 luminance.
	float maxLogLuminance = 15.0f;
	/// @brief Histogram bins; clamped to `[32, 256]` and rounded down to a power of two.
	std::uint32_t bins = 256;
	/// @brief Adaptation time constant in seconds; clamped to a small positive value.
	float tau = 1.0f;
	/// @brief Middle grey the measured luminance should land on.
	float targetLuminance = 0.18f;
	/// @brief Manual multiplier on top of the adaptive exposure.
	float exposureScale = 1.0f;
	/// @brief Tile edge in half-resolution texels; clamped to `[8, 64]`, multiple of 8.
	std::uint32_t tileSize = 16;
};

/** @brief Histogram bin count: @ref ExposureSettings::bins clamped to `[32, 256]`, power of two. */
[[nodiscard]] inline std::uint32_t exposureBinCount(const ExposureSettings& settings) noexcept
{
	const std::uint32_t clamped = std::clamp<std::uint32_t>(settings.bins, 32u, 256u);
	std::uint32_t bins = 32u;
	while (bins * 2u <= clamped) {
		bins *= 2u;
	}
	return bins;
}

/** @brief Tile edge in half-res texels: @ref ExposureSettings::tileSize clamped to `[8, 64]`, multiple of 8. */
[[nodiscard]] inline std::uint32_t exposureTileEdge(const ExposureSettings& settings) noexcept
{
	const std::uint32_t clamped = std::clamp<std::uint32_t>(settings.tileSize, 8u, 64u);
	return (clamped / 8u) * 8u;
}

/** @brief The histogram pass's dispatch grid and tile-buffer shape. */
struct ExposureHistogramShape {
	std::uint32_t bins = 0;       ///< Bins per tile histogram.
	std::uint32_t tileEdge = 0;   ///< Half-resolution texels per tile edge.
	std::uint32_t halfWidth = 0;  ///< Half-resolution image width.
	std::uint32_t halfHeight = 0; ///< Half-resolution image height.
	std::uint32_t tilesX = 0;     ///< Groups along x; one group is one tile.
	std::uint32_t tilesY = 0;     ///< Groups along y.
	/// @brief Number of tile histograms; one 8x8 group writes each.
	[[nodiscard]] std::uint32_t tileCount() const noexcept { return tilesX * tilesY; }
	/// @brief Size of the tile-histogram `uint` buffer in bytes.
	[[nodiscard]] std::uint32_t tileBufferBytes() const noexcept { return tileCount() * bins * 4u; }
};

/**
 * @brief Derives the histogram grid and buffer shape for a source extent.
 * @param width Source width in pixels; @param height Source height in pixels.
 * @param settings Tile size and bin count; the bin count and tile edge are normalised.
 * @return The shape the pass allocates its tile buffer for and dispatches over.
 */
[[nodiscard]] inline ExposureHistogramShape exposureHistogramShape(std::uint16_t width,
		std::uint16_t height, const ExposureSettings& settings) noexcept
{
	ExposureHistogramShape shape;
	shape.bins = exposureBinCount(settings);
	shape.tileEdge = exposureTileEdge(settings);
	shape.halfWidth = (std::uint32_t(width) + 1u) / 2u;
	shape.halfHeight = (std::uint32_t(height) + 1u) / 2u;
	shape.tilesX = shape.halfWidth == 0u ? 0u
		: Elv::Util::div_ceil(shape.halfWidth, shape.tileEdge);
	shape.tilesY = shape.halfHeight == 0u ? 0u
		: Elv::Util::div_ceil(shape.halfHeight, shape.tileEdge);
	return shape;
}

/**
 * @brief Maps one linear HDR colour to its histogram bin.
 * @param rgb Linear radiance.
 * @param settings Log range and bin count.
 * @return `0` for a non-finite or non-positive luminance (the excluded bin), `bins - 1` for a
 *         luminance at or above `maxLogLuminance`, and `1 + floor(v * (bins - 2))` in between.
 *
 * The mapping is the A-FX `1 + (uint)(v * 254)` rule generalised to any bin count: bin 0 is the
 * excluded/underflow bin the weighted average subtracts, the interior bins are `1 .. bins - 2`,
 * and `bins - 1` collects the outliers at or above the top of the range. The interior inverse in
 * @ref weightedLogAverageLuminance is exact for this mapping.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t luminanceBin(const glm::fvec3& rgb,
		const ExposureSettings& settings) noexcept;

/**
 * @brief Builds a histogram over a flat list of HDR colours.
 * @param colours Row-major colours; an empty span produces a zero histogram.
 * @param settings Log range and bin count.
 * @return A histogram of `exposureBinCount(settings)` entries; the sum equals `colours.size()`.
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::uint32_t> buildExposureHistogram(
		std::span<const glm::fvec3> colours, const ExposureSettings& settings);

/**
 * @brief Builds the histogram of a row-major HDR image.
 * @param hdr Row-major colours, `width * height` entries.
 * @param width Image width; @param height Image height.
 * @param settings Log range and bin count.
 * @return A histogram whose sum equals `width * height`; empty for a zero extent or a short span.
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::uint32_t> exposureHistogramForImage(
		std::span<const glm::fvec3> hdr, std::uint32_t width, std::uint32_t height,
		const ExposureSettings& settings);

/**
 * @brief The weighted log-average luminance of a histogram.
 * @param histogram Counts, `bins` entries as @ref luminanceBin produces.
 * @param settings Log range and bin count.
 * @return The exponential of the average log luminance; `0` for an empty histogram or when
 *         every pixel sits in the excluded bin `0`.
 *
 * `(sum(i * count_i) / max(pixels - count_0, 1) - 1) / (bins - 2) * range + minLog`, exponentiated
 * with base 2 - the A-FX histogram average, with bin 0 treated as the excluded bin.
 */
[[nodiscard]] MH_LOTTE_API float weightedLogAverageLuminance(
		std::span<const std::uint32_t> histogram, const ExposureSettings& settings) noexcept;

/**
 * @brief One exponential adaptation step.
 * @param previousLuminance Last frame's adapted luminance.
 * @param newLuminance Luminance measured this frame.
 * @param dtSeconds Elapsed time in seconds; zero or negative leaves the previous value untouched.
 * @param tau Time constant in seconds; clamped to a small positive value.
 * @return `previous + (new - previous) * (1 - exp(-dt / tau))`, floored at `1e-6`.
 *
 * The time-constant form of the A-FX adaptation (`1 - exp(-dt / tau)`): @p tau is the time to
 * cover ~63% of the gap, which is what makes `tau` mean the same thing at 30, 60 and 144 Hz.
 */
[[nodiscard]] MH_LOTTE_API float adaptExposure(float previousLuminance, float newLuminance,
		float dtSeconds, float tau) noexcept;

/**
 * @brief The exposure multiplier that maps @p luminance onto the target middle grey.
 * @param luminance Measured (adapted) luminance.
 * @param settings Target luminance and manual scale.
 * @return `exposureScale * targetLuminance / max(luminance, 1e-6)`.
 *
 * At the default target (`0.18`) and a luminance of `0.18` this is exactly `exposureScale`, so
 * the disabled chain (`GradeSettings::exposure`) and an adapted chain meet at the same value.
 */
[[nodiscard]] MH_LOTTE_API float exposureForLuminance(float luminance,
		const ExposureSettings& settings) noexcept;

/**
 * @brief The scene luminance (nits, cd/m²) an EV100 meter reads: `2^(EV100 - 3)`.
 *
 * ISO 100 reflected-light metering with the ISO 2720 constant `K = 12.5`:
 * `EV100 = log2(L * 100 / K) = log2(L) + 3`, inverted. It is the luminance a camera set to that
 * EV value exposes to middle grey, and the number @ref exposureForEv100 maps.
 */
[[nodiscard]] MH_LOTTE_API float ev100Luminance(float ev100) noexcept;

/**
 * @brief The EV100 that meters @p luminance: `log2(luminance) + 3`.
 * @return `0` for a non-finite or non-positive luminance (the "no reading" value).
 */
[[nodiscard]] MH_LOTTE_API float ev100ForLuminance(float luminance) noexcept;

/**
 * @brief The exposure multiplier a camera set to @p ev100 applies.
 * @param ev100 The exposure value (ISO 100); `exposureScale` is the linear form of compensation.
 * @param settings Target middle grey and the manual scale.
 * @return `exposureForLuminance(ev100Luminance(ev100), settings)`, i.e.
 *         `exposureScale * targetLuminance / 2^(ev100 - 3)`.
 *
 * The fixed-EV camera and the adaptive one are the same curve: for any measured luminance
 * `exposureForEv100(ev100ForLuminance(L), settings) == exposureForLuminance(L, settings)`, which
 * is the identity the adapt dispatch already computes. A manual-EV camera is therefore
 * `GradeSettings::exposure = exposureForEv100(ev100, settings)` with auto exposure off, and a
 * `+1`-stop exposure compensation is `ev100 - 1` (or `exposureScale * 2`).
 */
[[nodiscard]] MH_LOTTE_API float exposureForEv100(float ev100,
		const ExposureSettings& settings) noexcept;

/**
 * @brief Sets the histogram's log2 luminance range from an EV100 range.
 * @param settings The settings to modify.
 * @param minEv100 EV100 of the darkest bin; @param maxEv100 EV100 of the brightest bin.
 * @return The width of the range in stops (`maxEv100 - minEv100`).
 *
 * `ev100Luminance(ev) = 2^(ev - 3)`, so the bin range in log2 luminance is `ev - 3`: the default
 * `[-7, 15]` is EV100 `[-4, 18]`. A photometric scene should say its range in EV, not in nits.
 */
[[nodiscard]] MH_LOTTE_API float ev100HistogramRange(ExposureSettings& settings, float minEv100,
		float maxEv100) noexcept;

/**
 * @brief The 1x1 state an exposure readback delivers: `r` adapted luminance, `g` derived exposure.
 *
 * The twin of the channel contract @ref AutoExposurePass::exposureImage documents, without the
 * GPU: a HUD or an eye-adaptation readout decodes the bytes it read back into these two numbers.
 */
struct ExposureState {
	float luminance = 0.0f; ///< The adapted luminance the adapt dispatch wrote to `r`.
	float exposure = 1.0f;  ///< The derived exposure multiplier it wrote to `g`.
	/// @brief The EV100 @ref luminance meters (`ev100ForLuminance`), the number an EV camera HUD shows.
	float ev100 = 0.0f;
	bool valid = false;     ///< False when the readback was empty or short, or held a non-finite value.
};

/**
 * @brief Decodes the bytes of the 1x1 `RGBA32F` exposure readback into an @ref ExposureState.
 * @param data The readback bytes: `r`, `g`, `b`, `a` as floats, row-major (16 bytes for one pixel).
 * @param size Size of @p data in bytes.
 * @return The state; `valid` is false when @p data is null or shorter than the two floats, or
 *         either of them is not finite, and the state then stays at the neutral `{0, 1}` so a
 *         readout shows "no adaptation" rather than a NaN.
 */
[[nodiscard]] MH_LOTTE_API ExposureState decodeExposureReadback(const void* data,
		std::uint32_t size) noexcept;

/**
 * @brief The histogram auto exposure pass.
 *
 * Owns the tile-histogram `uint` buffer, a ping-pong pair of 1x1 `RGBA32F` state images and the
 * two compute pipelines. One @ref record call dispatches `exposure_histogram.comp` (one 8x8
 * group per tile, a `groupshared uint[256]` histogram per group, 2x2 box-averaged half-resolution
 * samples) and then `exposure_adapt.comp` (one 256-thread group merges the tiles, reduces the
 * weighted log average, adapts it and writes the 1x1 state). An `OpBufferBarrier` orders the tile
 * buffer between the dispatches and an `OpImageBarrier` publishes the state image for the
 * grading pass.
 */
class MH_LOTTE_API AutoExposurePass {
public:
	AutoExposurePass();
	~AutoExposurePass();
	AutoExposurePass(const AutoExposurePass&) = delete;
	AutoExposurePass& operator=(const AutoExposurePass&) = delete;
	AutoExposurePass(AutoExposurePass&&) noexcept;
	AutoExposurePass& operator=(AutoExposurePass&&) noexcept;

	/**
	 * @brief Creates the pipelines, sampler, tile buffer, state pair and uniform blocks.
	 * @param factory Factory that records every create/destroy command.
	 * @param width Source width in pixels; must be non-zero.
	 * @param height Source height in pixels; must be non-zero.
	 * @param settings Log range, bin count, tile size and calibration.
	 * @param conventions Clip-space conventions of the target; the histogram is orientation
	 *        invariant, the parameter keeps the pass signatures uniform.
	 * @throws std::invalid_argument When an extent is zero.
	 */
	[[nodiscard]] static AutoExposurePass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const ExposureSettings& settings = {},
			ClipSpaceConventions conventions = {});

	/** @brief True when both pipelines, the tile buffer and both state images exist. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief The settings the pass was created with. */
	[[nodiscard]] const ExposureSettings& settings() const noexcept { return settings_; }
	/** @brief The normalised histogram grid and buffer shape. */
	[[nodiscard]] const ExposureHistogramShape& shape() const noexcept { return shape_; }
	/**
	 * @brief The 1x1 `RGBA32F` image holding the latest state.
	 *
	 * `r` is the adapted luminance, `g` the derived exposure multiplier. It is a storage image
	 * while the adapt dispatch writes it and is bound as a sampled texture by the grading pass.
	 */
	[[nodiscard]] Kld::HandleId exposureImage() const noexcept
	{
		return exposure_.read().imageHandle();
	}
	/** @brief The tile-histogram storage buffer handle (for diagnostics and tests). */
	[[nodiscard]] Kld::HandleId histogramBuffer() const noexcept { return tileHistograms_.id(); }
	/** @brief Dispatches one @ref record call records (histogram, then adapt). */
	[[nodiscard]] static constexpr std::uint32_t dispatchCount() noexcept { return 2; }

	/** @brief Seeds the next @ref record from the measured luminance instead of the history. */
	void resetHistory() noexcept { resetPending_ = true; }

	/**
	 * @brief Records the histogram and adapt dispatches.
	 * @param sourceImage Linear HDR scene colour image.
	 * @param deltaSeconds Frame time in seconds; `0` freezes a non-reset adaptation.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId sourceImage, float deltaSeconds);

	/**
	 * @brief Records the readback of the 1x1 state the last @ref record wrote.
	 * @param commands Command buffer to append the `OpReadImage2D` to.
	 * @param callback Receives the `RGBA32F` pixel bytes (16 bytes, one row); decode them with
	 *        @ref decodeExposureReadback.
	 * @param userData Passed through to @p callback unchanged.
	 *
	 * Call it after @ref record in the same frame: @ref exposureImage is then the state image the
	 * adapt dispatch wrote, which is what a HUD/eye-adaptation readout wants. A null callback or
	 * an invalid pass records nothing.
	 */
	void recordReadback(CommandBuffer& commands, Kld::ImageReadbackCallback callback,
			void* userData) const;

private:
	struct HistogramUniforms;
	struct AdaptUniforms;
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline histogramPipeline_;
	Lotte::ComputePipeline adaptPipeline_;
	Sampler sampler_;
	Buffer tileHistograms_;
	PingPong<StorageTarget> exposure_;
	Buffer histogramUniforms_;
	Buffer adaptUniforms_;
	std::shared_ptr<HistogramUniforms> histogramData_;
	std::shared_ptr<AdaptUniforms> adaptData_;
	ExposureSettings settings_ {};
	ExposureHistogramShape shape_ {};
	ClipSpaceConventions conventions_;
	bool resetPending_ = true;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEAUTOEXPOSURE_HPP
