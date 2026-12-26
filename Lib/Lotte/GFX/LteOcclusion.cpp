/**
 * @file LteOcclusion.cpp
 * @brief The conservative depth pyramid and the occlusion-gate composition.
 *
 * The pyramid stores two values per texel per level, both from one 2x2 pass. The *farthest* depth
 * of the footprint (the *nearest* under reverse-Z) is "the last depth at which something was
 * actually drawn here" and makes an occlusion test a proof rather than an estimate; the *nearest*
 * depth is its mirror image, the value a Hi-Z screen-space ray march reads to skip a tile the ray
 * passes entirely in front of.
 */
#include "LteOcclusion.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Neutral element of the farthest reduction: a value that occludes nothing.
float neutralDepth(DepthPolarity polarity) noexcept
{
	return polarity == DepthPolarity::ZeroIsNear ? 0.0f : 1.0f;
}

/// @brief Neutral element of the nearest reduction: the far end, so `nearer(neutral, x) == x`.
float neutralNearestDepth(DepthPolarity polarity) noexcept
{
	return polarity == DepthPolarity::ZeroIsNear ? 1.0f : 0.0f;
}

/// @brief Reduces two depths to the conservative (farther) one.
float fartherDepth(DepthPolarity polarity, float first, float second) noexcept
{
	return polarity == DepthPolarity::ZeroIsNear ? std::max(first, second) : std::min(first, second);
}

/// @brief Reduces two depths to the nearest one - the counterpart of @ref fartherDepth.
float nearerDepth(DepthPolarity polarity, float first, float second) noexcept
{
	return polarity == DepthPolarity::ZeroIsNear ? std::min(first, second) : std::max(first, second);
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
	const float neutralNearest = neutralNearestDepth(polarity_);
	levels_.push_back(Level { width, height,
							  std::vector<float>(std::size_t(width) * height, neutral),
							  std::vector<float>(std::size_t(width) * height, neutralNearest) });
	while (levels_.back().width > 1 || levels_.back().height > 1) {
		const Level& previous = levels_.back();
		const std::uint32_t nextWidth = std::max(1u, previous.width / 2u);
		const std::uint32_t nextHeight = std::max(1u, previous.height / 2u);
		levels_.push_back(Level { nextWidth, nextHeight,
								  std::vector<float>(std::size_t(nextWidth) * nextHeight, neutral),
								  std::vector<float>(std::size_t(nextWidth) * nextHeight,
													 neutralNearest) });
	}
}

bool HierarchicalDepthBuffer::build(std::span<const float> depth)
{
	if (!isValid()) return false;
	Level& base = levels_.front();
	if (depth.size() != std::size_t(base.width) * base.height) return false;
	// Level 0 holds the image itself in both channels: the farthest and the nearest of a single
	// texel are the texel.
	std::copy(depth.begin(), depth.end(), base.farthest.begin());
	std::copy(depth.begin(), depth.end(), base.nearest.begin());

	for (std::size_t level = 1; level < levels_.size(); ++level) {
		const Level& previous = levels_[level - 1];
		Level& current = levels_[level];
		for (std::uint32_t y = 0; y < current.height; ++y) {
			for (std::uint32_t x = 0; x < current.width; ++x) {
				float farthest = neutralDepth(polarity_);
				float nearest = neutralNearestDepth(polarity_);
				for (std::uint32_t offsetY = 0; offsetY < 2; ++offsetY) {
					for (std::uint32_t offsetX = 0; offsetX < 2; ++offsetX) {
						// Odd sizes repeat their last row/column instead of reading past it.
						const std::uint32_t sourceX = std::min(previous.width - 1, x * 2 + offsetX);
						const std::uint32_t sourceY = std::min(previous.height - 1, y * 2 + offsetY);
						const std::size_t source =
							std::size_t(sourceY) * previous.width + sourceX;
						farthest = fartherDepth(polarity_, farthest, previous.farthest[source]);
						nearest = nearerDepth(polarity_, nearest, previous.nearest[source]);
					}
				}
				const std::size_t target = std::size_t(y) * current.width + x;
				current.farthest[target] = farthest;
				current.nearest[target] = nearest;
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
	return current.farthest[std::size_t(y) * current.width + x];
}

float HierarchicalDepthBuffer::nearestDepth(std::uint32_t level, std::uint32_t x,
											std::uint32_t y) const noexcept
{
	if (level >= levels_.size()) return 0.0f;
	const Level& current = levels_[level];
	if (x >= current.width || y >= current.height) return 0.0f;
	return current.nearest[std::size_t(y) * current.width + x];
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
			const float occluder = current.farthest[std::size_t(y) * current.width + x];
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

namespace {

float farPlaneDepth(DepthPolarity polarity) noexcept
{
	return polarity == DepthPolarity::ZeroIsNear ? 1.0f : 0.0f;
}

float nearPlaneDistance(const glm::vec4& clip, Elv::Util::ClipDepthRange range) noexcept
{
	return range == Elv::Util::ClipDepthRange::ZeroToOne ? clip.z : clip.z + clip.w;
}

/// @brief Sutherland-Hodgman clip of a triangle against the near plane in homogeneous clip space.
std::vector<glm::vec4> clipNearPlane(std::span<const glm::vec4, 3> triangle,
									 Elv::Util::ClipDepthRange range)
{
	std::vector<glm::vec4> clipped;
	clipped.reserve(4);
	for (std::size_t index = 0; index < 3; ++index) {
		const glm::vec4& current = triangle[index];
		const glm::vec4& next = triangle[(index + 1) % 3];
		const float currentDistance = nearPlaneDistance(current, range);
		const float nextDistance = nearPlaneDistance(next, range);
		const bool currentInside = currentDistance >= 0.0f;
		const bool nextInside = nextDistance >= 0.0f;
		if (currentInside)
			clipped.push_back(current);
		if (currentInside != nextInside) {
			const float denominator = currentDistance - nextDistance;
			const float t = std::abs(denominator) > 1e-20f ? currentDistance / denominator : 0.0f;
			clipped.push_back(current + (next - current) * std::clamp(t, 0.0f, 1.0f));
		}
	}
	return clipped;
}

} // namespace

std::vector<float> rasterizeOccluderDepth(std::span<const OccluderTriangle> triangles,
		std::uint32_t width, std::uint32_t height, const glm::mat4& viewProjection,
		DepthPolarity polarity, Elv::Util::ClipDepthRange clipDepth)
{
	if (width == 0 || height == 0)
		return {};
	const float farValue = farPlaneDepth(polarity);
	std::vector<float> depth(std::size_t(width) * height, farValue);
	const auto rasterize = [&](const glm::vec4& a, const glm::vec4& b, const glm::vec4& c) {
		if (a.w <= 1e-6f || b.w <= 1e-6f || c.w <= 1e-6f)
			return;
		const glm::vec3 ndcA = glm::vec3(a) / a.w;
		const glm::vec3 ndcB = glm::vec3(b) / b.w;
		const glm::vec3 ndcC = glm::vec3(c) / c.w;
		const auto windowDepth = [clipDepth](float ndcDepth) {
			return clipDepth == Elv::Util::ClipDepthRange::ZeroToOne
				? ndcDepth : ndcDepth * 0.5f + 0.5f;
		};
		const auto toScreen = [width, height](const glm::vec3& ndc) {
			return glm::fvec3((ndc.x * 0.5f + 0.5f) * float(width),
				(0.5f - ndc.y * 0.5f) * float(height), 0.0f);
		};
		glm::fvec3 p0 = toScreen(ndcA);
		glm::fvec3 p1 = toScreen(ndcB);
		glm::fvec3 p2 = toScreen(ndcC);
		p0.z = windowDepth(ndcA.z);
		p1.z = windowDepth(ndcB.z);
		p2.z = windowDepth(ndcC.z);
		const float area = (p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x);
		if (std::abs(area) <= 1e-10f)
			return;
		const int minX = std::max(0, static_cast<int>(std::floor(std::min(p0.x, std::min(p1.x, p2.x)))));
		const int maxX = std::min(static_cast<int>(width) - 1,
			static_cast<int>(std::ceil(std::max(p0.x, std::max(p1.x, p2.x)))));
		const int minY = std::max(0, static_cast<int>(std::floor(std::min(p0.y, std::min(p1.y, p2.y)))));
		const int maxY = std::min(static_cast<int>(height) - 1,
			static_cast<int>(std::ceil(std::max(p0.y, std::max(p1.y, p2.y)))));
		const float inverseArea = 1.0f / area;
		for (int y = minY; y <= maxY; ++y) {
			for (int x = minX; x <= maxX; ++x) {
				const float px = float(x) + 0.5f;
				const float py = float(y) + 0.5f;
				const float w0 = ((p1.x - px) * (p2.y - py) - (p1.y - py) * (p2.x - px)) * inverseArea;
				const float w1 = ((p2.x - px) * (p0.y - py) - (p2.y - py) * (p0.x - px)) * inverseArea;
				const float w2 = 1.0f - w0 - w1;
				if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f)
					continue;
				const float pixelDepth = w0 * p0.z + w1 * p1.z + w2 * p2.z;
				if (pixelDepth < 0.0f || pixelDepth > 1.0f)
					continue;
				float& destination = depth[std::size_t(y) * width + std::size_t(x)];
				if (polarity == DepthPolarity::ZeroIsNear) {
					destination = std::min(destination, pixelDepth);
				} else {
					destination = std::max(destination, pixelDepth);
				}
			}
		}
	};

	for (const OccluderTriangle& triangle : triangles) {
		const glm::vec4 clipA = viewProjection * glm::vec4(triangle.a, 1.0f);
		const glm::vec4 clipB = viewProjection * glm::vec4(triangle.b, 1.0f);
		const glm::vec4 clipC = viewProjection * glm::vec4(triangle.c, 1.0f);
		const std::array<glm::vec4, 3> input { clipA, clipB, clipC };
		const std::vector<glm::vec4> polygon = clipNearPlane(input, clipDepth);
		if (polygon.size() < 3)
			continue;
		for (std::size_t index = 1; index + 1 < polygon.size(); ++index)
			rasterize(polygon[0], polygon[index], polygon[index + 1]);
	}
	return depth;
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

std::size_t cullBoxes(const Elv::Util::Frustum& frustum,
					  std::span<const std::uint8_t> verdicts,
					  std::span<const Elv::Util::Aabb> boxes,
					  std::span<std::uint32_t> visible) noexcept
{
	const std::size_t limit = std::min(boxes.size(), visible.size());
	std::size_t count = 0;
	for (std::size_t index = 0; index < limit; ++index) {
		if (frustum.classify(boxes[index]) == Elv::Util::Visibility::Outside) continue;
		if (index < verdicts.size() && verdicts[index] != 0u) continue;
		visible[count++] = static_cast<std::uint32_t>(index);
	}
	return count;
}

void CompositeOcclusionGate::addGate(const OcclusionGate* gate)
{
	if (gate != nullptr)
		gates_.push_back(gate);
}

void CompositeOcclusionGate::clear() noexcept
{
	gates_.clear();
}

bool CompositeOcclusionGate::isReady() const noexcept
{
	for (const OcclusionGate* gate : gates_) {
		if (gate != nullptr && gate->isReady())
			return true;
	}
	return false;
}

OcclusionVerdict CompositeOcclusionGate::test(const Elv::Util::Aabb& bounds) const
{
	bool anyReady = false;
	for (const OcclusionGate* gate : gates_) {
		if (gate == nullptr || !gate->isReady())
			continue;
		anyReady = true;
		if (gate->test(bounds) == OcclusionVerdict::Occluded)
			return OcclusionVerdict::Occluded;
	}
	return anyReady ? OcclusionVerdict::Visible : OcclusionVerdict::Unknown;
}

QueryOcclusionGate::QueryOcclusionGate(QueryOcclusionGate&& other) noexcept
	: pool_(std::move(other.pool_))
	, results(std::move(other.results))
	, resolved(other.resolved)
	, slotsPerFrame_(other.slotsPerFrame_)
	, frameRingSize_(other.frameRingSize_)
	, frameCursor_(other.frameCursor_)
	, framesRecorded_(other.framesRecorded_)
	, ringTags_(std::move(other.ringTags_))
	, lastFirstQuery(other.lastFirstQuery)
{
	other.resolved = 0;
	other.slotsPerFrame_ = 0;
	other.frameRingSize_ = 1u;
	other.frameCursor_ = 0u;
	other.framesRecorded_ = 0u;
	rebindRingTags();
}

QueryOcclusionGate& QueryOcclusionGate::operator=(QueryOcclusionGate&& other) noexcept
{
	if (this == &other)
		return *this;
	pool_ = std::move(other.pool_);
	results = std::move(other.results);
	resolved = other.resolved;
	slotsPerFrame_ = other.slotsPerFrame_;
	frameRingSize_ = other.frameRingSize_;
	frameCursor_ = other.frameCursor_;
	framesRecorded_ = other.framesRecorded_;
	ringTags_ = std::move(other.ringTags_);
	lastFirstQuery = other.lastFirstQuery;
	other.resolved = 0;
	other.slotsPerFrame_ = 0;
	other.frameRingSize_ = 1u;
	other.frameCursor_ = 0u;
	other.framesRecorded_ = 0u;
	rebindRingTags();
	return *this;
}

void QueryOcclusionGate::rebindRingTags() noexcept
{
	for (const std::unique_ptr<ReadbackTag>& tag : ringTags_) {
		if (tag)
			tag->gate = this;
	}
}

void QueryOcclusionGate::reset(std::size_t queryCount)
{
	results.assign(queryCount, static_cast<std::int8_t>(-1));
	resolved = 0;
}

void QueryOcclusionGate::setQueryResult(std::uint32_t query, bool visible)
{
	if (query >= results.size())
		return;
	if (results[query] < 0)
		++resolved;
	results[query] = visible ? 1 : 0;
}

void QueryOcclusionGate::clearResults() noexcept
{
	std::fill(results.begin(), results.end(), static_cast<std::int8_t>(-1));
	resolved = 0;
}

bool QueryOcclusionGate::createPool(CommandBuffer& commands, std::size_t queryCount,
				    std::uint32_t framesInFlight)
{
	if (queryCount == 0)
		return false;
	frameRingSize_ = std::max(1u, framesInFlight);
	slotsPerFrame_ = queryCount;
	frameCursor_ = 0u;
	framesRecorded_ = 0u;
	const std::size_t totalQueries = queryCount * static_cast<std::size_t>(frameRingSize_);
	pool_ = KldOopDetail::createQueryPool(commands, Kld::QueryType::Occlusion,
					      static_cast<std::uint32_t>(totalQueries));
	ringTags_.clear();
	ringTags_.reserve(frameRingSize_);
	for (std::uint32_t slot = 0u; slot < frameRingSize_; ++slot) {
		auto tag = std::make_unique<ReadbackTag>();
		tag->gate = this;
		tag->firstQuery = static_cast<std::uint32_t>(slot * slotsPerFrame_);
		tag->ringMode = true;
		ringTags_.push_back(std::move(tag));
	}
	reset(totalQueries);
	return pool_.id() != 0;
}

std::uint32_t QueryOcclusionGate::frameQueryOffset(std::uint32_t frameSlot) const noexcept
{
	if (frameRingSize_ == 0u || slotsPerFrame_ == 0u)
		return 0u;
	return (frameSlot % frameRingSize_) * static_cast<std::uint32_t>(slotsPerFrame_);
}

void QueryOcclusionGate::beginFrame(CommandBuffer& commands)
{
	if (pool_.id() == 0 || slotsPerFrame_ == 0u)
		return;
	const std::uint32_t offset = frameQueryOffset(frameCursor_);
	const std::uint32_t count = static_cast<std::uint32_t>(slotsPerFrame_);
	if (framesRecorded_ >= frameRingSize_ && frameCursor_ < ringTags_.size()
	    && ringTags_[frameCursor_]) {
		pool_.readResults(offset, count, &QueryOcclusionGate::ringReadback,
				  ringTags_[frameCursor_].get());
	}
	resetRange(commands, offset, count);
}

void QueryOcclusionGate::beginForFrame(CommandBuffer& commands, std::uint32_t localQuery) const
{
	if (pool_.id() == 0 || localQuery >= slotsPerFrame_)
		return;
	begin(commands, frameQueryOffset(frameCursor_) + localQuery);
}

void QueryOcclusionGate::endForFrame(CommandBuffer& commands, std::uint32_t localQuery) const
{
	if (pool_.id() == 0 || localQuery >= slotsPerFrame_)
		return;
	end(commands, frameQueryOffset(frameCursor_) + localQuery);
}

void QueryOcclusionGate::endFrame(CommandBuffer& commands)
{
	(void)commands;
	if (pool_.id() == 0 || slotsPerFrame_ == 0u)
		return;
	++framesRecorded_;
	frameCursor_ = (frameCursor_ + 1u) % std::max(1u, frameRingSize_);
}

void QueryOcclusionGate::resetRange(CommandBuffer& commands, std::uint32_t firstQuery,
				    std::uint32_t queryCount) const
{
	(void)commands;
	if (pool_.id() == 0)
		return;
	const std::uint32_t total = static_cast<std::uint32_t>(results.size());
	const std::uint32_t count = queryCount == 0 ? (firstQuery < total ? total - firstQuery : 0)
						    : queryCount;
	if (count != 0 && firstQuery < total)
		pool_.reset(firstQuery, std::min(count, total - firstQuery));
}

void QueryOcclusionGate::begin(CommandBuffer& commands, std::uint32_t query) const
{
	(void)commands;
	if (pool_.id() != 0)
		pool_.begin(query);
}

void QueryOcclusionGate::end(CommandBuffer& commands, std::uint32_t query) const
{
	(void)commands;
	if (pool_.id() != 0)
		pool_.end(query);
}

void QueryOcclusionGate::readResults(CommandBuffer& commands, std::uint32_t firstQuery,
				     std::uint32_t queryCount) const
{
	(void)commands;
	if (pool_.id() == 0)
		return;
	const std::uint32_t total = static_cast<std::uint32_t>(results.size());
	const std::uint32_t count = queryCount == 0 ? (firstQuery < total ? total - firstQuery : 0)
						    : std::min(queryCount, firstQuery < total ? total - firstQuery : 0);
	if (count == 0)
		return;
	lastFirstQuery = firstQuery;
	pool_.readResults(firstQuery, count, &QueryOcclusionGate::queryReadback,
			  const_cast<QueryOcclusionGate*>(this));
}

void QueryOcclusionGate::queryReadback(const std::uint64_t* values, std::uint32_t count,
				       void* userData)
{
	if (userData == nullptr || values == nullptr)
		return;
	static_cast<QueryOcclusionGate*>(userData)->applyQueryResults(values, count);
}

void QueryOcclusionGate::ringReadback(const std::uint64_t* values, std::uint32_t count,
				      void* userData)
{
	if (userData == nullptr || values == nullptr)
		return;
	const auto* tag = static_cast<const ReadbackTag*>(userData);
	if (tag->gate == nullptr)
		return;
	const std::uint32_t limit = std::min<std::uint32_t>(
		count, static_cast<std::uint32_t>(tag->gate->results.size()));
	for (std::uint32_t i = 0; i < limit; ++i)
		tag->gate->setQueryResult(i, values[i] != 0);
}

void QueryOcclusionGate::applyQueryResults(const std::uint64_t* values, std::uint32_t count)
{
	if (values == nullptr)
		return;
	for (std::uint32_t i = 0; i < count; ++i)
		setQueryResult(lastFirstQuery + i, values[i] != 0);
}

OcclusionVerdict QueryOcclusionGate::testQuery(std::uint32_t query) const noexcept
{
	if (query >= results.size() || results[query] < 0)
		return OcclusionVerdict::Unknown;
	return results[query] != 0 ? OcclusionVerdict::Visible : OcclusionVerdict::Occluded;
}

OccluderDepthImage buildOccluderDepthImage(std::span<const OccluderTriangle> triangles,
		std::uint32_t width, std::uint32_t height, const glm::mat4& viewProjection,
		DepthPolarity polarity, Elv::Util::ClipDepthRange clipDepth)
{
	OccluderDepthImage image;
	if (width == 0 || height == 0)
		return image;
	image.depth = rasterizeOccluderDepth(triangles, width, height, viewProjection, polarity, clipDepth);
	image.hierarchy.reset(width, height, polarity, clipDepth);
	image.hierarchy.build(image.depth);
	return image;
}

OccluderDepthImage readbackOccluderDepthImage(std::uint32_t width, std::uint32_t height,
		const OccluderDepthReadback& readback, DepthPolarity polarity,
		Elv::Util::ClipDepthRange clipDepth)
{
	OccluderDepthImage image;
	if (width == 0 || height == 0 || !readback)
		return image;
	image.depth.assign(std::size_t(width) * height,
		polarity == DepthPolarity::ZeroIsNear ? 1.0f : 0.0f);
	if (!readback(image.depth)) {
		image.depth.clear();
		return image;
	}
	image.hierarchy.reset(width, height, polarity, clipDepth);
	image.hierarchy.build(image.depth);
	return image;
}

} // namespace Gfx
} // namespace Lotte
