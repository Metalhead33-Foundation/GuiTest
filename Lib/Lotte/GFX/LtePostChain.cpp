#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvLuminance.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

#include "LteSmaaTableData.inc"

/// @brief Weight of the current level in the combine walk; the accumulator takes `1 - this`.
constexpr float kCombineWeight = 0.5f;

/// @brief Rec. 709 luma of a colour; the quantity both the bright pass and the AA edge test use.
float luminance(const glm::fvec3& colour) noexcept
{
	return Elv::Util::rec709Luminance(colour);
}

/// @brief Bilinear fetch with the clamped edge rule, through the tree's one sampler.
glm::fvec3 sampleBilinear(const std::vector<glm::fvec3>& texels, std::uint32_t width,
						  std::uint32_t height, float x, float y) noexcept
{
	return Elv::Util::bilinearSample(std::span<const glm::fvec3>(texels), width, height, x, y);
}

/// @brief Area average of @p source into a @p targetWidth x @p targetHeight image.
///
/// Four bilinear taps at the corners of each target texel's footprint. For the exact 2:1 step the
/// levels use, those taps are the four source texel centres under the target pixel, so this *is*
/// the 2x2 box average the shader's four corner taps compute - the same integral-preserving
/// filter, which is the property `[bloom]` asserts.
std::vector<glm::fvec3> areaAverage(const std::vector<glm::fvec3>& source, std::uint32_t sourceWidth,
									std::uint32_t sourceHeight, std::uint32_t targetWidth,
									std::uint32_t targetHeight)
{
	std::vector<glm::fvec3> result(std::size_t(targetWidth) * targetHeight);
	const float scaleX = float(sourceWidth) / float(targetWidth);
	const float scaleY = float(sourceHeight) / float(targetHeight);
	for (std::uint32_t y = 0; y < targetHeight; ++y) {
		const float y0 = float(y) * scaleY;
		const float y1 = std::max(y0, float(y + 1) * scaleY - 1.0f);
		for (std::uint32_t x = 0; x < targetWidth; ++x) {
			const float x0 = float(x) * scaleX;
			const float x1 = std::max(x0, float(x + 1) * scaleX - 1.0f);
			result[std::size_t(y) * targetWidth + x] =
				(sampleBilinear(source, sourceWidth, sourceHeight, x0, y0) +
				 sampleBilinear(source, sourceWidth, sourceHeight, x1, y0) +
				 sampleBilinear(source, sourceWidth, sourceHeight, x0, y1) +
				 sampleBilinear(source, sourceWidth, sourceHeight, x1, y1)) *
				0.25f;
		}
	}
	return result;
}

/// @brief Normalised-tent upsample: bilinear at the target pixel centres, which sums to the source.
std::vector<glm::fvec3> tentUpsample(const std::vector<glm::fvec3>& source, std::uint32_t sourceWidth,
									 std::uint32_t sourceHeight, std::uint32_t targetWidth,
									 std::uint32_t targetHeight)
{
	std::vector<glm::fvec3> result(std::size_t(targetWidth) * targetHeight);
	const float scaleX = float(sourceWidth) / float(targetWidth);
	const float scaleY = float(sourceHeight) / float(targetHeight);
	for (std::uint32_t y = 0; y < targetHeight; ++y) {
		const float v = (float(y) + 0.5f) * scaleY - 0.5f;
		for (std::uint32_t x = 0; x < targetWidth; ++x) {
			const float u = (float(x) + 0.5f) * scaleX - 0.5f;
			result[std::size_t(y) * targetWidth + x] =
				sampleBilinear(source, sourceWidth, sourceHeight, u, v);
		}
	}
	return result;
}

/// @brief Half of @p value, floored at 1 - a level is never empty.
std::uint16_t halve(std::uint16_t value) noexcept
{
	return std::max<std::uint16_t>(1, value / 2);
}

} // namespace

glm::fvec3 bloomPrefilter(const glm::fvec3& hdr, const BloomSettings& settings,
		float exposure) noexcept
{
	// The threshold is in exposed (display-referred) units: the test reads `hdr * exposure`,
	// and only the dimensionless contribution ratio reaches the result, so the returned colour
	// stays in scene radiance units and the effective scene-radiance threshold is
	// `threshold / exposure`.
	const glm::fvec3 colour = glm::max(hdr, glm::fvec3(0.0f));
	const glm::fvec3 exposed = colour * std::max(exposure, 0.0f);
	// The physical variant divides by the luminance-weighted exponent so a very bright
	// source does not dominate the bloom by its raw value; the default keeps the classic
	// thresholded soft-knee contract pinned by `[bloom]`.
	if (settings.physical) {
		const float brightness = std::max({ exposed.x, exposed.y, exposed.z });
		if (brightness <= settings.threshold) return glm::fvec3(0.0f);
		const float knee = std::max(settings.softKnee, 0.0f);
		float contribution = brightness - settings.threshold;
		if (knee > 0.0f) {
			float soft = std::clamp(brightness - settings.threshold + knee,
						0.0f, 2.0f * knee);
			soft = soft * soft / (4.0f * knee + 1e-5f);
			contribution = std::max(soft, contribution);
		}
		const float luma = std::max(Elv::Util::rec709Luminance(exposed), 1e-4f);
		return colour * (contribution / brightness / std::sqrt(luma));
	}
	const float brightness = std::max(exposed.r, std::max(exposed.g, exposed.b));
	if (brightness <= settings.threshold) {
		// Exactly zero, not "nearly": the test that pins the curve reads this boundary.
		return glm::fvec3(0.0f);
	}
	const float knee = std::max(settings.softKnee, 0.0f);
	float contribution = brightness - settings.threshold;
	if (knee > 0.0f) {
		// The quadratic knee: the contribution ramps from 0 at the threshold to the hard cut's
		// value at `threshold + knee`, and the wider of the two wins.
		float soft = brightness - settings.threshold + knee;
		soft = std::clamp(soft, 0.0f, 2.0f * knee);
		soft = soft * soft / (4.0f * knee + 1e-5f);
		contribution = std::max(soft, contribution);
	}
	return colour * (contribution / brightness);
}

BloomPyramid BloomPyramid::build(std::span<const glm::fvec3> hdr, std::uint32_t width,
								 std::uint32_t height, const BloomSettings& settings, float exposure)
{
	BloomPyramid pyramid;
	if (width == 0 || height == 0 || hdr.size() < std::size_t(width) * height) {
		return pyramid;
	}
	pyramid.settings_ = settings;
	pyramid.width_ = width;
	pyramid.height_ = height;

	// The bright pass runs at the source resolution, then level 0's 2x2 average folds it down - the
	// same two steps the GPU takes (one prefilter fragment per half-res pixel).
	std::vector<glm::fvec3> bright(std::size_t(width) * height);
	for (std::size_t texel = 0; texel < bright.size(); ++texel) {
		bright[texel] = bloomPrefilter(hdr[texel], settings, exposure);
	}

	const std::uint32_t levels = std::clamp<std::uint32_t>(
		settings.mipCount, 1u, static_cast<std::uint32_t>(BloomSettings::MaximumLevels));
	Level first;
	first.width = std::max(1u, width / 2);
	first.height = std::max(1u, height / 2);
	first.texels = areaAverage(bright, width, height, first.width, first.height);
	pyramid.levels_.push_back(std::move(first));

	while (pyramid.levels_.size() < levels) {
		const Level& previous = pyramid.levels_.back();
		if (previous.width <= 1 && previous.height <= 1) {
			break;
		}
		Level next;
		next.width = std::max(1u, previous.width / 2);
		next.height = std::max(1u, previous.height / 2);
		next.texels = areaAverage(previous.texels, previous.width, previous.height, next.width,
								  next.height);
		pyramid.levels_.push_back(std::move(next));
	}
	return pyramid;
}

std::uint32_t BloomPyramid::levelWidth(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? levels_[level].width : 0;
}

std::uint32_t BloomPyramid::levelHeight(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? levels_[level].height : 0;
}

std::span<const glm::fvec3> BloomPyramid::level(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? std::span<const glm::fvec3>(levels_[level].texels)
								  : std::span<const glm::fvec3>();
}


std::vector<glm::fvec3> BloomPyramid::composite() const
{
	if (levels_.empty()) {
		return {};
	}
	// The topmost level is already the most blurred image, so the accumulator starts there and each
	// step below mixes its own level with the upsampled accumulator: a convex pair, which is what
	// keeps the integral equal to the bright pass's for any level count.
	std::vector<glm::fvec3> accumulator = levels_.back().texels;
	std::uint32_t accumulatorWidth = levels_.back().width;
	std::uint32_t accumulatorHeight = levels_.back().height;
	for (std::size_t index = levels_.size() - 1; index-- > 0;) {
		const Level& current = levels_[index];
		const std::vector<glm::fvec3> upsampled = tentUpsample(
			accumulator, accumulatorWidth, accumulatorHeight, current.width, current.height);
		std::vector<glm::fvec3> combined(current.texels.size());
		for (std::size_t texel = 0; texel < combined.size(); ++texel) {
			combined[texel] = current.texels[texel] * (1.0f - kCombineWeight) +
							  upsampled[texel] * kCombineWeight;
		}
		accumulator = std::move(combined);
		accumulatorWidth = current.width;
		accumulatorHeight = current.height;
	}
	return tentUpsample(accumulator, accumulatorWidth, accumulatorHeight, width_, height_);
}

std::vector<glm::fvec3> BloomPyramid::gradedComposite() const
{
	std::vector<glm::fvec3> result = composite();
	// Intensity and tint are applied *after* the chain, so they cannot change the energy the level
	// count is supposed to preserve - only its scale.
	const glm::fvec3 scale = settings_.tint * settings_.intensity;
	for (glm::fvec3& texel : result) {
		texel *= scale;
	}
	return result;
}

float BloomPyramid::energy() const
{
	const std::vector<glm::fvec3> result = composite();
	float total = 0.0f;
	for (const glm::fvec3& texel : result) {
		total += luminance(texel);
	}
	return total;
}

namespace {

constexpr float kSmaaAreaMaxDistance = 16.0f;
constexpr float kSmaaAreaMaxDistanceDiag = 20.0f;
constexpr float kSmaaAreaPixelX = 1.0f / 160.0f;
constexpr float kSmaaAreaPixelY = 1.0f / 560.0f;
constexpr float kSmaaAreaSubtexSize = 1.0f / 7.0f;
constexpr float kSmaaSearchSizeX = 66.0f;
constexpr float kSmaaSearchSizeY = 33.0f;
constexpr float kSmaaSearchPackedX = 64.0f;
constexpr float kSmaaSearchPackedY = 16.0f;

const std::vector<glm::fvec2>& smaaAreaGrid()
{
	static const std::vector<glm::fvec2> grid = [] {
		std::vector<glm::fvec2> result(std::size_t(SmaaAreaTexWidth) * SmaaAreaTexHeight);
		for (std::size_t i = 0; i < result.size(); ++i) {
			result[i] = glm::fvec2(kSmaaAreaTexBytes[i * 2u + 0u] / 255.0f,
								 kSmaaAreaTexBytes[i * 2u + 1u] / 255.0f);
		}
		return result;
	}();
	return grid;
}

const std::vector<float>& smaaSearchGrid()
{
	static const std::vector<float> grid = [] {
		std::vector<float> result(std::size_t(SmaaSearchTexWidth) * SmaaSearchTexHeight);
		for (std::size_t i = 0; i < result.size(); ++i) {
			result[i] = kSmaaSearchTexBytes[i] / 255.0f;
		}
		return result;
	}();
	return grid;
}

template <typename T>
T smaaSampleGrid(const std::vector<T>& grid, std::uint32_t width,
						 std::uint32_t height, glm::fvec2 uv)
{
	return Elv::Util::bilinearSample(std::span<const T>(grid), width, height,
							 uv.x * float(width) - 0.5f,
							 uv.y * float(height) - 0.5f);
}

float smaaSampleSearch(glm::fvec2 uv)
{
	const std::vector<float>& grid = smaaSearchGrid();
	return Elv::Util::bilinearSample(std::span<const float>(grid), SmaaSearchTexWidth,
					  SmaaSearchTexHeight, uv.x * float(SmaaSearchTexWidth) - 0.5f,
					  uv.y * float(SmaaSearchTexHeight) - 0.5f);
}

/// @brief The full CPU SMAA 1x pass state: source, edges and blending weights.
struct SmaaCpuResolve {
	SmaaCpuResolve(std::span<const glm::fvec3> ldr, std::uint32_t width, std::uint32_t height,
				   const SmaaSettings& settings)
		: width_(width), height_(height), settings_(settings),
		  texel_(1.0f / float(width), 1.0f / float(height)),
		  colours_(ldr.begin(), ldr.begin() + std::ptrdiff_t(std::size_t(width) * height)),
		  lumas_(std::size_t(width) * height)
	{
		for (std::size_t i = 0; i < lumas_.size(); ++i) lumas_[i] = luminance(colours_[i]);
		edges_.resize(std::size_t(width) * height);
		weights_.resize(std::size_t(width) * height);
	}

	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	SmaaSettings settings_ {};
	glm::fvec2 texel_ { 1.0f, 1.0f };
	std::vector<glm::fvec3> colours_;
	std::vector<float> lumas_;
	std::vector<glm::fvec2> edges_;
	std::vector<glm::fvec4> weights_;

	glm::fvec3 colourAt(glm::fvec2 uv) const
	{
		return Elv::Util::bilinearSample(std::span<const glm::fvec3>(colours_), width_, height_,
						 uv.x * float(width_) - 0.5f,
						 uv.y * float(height_) - 0.5f);
	}
	float lumaAt(int x, int y) const
	{
		const int cx = std::clamp(x, 0, int(width_) - 1);
		const int cy = std::clamp(y, 0, int(height_) - 1);
		return lumas_[std::size_t(cy) * width_ + std::size_t(cx)];
	}
	glm::fvec2 edgesAt(glm::fvec2 uv) const
	{
		return smaaSampleGrid(edges_, width_, height_, uv);
	}
	glm::fvec2 edgesOffset(glm::fvec2 uv, int ox, int oy) const
	{
		return edgesAt(uv + glm::fvec2(float(ox), float(oy)) * texel_);
	}
	glm::fvec4 weightsAt(glm::fvec2 uv) const
	{
		return smaaSampleGrid(weights_, width_, height_, uv);
	}

	static glm::fvec2 decodeDiag(glm::fvec2 e)
	{
		e.x = e.x * std::abs(5.0f * e.x - 5.0f * 0.75f);
		e.y = e.y * std::abs(5.0f * e.y - 5.0f * 0.75f);
		return glm::round(e);
	}
	static glm::fvec4 decodeDiag(glm::fvec4 e)
	{
		e.r = e.r * std::abs(5.0f * e.r - 5.0f * 0.75f);
		e.b = e.b * std::abs(5.0f * e.b - 5.0f * 0.75f);
		return glm::round(e);
	}
	static float stepValue(float edge, float value) noexcept { return value >= edge ? 1.0f : 0.0f; }

	void buildEdges()
	{
		const float threshold = settings_.threshold;
		const float adaptation = settings_.localContrastAdaptationFactor;
		for (std::uint32_t y = 0; y < height_; ++y) {
			for (std::uint32_t x = 0; x < width_; ++x) {
				const float l = lumaAt(int(x), int(y));
				const float lLeft = lumaAt(int(x) - 1, int(y));
				const float lTop = lumaAt(int(x), int(y) - 1);
				glm::fvec2 edges(stepValue(threshold, std::abs(l - lLeft)),
						 stepValue(threshold, std::abs(l - lTop)));
				if (edges.x + edges.y == 0.0f) {
					edges_[std::size_t(y) * width_ + x] = glm::fvec2(0.0f);
					continue;
				}
				const float lRight = lumaAt(int(x) + 1, int(y));
				const float lBottom = lumaAt(int(x), int(y) + 1);
				glm::fvec2 deltaA(std::abs(l - lLeft), std::abs(l - lTop));
				glm::fvec2 deltaB(std::abs(l - lRight), std::abs(l - lBottom));
				glm::fvec2 maxDelta = glm::max(deltaA, deltaB);
				const float lLeftLeft = lumaAt(int(x) - 2, int(y));
				const float lTopTop = lumaAt(int(x), int(y) - 2);
				deltaB = glm::fvec2(std::abs(lLeft - lLeftLeft), std::abs(lTop - lTopTop));
				maxDelta = glm::max(maxDelta, deltaB);
				const float finalDelta = std::max(maxDelta.x, maxDelta.y);
				edges.x *= adaptation * deltaA.x >= finalDelta ? 1.0f : 0.0f;
				edges.y *= adaptation * deltaA.y >= finalDelta ? 1.0f : 0.0f;
				edges_[std::size_t(y) * width_ + x] = edges;
			}
		}
	}

	glm::fvec2 areaAt(glm::fvec2 tc) const
	{
		return smaaSampleGrid(smaaAreaGrid(), SmaaAreaTexWidth, SmaaAreaTexHeight, tc);
	}
	float searchAt(glm::fvec2 tc) const { return smaaSampleSearch(tc); }

	glm::fvec2 area(const glm::fvec2& dist, float e1, float e2, float offset) const
	{
		glm::fvec2 tc(kSmaaAreaMaxDistance * std::round(4.0f * e1) + dist.x,
			      kSmaaAreaMaxDistance * std::round(4.0f * e2) + dist.y);
		tc = glm::fvec2(kSmaaAreaPixelX, kSmaaAreaPixelY) * tc +
		     glm::fvec2(0.5f * kSmaaAreaPixelX, 0.5f * kSmaaAreaPixelY);
		tc.y = kSmaaAreaSubtexSize * offset + tc.y;
		return areaAt(tc);
	}
	glm::fvec2 areaDiag(const glm::fvec2& dist, const glm::fvec2& e, float offset) const
	{
		glm::fvec2 tc = glm::fvec2(kSmaaAreaMaxDistanceDiag, kSmaaAreaMaxDistanceDiag) * e + dist;
		tc = glm::fvec2(kSmaaAreaPixelX, kSmaaAreaPixelY) * tc +
		     glm::fvec2(0.5f * kSmaaAreaPixelX, 0.5f * kSmaaAreaPixelY);
		tc.x += 0.5f;
		tc.y += kSmaaAreaSubtexSize * offset;
		return areaAt(tc);
	}
	float searchLength(glm::fvec2 e, float offset) const
	{
		glm::fvec2 scale(kSmaaSearchSizeX * 0.5f, -kSmaaSearchSizeY);
		glm::fvec2 bias(kSmaaSearchSizeX * offset, kSmaaSearchSizeY);
		scale += glm::fvec2(-1.0f, 1.0f);
		bias += glm::fvec2(0.5f, -0.5f);
		scale /= glm::fvec2(kSmaaSearchPackedX, kSmaaSearchPackedY);
		bias /= glm::fvec2(kSmaaSearchPackedX, kSmaaSearchPackedY);
		return searchAt(scale * e + bias);
	}

	glm::fvec2 searchDiag1(glm::fvec2 uv, glm::fvec2 dir, glm::fvec2& e) const
	{
		glm::vec4 coord(uv.x, uv.y, -1.0f, 1.0f);
		const glm::fvec3 stepSize(texel_.x, texel_.y, 1.0f);
		const float limit = float(std::clamp<std::uint32_t>(settings_.maxSearchStepsDiagonal, 1u, 16u) - 1u);
		while (coord.z < limit && coord.w > 0.9f) {
			coord.x += stepSize.x * dir.x;
			coord.y += stepSize.y * dir.y;
			coord.z += 1.0f;
			e = edgesAt(glm::fvec2(coord.x, coord.y));
			coord.w = (e.x + e.y) * 0.5f;
		}
		return glm::fvec2(coord.z, coord.w);
	}
	glm::fvec2 searchDiag2(glm::fvec2 uv, glm::fvec2 dir, glm::fvec2& e) const
	{
		glm::vec4 coord(uv.x + 0.25f * texel_.x, uv.y, -1.0f, 1.0f);
		const glm::fvec3 stepSize(texel_.x, texel_.y, 1.0f);
		const float limit = float(std::clamp<std::uint32_t>(settings_.maxSearchStepsDiagonal, 1u, 16u) - 1u);
		while (coord.z < limit && coord.w > 0.9f) {
			coord.x += stepSize.x * dir.x;
			coord.y += stepSize.y * dir.y;
			coord.z += 1.0f;
			e = decodeDiag(edgesAt(glm::fvec2(coord.x, coord.y)));
			coord.w = (e.x + e.y) * 0.5f;
		}
		return glm::fvec2(coord.z, coord.w);
	}

	glm::fvec2 calculateDiagWeights(glm::fvec2 uv, glm::fvec2 e) const
	{
		glm::fvec2 weights(0.0f);
		glm::vec4 d;
		glm::fvec2 ending;
		if (e.x > 0.0f) {
			const glm::fvec2 found = searchDiag1(uv, glm::fvec2(-1.0f, 1.0f), ending);
			d.x = found.x;
			d.z = found.y;
			d.x += ending.y > 0.9f ? 1.0f : 0.0f;
		} else {
			d.x = d.z = 0.0f;
		}
		const glm::fvec2 found = searchDiag1(uv, glm::fvec2(1.0f, -1.0f), ending);
		d.y = found.x;
		d.w = found.y;
		if (d.x + d.y > 2.0f) {
			const glm::fvec4 coords(-d.x + 0.25f, d.x, d.y, -d.y - 0.25f);
			const glm::fvec2 p0 = uv + glm::fvec2(coords.x * texel_.x, coords.y * texel_.y);
			const glm::fvec2 p1 = uv + glm::fvec2(coords.z * texel_.x, coords.w * texel_.y);
			glm::fvec4 c;
			const glm::fvec2 cxy = edgesOffset(p0, -1, 0);
			const glm::fvec2 czw = edgesOffset(p1, 1, 0);
			c.x = cxy.x;
			c.y = cxy.y;
			c.z = czw.x;
			c.w = czw.y;
			const glm::fvec4 decoded = decodeDiag(c);
			c = glm::fvec4(decoded.y, decoded.x, decoded.w, decoded.z);
			glm::fvec2 cc(2.0f * c.x + c.y, 2.0f * c.z + c.w);
			if (d.z >= 0.9f) cc.x = 0.0f;
			if (d.w >= 0.9f) cc.y = 0.0f;
			weights += areaDiag(glm::fvec2(d.x, d.y), cc, 0.0f);
		}

		const glm::fvec2 found2 = searchDiag2(uv, glm::fvec2(-1.0f, -1.0f), ending);
		d.x = found2.x;
		d.z = found2.y;
		if (edgesOffset(uv, 1, 0).x > 0.0f) {
			const glm::fvec2 found3 = searchDiag2(uv, glm::fvec2(1.0f, 1.0f), ending);
			d.y = found3.x;
			d.w = found3.y;
			d.y += ending.y > 0.9f ? 1.0f : 0.0f;
		} else {
			d.y = d.w = 0.0f;
		}
		if (d.x + d.y > 2.0f) {
			const glm::fvec4 coords(-d.x, -d.x, d.y, d.y);
			const glm::fvec2 p0 = uv + glm::fvec2(coords.x * texel_.x, coords.y * texel_.y);
			const glm::fvec2 p1 = uv + glm::fvec2(coords.z * texel_.x, coords.w * texel_.y);
			glm::fvec4 c;
			c.x = edgesOffset(p0, -1, 0).y;
			c.y = edgesOffset(p0, 0, -1).x;
			c.z = edgesOffset(p1, 1, 0).y;
			c.w = edgesOffset(p1, 1, 0).x;
			glm::fvec2 cc(2.0f * c.x + c.y, 2.0f * c.z + c.w);
			if (d.z >= 0.9f) cc.x = 0.0f;
			if (d.w >= 0.9f) cc.y = 0.0f;
			const glm::fvec2 diagonal = areaDiag(glm::fvec2(d.x, d.y), cc, 0.0f);
			weights += glm::fvec2(diagonal.y, diagonal.x);
		}
		return weights;
	}

	float searchXLeft(glm::fvec2 uv, float end) const
	{
		glm::fvec2 e(0.0f, 1.0f);
		while (uv.x > end && e.y > 0.8281f && e.x == 0.0f) {
			e = edgesAt(uv);
			uv.x -= 2.0f * texel_.x;
		}
		const float offset = -(255.0f / 127.0f) * searchLength(e, 0.0f) + 3.25f;
		return texel_.x * offset + uv.x;
	}
	float searchXRight(glm::fvec2 uv, float end) const
	{
		glm::fvec2 e(0.0f, 1.0f);
		while (uv.x < end && e.y > 0.8281f && e.x == 0.0f) {
			e = edgesAt(uv);
			uv.x += 2.0f * texel_.x;
		}
		const float offset = -(255.0f / 127.0f) * searchLength(e, 0.5f) + 3.25f;
		return -texel_.x * offset + uv.x;
	}
	float searchYUp(glm::fvec2 uv, float end) const
	{
		glm::fvec2 e(1.0f, 0.0f);
		while (uv.y > end && e.x > 0.8281f && e.y == 0.0f) {
			e = edgesAt(uv);
			uv.y -= 2.0f * texel_.y;
		}
		const float offset = -(255.0f / 127.0f) * searchLength(glm::fvec2(e.y, e.x), 0.0f) + 3.25f;
		return texel_.y * offset + uv.y;
	}
	float searchYDown(glm::fvec2 uv, float end) const
	{
		glm::fvec2 e(1.0f, 0.0f);
		while (uv.y < end && e.x > 0.8281f && e.y == 0.0f) {
			e = edgesAt(uv);
			uv.y += 2.0f * texel_.y;
		}
		const float offset = -(255.0f / 127.0f) * searchLength(glm::fvec2(e.y, e.x), 0.5f) + 3.25f;
		return -texel_.y * offset + uv.y;
	}

	glm::fvec2 stepVector(glm::fvec2 edge, glm::fvec2 value) const
	{
		return glm::fvec2(value.x >= edge.x ? 1.0f : 0.0f, value.y >= edge.y ? 1.0f : 0.0f);
	}
	void horizontalCorner(glm::fvec2& weights, glm::fvec4 texcoord, glm::fvec2 d) const
	{
		const glm::fvec2 leftRight = stepVector(glm::fvec2(d.x, d.y), glm::fvec2(d.y, d.x));
		glm::fvec2 rounding = (1.0f - settings_.cornerRounding / 100.0f) * leftRight;
		const float sum = leftRight.x + leftRight.y;
		rounding /= sum > 0.0f ? sum : 1.0f;
		glm::fvec2 factor(1.0f);
		factor.x -= rounding.x * edgesOffset(glm::fvec2(texcoord.x, texcoord.y), 0, 1).x;
		factor.x -= rounding.y * edgesOffset(glm::fvec2(texcoord.z, texcoord.w), 1, 1).x;
		factor.y -= rounding.x * edgesOffset(glm::fvec2(texcoord.x, texcoord.y), 0, -2).x;
		factor.y -= rounding.y * edgesOffset(glm::fvec2(texcoord.z, texcoord.w), 1, -2).x;
		weights *= glm::clamp(factor, glm::fvec2(0.0f), glm::fvec2(1.0f));
	}
	void verticalCorner(glm::fvec2& weights, glm::fvec4 texcoord, glm::fvec2 d) const
	{
		const glm::fvec2 leftRight = stepVector(glm::fvec2(d.x, d.y), glm::fvec2(d.y, d.x));
		glm::fvec2 rounding = (1.0f - settings_.cornerRounding / 100.0f) * leftRight;
		const float sum = leftRight.x + leftRight.y;
		rounding /= sum > 0.0f ? sum : 1.0f;
		glm::fvec2 factor(1.0f);
		factor.x -= rounding.x * edgesOffset(glm::fvec2(texcoord.x, texcoord.y), 1, 0).y;
		factor.x -= rounding.y * edgesOffset(glm::fvec2(texcoord.z, texcoord.w), 1, 1).y;
		factor.y -= rounding.x * edgesOffset(glm::fvec2(texcoord.x, texcoord.y), -2, 0).y;
		factor.y -= rounding.y * edgesOffset(glm::fvec2(texcoord.z, texcoord.w), -2, 1).y;
		weights *= glm::clamp(factor, glm::fvec2(0.0f), glm::fvec2(1.0f));
	}
	glm::fvec4 weightsPixel(std::uint32_t x, std::uint32_t y) const
	{
		const glm::fvec2 uv((float(x) + 0.5f) * texel_.x, (float(y) + 0.5f) * texel_.y);
		const glm::fvec2 pixcoord(float(x) + 0.5f, float(y) + 0.5f);
		const glm::fvec4 texel4(texel_.x, texel_.y, texel_.x, texel_.y);
		const glm::fvec4 offset0 = glm::fvec4(uv.x, uv.y, uv.x, uv.y) +
			glm::fvec4(-0.25f, -0.125f, 1.25f, -0.125f) * texel4;
		const glm::fvec4 offset1 = glm::fvec4(uv.x, uv.y, uv.x, uv.y) +
			glm::fvec4(-0.125f, -0.25f, -0.125f, 1.25f) * texel4;
		const float searchSteps = float(std::clamp<std::uint32_t>(settings_.maxSearchSteps, 1u, 32u));
		const glm::fvec4 offset2(offset0.x - 2.0f * searchSteps * texel_.x,
					 offset0.z + 2.0f * searchSteps * texel_.x,
					 offset1.y - 2.0f * searchSteps * texel_.y,
					 offset1.w + 2.0f * searchSteps * texel_.y);

		glm::fvec4 weights(0.0f);
		glm::fvec2 e = edgesAt(uv);
		if (e.y > 0.0f) {
			const glm::fvec2 diag = calculateDiagWeights(uv, e);
			weights.x = diag.x;
			weights.y = diag.y;
			if (weights.x == -weights.y) {
				glm::fvec2 d;
				glm::vec3 coords;
				coords.x = searchXLeft(glm::fvec2(offset0.x, offset0.y), offset2.x);
				coords.y = offset1.y;
				d.x = coords.x;
				const float e1 = edgesAt(glm::fvec2(coords.x, coords.y)).x;
				coords.z = searchXRight(glm::fvec2(offset0.z, offset0.w), offset2.y);
				d.y = coords.z;
				d = glm::abs(glm::round(glm::fvec2(float(width_), float(width_)) * d -
							glm::fvec2(pixcoord.x)));
				const glm::fvec2 sqrtD = glm::sqrt(d);
				const float e2 = edgesOffset(glm::fvec2(coords.z, coords.y), 1, 0).x;
				const glm::fvec2 areas = area(sqrtD, e1, e2, 0.0f);
				weights.x = areas.x;
				weights.y = areas.y;
				coords.y = uv.y;
				glm::fvec2 rg(weights.x, weights.y);
				horizontalCorner(rg, glm::fvec4(coords.x, coords.y, coords.z, coords.y), d);
				weights.x = rg.x;
				weights.y = rg.y;
			} else {
				e.x = 0.0f;
			}
		}
		if (e.x > 0.0f) {
			glm::fvec2 d;
			glm::vec3 coords;
			coords.y = searchYUp(glm::fvec2(offset1.x, offset1.y), offset2.z);
			coords.x = offset0.x;
			d.x = coords.y;
			const float e1 = edgesAt(glm::fvec2(coords.x, coords.y)).y;
			coords.z = searchYDown(glm::fvec2(offset1.z, offset1.w), offset2.w);
			d.y = coords.z;
			d = glm::abs(glm::round(glm::fvec2(float(height_), float(height_)) * d -
						glm::fvec2(pixcoord.y)));
			const glm::fvec2 sqrtD = glm::sqrt(d);
			const float e2 = edgesOffset(glm::fvec2(coords.x, coords.z), 0, 1).y;
			const glm::fvec2 ba = area(sqrtD, e1, e2, 0.0f);
			weights.z = ba.x;
			weights.w = ba.y;
			coords.x = uv.x;
			glm::fvec2 baFixed(weights.z, weights.w);
			verticalCorner(baFixed, glm::fvec4(coords.x, coords.y, coords.x, coords.z), d);
			weights.z = baFixed.x;
			weights.w = baFixed.y;
		}
		return glm::clamp(weights, glm::fvec4(0.0f), glm::fvec4(1.0f));
	}

	glm::fvec3 blendPixel(std::uint32_t x, std::uint32_t y) const
	{
		const glm::fvec2 uv((float(x) + 0.5f) * texel_.x, (float(y) + 0.5f) * texel_.y);
		const glm::fvec4 currentWeights = weightsAt(uv);
		const glm::fvec4 rightWeights = weightsAt(uv + glm::fvec2(texel_.x, 0.0f));
		const glm::fvec4 topWeights = weightsAt(uv + glm::fvec2(0.0f, texel_.y));
		glm::fvec4 a(0.0f);
		a.x = rightWeights.w;
		a.y = topWeights.y;
		a.w = currentWeights.x;
		a.z = currentWeights.z;
		if (a.x + a.y + a.z + a.w < 1e-5f) {
			return colourAt(uv);
		}
		const bool horizontal = std::max(a.x, a.z) > std::max(a.y, a.w);
		glm::fvec4 blendingOffset(0.0f, a.y, 0.0f, a.w);
		glm::fvec2 blendingWeight(a.y, a.w);
		if (horizontal) {
			blendingOffset = glm::fvec4(a.x, 0.0f, a.z, 0.0f);
			blendingWeight = glm::fvec2(a.x, a.z);
		}
		const float weightSum = blendingWeight.x + blendingWeight.y;
		if (weightSum > 0.0f) blendingWeight /= weightSum;
		const glm::fvec4 blendingCoord = glm::fvec4(uv.x, uv.y, uv.x, uv.y) +
			blendingOffset * glm::fvec4(texel_.x, texel_.y, -texel_.x, -texel_.y);
		glm::fvec3 colour = blendingWeight.x * colourAt(glm::fvec2(blendingCoord.x, blendingCoord.y));
		colour += blendingWeight.y * colourAt(glm::fvec2(blendingCoord.z, blendingCoord.w));
		const float blendScale = std::clamp(settings_.maxBlend / 0.5f, 0.0f, 1.0f);
		if (blendScale < 0.999f) {
			colour = glm::mix(colourAt(uv), colour, blendScale);
		}
		return colour;
	}

	std::vector<glm::fvec3> resolve()
	{
		buildEdges();
		for (std::uint32_t y = 0; y < height_; ++y) {
			for (std::uint32_t x = 0; x < width_; ++x) {
				weights_[std::size_t(y) * width_ + x] = weightsPixel(x, y);
			}
		}
		std::vector<glm::fvec3> result(std::size_t(width_) * height_);
		for (std::uint32_t y = 0; y < height_; ++y) {
			for (std::uint32_t x = 0; x < width_; ++x) {
				result[std::size_t(y) * width_ + x] = blendPixel(x, y);
			}
		}
		return result;
	}
};

} // namespace

std::vector<glm::fvec3> smaaResolveImage(std::span<const glm::fvec3> ldr, std::uint32_t width,
							std::uint32_t height,
							const SmaaSettings& settings)
{
	if (width == 0 || height == 0 || ldr.size() < std::size_t(width) * height) {
		return {};
	}
	SmaaCpuResolve resolve(ldr, width, height, settings);
	return resolve.resolve();
}

glm::fvec3 smaaResolve(std::span<const glm::fvec3> ldr, std::uint32_t width, std::uint32_t height,
					   std::uint32_t x, std::uint32_t y, const SmaaSettings& settings) noexcept
{
	if (width == 0 || height == 0 || x >= width || y >= height
	    || ldr.size() < std::size_t(width) * height) {
		return glm::fvec3(0.0f);
	}
	try {
		const std::vector<glm::fvec3> resolved = smaaResolveImage(ldr, width, height, settings);
		return resolved.empty() ? glm::fvec3(0.0f) : resolved[std::size_t(y) * width + x];
	} catch (...) {
		return ldr[std::size_t(y) * width + x];
	}
}

glm::fvec3 fxaaResolve(std::span<const glm::fvec3> ldr, std::uint32_t width, std::uint32_t height,
					   std::uint32_t x, std::uint32_t y, const FxaaSettings& settings) noexcept
{
	if (width == 0 || height == 0 || ldr.size() < std::size_t(width) * height) {
		return glm::fvec3(0.0f);
	}
	const auto at = [&](int dx, int dy) {
		const int cx = std::clamp(static_cast<int>(x) + dx, 0, static_cast<int>(width) - 1);
		const int cy = std::clamp(static_cast<int>(y) + dy, 0, static_cast<int>(height) - 1);
		return ldr[std::size_t(cy) * width + std::size_t(cx)];
	};
	const glm::fvec3 centre = at(0, 0);
	const glm::fvec3 north = at(0, -1);
	const glm::fvec3 south = at(0, 1);
	const glm::fvec3 east = at(1, 0);
	const glm::fvec3 west = at(-1, 0);
	const float lumaCentre = luminance(centre);
	const float lumaNorth = luminance(north);
	const float lumaSouth = luminance(south);
	const float lumaEast = luminance(east);
	const float lumaWest = luminance(west);
	const float minimum =
		std::min(lumaCentre, std::min(std::min(lumaNorth, lumaSouth), std::min(lumaEast, lumaWest)));
	const float maximum =
		std::max(lumaCentre, std::max(std::max(lumaNorth, lumaSouth), std::max(lumaEast, lumaWest)));
	const float range = maximum - minimum;
	if (range <= std::max(settings.thresholdMin, maximum * settings.threshold)) {
		return centre;
	}
	const float horizontalGradient = std::abs(lumaWest + lumaEast - 2.0f * lumaCentre);
	const float verticalGradient = std::abs(lumaNorth + lumaSouth - 2.0f * lumaCentre);
	glm::fvec3 partner = centre;
	float difference = 0.0f;
	if (horizontalGradient >= verticalGradient) {
		const float westDifference = std::abs(lumaWest - lumaCentre);
		const float eastDifference = std::abs(lumaEast - lumaCentre);
		if (westDifference >= eastDifference) {
			partner = west;
			difference = westDifference;
		} else {
			partner = east;
			difference = eastDifference;
		}
	} else {
		const float northDifference = std::abs(lumaNorth - lumaCentre);
		const float southDifference = std::abs(lumaSouth - lumaCentre);
		if (northDifference >= southDifference) {
			partner = north;
			difference = northDifference;
		} else {
			partner = south;
			difference = southDifference;
		}
	}
	const float weight = std::clamp(difference / range, 0.0f, 1.0f) *
						 std::clamp(settings.maxBlend, 0.0f, 0.5f);
	return glm::mix(centre, partner, weight);
}


/**
 * @brief The heap block the three create commands keep pointers into until submission.
 *
 * Two binding layouts share the arrays: the single-texture one binds a prefilter or a downsample,
 * the dual one binds a combine (the level and the accumulator). The arrays are members, so the
 * layout pointers stay valid while the pipelines exist.
 */
struct BloomPass::Layout {
	Kld::ShaderBinaryDescriptor prefilter {};
	Kld::ShaderBinaryDescriptor downsample {};
	Kld::ShaderBinaryDescriptor combine {};
	std::array<Kld::SampledTextureBindingLayout, 1> single { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SampledTextureBindingLayout, 2> dual { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(BloomUniforms)),
										  Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
										 Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout singleBinding {};
	Kld::PipelineBindingLayout dualBinding {};
};

BloomPass::BloomPass() = default;
BloomPass::~BloomPass() = default;
BloomPass::BloomPass(BloomPass&&) noexcept = default;
BloomPass& BloomPass::operator=(BloomPass&&) noexcept = default;

BloomPass BloomPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
							const BloomSettings& settings)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("BloomPass: the scene extent is zero");
	}
	BloomPass pass;
	pass.factory_ = &factory;

	auto layout = std::make_shared<Layout>();
	layout->singleBinding.sampledTextures = layout->single.data();
	layout->singleBinding.sampledTextureCount = 1;
	layout->singleBinding.samplers = layout->samplers.data();
	layout->singleBinding.samplerCount = 1;
	layout->singleBinding.uniformBuffers = layout->uniformBuffers.data();
	layout->singleBinding.uniformBufferCount = 1;
	layout->singleBinding.storageImages = layout->images.data();
	layout->singleBinding.storageImageCount = 1;
	layout->dualBinding = layout->singleBinding;
	layout->dualBinding.sampledTextures = layout->dual.data();
	layout->dualBinding.sampledTextureCount = 2;

	layout->prefilter = embeddedShader("bloom.prefilter").descriptor();
	layout->downsample = embeddedShader("bloom.downsample").descriptor();
	layout->combine = embeddedShader("bloom.combine").descriptor();
	factory.retain(layout);

	pass.prefilterPipeline_ = factory.createComputePipeline("LotteBloomPrefilter",
		&layout->prefilter, &layout->dualBinding);
	pass.downsamplePipeline_ = factory.createComputePipeline("LotteBloomDownsample",
		&layout->downsample, &layout->singleBinding);
	pass.combinePipeline_ = factory.createComputePipeline("LotteBloomCombine",
		&layout->combine, &layout->dualBinding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	pass.levelCount_ = std::clamp<std::uint8_t>(settings.mipCount, 1, BloomSettings::MaximumLevels);
	std::uint16_t levelWidth = width;
	std::uint16_t levelHeight = height;
	for (std::uint8_t level = 0; level < pass.levelCount_; ++level) {
		RenderTargetDescription description;
		description.width = halve(levelWidth);
		description.height = halve(levelHeight);
		description.colorFormat = Kld::TextureFormat::RGBA16F;
		// No depth attachment: a post-processing target has no geometry to sort.
		description.depth = false;
		description.mipLevels = 1;
		description.sampleable = true;
		pass.downPoly_[level] = RenderTarget::create(factory, description);
		pass.upPoly_[level] = RenderTarget::create(factory, description);

		auto block = std::make_shared<BloomUniforms>();
		// The texel size belongs to the level's *source*: the downsample samples it with offsets.
		block->texelSize = glm::fvec2(1.0f / static_cast<float>(levelWidth),
									  1.0f / static_cast<float>(levelHeight));
		block->threshold = settings.threshold;
		block->softKnee = settings.softKnee;
		block->physical = settings.physical ? 1.0f : 0.0f;
		block->weight = kCombineWeight;
		block->targetRect = glm::fvec4(
			1.0f / static_cast<float>(description.width),
			1.0f / static_cast<float>(description.height),
			static_cast<float>(description.width), static_cast<float>(description.height));
		pass.bufferData_[level] = block;
		pass.buffers_[level] = factory.createBuffer(
			static_cast<std::uint32_t>(sizeof(BloomUniforms)), Kld::BUFFER_USAGE_UNIFORM,
			block.get(), block);
		levelWidth = description.width;
		levelHeight = description.height;
	}
	// The final composite is at the scene's extent, not level 0's half extent: the tonemap and AA
	// stages both expect a full-resolution image.
	RenderTargetDescription composite;
	composite.width = width;
	composite.height = height;
	composite.colorFormat = Kld::TextureFormat::RGBA16F;
	composite.depth = false;
	composite.sampleable = true;
	pass.composite_ = RenderTarget::create(factory, composite);
	pass.compositeData_ = std::make_shared<BloomUniforms>();
	pass.compositeData_->weight = std::clamp(settings.intensity, 0.0f, 1.0f);
	pass.compositeData_->targetRect = glm::fvec4(1.0f / static_cast<float>(width),
		1.0f / static_cast<float>(height), static_cast<float>(width),
		static_cast<float>(height));
	pass.compositeBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(BloomUniforms)), Kld::BUFFER_USAGE_UNIFORM,
		pass.compositeData_.get(), pass.compositeData_);
	return pass;
}

std::uint16_t BloomPass::levelWidth(std::uint8_t level) const noexcept
{
	return level < levelCount_ ? downPoly_[level].width() : 0;
}

std::uint16_t BloomPass::levelHeight(std::uint8_t level) const noexcept
{
	return level < levelCount_ ? downPoly_[level].height() : 0;
}


void BloomPass::recordLevel(std::uint8_t level, std::uint8_t pipeline, Kld::HandleId source0,
							Kld::HandleId source1)
{
	const bool combining = pipeline == 2;
	const RenderTarget& target = combining ? upPoly_[level] : downPoly_[level];
	CommandBuffer& commands = factory_->commands();
	const Lotte::ComputePipeline& handle =
		combining ? combinePipeline_ : (pipeline == 0 ? prefilterPipeline_ : downsamplePipeline_);
	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { handle.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, source0, Kld::TextureBindingType::Texture2D } } });
	if (pipeline != 1) {
		// The prefilter (exposure image) and the combine (second level) declare slot 1, and a
		// pipeline that declares a binding needs a resource there - so the second fetch is bound
		// exactly when the layout has it.
		commands.push({ Kld::Opcode::BindTexture,
						{ .opBindTexture = { 1, source1, Kld::TextureBindingType::Texture2D } } });
	}
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, buffers_[level].id(), 0,
											   static_cast<std::uint32_t>(
												   sizeof(BloomUniforms)) } } });
	target.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(target.width()) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(target.height()) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
					{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, target.colorImage().id(), Kld::ResourceState::ShaderWrite,
					   Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
					   Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
					   Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

Kld::HandleId BloomPass::record(Kld::HandleId scene, float exposure,
		Kld::HandleId exposureImage)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("BloomPass: the pass is invalid");
	}
	if (levelCount_ == 0) {
		return 0;
	}
	// The bright-pass threshold is in exposed units: the prefilter multiplies this frame's
	// exposure (`GradeSettings::exposure` and, when bound, the 1x1 auto-exposure state's `g`)
	// into the scene before the test. A declared sampled texture needs a descriptor even with
	// auto exposure off, so slot 1 is always bound: the state image or a neutral one.
	bool autoExposure = exposureImage != 0;
	if (exposureImage == 0) {
		if (!fallbackExposure_) {
			fallbackExposure_.emplace(factory_->createTexture2D(Kld::TextureFormat::RGBA32F,
				1, 1, fallbackExposurePixels_.data()));
		}
		exposureImage = fallbackExposure_->id();
	}
	bufferData_[0]->exposure = exposure;
	bufferData_[0]->autoExposure = autoExposure ? 1.0f : 0.0f;
	buffers_[0].update(0, static_cast<std::uint32_t>(sizeof(BloomUniforms)),
		bufferData_[0].get());
	// Down: the bright pass writes level 0 from the scene, then each level halves the previous one.
	for (std::uint8_t level = 0; level < levelCount_; ++level) {
		const Kld::HandleId source =
			level == 0 ? scene : downPoly_[level - 1].colorImage().id();
		recordLevel(level, level == 0 ? 0 : 1, source, level == 0 ? exposureImage : 0);
	}
	// Up: the topmost level is already accumulated; each step below mixes its own level with the
	// upsampled accumulator, which is the same convex pair the CPU reference walks.
	Kld::HandleId accumulator = downPoly_[levelCount_ - 1].colorImage().id();
	for (std::uint8_t level = levelCount_; level-- > 1;) {
		recordLevel(level - 1, 2, accumulator, downPoly_[level - 1].colorImage().id());
		accumulator = upPoly_[level - 1].colorImage().id();
	}
	// The mip chain is the bright contribution only. Add it back to the scene at the configured
	// intensity, in a full-resolution target, so the tonemap sees the complete radiance image.
	{
		CommandBuffer& commands = factory_->commands();
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { combinePipeline_.id() } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, scene, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 1, accumulator, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler,
			{ .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, compositeBuffer_.id(), 0,
				static_cast<std::uint32_t>(sizeof(BloomUniforms)) } } });
		composite_.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
		const std::uint32_t groupsX = (std::uint32_t(composite_.width()) + 7u) / 8u;
		const std::uint32_t groupsY = (std::uint32_t(composite_.height()) + 7u) / 8u;
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
		recordImageBarrier(commands, composite_.colorImage().id(),
			Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	}
	bloomTexture_ = composite_.colorImage().id();
	return bloomTexture_;
}

namespace {

/// @brief The heap block FXAA's create command keeps pointers into until submission.
struct AntiAliasLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 32, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
										 Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Heap layout for the SMAA edge pass: one source texture, one uniform, one output image.
struct SmaaEdgeLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 48, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
										 Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Heap layout for the SMAA weights pass: edges + AreaTex + SearchTex.
struct SmaaWeightsLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 3> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 48, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
										 Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Heap layout for the SMAA blend pass: source + weights.
struct SmaaBlendLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 2> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 48, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
										 Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

std::span<const std::uint8_t> smaaAreaTexels() noexcept
{
	return std::span<const std::uint8_t>(kSmaaAreaTexBytes);
}

std::span<const std::uint8_t> smaaSearchTexels() noexcept
{
	return std::span<const std::uint8_t>(kSmaaSearchTexBytes);
}

SmaaPass::SmaaPass() = default;
SmaaPass::~SmaaPass() = default;
SmaaPass::SmaaPass(SmaaPass&&) noexcept = default;
SmaaPass& SmaaPass::operator=(SmaaPass&&) noexcept = default;

bool SmaaPass::isValid() const noexcept
{
	return edgePipeline_.id() != 0 && weightsPipeline_.id() != 0 && blendPipeline_.id() != 0
		&& areaTexture_.id() != 0 && searchTexture_.id() != 0 && edges_.isValid()
		&& weights_.isValid();
}

SmaaPass SmaaPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
						  const SmaaSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("SmaaPass: the source extent is zero");
	}
	SmaaPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;
	pass.width_ = width;
	pass.height_ = height;

	auto edgeLayout = std::make_shared<SmaaEdgeLayout>();
	edgeLayout->binding.sampledTextures = edgeLayout->textures.data();
	edgeLayout->binding.sampledTextureCount = 1;
	edgeLayout->binding.samplers = edgeLayout->samplers.data();
	edgeLayout->binding.samplerCount = 1;
	edgeLayout->binding.uniformBuffers = edgeLayout->uniforms.data();
	edgeLayout->binding.uniformBufferCount = 1;
	edgeLayout->binding.storageImages = edgeLayout->images.data();
	edgeLayout->binding.storageImageCount = 1;
	edgeLayout->shader = embeddedShader("smaa.edge").descriptor();
	factory.retain(edgeLayout);
	pass.edgePipeline_ = factory.createComputePipeline("LotteSmaaEdge", &edgeLayout->shader,
									   &edgeLayout->binding);

	auto weightsLayout = std::make_shared<SmaaWeightsLayout>();
	weightsLayout->binding.sampledTextures = weightsLayout->textures.data();
	weightsLayout->binding.sampledTextureCount = 3;
	weightsLayout->binding.samplers = weightsLayout->samplers.data();
	weightsLayout->binding.samplerCount = 1;
	weightsLayout->binding.uniformBuffers = weightsLayout->uniforms.data();
	weightsLayout->binding.uniformBufferCount = 1;
	weightsLayout->binding.storageImages = weightsLayout->images.data();
	weightsLayout->binding.storageImageCount = 1;
	weightsLayout->shader = embeddedShader("smaa.weights").descriptor();
	factory.retain(weightsLayout);
	pass.weightsPipeline_ = factory.createComputePipeline("LotteSmaaWeights",
										  &weightsLayout->shader,
										  &weightsLayout->binding);

	auto blendLayout = std::make_shared<SmaaBlendLayout>();
	blendLayout->binding.sampledTextures = blendLayout->textures.data();
	blendLayout->binding.sampledTextureCount = 2;
	blendLayout->binding.samplers = blendLayout->samplers.data();
	blendLayout->binding.samplerCount = 1;
	blendLayout->binding.uniformBuffers = blendLayout->uniforms.data();
	blendLayout->binding.uniformBufferCount = 1;
	blendLayout->binding.storageImages = blendLayout->images.data();
	blendLayout->binding.storageImageCount = 1;
	blendLayout->shader = embeddedShader("smaa.resolve").descriptor();
	factory.retain(blendLayout);
	pass.blendPipeline_ = factory.createComputePipeline("LotteSmaaResolve", &blendLayout->shader,
												&blendLayout->binding);

	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.areaTexture_ = factory.createTexture2D(Kld::TextureFormat::RG8U, SmaaAreaTexWidth,
									SmaaAreaTexHeight, kSmaaAreaTexBytes);
	pass.searchTexture_ = factory.createTexture2D(Kld::TextureFormat::R8U, SmaaSearchTexWidth,
										  SmaaSearchTexHeight, kSmaaSearchTexBytes);

	RenderTargetDescription intermediate;
	intermediate.width = width;
	intermediate.height = height;
	intermediate.colorFormat = Kld::TextureFormat::RGBA8U;
	intermediate.depth = false;
	intermediate.sampleable = true;
	pass.edges_ = RenderTarget::create(factory, intermediate);
	pass.weights_ = RenderTarget::create(factory, intermediate);

	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->texelSize =
		glm::fvec2(1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
	pass.uniformData_->flipV = 1.0f;
	pass.uniformData_->threshold = settings.threshold;
	pass.uniformData_->localContrastAdaptationFactor =
		std::clamp(settings.localContrastAdaptationFactor, 0.1f, 10.0f);
	pass.uniformData_->cornerRounding = std::clamp(settings.cornerRounding, 0.0f, 100.0f);
	pass.uniformData_->maxSearchSteps = std::clamp<std::uint32_t>(settings.maxSearchSteps, 1u, 32u);
	pass.uniformData_->maxSearchStepsDiagonal =
		std::clamp<std::uint32_t>(settings.maxSearchStepsDiagonal, 1u, 16u);
	pass.uniformData_->blendScale = std::clamp(settings.maxBlend / 0.5f, 0.0f, 1.0f);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
									  Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(),
									  pass.uniformData_);
	return pass;
}

void SmaaPass::record(Kld::HandleId source, Kld::HandleId destination)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("SmaaPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	const std::uint32_t dispatchX = std::max((width_ + 7u) / 8u, 1u);
	const std::uint32_t dispatchY = std::max((height_ + 7u) / 8u, 1u);
	const auto dispatch = [&]() {
		commands.push({ Kld::Opcode::DispatchCompute,
						{ .opDispatchCompute = { dispatchX, dispatchY, 1u } } });
	};
	const auto barrier = [&](Kld::HandleId image) {
		recordImageBarrier(commands, image, Kld::ResourceState::ShaderWrite,
							   Kld::ResourceState::ShaderRead,
							   Kld::PIPELINE_STAGE_COMPUTE_SHADER,
							   Kld::PIPELINE_STAGE_COMPUTE_SHADER
								   | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
							   Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	};

	// 1. Luma edge detection: source -> edges.
	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { edgePipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, source, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
										   static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, edges_.colorImage().id(), 0, Kld::StorageAccess::WriteOnly);
	dispatch();
	barrier(edges_.colorImage().id());

	// 2. Blending weights: edges + AreaTex + SearchTex -> weights.
	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { weightsPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, edges_.colorImage().id(),
										 Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 1, areaTexture_.id(),
										 Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 2, searchTexture_.id(),
										 Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
										   static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, weights_.colorImage().id(), 0,
							   Kld::StorageAccess::WriteOnly);
	dispatch();
	barrier(weights_.colorImage().id());

	// 3. Neighborhood blending: source + weights -> destination.
	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { blendPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, source, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 1, weights_.colorImage().id(),
										 Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
										   static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, destination, 0, Kld::StorageAccess::WriteOnly);
	dispatch();
	barrier(destination);
}

FxaaPass::FxaaPass() = default;
FxaaPass::~FxaaPass() = default;
FxaaPass::FxaaPass(FxaaPass&&) noexcept = default;
FxaaPass& FxaaPass::operator=(FxaaPass&&) noexcept = default;

FxaaPass FxaaPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
						  const FxaaSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("FxaaPass: the source extent is zero");
	}
	FxaaPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;
	pass.width_ = width;
	pass.height_ = height;

	auto layout = std::make_shared<AntiAliasLayout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 1;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = 1;

	const EmbeddedShader& compute = embeddedShader("fxaa.resolve");
	layout->shader = compute.descriptor();
	factory.retain(layout);

	pass.pipeline_ = factory.createComputePipeline("LotteFxaaResolve", &layout->shader,
												&layout->binding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->texelSize =
		glm::fvec2(1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
	pass.uniformData_->threshold = settings.threshold;
	pass.uniformData_->thresholdMin = settings.thresholdMin;
	pass.uniformData_->maxBlend = std::clamp(settings.maxBlend, 0.0f, 0.5f);
	pass.uniformData_->flipV = 1.0f;
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
										  Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(),
										  pass.uniformData_);
	return pass;
}

void FxaaPass::record(Kld::HandleId source, Kld::HandleId destination)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("FxaaPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, source, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
											   static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, destination, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (width_ + 7u) / 8u;
	const std::uint32_t groupsY = (height_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
					{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, destination, Kld::ResourceState::ShaderWrite,
					   Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
					   Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
					   Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

HdrChain::HdrChain() = default;
HdrChain::~HdrChain() = default;
HdrChain::HdrChain(HdrChain&&) noexcept = default;
HdrChain& HdrChain::operator=(HdrChain&&) noexcept = default;

HdrChain HdrChain::create(ResourceFactory& factory, const HdrChainDescription& description)
{
	if (description.width == 0 || description.height == 0) {
		throw std::invalid_argument("HdrChain: the scene extent is zero");
	}
	HdrChain chain;
	chain.factory_ = &factory;
	chain.description_ = description;
	chain.conventions_ = factory.conventions();

	// The scene keeps radiance linear and above 1: that is the whole point of the HDR target, and
	// `RGBA16F` is a format every Kaldi backend already accepts (§5.7).
	RenderTargetDescription scene;
	scene.width = description.width;
	scene.height = description.height;
	scene.colorFormat = Kld::TextureFormat::RGBA16F;
	scene.depth = true;
	scene.depthFormat = description.sceneDepthFormat;
	scene.sampleable = true;
	scene.samples = description.sceneSamples;
	// Attachment 0 is colour, 1 geometric normal, 2 ambient-only, 3 the transmission record and 4
	// the volume attenuation record. The AO and transmission stages are optional but the MRT layout
	// is fixed so the forward shader has one variant.
	scene.extraColorFormats = { Kld::TextureFormat::RGBA16F, Kld::TextureFormat::RGBA16F,
		Kld::TextureFormat::RGBA16F, Kld::TextureFormat::RGBA16F };
	scene.extraClearColors = { glm::fvec4(0.0f), glm::fvec4(0.0f), glm::fvec4(0.0f),
		glm::fvec4(0.0f) };
	chain.scene_ = RenderTarget::create(factory, scene);
	if (description.screenSpaceDisplacement.enabled) {
		chain.ssd_ = ScreenSpaceDisplacementPass::create(factory, description.width,
			description.height, chain.conventions_);
	}
	if (description.aoEnabled) {
		RenderTargetDescription ao;
		ao.width = description.width;
		ao.height = description.height;
		ao.colorFormat = Kld::TextureFormat::RGBA16F;
		ao.depth = false;
		ao.sampleable = true;
		chain.ssaoTarget_ = RenderTarget::create(factory, ao);
		chain.ssao_ = description.aoHalfResolution
			? SsaoPass::createHalfResolution(factory, description.width, description.height,
				chain.conventions_)
			: SsaoPass::create(factory, chain.conventions_);
	}
	if (description.transmissionEnabled) {
		RenderTargetDescription transmissionSurface;
		transmissionSurface.width = description.width;
		transmissionSurface.height = description.height;
		transmissionSurface.colorFormat = Kld::TextureFormat::RGBA16F;
		transmissionSurface.depth = true;
		transmissionSurface.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
		transmissionSurface.sampleable = true;
		transmissionSurface.extraColorFormats = { Kld::TextureFormat::RGBA16F,
			Kld::TextureFormat::RGBA16F, Kld::TextureFormat::RGBA16F,
			Kld::TextureFormat::RGBA16F };
		transmissionSurface.extraClearColors = { glm::fvec4(0.0f), glm::fvec4(0.0f),
			glm::fvec4(0.0f), glm::fvec4(0.0f) };
		chain.transmissionSurface_ = RenderTarget::create(factory, transmissionSurface);
		RenderTargetDescription transmission;
		transmission.width = description.width;
		transmission.height = description.height;
		transmission.colorFormat = Kld::TextureFormat::RGBA16F;
		transmission.depth = false;
		transmission.sampleable = true;
		chain.transmissionTarget_ = RenderTarget::create(factory, transmission);
		chain.transmission_ = TransmissionPass::create(factory, chain.conventions_);
		// The scene's two-channel Hi-Z chain: recorded once per frame by `recordDepthHierarchy`
		// (a caller with a pre-resolve consumer) or by `resolve` itself before the transmission
		// pass, whose march skips with the farthest channel.
		chain.depthHierarchy_ = DepthHierarchyPass::create(factory, description.width,
			description.height);
	} else if (description.depthHierarchyEnabled) {
		chain.depthHierarchy_ = DepthHierarchyPass::create(factory, description.width,
			description.height);
	}

	// The display-referred intermediate exists only so the AA pass has a full-resolution, LDR image
	// to read: the tonemap writes it, the resolve samples it, and nothing else touches it.
	RenderTargetDescription ldr;
	ldr.width = description.width;
	ldr.height = description.height;
	ldr.colorFormat = description.outputFormat;
	ldr.depth = false;
	ldr.sampleable = true;
	chain.ldr_ = RenderTarget::create(factory, ldr);

	if (description.fog.enabled) {
		RenderTargetDescription fog;
		fog.width = description.width;
		fog.height = description.height;
		fog.colorFormat = Kld::TextureFormat::RGBA16F;
		fog.depth = false;
		fog.sampleable = true;
		chain.fogTarget_ = RenderTarget::create(factory, fog);
		chain.fog_ = FroxelFogPass::create(factory, chain.conventions_);
	}
	if (description.taa.enabled) {
		chain.taa_ = TaaPass::create(factory, description.width, description.height,
			description.taa, chain.conventions_);
	}
	if (description.wboitEnabled) {
		// The emit targets share the scene depth: a transparent fragment behind opaque geometry
		// is rejected by the hardware depth test with the opaque pass's own projection.
		chain.wboit_ = WboitPass::create(factory, description.width, description.height,
			chain.conventions_, description.wboitLayers,
			chain.scene_.depthImage().id(), description.wboitTier);
	}
	if (description.outlineEnabled) {
		// The selection mask shares the scene depth too, so an occluded part of the selection is
		// not marked and the outline follows only the visible silhouette.
		chain.outline_ = OutlinePass::create(factory, description.width, description.height,
			chain.conventions_, chain.scene_.depthImage().id());
	}
	if (description.dofEnabled) {
		chain.dof_ = DofPass::create(factory, description.width, description.height,
			description.dof, chain.conventions_);
	}
	if (description.bokehEnabled) {
		chain.bokeh_ = BokehDofPass::create(factory, description.width, description.height,
			description.bokeh, chain.conventions_);
	}
	if (description.autoExposure.enabled) {
		chain.autoExposure_ = AutoExposurePass::create(factory, description.width,
			description.height, description.autoExposure, chain.conventions_);
	}
	if (description.motionBlurEnabled) {
		chain.velocity_ = VelocityPass::create(factory, description.width, description.height,
			chain.conventions_);
		chain.motionBlur_ = MotionBlurPass::create(factory, description.width, description.height,
			description.motionBlur, chain.conventions_);
	}
	if (description.lensFlareEnabled) {
		chain.lensFlare_ = LensFlarePass::create(factory, description.width, description.height,
			description.lensFlare, chain.conventions_);
	}
	if (description.godRays.enabled) {
		chain.godRays_ = GodRaysPass::create(factory, description.width, description.height,
			description.godRays, chain.conventions_);
	}
	chain.bloom_ = BloomPass::create(factory, description.width, description.height,
									 description.bloom);
	chain.grade_ = ColorGradingPass::create(factory, chain.conventions_);
	chain.smaa_ = SmaaPass::create(factory, description.width, description.height,
								   description.smaa, chain.conventions_);
	chain.fxaa_ = FxaaPass::create(factory, description.width, description.height,
								   description.fxaa, chain.conventions_);
	return chain;
}

void HdrChain::resolve(const GradeSettings& grade, const RenderTarget& output, Kld::HandleId lut,
	const glm::mat4& inverseViewProjection, const glm::vec3& cameraPosition,
	const glm::mat4& previousViewProjection, Kld::HandleId velocityTexture, float deltaSeconds,
	std::span<const ScreenFlare> screenFlares)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("HdrChain: the chain is invalid");
	}
	if (!output.isValid()) {
		throw std::logic_error("HdrChain: the output target is invalid");
	}

	// 0. Resolve the multisampled scene target (colour and depth) before any post stage samples
	//    it. A single-sample scene target records nothing here.
	scene_.resolve(factory_->commands());

	HdrSceneInputs inputs;
	inputs.colour = scene_.colorImage().id();
	inputs.depth = scene_.depthImage().id();
	inputs.normal = scene_.colorImage(1).id();
	inputs.ambient = scene_.colorImage(2).id();
	inputs.surface = scene_.colorImage(3).id();
	resolveWithInputs(inputs, grade, output, lut, inverseViewProjection, cameraPosition,
		previousViewProjection, velocityTexture, deltaSeconds, screenFlares);
}

void HdrChain::resolveWithInputs(const HdrSceneInputs& inputs, const GradeSettings& grade,
	const RenderTarget& output, Kld::HandleId lut, const glm::mat4& inverseViewProjection,
	const glm::vec3& cameraPosition, const glm::mat4& previousViewProjection,
	Kld::HandleId velocityTexture, float deltaSeconds, std::span<const ScreenFlare> screenFlares)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("HdrChain: the chain is invalid");
	}
	if (!output.isValid()) {
		throw std::logic_error("HdrChain: the output target is invalid");
	}
	if (inputs.colour == 0u) {
		throw std::logic_error("HdrChain::resolveWithInputs: scene colour handle is zero");
	}

	CommandBuffer& commands = factory_->commands();
	const auto writeStamp = [&](std::uint32_t offset) {
		if (timestampPool_ != 0u) {
			commands.push({ Kld::Opcode::WriteTimestamp,
				{ .opWriteTimestamp = { timestampPool_, timestampFirstQuery_ + offset,
										Kld::PIPELINE_STAGE_BOTTOM_OF_PIPE } } });
		}
	};

	// 0a. Optional Screen Space Displacement: shifts G-buffer colour, depth, geometric normal,
	//     and ambient in screen space before SSAO, transmission, fog, TAA, DOF, and velocity.
	Kld::HandleId sceneColour = inputs.colour;
	Kld::HandleId sceneDepth = inputs.depth;
	Kld::HandleId sceneNormal = inputs.normal;
	Kld::HandleId sceneAmbient = inputs.ambient;
	if (description_.screenSpaceDisplacement.enabled && ssd_.isValid()
		&& inverseViewProjection != glm::mat4(1.0f)
		&& sceneDepth != 0u && sceneNormal != 0u && sceneAmbient != 0u && inputs.surface != 0u) {
		ssd_.record(sceneColour, sceneDepth, sceneNormal, sceneAmbient, inverseViewProjection,
			description_.screenSpaceDisplacement, inputs.surface, true);
		sceneColour = ssd_.resultColorImage();
		sceneDepth = ssd_.resultDepthImage();
		sceneNormal = ssd_.resultNormalImage();
		sceneAmbient = ssd_.resultAmbientImage();
	}

	// 0. Optional depth-only AO. Its output is the colour the rest of the chain consumes; the
	// scene target itself stays untouched because a pass may not sample the image it writes.
	if (description_.aoEnabled && ssao_.isValid() && ssaoTarget_.isValid()
		&& inverseViewProjection != glm::mat4(1.0f)
		&& sceneDepth != 0u && sceneNormal != 0u && sceneAmbient != 0u) {
		ssao_.record(sceneColour, sceneDepth, sceneNormal, sceneAmbient, inverseViewProjection,
			description_.ao, ssaoTarget_.width(), ssaoTarget_.height(),
			ssaoTarget_.colorImage().id());
		sceneColour = ssaoTarget_.colorImage().id();
	}
	writeStamp(0u);

	// 0b. Optional bounded screen-space transmission/refraction resolve. It reads the scene
	// colour, depth, geometric normal and the two forward MRT records and writes a separate
	// resolved scene-colour target (a pass may not sample the image it writes).
	if (description_.transmissionEnabled && transmissionActive_
		&& transmission_.isValid() && transmissionTarget_.isValid() && sceneDepth != 0u) {
		// The Hi-Z chain: a caller that recorded it early (`recordDepthHierarchy`, for a pass
		// ahead of this resolve) has already published it; otherwise build it from the scene
		// depth now. Either way the transmission pass reads the farthest channel.
		if (depthHierarchy_.isValid() && !depthHierarchyRecorded_) {
			depthHierarchy_.record(sceneDepth);
		}
		const Kld::HandleId hierarchy =
			depthHierarchy_.isValid() ? depthHierarchy_.farthestImageHandle() : 0u;
		const std::uint32_t hierarchyLevels =
			depthHierarchy_.isValid() ? depthHierarchy_.levelCount() : 0u;
		transmission_.record(sceneColour, sceneDepth,
			transmissionSurface_.colorImage().id(),
			transmissionSurface_.depthImage().id(),
			transmissionSurface_.colorImage(1).id(),
			transmissionSurface_.colorImage(3).id(),
			transmissionSurface_.colorImage(4).id(),
			inverseViewProjection, cameraPosition,
			description_.transmission, transmissionTarget_.width(),
			transmissionTarget_.height(), transmissionTarget_.colorImage().id(),
			hierarchy, hierarchyLevels);
		depthHierarchyRecorded_ = false;
		sceneColour = transmissionTarget_.colorImage().id();
	}
	depthHierarchyRecorded_ = false;

	// 0b1. Optional weighted-blended OIT resolve. The caller fills the pass-owned accumulation
	// and revealage targets with transparent draws; this composites them over the opaque scene.
	if (description_.wboitEnabled && wboit_.isValid()) {
		wboit_.record(sceneColour);
		sceneColour = wboit_.resultImage();
	}

	// 0b2. Optional bounded fog composite. It writes a separate scene target so the pass never
	// samples the image it writes; the fogged colour feeds TAA and bloom.
	if (description_.fog.enabled && fog_.isValid() && fogTarget_.isValid() && sceneDepth != 0u) {
		fog_.record(sceneColour, sceneDepth, inverseViewProjection,
			cameraPosition, description_.fog, fogTarget_.width(), fogTarget_.height(),
			fogTarget_.colorImage().id());
		sceneColour = fogTarget_.colorImage().id();
	}

	// 0c. Optional temporal resolve. It sits before bloom so hashed-alpha and stochastic
	// screen-space noise are filtered before the bright pass sees them.
	if (description_.taa.enabled && taa_.isValid() && sceneDepth != 0u) {
		taa_.record(sceneColour, sceneDepth, inverseViewProjection,
			previousViewProjection);
		sceneColour = taa_.resultImage();
	}
	if (description_.dofEnabled && dof_.isValid() && sceneDepth != 0u) {
		dof_.record(sceneColour, sceneDepth);
		sceneColour = dof_.resultImage();
	}
	if (description_.bokehEnabled && bokeh_.isValid() && sceneDepth != 0u) {
		bokeh_.record(sceneColour, sceneDepth);
		sceneColour = bokeh_.resultImage();
	}
	// 0c1. Optional motion blur. The velocity texture is the caller's when one is supplied;
	//      otherwise the chain produces it from the scene depth and the previous view-projection
	//      (`VelocityPass`), and skips the stage on a first frame (identity previous projection)
	//      rather than reprojecting through it.
	Kld::HandleId velocityImage = velocityTexture;
	if (description_.motionBlurEnabled && velocityImage == 0 && velocity_.isValid()
			&& previousViewProjection != glm::mat4(1.0f) && sceneDepth != 0u) {
		velocity_.record(sceneDepth, inverseViewProjection, previousViewProjection);
		velocityImage = velocity_.resultImage();
	}
	if (description_.motionBlurEnabled && motionBlur_.isValid() && velocityImage != 0) {
		motionBlur_.record(sceneColour, velocityImage);
		sceneColour = motionBlur_.resultImage();
	}

	// 0d. Optional histogram auto exposure. It measures the final pre-bloom colour and the grading
	//     pass multiplies the derived exposure into `GradeSettings::exposure`; the scene image
	//     itself is untouched.
	if (description_.autoExposure.enabled && autoExposure_.isValid()) {
		autoExposure_.record(sceneColour, deltaSeconds);
	}
	const Kld::HandleId exposureImage =
		description_.autoExposure.enabled && autoExposure_.isValid()
		? autoExposure_.exposureImage()
		: Kld::HandleId(0);

	// 0d0. Optional selection outline. The mask pass depth-tested the selected geometry against
	//      the scene depth, so the mask holds only its visible fragments; the composite tints the
	//      mask's inner silhouette boundary over the scene colour. It runs after the exposure
	//      measurement, so selecting an object never moves the exposure adaptation.
	if (description_.outlineEnabled && outlineActive_ && outline_.isValid()) {
		outline_.record(sceneColour, description_.outline);
		sceneColour = outline_.resultImage();
	}

	// 0d0b. Optional screen-space god rays. The radial bright pass runs before the lens-flare
	//       layer and bloom so the shafts are part of the scene radiance the bright pass sees.
	if (description_.godRays.enabled && godRays_.isValid()) {
		godRays_.record(sceneColour);
		sceneColour = godRays_.resultImage();
	}

	// 0d1. Optional image-space lens flare. It runs after the exposure measurement - a flare is an
	//      optical artifact and must not move the exposure - and before bloom, so the bright pass
	//      sees the flare layer like any other radiance.
	if (description_.lensFlareEnabled && lensFlare_.isValid() && !screenFlares.empty()) {
		lensFlare_.setFlares(screenFlares);
		lensFlare_.record(sceneColour);
		sceneColour = lensFlare_.resultImage();
	}

	// 1. Bloom, from the (possibly AO-modulated, transmission-resolved and temporally resolved)
	//    scene colour image.
	//    Every level is its own pass, so the chain is a graph of passes rather than one shader -
	//    which is what `buildPlan` describes.
	// The bright-pass threshold is in the camera's exposed units, so the exposure the grading
	// pass will apply - the manual multiplier and the measured one - goes in here too.
	writeStamp(1u);
	const Kld::HandleId bloom = bloom_.record(sceneColour, grade.exposure, exposureImage);
	writeStamp(2u);

	// 2. Tonemap + exposure + the CLUT as a compute dispatch. With no AA selected the composite
	//    writes the caller's target directly; otherwise it writes the LDR intermediate.
	if (description_.antialias == AntialiasMode::None) {
		grade_.record(bloom, grade, output.colorImage().id(), output.width(), output.height(),
				lut, exposureImage);
		writeStamp(3u);
		return;
	}
	grade_.record(bloom, grade, ldr_.colorImage().id(), ldr_.width(), ldr_.height(), lut,
			exposureImage);

	// 3. The selected AA resolve, dispatched into the caller's target.
	if (description_.antialias == AntialiasMode::Fxaa)
		fxaa_.record(ldr_.colorImage().id(), output.colorImage().id());
	else
		smaa_.record(ldr_.colorImage().id(), output.colorImage().id());
	writeStamp(3u);
}

void HdrChain::setScreenSpaceDisplacement(const ScreenSpaceDisplacementSettings& settings)
{
	description_.screenSpaceDisplacement = settings;
	if (settings.enabled && !ssd_.isValid() && factory_ != nullptr) {
		ssd_ = ScreenSpaceDisplacementPass::create(*factory_, description_.width,
			description_.height, conventions_);
	}
}

void HdrChain::recordDepthHierarchy(Kld::HandleId sceneDepth)
{
	if (!depthHierarchy_.isValid() || sceneDepth == 0u) {
		return;
	}
	depthHierarchy_.record(sceneDepth);
	depthHierarchyRecorded_ = true;
}

void HdrChain::recordExposureReadback(CommandBuffer& commands, Kld::ImageReadbackCallback callback,
		void* userData) const
{
	if (callback == nullptr || !description_.autoExposure.enabled || !autoExposure_.isValid()) {
		return;
	}
	autoExposure_.recordReadback(commands, callback, userData);
}

void HdrChain::buildPlan(LinearFrameGraph& graph) const
{
	graph.reset();
	const std::uint32_t bytesPerRGBA16 = 8;
	const std::uint32_t bytesPerRGBA8 = 4;
	const std::uint32_t sceneBytes =
		std::uint32_t(description_.width) * description_.height * bytesPerRGBA16;
	const std::uint32_t levelBytes = std::uint32_t(std::max<std::uint16_t>(1, description_.width / 2))
									 * std::max<std::uint16_t>(1, description_.height / 2)
									 * bytesPerRGBA16;
	const std::uint32_t ldrBytes =
		std::uint32_t(description_.width) * description_.height * bytesPerRGBA8;

	FrameGraphResourceDesc scene;
	scene.name = "scene";
	scene.kind = FrameGraphResourceKind::RenderTarget;
	scene.bytes = sceneBytes;
	const FrameGraphResourceId sceneId = graph.declareResource(scene);

	FrameGraphResourceDesc bloomResource;
	bloomResource.name = "bloom";
	bloomResource.kind = FrameGraphResourceKind::Texture;
	bloomResource.bytes = levelBytes;
	const FrameGraphResourceId bloomId = graph.declareResource(bloomResource);

	const bool hasAntialias = description_.antialias != AntialiasMode::None;
	FrameGraphResourceId ldrId {};
	if (hasAntialias) {
		FrameGraphResourceDesc ldr;
		ldr.name = "ldr";
		ldr.kind = FrameGraphResourceKind::RenderTarget;
		ldr.bytes = ldrBytes;
		ldrId = graph.declareResource(ldr);
	}

	FrameGraphResourceDesc output;
	output.name = "output";
	output.kind = FrameGraphResourceKind::RenderTarget;
	output.bytes = ldrBytes;
	output.external = true;
	const FrameGraphResourceId outputId = graph.declareResource(output);

	FrameGraphPassDesc scenePass;
	scenePass.name = "scene";
	scenePass.writes = { sceneId };
	graph.addPass(scenePass);

	FrameGraphResourceId transmissionId = sceneId;
	if (description_.screenSpaceDisplacement.enabled) {
		FrameGraphResourceDesc ssdRes;
		ssdRes.name = "ssd";
		ssdRes.kind = FrameGraphResourceKind::RenderTarget;
		ssdRes.bytes = sceneBytes;
		const FrameGraphResourceId ssdId = graph.declareResource(ssdRes);
		FrameGraphPassDesc ssdPass;
		ssdPass.name = "ssd";
		ssdPass.queue = FrameGraphQueue::Compute;
		ssdPass.reads = { sceneId };
		ssdPass.writes = { ssdId };
		graph.addPass(ssdPass);
		transmissionId = ssdId;
	}
	if (description_.transmissionEnabled || description_.depthHierarchyEnabled) {
		// The scene's two-channel Hi-Z chain: the transmission march skips with its farthest
		// channel (bytes: the two R32F chains at level 0, one per channel).
		FrameGraphResourceDesc hierarchy;
		hierarchy.name = "depthHierarchy";
		hierarchy.kind = FrameGraphResourceKind::Texture;
		hierarchy.bytes = std::uint32_t(description_.width) * description_.height * 4u * 2u;
		const FrameGraphResourceId hierarchyId = graph.declareResource(hierarchy);
		FrameGraphPassDesc hierarchyPass;
		hierarchyPass.name = "depthHierarchy";
		hierarchyPass.reads = { sceneId };
		hierarchyPass.writes = { hierarchyId };
		hierarchyPass.queue = FrameGraphQueue::Compute;
		graph.addPass(hierarchyPass);
		if (description_.transmissionEnabled) {
			FrameGraphResourceDesc transmission;
			transmission.name = "transmission";
			transmission.kind = FrameGraphResourceKind::RenderTarget;
			transmission.bytes = sceneBytes;
			transmissionId = graph.declareResource(transmission);
			FrameGraphPassDesc transmissionPass;
			transmissionPass.name = "transmission";
			transmissionPass.reads = { sceneId, hierarchyId };
			transmissionPass.writes = { transmissionId };
			graph.addPass(transmissionPass);
		}
	}

	FrameGraphResourceId sceneColourId = transmissionId;
	if (description_.wboitEnabled) {
		FrameGraphResourceDesc wboit;
		wboit.name = "wboit";
		wboit.kind = FrameGraphResourceKind::RenderTarget;
		wboit.bytes = sceneBytes;
		const FrameGraphResourceId wboitId = graph.declareResource(wboit);
		FrameGraphPassDesc wboitPass;
		wboitPass.name = "wboit";
		wboitPass.reads = { sceneColourId };
		wboitPass.writes = { wboitId };
		graph.addPass(wboitPass);
		sceneColourId = wboitId;
	}
	if (description_.fog.enabled) {
		FrameGraphResourceDesc fog;
		fog.name = "fog";
		fog.kind = FrameGraphResourceKind::RenderTarget;
		fog.bytes = sceneBytes;
		const FrameGraphResourceId fogId = graph.declareResource(fog);
		FrameGraphPassDesc fogPass;
		fogPass.name = "fog";
		fogPass.reads = { sceneColourId };
		fogPass.writes = { fogId };
		graph.addPass(fogPass);
		sceneColourId = fogId;
	}

	FrameGraphResourceId bloomInputId = sceneColourId;
	if (description_.taa.enabled) {
		FrameGraphResourceDesc taa;
		taa.name = "taa";
		taa.kind = FrameGraphResourceKind::RenderTarget;
		taa.bytes = sceneBytes;
		const FrameGraphResourceId taaId = graph.declareResource(taa);
		FrameGraphPassDesc taaPass;
		taaPass.name = "taa";
		taaPass.reads = { sceneColourId };
		taaPass.writes = { taaId };
		graph.addPass(taaPass);
		bloomInputId = taaId;
	}
	if (description_.dofEnabled) {
		FrameGraphResourceDesc dof;
		dof.name = "dof";
		dof.kind = FrameGraphResourceKind::RenderTarget;
		dof.bytes = sceneBytes;
		const FrameGraphResourceId dofId = graph.declareResource(dof);
		FrameGraphPassDesc dofPass;
		dofPass.name = "dof";
		dofPass.reads = { bloomInputId };
		dofPass.writes = { dofId };
		graph.addPass(dofPass);
		bloomInputId = dofId;
	}
	if (description_.bokehEnabled) {
		FrameGraphResourceDesc bokeh;
		bokeh.name = "bokeh";
		bokeh.kind = FrameGraphResourceKind::RenderTarget;
		bokeh.bytes = sceneBytes;
		const FrameGraphResourceId bokehId = graph.declareResource(bokeh);
		FrameGraphPassDesc bokehPass;
		bokehPass.name = "bokeh";
		bokehPass.reads = { bloomInputId };
		bokehPass.writes = { bokehId };
		graph.addPass(bokehPass);
		bloomInputId = bokehId;
	}
	if (description_.motionBlurEnabled) {
		FrameGraphResourceDesc velocity;
		velocity.name = "velocity";
		velocity.kind = FrameGraphResourceKind::RenderTarget;
		velocity.bytes = std::uint32_t(description_.width) * description_.height * 4u;
		const FrameGraphResourceId velocityId = graph.declareResource(velocity);
		FrameGraphPassDesc velocityPass;
		velocityPass.name = "velocity";
		velocityPass.queue = FrameGraphQueue::Compute;
		velocityPass.reads = { sceneId };
		velocityPass.writes = { velocityId };
		graph.addPass(velocityPass);
		FrameGraphResourceDesc motionBlur;
		motionBlur.name = "motionblur";
		motionBlur.kind = FrameGraphResourceKind::RenderTarget;
		motionBlur.bytes = sceneBytes;
		const FrameGraphResourceId motionBlurId = graph.declareResource(motionBlur);
		FrameGraphPassDesc motionBlurPass;
		motionBlurPass.name = "motionblur";
		motionBlurPass.reads = { bloomInputId };
		motionBlurPass.writes = { motionBlurId };
		graph.addPass(motionBlurPass);
		bloomInputId = motionBlurId;
	}

	FrameGraphResourceId exposureId {};
	if (description_.autoExposure.enabled) {
		const ExposureHistogramShape histogramShape = exposureHistogramShape(
			description_.width, description_.height, description_.autoExposure);
		FrameGraphResourceDesc histogram;
		histogram.name = "exposureHistogram";
		histogram.kind = FrameGraphResourceKind::Buffer;
		histogram.bytes = histogramShape.tileBufferBytes();
		const FrameGraphResourceId histogramId = graph.declareResource(histogram);
		FrameGraphResourceDesc exposure;
		exposure.name = "exposure";
		exposure.kind = FrameGraphResourceKind::Texture;
		exposure.bytes = 16;
		exposureId = graph.declareResource(exposure);
		FrameGraphPassDesc histogramPass;
		histogramPass.name = "exposure.histogram";
		histogramPass.queue = FrameGraphQueue::Compute;
		histogramPass.reads = { bloomInputId };
		histogramPass.writes = { histogramId };
		graph.addPass(histogramPass);
		FrameGraphPassDesc adaptPass;
		adaptPass.name = "exposure.adapt";
		adaptPass.queue = FrameGraphQueue::Compute;
		adaptPass.reads = { histogramId };
		adaptPass.writes = { exposureId };
		graph.addPass(adaptPass);
	}

	if (description_.outlineEnabled) {
		FrameGraphResourceDesc outline;
		outline.name = "outline";
		outline.kind = FrameGraphResourceKind::RenderTarget;
		outline.bytes = sceneBytes;
		const FrameGraphResourceId outlineId = graph.declareResource(outline);
		FrameGraphPassDesc outlinePass;
		outlinePass.name = "outline";
		outlinePass.reads = { bloomInputId };
		outlinePass.writes = { outlineId };
		graph.addPass(outlinePass);
		bloomInputId = outlineId;
	}

	if (description_.godRays.enabled) {
		FrameGraphResourceDesc godRays;
		godRays.name = "godrays";
		godRays.kind = FrameGraphResourceKind::RenderTarget;
		godRays.bytes = sceneBytes;
		const FrameGraphResourceId godRayId = graph.declareResource(godRays);
		FrameGraphPassDesc godRayPass;
		godRayPass.name = "godrays";
		godRayPass.reads = { bloomInputId };
		godRayPass.writes = { godRayId };
		graph.addPass(godRayPass);
		bloomInputId = godRayId;
	}

	if (description_.lensFlareEnabled) {
		FrameGraphResourceDesc lensFlare;
		lensFlare.name = "lensflare";
		lensFlare.kind = FrameGraphResourceKind::RenderTarget;
		lensFlare.bytes = sceneBytes;
		const FrameGraphResourceId lensFlareId = graph.declareResource(lensFlare);
		FrameGraphPassDesc lensFlarePass;
		lensFlarePass.name = "lensflare";
		lensFlarePass.reads = { bloomInputId };
		lensFlarePass.writes = { lensFlareId };
		graph.addPass(lensFlarePass);
		bloomInputId = lensFlareId;
	}

	FrameGraphPassDesc bloomPass;
	bloomPass.name = "bloom";
	bloomPass.reads = { bloomInputId };
	bloomPass.writes = { bloomId };
	graph.addPass(bloomPass);

	FrameGraphPassDesc tonemapPass;
	tonemapPass.name = "tonemap";
	tonemapPass.reads = { bloomId };
	if (description_.autoExposure.enabled) {
		tonemapPass.reads.push_back(exposureId);
	}
	tonemapPass.writes = { hasAntialias ? ldrId : outputId };
	if (!hasAntialias)
		tonemapPass.sideEffects = true;
	graph.addPass(tonemapPass);

	if (hasAntialias) {
		FrameGraphPassDesc aaPass;
		aaPass.name = description_.antialias == AntialiasMode::Fxaa ? "fxaa" : "smaa";
		aaPass.reads = { ldrId };
		aaPass.writes = { outputId };
		// The resolve writes what is presented, so it is a cull root even before the caller names
		// an external resource it does not own.
		aaPass.sideEffects = true;
		graph.addPass(aaPass);
	}

	graph.compile();
}

} // namespace Gfx
} // namespace Lotte

