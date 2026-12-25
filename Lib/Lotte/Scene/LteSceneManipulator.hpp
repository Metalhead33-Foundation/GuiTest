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
 * | undo storage | `glm::dmat4` before/after snapshots (`SceneTransformEdit`) | an editor command framework |
 *
 * Constraints (per-axis locks, snap steps, scale clamps), the undo/redo history and cancel are
 * in; ray projection and multiple selection are still the application's. This header keeps no
 * input or window dependency so editor code can depend on a stable interface.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstddef>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief One manipulator step in delta form. */
struct SceneManipulatorDelta {
	glm::dvec3 translation { 0.0 };
	glm::dquat rotation { 1.0, 0.0, 0.0, 0.0 };
	glm::dvec3 scale { 1.0 };
};

/**
 * @brief Constraints applied to every @ref SceneManipulatorDelta before it reaches the node.
 *
 * Locks zero the translation axes that are off. Snap steps quantise the *delta* - a translation
 * snap of 0.25 makes every applied step a multiple of 0.25, a rotation snap of 15 degrees a
 * multiple of that, a scale snap a multiple of the factor - so a gesture is a sum of grid steps
 * rather than a value clamped to a grid. The scale clamp bounds the resulting scale of a
 * `SceneTransform` node (a matrix-only node keeps the raw factor, its decomposition is the
 * caller's).
 */
struct SceneManipulatorConstraints {
	bool allowX = true; ///< Whether the translation delta's x survives.
	bool allowY = true; ///< Whether the translation delta's y survives.
	bool allowZ = true; ///< Whether the translation delta's z survives.
	/// @brief Translation snap step in world units; `<= 0` disables snapping.
	double snapTranslation = 0.0;
	/// @brief Rotation snap step in radians; `<= 0` disables snapping.
	double snapRotation = 0.0;
	/// @brief Scale-factor snap step; `<= 0` disables snapping.
	double snapScale = 0.0;
	/// @brief Smallest resulting scale passed through; `<= 0` disables the clamp.
	double minScale = 0.0;
	/// @brief Largest resulting scale passed through; `<= 0` disables the clamp.
	double maxScale = 0.0;
};

/** @brief One committed transform edit: the node and the local matrices either side of it. */
struct SceneTransformEdit {
	SceneNode* node = nullptr;
	glm::dmat4 before { 1.0 };
	glm::dmat4 after { 1.0 };
};

/**
 * @brief Undo/redo stack of committed transform edits.
 *
 * @ref SceneTransformManipulator::end pushes one edit per gesture when a history is attached;
 * @ref undo restores the edit's `before` matrix on its node and @ref redo its `after` matrix.
 * Pushing a new edit clears the redo stack, the usual undo-stack discipline. Nothing here owns
 * a node: an edit whose node was destroyed is the caller's to drop with @ref clear.
 */
class MH_LOTTE_API SceneManipulatorHistory {
public:
	/** @brief Records a committed edit and clears the redo stack. */
	void push(SceneTransformEdit edit);
	/** @brief Reverts the newest edit; false when nothing is undoable. */
	bool undo();
	/** @brief Re-applies the newest undone edit; false when nothing is redoable. */
	bool redo();
	[[nodiscard]] bool canUndo() const noexcept { return !undo_.empty(); }
	[[nodiscard]] bool canRedo() const noexcept { return !redo_.empty(); }
	[[nodiscard]] std::size_t undoCount() const noexcept { return undo_.size(); }
	[[nodiscard]] std::size_t redoCount() const noexcept { return redo_.size(); }
	void clear() noexcept
	{
		undo_.clear();
		redo_.clear();
	}

private:
	std::vector<SceneTransformEdit> undo_;
	std::vector<SceneTransformEdit> redo_;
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
 * @brief Transform manipulator: constrained translation/rotation/scale deltas, cancel and undo.
 *
 * @ref begin snapshots the target's local matrix, @ref apply runs the delta through
 * @ref constraints, @ref end commits a @ref SceneTransformEdit to an attached
 * @ref SceneManipulatorHistory (when the matrix actually changed), and @ref cancel restores the
 * snapshot. Ray projection and multiple selection belong to the application.
 */
class MH_LOTTE_API SceneTransformManipulator : public SceneManipulator {
public:
	void begin(SceneNode& target) override;
	void apply(const SceneManipulatorDelta& delta) override;
	void end() override;
	void cancel() override;

	[[nodiscard]] SceneNode* target() const noexcept { return target_; }
	/** @brief The constraints @ref apply runs each delta through. */
	void setConstraints(const SceneManipulatorConstraints& constraints) noexcept
	{
		constraints_ = constraints;
	}
	[[nodiscard]] const SceneManipulatorConstraints& constraints() const noexcept
	{
		return constraints_;
	}
	/** @brief History @ref end commits to; null disables undo. */
	void setHistory(SceneManipulatorHistory* history) noexcept { history_ = history; }
	[[nodiscard]] SceneManipulatorHistory* history() const noexcept { return history_; }
	/** @brief Runs @p delta through @ref constraints; the pure filter @ref apply uses. */
	[[nodiscard]] static SceneManipulatorDelta constrain(const SceneManipulatorDelta& delta,
			const SceneManipulatorConstraints& constraints) noexcept;

private:
	SceneNode* target_ = nullptr;
	glm::dmat4 startLocal_ { 1.0 };
	SceneManipulatorConstraints constraints_ {};
	SceneManipulatorHistory* history_ = nullptr;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEMANIPULATOR_HPP
