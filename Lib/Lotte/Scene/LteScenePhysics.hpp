#ifndef LTESCENEPHYSICS_HPP
#define LTESCENEPHYSICS_HPP
/**
 * @file LteScenePhysics.hpp
 * @brief Embedder seam for physics; Lotte owns no physics implementation.
 *
 * @section lte_scene_physics_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | frame time for a physics step | `SceneUpdateContext` (`LteSceneTypes.hpp`) | a second clock |
 * | body identity | `ScenePhysicsBodyId` | a physics handle table |
 * | node transform sync | `SceneNode::worldMatrix` / `setWorldMatrix` | a second transform type |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>

namespace Lotte {
namespace Scene {

class SceneNode;
class SceneGraph;

/**
 * @brief Abstract bridge implemented by an embedder's physics subsystem.
 *
 * The scene graph never links a physics library and never interprets collision shapes. It calls
 * @ref attach when a node is bound, @ref detach when it leaves, and exposes @ref step and
 * @ref sync as ordered hooks around scene update. The embedder maps `SceneNodeId`/body ids,
 * reads `SceneNode::worldMatrix()`, and writes a transform back through
 * `SceneNode::setWorldMatrix()` (or the subclass methods). Disabled bindings are ignored.
 */
class MH_LOTTE_API ScenePhysics {
public:
	virtual ~ScenePhysics() = default;

	/** @brief Creates a body for @p node and returns its id (0 means "not attached"). */
	virtual ScenePhysicsBodyId attach(SceneNode& node) = 0;
	/** @brief Destroys the body previously returned by @ref attach. */
	virtual void detach(ScenePhysicsBodyId body) = 0;
	/** @brief Advances the physics world by @p context (called before scene sync). */
	virtual void step(SceneUpdateContext& context) = 0;
	/** @brief Copies physics-driven transforms/state back into @p scene. */
	virtual void sync(SceneGraph& scene) = 0;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEPHYSICS_HPP
