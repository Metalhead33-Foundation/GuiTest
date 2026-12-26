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
#include <Lotte/Material/LteTransparency.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Elv {
namespace Io {
class Device;
} // namespace Io
} // namespace Elv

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

/** @brief Result of one @ref LodCrossfadeSelector::update call. */
struct LodCrossfadeResult {
	/// @brief Target (incoming) LOD level index.
	std::size_t currentLevel = 0u;
	/// @brief Outgoing LOD level index while a crossfade is active.
	std::size_t previousLevel = 0u;
	/// @brief Blend factor in `[0, 1]`: `0` = outgoing only, `1` = incoming only.
	float blend = 1.0f;

	/// @brief True while both outgoing and incoming levels participate in the fade.
	[[nodiscard]] bool isCrossfading() const noexcept
	{
		return previousLevel != currentLevel && blend < 1.0f;
	}
	/// @brief Coverage weight for the incoming LOD level.
	[[nodiscard]] float incomingAlpha() const noexcept
	{
		return isCrossfading() ? blend : 1.0f;
	}
	/// @brief Coverage weight for the outgoing LOD level.
	[[nodiscard]] float outgoingAlpha() const noexcept
	{
		return isCrossfading() ? (1.0f - blend) : 0.0f;
	}
};

/**
 * @brief Stateful LOD selector with hysteresis, frame debounce and timed crossfade blending.
 *
 * Wraps @ref LodSelector so boundary transitions ramp smoothly over `durationSeconds` instead of
 * popping. If the target reverses back to the outgoing level mid-fade, the blend flips cleanly
 * from `1 - blend`.
 */
class LodCrossfadeSelector {
public:
	explicit LodCrossfadeSelector(float durationSeconds = 0.25f, float hysteresis = 0.1f,
			std::uint32_t holdFrames = 0u) noexcept
		: selector_(hysteresis, holdFrames)
		, durationSeconds_(std::max(durationSeconds, 0.0f))
	{
	}

	/// @brief Current target LOD level index.
	[[nodiscard]] std::size_t current() const noexcept { return current_; }
	/// @brief Crossfade duration in seconds (`0` snaps immediately).
	[[nodiscard]] float durationSeconds() const noexcept { return durationSeconds_; }
	/// @brief Sets the crossfade duration in seconds (clamped to `>= 0`).
	void setDurationSeconds(float seconds) noexcept
	{
		durationSeconds_ = std::max(seconds, 0.0f);
	}

	/**
	 * @brief Advances the active fade and evaluates @p chain for @p error.
	 * @param chain Threshold chain ordered finest first.
	 * @param error Current screen-space error.
	 * @param deltaSeconds Elapsed frame time in seconds (negative values are clamped to 0).
	 * @return Outgoing/incoming levels and blend factor in `[0, 1]`.
	 */
	[[nodiscard]] LodCrossfadeResult update(const LodChain& chain, float error,
			float deltaSeconds) noexcept
	{
		const float dt = std::max(deltaSeconds, 0.0f);
		if (previous_ != current_) {
			if (durationSeconds_ <= 0.0f) {
				previous_ = current_;
				blend_ = 1.0f;
			} else {
				blend_ = Elv::Util::clamp01(blend_ + dt / durationSeconds_);
				if (blend_ >= 1.0f) {
					previous_ = current_;
					blend_ = 1.0f;
				}
			}
		}

		const std::size_t target = selector_.select(chain, error);
		if (target != current_) {
			if (durationSeconds_ <= 0.0f) {
				previous_ = target;
				current_ = target;
				blend_ = 1.0f;
			} else if (previous_ != current_ && target == previous_) {
				std::swap(previous_, current_);
				blend_ = 1.0f - blend_;
			} else {
				previous_ = current_;
				current_ = target;
				blend_ = 0.0f;
			}
		}
		return LodCrossfadeResult { current_, previous_, blend_ };
	}

	/// @brief Resets to level 0 with no active crossfade.
	void reset() noexcept
	{
		selector_.reset();
		previous_ = 0u;
		current_ = 0u;
		blend_ = 1.0f;
	}

private:
	LodSelector selector_;
	float durationSeconds_ = 0.25f;
	std::size_t previous_ = 0u;
	std::size_t current_ = 0u;
	float blend_ = 1.0f;
};

/**
 * @brief Screen-space dithered LOD crossfade test for the incoming level.
 *
 * Reuses `Material::interleavedGradientNoise` so coverage matches `blend` without sorting.
 */
[[nodiscard]] inline bool lodCrossfadeKeepIncoming(float blend, const glm::fvec2& screenPosition,
		std::uint32_t frame = 0u) noexcept
{
	const float coverage = Elv::Util::clamp01(blend);
	if (coverage >= 1.0f)
		return true;
	if (coverage <= 0.0f)
		return false;
	return Material::interleavedGradientNoise(screenPosition, frame) < coverage;
}

/**
 * @brief Complementary screen-space dithered LOD crossfade test for the outgoing level.
 *
 * Exact logical complement of @ref lodCrossfadeKeepIncoming so the two levels partition every
 * pixel with no holes and no double draw.
 */
[[nodiscard]] inline bool lodCrossfadeKeepOutgoing(float blend, const glm::fvec2& screenPosition,
		std::uint32_t frame = 0u) noexcept
{
	return !lodCrossfadeKeepIncoming(blend, screenPosition, frame);
}

/**
 * @brief Object-space dithered LOD crossfade test for the incoming level (no TAA required).
 *
 * Reuses `Material::objectSpaceNoise` with the same `cellSize`/`seed` contract as
 * `Material::hashedAlphaObjectSpace`.
 */
[[nodiscard]] inline bool lodCrossfadeKeepIncomingObjectSpace(float blend,
		const glm::vec3& objectPosition, float cellSize = 0.05f,
		std::uint32_t seed = 0u) noexcept
{
	const float coverage = Elv::Util::clamp01(blend);
	if (coverage >= 1.0f)
		return true;
	if (coverage <= 0.0f)
		return false;
	return Material::objectSpaceNoise(objectPosition, cellSize, seed) < coverage;
}

/**
 * @brief Complementary object-space dithered LOD crossfade test for the outgoing level.
 */
[[nodiscard]] inline bool lodCrossfadeKeepOutgoingObjectSpace(float blend,
		const glm::vec3& objectPosition, float cellSize = 0.05f,
		std::uint32_t seed = 0u) noexcept
{
	return !lodCrossfadeKeepIncomingObjectSpace(blend, objectPosition, cellSize, seed);
}

/** @brief Mesh draw pair emitted by @ref LodMeshChain::selectCrossfade. */
struct LodCrossfadeDraw {
	/// @brief Incoming (target) mesh, or `nullptr` when the chain has no levels.
	const MeshData* incoming = nullptr;
	/// @brief Outgoing mesh while crossfading; `nullptr` otherwise.
	const MeshData* outgoing = nullptr;
	/// @brief Clamped incoming level index.
	std::size_t incomingLevel = 0u;
	/// @brief Clamped outgoing level index.
	std::size_t outgoingLevel = 0u;
	/// @brief Crossfade blend factor in `[0, 1]`.
	float blend = 1.0f;

	/// @brief True when both outgoing and incoming meshes should be drawn with stipple masks.
	[[nodiscard]] bool isCrossfading() const noexcept
	{
		return outgoing != nullptr && outgoing != incoming && blend < 1.0f;
	}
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
	/**
	 * @brief Selects incoming/outgoing meshes and blend factor for a timed LOD crossfade.
	 */
	[[nodiscard]] LodCrossfadeDraw selectCrossfade(LodCrossfadeSelector& selector,
			const glm::vec3& cameraPosition, const glm::vec3& centre, float radius,
			float fovYRadians, float viewportHeight, float deltaSeconds) const noexcept
	{
		LodCrossfadeDraw draw;
		if (levels_.empty())
			return draw;
		const float error = screenSpaceError(radius,
			glm::length(centre - cameraPosition), fovYRadians, viewportHeight);
		const LodCrossfadeResult res = selector.update(chain_, error, deltaSeconds);
		const std::size_t maxLevel = levels_.size() - 1u;
		draw.incomingLevel = std::min(res.currentLevel, maxLevel);
		draw.outgoingLevel = std::min(res.previousLevel, maxLevel);
		draw.incoming = &levels_[draw.incomingLevel];
		draw.blend = res.blend;
		if (res.isCrossfading() && draw.outgoingLevel != draw.incomingLevel)
			draw.outgoing = &levels_[draw.outgoingLevel];
		return draw;
	}

private:
	LodChain chain_;
	std::vector<MeshData> levels_;
};

/**
 * @brief Loads a multi-LOD `.lmesh` chain from open devices, ordered finest first.
 * @param chain Threshold chain describing the levels.
 * @param devices One open `Elv::Io::Device*` per LOD level.
 * @param errorOut Optional output string receiving the first failure message.
 * @return The loaded `LodMeshChain`, or `std::nullopt` if any device is null or fails to read.
 */
[[nodiscard]] MH_LOTTE_API std::optional<LodMeshChain> loadLodMeshChain(
		const LodChain& chain, std::span<Elv::Io::Device* const> devices,
		std::string* errorOut = nullptr);

/**
 * @brief Automatic LOD simplifier: vertex clustering on a regular grid.
 *
 * Vertices whose positions fall in the same @p cellSize cube collapse to their centroid; every
 * vertex channel other than Position is copied from the cluster's first vertex, and triangles
 * that become degenerate are dropped while each source submesh keeps its material index and
 * range. A non-positive @p cellSize returns the source unchanged. This is deliberately a
 * conservative base LOD generator for importers/bakes, not a quadric-error simplifier.
 */
[[nodiscard]] inline MeshData simplifyMeshByClustering(const MeshData& source, float cellSize)
{
	if (!(cellSize > 0.0f) || source.vertexCount() == 0u) {
		return source;
	}
	const std::uint32_t stride = static_cast<std::uint32_t>(source.vertexLayout().stride());
	if (stride == 0u) {
		return MeshData(source.vertexLayout());
	}
	struct Cluster {
		glm::fvec3 sum { 0.0f };
		std::uint32_t count = 0u;
		std::uint32_t first = 0u;
	};
	std::map<std::array<int, 3>, std::uint32_t> cells;
	std::vector<Cluster> clusters;
	std::vector<std::uint32_t> remap(source.vertexCount(), 0u);
	std::array<float, 4> values {};
	for (std::uint32_t vertex = 0u; vertex < source.vertexCount(); ++vertex) {
		values.fill(0.0f);
		const std::size_t written = source.vertexChannel(vertex, VertexChannel::Position,
			values);
		const glm::fvec3 position = written >= 3u
			? glm::fvec3(values[0], values[1], values[2]) : glm::fvec3(0.0f);
		const int x = static_cast<int>(std::floor(position.x / cellSize));
		const int y = static_cast<int>(std::floor(position.y / cellSize));
		const int z = static_cast<int>(std::floor(position.z / cellSize));
		const auto [it, inserted] = cells.emplace(std::array<int, 3> { x, y, z },
			static_cast<std::uint32_t>(clusters.size()));
		if (inserted) {
			Cluster cluster;
			cluster.first = vertex;
			clusters.push_back(cluster);
		}
		const std::uint32_t id = it->second;
		clusters[id].sum += position;
		clusters[id].count += 1u;
		remap[vertex] = id;
	}
	MeshData result(source.vertexLayout());
	result.setName(source.name());
	std::vector<std::uint32_t> newIndex(clusters.size(), 0u);
	for (std::uint32_t id = 0u; id < clusters.size(); ++id) {
		const std::uint32_t index = result.pushVertex();
		newIndex[id] = index;
		const Cluster& cluster = clusters[id];
		for (std::uint32_t channelIndex = 0u; channelIndex < VertexChannelCount;
				++channelIndex) {
			const auto channel = static_cast<VertexChannel>(channelIndex);
			values.fill(0.0f);
			std::size_t written = source.vertexChannel(cluster.first, channel, values);
			if (channel == VertexChannel::Position && cluster.count > 0u) {
				const glm::fvec3 centroid = cluster.sum / float(cluster.count);
				values[0] = centroid.x;
				values[1] = centroid.y;
				values[2] = centroid.z;
				written = std::max<std::size_t>(written, 3u);
			}
			if (written > 0u) {
				result.setVertexChannel(index, channel,
					std::span<const float>(values.data(), written));
			}
		}
	}
	const auto appendRemapped = [&](std::uint32_t offset, std::uint32_t count,
			std::int32_t vertexOffset, std::uint32_t material) {
		std::vector<std::uint32_t> indices;
		indices.reserve(count);
		const auto indicesSpan = source.indices();
		for (std::uint32_t i = 0u; i < count && std::size_t(offset) + i < indicesSpan.size();
				++i) {
			const std::int64_t raw = static_cast<std::int64_t>(indicesSpan[offset + i])
				+ vertexOffset;
			if (raw < 0 || raw >= static_cast<std::int64_t>(remap.size())) {
				continue;
			}
			indices.push_back(newIndex[remap[static_cast<std::size_t>(raw)]]);
		}
		if (indices.size() < 3u) {
			return;
		}
		const std::uint32_t submesh = result.openSubmesh(material, 0);
		for (std::size_t i = 0u; i + 2u < indices.size(); i += 3u) {
			if (indices[i] == indices[i + 1u] || indices[i + 1u] == indices[i + 2u]
				|| indices[i] == indices[i + 2u]) {
				continue;
			}
			result.appendIndices(std::span<const std::uint32_t>(
				indices.data() + i, 3u));
		}
		result.closeSubmesh();
		(void)submesh;
	};
	if (source.submeshes().empty()) {
		appendRemapped(0u, source.indexCount(), 0, ~std::uint32_t(0));
	} else {
		for (const MeshSubmesh& submesh : source.submeshes()) {
			appendRemapped(submesh.indexOffset, submesh.indexCount, submesh.vertexOffset,
				submesh.material);
		}
	}
	return result;
}

} // namespace Gfx
} // namespace Lotte

#endif // LTELOD_HPP
