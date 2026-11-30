/**
 * @file LteOcclusion.cpp
 * @brief The conservative depth pyramid and the occlusion-gate composition.
 *
 * The pyramid stores one value per texel per level: the *farthest* depth of that texel's
 * footprint under a conventional depth range, or the *nearest* under reverse-Z. Both cases
 * mean the same thing - "the last depth at which something was actually drawn here" - which
 * is what makes the test a proof rather than an estimate.
 */
#include "LteOcclusion.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Neutral element of the reduction: a value that occludes nothing.
float neutralDepth(DepthPolarity polarity) noexcept
{
	return polarity == DepthPolarity::ZeroIsNear ? 0.0f : 1.0f;
}

/// @brief Reduces two depths to the conservative (farther) one.
float fartherDepth(DepthPolarity polarity, float first, float second) noexcept
{
	return polarity == DepthPolarity::ZeroIsNear ? std::max(first, second) : std::min(first, second);
}

/// @brief True when @p candidate is strictly farther than @p occluder.
bool isBehind(DepthPolarity polarity, float candidate, float occluder) noexcept
{
	return polarity == DepthPolarity::ZeroIsNear ? candidate > occluder : candidate < occluder;
}

} // namespace

HierarchicalDepthBuffer::HierarchicalDepthBuffer(std::uint32_t width, std::uint32_t height,
												 DepthPolarity polarity,
												 Elv::Util::ClipDepthRange clipDepth)
{
	reset(width, height, polarity, clipDepth);
}

void HierarchicalDepthBuffer::reset(std::uint32_t width, std::uint32_t height,
									DepthPolarity polarity, Elv::Util::ClipDepthRange clipDepth)
{
	levels_.clear();
	built_ = false;
	polarity_ = polarity;
	clipDepth_ = clipDepth;
	if (width == 0 || height == 0) return;

	// The whole chain is allocated up front: `build` then only fills it, and a test never
	// reallocates (which is what lets it run on several threads).
	const float neutral = neutralDepth(polarity_);
	levels_.push_back(
		Level { width, height, std::vector<float>(std::size_t(width) * height, neutral) });
	while (levels_.back().width > 1 || levels_.back().height > 1) {
		const Level& previous = levels_.back();
		const std::uint32_t nextWidth = std::max(1u, previous.width / 2u);
		const std::uint32_t nextHeight = std::max(1u, previous.height / 2u);
		levels_.push_back(Level { nextWidth, nextHeight,
								  std::vector<float>(std::size_t(nextWidth) * nextHeight, neutral) });
	}
}

bool HierarchicalDepthBuffer::build(std::span<const float> depth)
{
	if (!isValid()) return false;
	Level& base = levels_.front();
	if (depth.size() != std::size_t(base.width) * base.height) return false;
	std::copy(depth.begin(), depth.end(), base.depths.begin());

	for (std::size_t level = 1; level < levels_.size(); ++level) {
		const Level& previous = levels_[level - 1];
		Level& current = levels_[level];
		for (std::uint32_t y = 0; y < current.height; ++y) {
			for (std::uint32_t x = 0; x < current.width; ++x) {
				float value = neutralDepth(polarity_);
				for (std::uint32_t offsetY = 0; offsetY < 2; ++offsetY) {
					for (std::uint32_t offsetX = 0; offsetX < 2; ++offsetX) {
						// Odd sizes repeat their last row/column instead of reading past it.
						const std::uint32_t sourceX = std::min(previous.width - 1, x * 2 + offsetX);
						const std::uint32_t sourceY = std::min(previous.height - 1, y * 2 + offsetY);
						value = fartherDepth(
							polarity_, value,
							previous.depths[std::size_t(sourceY) * previous.width + sourceX]);
					}
				}
				current.depths[std::size_t(y) * current.width + x] = value;
			}
		}
	}
	built_ = true;
	return true;
}

std::uint32_t HierarchicalDepthBuffer::width(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? levels_[level].width : 0;
}

std::uint32_t HierarchicalDepthBuffer::height(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? levels_[level].height : 0;
}

float HierarchicalDepthBuffer::conservativeDepth(std::uint32_t level, std::uint32_t x,
												 std::uint32_t y) const noexcept
{
	if (level >= levels_.size()) return 0.0f;
	const Level& current = levels_[level];
	if (x >= current.width || y >= current.height) return 0.0f;
	return current.depths[std::size_t(y) * current.width + x];
}

OcclusionVerdict HierarchicalDepthBuffer::test(const Elv::Util::Aabb& bounds,
											   const glm::mat4& viewProjection) const noexcept
{
	if (!isValid() || !built_ || bounds.isEmpty()) return OcclusionVerdict::Unknown;
	const Level& base = levels_.front();

	float minimumX = std::numeric_limits<float>::infinity();
	float minimumY = std::numeric_limits<float>::infinity();
	float minimumZ = std::numeric_limits<float>::infinity();
	float maximumX = -std::numeric_limits<float>::infinity();
	float maximumY = -std::numeric_limits<float>::infinity();
	float maximumZ = -std::numeric_limits<float>::infinity();
	for (const glm::vec3& corner : bounds.corners()) {
		const glm::vec4 clip = viewProjection * glm::vec4(corner, 1.0f);
		// A corner on or behind the eye has no projected position; the box's screen extent is
		// unbounded, so the only safe answer is "draw it".
		if (!(clip.w > 1.0e-6f)) return OcclusionVerdict::Visible;
		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		minimumX = std::min(minimumX, ndc.x);
		maximumX = std::max(maximumX, ndc.x);
		minimumY = std::min(minimumY, ndc.y);
		maximumY = std::max(maximumY, ndc.y);
		minimumZ = std::min(minimumZ, ndc.z);
		maximumZ = std::max(maximumZ, ndc.z);
	}

	// Window-space depth, matching the image convention.
	const auto toWindowDepth = [this](float z) {
		return clipDepth_ == Elv::Util::ClipDepthRange::ZeroToOne ? z : z * 0.5f + 0.5f;
	};
	const float depthA = toWindowDepth(minimumZ);
	const float depthB = toWindowDepth(maximumZ);
	// The depth the candidate would write closest to the eye: the smallest for a conventional
	// range and the largest for reverse-Z.
	const float candidateDepth = polarity_ == DepthPolarity::ZeroIsNear ? std::min(depthA, depthB)
																	   : std::max(depthA, depthB);

	// Pixel rectangle; the image contract puts row 0 at NDC y = +1.
	const float left = (minimumX * 0.5f + 0.5f) * static_cast<float>(base.width);
	const float right = (maximumX * 0.5f + 0.5f) * static_cast<float>(base.width);
	const float top = (0.5f - maximumY * 0.5f) * static_cast<float>(base.height);
	const float bottom = (0.5f - minimumY * 0.5f) * static_cast<float>(base.height);

	const auto clampTo = [](float value, std::uint32_t limit) {
		if (!(value > 0.0f)) return 0u;
		if (value >= static_cast<float>(limit)) return limit;
		return static_cast<std::uint32_t>(value);
	};
	const std::uint32_t xBegin = clampTo(std::floor(left), base.width);
	const std::uint32_t xEnd = clampTo(std::ceil(right), base.width);
	const std::uint32_t yBegin = clampTo(std::floor(top), base.height);
	const std::uint32_t yEnd = clampTo(std::ceil(bottom), base.height);
	if (xBegin >= xEnd || yBegin >= yEnd) return OcclusionVerdict::Visible;

	// Use the deepest level whose texel still has a chance of fitting inside the candidate's
	// rectangle. A tile that sticks out includes depths from geometry the candidate does not
	// cover, which can only make the test more permissive - never less - so a coarse level is
	// safe; a level that would collapse the rectangle is not useful, hence the bound.
	std::uint32_t level = 0;
	while (level + 1 < levelCount() && ((xEnd - xBegin) >> (level + 1)) >= 1 &&
		   ((yEnd - yBegin) >> (level + 1)) >= 1) {
		++level;
	}
	const Level& current = levels_[level];
	const std::uint32_t scale = 1u << level;
	const std::uint32_t tileXBegin = xBegin >> level;
	const std::uint32_t tileXEnd = std::min(current.width, (xEnd + scale - 1u) >> level);
	const std::uint32_t tileYBegin = yBegin >> level;
	const std::uint32_t tileYEnd = std::min(current.height, (yEnd + scale - 1u) >> level);
	if (tileXBegin >= tileXEnd || tileYBegin >= tileYEnd) return OcclusionVerdict::Visible;

	for (std::uint32_t y = tileYBegin; y < tileYEnd; ++y) {
		for (std::uint32_t x = tileXBegin; x < tileXEnd; ++x) {
			const float occluder = current.depths[std::size_t(y) * current.width + x];
			// One tile with a nearer depth and the candidate may poke through: keep it.
			if (!isBehind(polarity_, candidateDepth, occluder)) return OcclusionVerdict::Visible;
		}
	}
	return OcclusionVerdict::Occluded;
}

OcclusionGate::~OcclusionGate() = default;

HierarchicalOcclusionGate::HierarchicalOcclusionGate(const HierarchicalDepthBuffer* buffer,
													 const glm::mat4* viewProjection) noexcept
	: buffer_(buffer), viewProjection_(viewProjection)
{
}

bool HierarchicalOcclusionGate::isReady() const noexcept
{
	return buffer_ != nullptr && viewProjection_ != nullptr && buffer_->isBuilt();
}

OcclusionVerdict HierarchicalOcclusionGate::test(const Elv::Util::Aabb& bounds) const
{
	if (!isReady()) return OcclusionVerdict::Unknown;
	return buffer_->test(bounds, *viewProjection_);
}

OcclusionVerdict QueryOcclusionGate::test(const Elv::Util::Aabb& bounds) const
{
	(void)bounds;
	return OcclusionVerdict::Unknown;
}

std::size_t cullBoxes(const Elv::Util::Frustum& frustum, const OcclusionGate* gate,
					  std::span<const Elv::Util::Aabb> boxes,
					  std::span<std::uint32_t> visible) noexcept
{
	const std::size_t limit = std::min(boxes.size(), visible.size());
	const bool useGate = gate != nullptr && gate->isReady();
	std::size_t count = 0;
	for (std::size_t index = 0; index < limit; ++index) {
		if (frustum.classify(boxes[index]) == Elv::Util::Visibility::Outside) continue;
		if (useGate && gate->test(boxes[index]) == OcclusionVerdict::Occluded) continue;
		visible[count++] = static_cast<std::uint32_t>(index);
	}
	return count;
}

} // namespace Gfx
} // namespace Lotte
