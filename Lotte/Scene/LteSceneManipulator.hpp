#ifndef LTESCENEMANIPULATOR_HPP
#define LTESCENEMANIPULATOR_HPP
/**
 * @file LteSceneManipulator.hpp
 * @brief Editor manipulator and transform gesture seam for the scene graph.
 *
 * @section lte_scene_manipulator_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | target transform | `SceneNode`, `SceneTransform` (`LteSceneNode.hpp`) | a second transform node |
 * | ray/input vocabulary (future) | `Elv::Util::Ray` (`ElvRay.hpp`) | a second ray type |
 * | selection identity | `SceneNodeId` (`LteSceneTypes.hpp`) | an editor selection type |
 *
 * Ray projection, snapping constraints, multiple selection and undo/command integration are
 * TODO; this seam lets editor code depend on a stable interface without importing an external
 * manipulator library.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Lotte {
namespace Scene {

/** @brief One manipulator step in delta form. */
struct SceneManipulatorDelta {
	glm::dvec3 translation { 0.0 };
	glm::dquat rotation { 1.0, 0.0, 0.0, 0.0 };
	glm::dvec3 scale { 1.0 };
};

/** @brief Editor manipulator command seam; no input/window dependency belongs here. */
class MH_LOTTE_API SceneManipulator {
public:
	virtual ~SceneManipulator() = default;
	/** @brief Begins a manipulation gesture on @p target. */
	virtual void begin(SceneNode& target) = 0;
	/** @brief Applies one motion increment. */
	virtual void apply(const SceneManipulatorDelta& delta) = 0;
	/** @brief Commits the gesture. */
	virtual void end() = 0;
	/** @brief Restores the gesture's starting state. */
	virtual void cancel() = 0;
};

/**
 * @brief Minimal transform manipulator stub: translation/rotation/scale deltas on a node.
 *
 * Ray projection, snapping constraints, multiple selection and undo/command integration are
 * TODO; this seam exists so editor code can depend on a stable interface without importing
 * an external manipulator library.
 */
class MH_LOTTE_API SceneTransformManipulator : public SceneManipulator {
public:
	void begin(SceneNode& target) override;
	void apply(const SceneManipulatorDelta& delta) override;
	void end() override;
	void cancel() override;

	[[nodiscard]] SceneNode* target() const noexcept { return target_; }

private:
	SceneNode* target_ = nullptr;
	glm::dmat4 startLocal_ { 1.0 };
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEMANIPULATOR_HPP
