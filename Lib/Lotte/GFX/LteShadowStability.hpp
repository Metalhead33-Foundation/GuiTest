#ifndef LTESHADOWSTABILITY_HPP
#define LTESHADOWSTABILITY_HPP
/**
 * @file LteShadowStability.hpp
 * @brief The CPU metric seam for the camera-motion shadow stability study
 *        (`docs/graphics/RENDERING_ROADMAP.md` §5.3).
 *
 * The roadmap's rule is that shadow turbulence needs a measured fix, not a guessed one. A capture
 * set is a sequence of display luma frames from a static, translating and rotating camera; this
 * header turns that sequence into the numbers the comparison needs: edge flicker area, temporal
 * coverage range and the mean per-pixel temporal luma range. It contains no renderer state.
 */
#include <Lotte/LotteLib.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Lotte {
namespace Gfx {

/** @brief Thresholds the shadow-stability metric uses to classify a pixel. */
struct ShadowStabilitySettings {
	/// @brief Luma at or below which a pixel counts as shadowed.
	float shadowThreshold = 0.25f;
	/// @brief Spatial luma step that marks one side of a shadow edge.
	float edgeThreshold = 0.08f;
};

/** @brief The metrics measured over one static/translating/rotating capture set. */
struct ShadowStabilityMetrics {
	std::uint32_t width = 0;           ///< Frame width in pixels.
	std::uint32_t height = 0;          ///< Frame height in pixels.
	std::size_t frameCount = 0;        ///< Number of frames measured.
	std::size_t edgeFlickerPixels = 0; ///< Edge pixels whose shadow state toggled over time.
	double edgeFlickerArea = 0.0;      ///< @ref edgeFlickerPixels divided by the frame area.
	double minCoverage = 0.0;          ///< Smallest shadowed fraction over the frame set.
	double maxCoverage = 0.0;          ///< Largest shadowed fraction over the frame set.
	double meanCoverage = 0.0;         ///< Mean shadowed fraction over the frame set.
	double meanTemporalRange = 0.0;    ///< Mean per-pixel `max(luma) - min(luma)` over time.
};

/**
 * @brief Measures shadow coverage and temporal flicker over a sequence of luma frames.
 * @param frames One row-major luma frame per time step; each must hold `width * height` values.
 * @param width Frame width in pixels.
 * @param height Frame height in pixels.
 * @param settings Thresholds used to classify shadow coverage and edges.
 * @return The measured metrics; all zero when the inputs are unusable.
 */
[[nodiscard]] inline ShadowStabilityMetrics measureShadowStability(
	std::span<const std::span<const float>> frames, std::uint32_t width, std::uint32_t height,
	const ShadowStabilitySettings& settings = {}) noexcept
{
	ShadowStabilityMetrics metrics;
	metrics.width = width;
	metrics.height = height;
	metrics.frameCount = frames.size();
	if (frames.empty() || width == 0 || height == 0)
		return metrics;
	const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
	for (const auto frame : frames) {
		if (frame.size() < pixelCount)
			return ShadowStabilityMetrics {};
	}
	const auto shadowed = [&settings](float luma) noexcept {
		return luma <= settings.shadowThreshold;
	};

	double coverageMinimum = 1.0;
	double coverageMaximum = 0.0;
	double coverageSum = 0.0;
	for (const auto frame : frames) {
		std::size_t shadowedCount = 0;
		for (std::size_t pixel = 0; pixel < pixelCount; ++pixel) {
			if (shadowed(frame[pixel]))
				++shadowedCount;
		}
		const double coverage = static_cast<double>(shadowedCount) / static_cast<double>(pixelCount);
		coverageMinimum = std::min(coverageMinimum, coverage);
		coverageMaximum = std::max(coverageMaximum, coverage);
		coverageSum += coverage;
	}
	metrics.minCoverage = coverageMinimum;
	metrics.maxCoverage = coverageMaximum;
	metrics.meanCoverage = coverageSum / static_cast<double>(frames.size());

	double temporalRangeSum = 0.0;
	std::size_t flickerPixels = 0;
	for (std::size_t pixel = 0; pixel < pixelCount; ++pixel) {
		float minimum = frames.front()[pixel];
		float maximum = minimum;
		const bool initialState = shadowed(minimum);
		bool toggled = false;
		for (std::size_t frameIndex = 1; frameIndex < frames.size(); ++frameIndex) {
			const float value = frames[frameIndex][pixel];
			minimum = std::min(minimum, value);
			maximum = std::max(maximum, value);
			if (shadowed(value) != initialState)
				toggled = true;
		}
		temporalRangeSum += static_cast<double>(maximum - minimum);
		if (!toggled)
			continue;
		const std::uint32_t x = static_cast<std::uint32_t>(pixel % width);
		const std::uint32_t y = static_cast<std::uint32_t>(pixel / width);
		bool onEdge = false;
		for (std::size_t frameIndex = 0; frameIndex < frames.size() && !onEdge; ++frameIndex) {
			const auto& frame = frames[frameIndex];
			const float centre = frame[pixel];
			if (x + 1 < width &&
				std::abs(frame[pixel + 1] - centre) > settings.edgeThreshold)
				onEdge = true;
			if (y + 1 < height &&
				std::abs(frame[pixel + width] - centre) > settings.edgeThreshold)
				onEdge = true;
		}
		if (onEdge)
			++flickerPixels;
	}
	metrics.edgeFlickerPixels = flickerPixels;
	metrics.edgeFlickerArea =
		static_cast<double>(flickerPixels) / static_cast<double>(pixelCount);
	metrics.meanTemporalRange = temporalRangeSum / static_cast<double>(pixelCount);
	return metrics;
}

}
}
#endif // LTESHADOWSTABILITY_HPP
