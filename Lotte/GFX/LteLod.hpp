#ifndef LTELOD_HPP
#define LTELOD_HPP
/**
 * @file LteLod.hpp
 * @brief Abstract LOD chain and stateful selector around `screenSpaceError` / `selectLod`.
 *
 * This is deliberately not a geometry simplifier or a `.lmesh` producer: it is the renderer-facing
 * choice seam, with descending screen-space thresholds, a shadow-bias hook and hysteresis/debounce
 * state. The default `TheLodChain`/selection delegates to the existing pure helpers in
 * `LteInstancing.hpp`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Ordered LOD levels and their screen-space thresholds, finest first. */
struct LodChain {
	/// @brief Descending error bounds, one fewer than the level count; see `selectLod`.
	std::vector<float> thresholds;
	/// @brief Base shadow bias multiplier; coarser levels scale it through @ref shadowBiasFor.
	float shadowBias = 1.0f;

	/** @brief Number of levels, including level 0. */
	[[nodiscard]] std::size_t levelCount() const noexcept { return thresholds.size() + 1u; }
	/** @brief Delegates to `selectLod(error, thresholds)`. */
	[[nodiscard]] std::size_t select(float error) const noexcept
	{
		return selectLod(error, thresholds);
	}
	/** @brief Shadow-bias hook for a level; grows linearly with the level index. */
	[[nodiscard]] float shadowBiasFor(std::size_t level) const noexcept
	{
		return shadowBias * (1.0f + 0.25f * float(level));
	}
};

/**
 * @brief Stateful LOD selector with boundary hysteresis and optional frame debounce.
 *
 * A transition only passes when the error clears the boundary by `hysteresis` (fractional) and,
 * when `holdFrames` is non-zero, remains a candidate for that many calls.
 */
class LodSelector {
public:
	explicit LodSelector(float hysteresis = 0.1f, std::uint32_t holdFrames = 0) noexcept
		: hysteresis_(std::max(hysteresis, 0.0f))
		, holdFrames_(holdFrames)
	{
	}

	[[nodiscard]] std::size_t current() const noexcept { return current_; }
	[[nodiscard]] std::uint32_t holdFrames() const noexcept { return holdFrames_; }

	/** @brief Selects a level for @p error, applying hysteresis and debounce. */
	[[nodiscard]] std::size_t select(const LodChain& chain, float error) noexcept
	{
		const std::size_t candidate = chain.select(error);
		if (candidate == current_) {
			pending_ = current_;
			pendingFrames_ = 0;
			return current_;
		}
		bool accept = false;
		if (candidate > current_) {
			// Coarser: must fall clearly below the current level's lower boundary.
			if (current_ < chain.thresholds.size()) {
				const float boundary = chain.thresholds[current_];
				accept = error < boundary * (1.0f - hysteresis_);
			}
		} else {
			// Finer: must rise clearly above the target level's upper boundary.
			if (candidate < chain.thresholds.size()) {
				const float boundary = chain.thresholds[candidate];
				accept = error > boundary * (1.0f + hysteresis_);
			}
		}
		if (!accept)
			return current_;
		if (holdFrames_ == 0) {
			current_ = candidate;
			pending_ = current_;
			pendingFrames_ = 0;
			return current_;
		}
		if (pending_ == candidate) {
			++pendingFrames_;
		} else {
			pending_ = candidate;
			pendingFrames_ = 1;
		}
		if (pendingFrames_ >= holdFrames_) {
			current_ = candidate;
			pendingFrames_ = 0;
		}
		return current_;
	}

	/** @brief Resets to level 0 and clears any pending transition. */
	void reset() noexcept
	{
		current_ = 0;
		pending_ = 0;
		pendingFrames_ = 0;
	}

private:
	float hysteresis_ = 0.1f;
	std::uint32_t holdFrames_ = 0;
	std::size_t current_ = 0;
	std::size_t pending_ = 0;
	std::uint32_t pendingFrames_ = 0;
};

/**
 * @brief Owns one mesh per LOD level and selects a level from camera distance.
 *
 * This is the producer side of `LodChain`: levels are ordered finest first and each level's
 * projected sphere size is compared with @ref LodChain::thresholds. It is a runtime
 * selection seam, not an automatic mesh simplifier; an importer/bake can fill the levels.
 */
class LodMeshChain {
public:
	LodMeshChain() = default;
	explicit LodMeshChain(LodChain chain) noexcept : chain_(std::move(chain)) {}

	/** @brief Appends one level, finest first. */
	void addLevel(MeshData mesh) { levels_.push_back(std::move(mesh)); }
	/** @brief Number of mesh levels. */
	[[nodiscard]] std::size_t levelCount() const noexcept { return levels_.size(); }
	/** @brief The selection thresholds. */
	[[nodiscard]] const LodChain& chain() const noexcept { return chain_; }
	/** @brief The mesh at @p level, or null when out of range. */
	[[nodiscard]] const MeshData* mesh(std::size_t level) const noexcept
	{
		return level < levels_.size() ? &levels_[level] : nullptr;
	}
	/** @brief Selects a level from the projected bounding sphere of @p radius at @p centre. */
	[[nodiscard]] std::size_t select(const glm::vec3& cameraPosition, const glm::vec3& centre,
					 float radius, float fovYRadians,
					 float viewportHeight) const noexcept
	{
		if (levels_.empty()) return 0u;
		const float error = screenSpaceError(radius,
			glm::length(centre - cameraPosition), fovYRadians, viewportHeight);
		return std::min(chain_.select(error), levels_.size() - 1u);
	}

private:
	LodChain chain_;
	std::vector<MeshData> levels_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTELOD_HPP
