#ifndef LTESCENETYPES_HPP
#define LTESCENETYPES_HPP
/**
 * @file LteSceneTypes.hpp
 * @brief Small shared vocabulary for the Lotte scene graph.
 *
 * @section lte_scene_types_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | bounds and rays | `Elv::Util::Aabb`, `Sphere`, `Ray` (`ElvBounds.hpp`, `ElvRay.hpp`) | a second geometry vocabulary |
 * | node identity | `std::uint64_t` monotonic id | a UUID dependency or pointer identity |
 * | traversal masks | 64-bit mask + include/override pair | a per-node callback mask registry |
 * | update time | plain `SceneUpdateContext` | a second frame-stamp abstraction |
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Stable node identity; zero is invalid. */
using SceneNodeId = std::uint64_t;
/** @brief Invalid node id. */
inline constexpr SceneNodeId InvalidSceneNodeId = 0;

/** @brief Bit mask selecting layers/capabilities of a node. */
using SceneMask = std::uint64_t;
/** @brief Physics body identity owned by an embedder's physics backend. */
using ScenePhysicsBodyId = std::uint64_t;

/** @brief Named mask bits used by the built-in traversals. */
namespace SceneMasks {
inline constexpr SceneMask None = 0;
inline constexpr SceneMask Default = SceneMask(1) << 0;
inline constexpr SceneMask Opaque = SceneMask(1) << 1;
inline constexpr SceneMask Transparent = SceneMask(1) << 2;
inline constexpr SceneMask ShadowCaster = SceneMask(1) << 3;
inline constexpr SceneMask Pickable = SceneMask(1) << 4;
inline constexpr SceneMask Debug = SceneMask(1) << 5;
inline constexpr SceneMask Standard = Default | Opaque | ShadowCaster | Pickable;
inline constexpr SceneMask All = ~SceneMask(0);
} // namespace SceneMasks

/** @brief Include/override mask pair; same rule as OSG's traversal mask. */
struct SceneTraversalMask {
	SceneMask include = SceneMasks::All;
	SceneMask overrideMask = SceneMasks::None;

	[[nodiscard]] bool accepts(SceneMask nodeMask) const noexcept
	{
		return (include & (overrideMask | nodeMask)) != SceneMasks::None;
	}
};

/** @brief Frame/time context passed to scene update and physics seams. */
struct SceneUpdateContext {
	double simulationTime = 0.0;
	float deltaSeconds = 0.0f;
	std::uint64_t frame = 0;
};

/** @brief One ray-pick hit. */
struct ScenePickResult {
	bool hit = false;
	SceneNodeId node = InvalidSceneNodeId;
	float distance = 0.0f;
	glm::fvec3 point { 0.0f };
	glm::fvec3 normal { 0.0f };
	/// @brief Root-to-hit node chain, including @ref node as its last entry.
	std::vector<SceneNodeId> nodePath;
};

/**
 * @brief Per-node physics attachment data; the body lives in an embedder backend.
 *
 * `body` is whatever `ScenePhysics::attach` returned. The remaining fields are the contract
 * between the scene graph caller and the embedder's backend: the graph stores them on the node,
 * and the backend reads them when stepping/syncing (skip disabled bodies, treat kinematic
 * bodies as scene-driven, and honour the two direction flags).
 */
struct ScenePhysicsBinding {
	ScenePhysicsBodyId body = 0;
	bool enabled = true;
	bool kinematic = false;
	bool syncSceneToPhysics = true;
	bool syncPhysicsToScene = true;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENETYPES_HPP
