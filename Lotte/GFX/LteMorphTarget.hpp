#ifndef LTEMORPHTARGET_HPP
#define LTEMORPHTARGET_HPP
/**
 * @file LteMorphTarget.hpp
 * @brief The morph-target seam: per-vertex deltas and their weights, separate from the vertex layout.
 *
 * glTF stores blend shapes in `primitives[].targets[]` as accessors of **deltas**, not as extra
 * vertex channels. The importer records those accessors (`GltfPrimitive::targets`, `GltfMesh::weights`)
 * and this type is where a producer turns them into the CPU side of the future shader path. It is
 * deliberately a data holder plus the one CPU reference sum, not a second mesh type and not a
 * vertex layout: `docs/graphics/MATERIALS.md` §8.2 explains that both a morph target and a joint
 * palette are per-mesh parameters a vertex shader reads from a buffer, while the base positions
 * stay in `MeshData`.
 *
 * @section lte_morph_target_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | positions and deltas | `glm::vec3` | a vector type |
 * | the base mesh | `Gfx::MeshData` | a second vertex blob |
 * | target accessors | `GltfPrimitive::targets` | a second glTF parse |
 *
 * The GPU half (a delta buffer, a weight uniform and the vertex-shader add) is intentionally not
 * here yet; it lands with the skinning palette and shares its per-mesh buffer decision.
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One target's per-vertex deltas, in the same order as the base mesh. */
struct MorphTarget {
	/// @brief Position deltas; empty when the target does not move positions.
	std::vector<glm::fvec3> positions;
	/// @brief Normal deltas; empty when the target does not tilt normals.
	std::vector<glm::fvec3> normals;
	/// @brief Tangent deltas; empty when the target does not change tangents.
	std::vector<glm::fvec3> tangents;
};

/**
 * @brief A mesh's morph targets and the weights a host animates.
 *
 * Weights are stored in target order and default to zero. `displacement` and `normalDelta` are the
 * CPU reference for the shader's sum; the renderer can upload `deltas()` and `weights()` together
 * once the vertex stage reads them.
 */
class MH_LOTTE_API MorphTargetSet {
public:
	/** @brief Creates an empty set. */
	MorphTargetSet() = default;

	/** @brief Sets the number of base vertices the targets apply to. */
	void setVertexCount(std::uint32_t count) noexcept { vertexCount_ = count; }
	/** @brief Number of base vertices. */
	[[nodiscard]] std::uint32_t vertexCount() const noexcept { return vertexCount_; }

	/**
	 * @brief Adds a target and one weight for it.
	 * @param target Deltas; every non-empty array must have @ref vertexCount() entries.
	 * @return False when a delta array has the wrong length; the set is unchanged then.
	 */
	bool addTarget(MorphTarget target);
	/** @brief Number of targets. */
	[[nodiscard]] std::uint32_t targetCount() const noexcept
	{
		return static_cast<std::uint32_t>(targets_.size());
	}
	/** @brief The targets, in weight order. */
	[[nodiscard]] std::span<const MorphTarget> targets() const noexcept { return targets_; }

	/** @brief Sets one weight, clamped to `[0, 1]`; out-of-range indices are ignored. */
	void setWeight(std::uint32_t target, float weight) noexcept;
	/** @brief One weight, or zero when the index is out of range. */
	[[nodiscard]] float weight(std::uint32_t target) const noexcept;
	/** @brief Every weight, in target order. */
	[[nodiscard]] std::span<const float> weights() const noexcept { return weights_; }

	/**
	 * @brief The weighted position displacement at @p vertex.
	 * @param vertex Base-vertex index.
	 * @return The sum of `weight[t] * positions[t][vertex]`; zero for a missing target or index.
	 */
	[[nodiscard]] glm::fvec3 displacement(std::uint32_t vertex) const noexcept;
	/** @brief The weighted normal displacement at @p vertex. */
	[[nodiscard]] glm::fvec3 normalDelta(std::uint32_t vertex) const noexcept;

private:
	/// @brief Number of base vertices.
	std::uint32_t vertexCount_ = 0;
	/// @brief Targets in declaration order.
	std::vector<MorphTarget> targets_;
	/// @brief One weight per target.
	std::vector<float> weights_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEMORPHTARGET_HPP
