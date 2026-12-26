#ifndef LTESCENEPOSE_HPP
#define LTESCENEPOSE_HPP
/**
 * @file LteScenePose.hpp
 * @brief Runtime pose-space evaluation, bone masks, crossfades, root-motion extraction, and
 *        lightweight analytic IK / look-at modifiers above `.lanim` clips.
 *
 * Keeps animation blend trees and procedural rig modifiers strictly outside the `.lanim` file
 * format: clips sample into @ref Lotte::Scene::RigPose buffers, blend through
 * @ref Lotte::Scene::BoneMask and @ref Lotte::Scene::PoseCrossfade, yield
 * @ref Lotte::Scene::RootMotionDelta records, and apply onto a `SceneGraph` before optional
 * two-bone analytic IK / look-at adjustments feed `SceneSkinNode`.
 *
 * @section lte_scene_pose_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Clip tracks & sampling | `SceneAnimation`, `SceneAnimationTrack` | A second clip player |
 * | Scene joint hierarchy | `SceneGraph`, `SceneTransform`, `SceneSkinNode` | A duplicate skeleton tree |
 * | Bone/joint identity | `SceneNodeId` | A parallel bone handle |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneAnimation.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneSkin.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstddef>
#include <span>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Local TRS pose of one joint. */
struct JointPose {
	glm::dvec3 translation { 0.0 };            ///< Local translation.
	glm::dquat rotation { 1.0, 0.0, 0.0, 0.0 }; ///< Local unit rotation (`w, x, y, z`).
	glm::dvec3 scale { 1.0 };                  ///< Local scale.
};

/**
 * @class RigPose
 * @brief Snapshot of local TRS transforms (plus optional morph weights) for an ordered joint list.
 */
class MH_LOTTE_API RigPose {
public:
	RigPose() = default;

	/**
	 * @brief Captures local TRS values for @p jointIds from @p graph.
	 * @param graph Source scene graph.
	 * @param jointIds Ordered joint identifiers (matching skin palette order when applicable).
	 * @return Captured pose; missing or non-transform nodes keep identity TRS.
	 */
	[[nodiscard]] static RigPose captureFromGraph(const SceneGraph& graph,
		std::span<const SceneNodeId> jointIds);

	/**
	 * @brief Captures local TRS values for every joint referenced by @p skin.
	 * @param skin Skin node supplying the ordered joint list.
	 * @return Captured pose matching `skin.joints()` order.
	 */
	[[nodiscard]] static RigPose captureFromSkin(const SceneSkinNode& skin);

	/**
	 * @brief Samples @p clip at @p time (seconds) into matching joints of this pose without
	 *        mutating any scene node.
	 * @param clip Animation clip to evaluate.
	 * @param time Clip time in seconds (speed, duration and looping rules match `SceneAnimation::update`).
	 */
	void sampleAnimation(const SceneAnimation& clip, double time);

	/**
	 * @brief Writes every joint pose back to its matching `SceneTransform` in @p graph.
	 * @param graph Target scene graph.
	 */
	void applyToGraph(SceneGraph& graph) const;

	/** @brief Number of joints in this pose. */
	[[nodiscard]] std::size_t jointCount() const noexcept { return joints_.size(); }

	/** @brief Ordered joint identifiers. */
	[[nodiscard]] std::span<const SceneNodeId> jointIds() const noexcept { return jointIds_; }

	/** @brief Read-only view of joint TRS entries. */
	[[nodiscard]] std::span<const JointPose> joints() const noexcept { return joints_; }

	/** @brief Mutable view of joint TRS entries. */
	[[nodiscard]] std::span<JointPose> joints() noexcept { return joints_; }

	/** @brief Returns a mutable reference to joint @p index. */
	[[nodiscard]] JointPose& joint(std::size_t index) { return joints_.at(index); }

	/** @brief Returns a read-only reference to joint @p index. */
	[[nodiscard]] const JointPose& joint(std::size_t index) const { return joints_.at(index); }

	/** @brief Sampled morph weights, if any track populated them. */
	[[nodiscard]] const std::vector<float>& morphWeights() const noexcept { return morphWeights_; }

	/** @brief Mutable morph weight vector. */
	[[nodiscard]] std::vector<float>& morphWeights() noexcept { return morphWeights_; }

	/**
	 * @brief Looks up the index of @p id inside @ref jointIds.
	 * @param id Node identifier to search for.
	 * @return Index when present, or `jointCount()` when absent.
	 */
	[[nodiscard]] std::size_t findJointIndex(SceneNodeId id) const noexcept;

private:
	std::vector<SceneNodeId> jointIds_; ///< Ordered node IDs.
	std::vector<JointPose> joints_;     ///< Local TRS matching `jointIds_`.
	std::vector<float> morphWeights_;   ///< Optional morph-target weights.
};

/**
 * @struct BoneMask
 * @brief Per-joint blend weight mask clamped to `[0, 1]` for layered animation blending.
 */
struct MH_LOTTE_API BoneMask {
	std::vector<float> weights; ///< One weight per joint in skin order.

	/** @brief Builds a uniform mask covering @p jointCount joints. */
	[[nodiscard]] static BoneMask all(std::size_t jointCount, float weight = 1.0f);

	/**
	 * @brief Builds a hierarchical mask marking @p branchRoot and its descendants in @p skin.
	 * @param skin Skin node supplying the ordered joints.
	 * @param branchRoot Root node of the masked subtree (for example the spine joint).
	 * @param insideWeight Weight assigned to @p branchRoot and its descendants.
	 * @param outsideWeight Weight assigned to joints outside that subtree.
	 * @return Per-joint mask aligned with `skin.joints()`.
	 */
	[[nodiscard]] static BoneMask fromBranch(const SceneSkinNode& skin, SceneNodeId branchRoot,
		float insideWeight = 1.0f, float outsideWeight = 0.0f);

	/** @brief Returns the clamped weight for @p index (`1.0f` if out of range). */
	[[nodiscard]] float weightAt(std::size_t index) const noexcept;
};

/**
 * @brief Blends @p overlay over @p base by @p alpha and an optional @p mask.
 *
 * Uses shortest-arc `glm::slerp` for rotations and linear mixing for translations, scales, and
 * morph weights. When @p additive is true, @p overlay is interpreted as a delta relative to
 * @p additiveReference (or identity TRS when null) and added/multiplied onto @p base.
 *
 * @param base Lower-priority base pose.
 * @param overlay Higher-priority overlay or additive pose.
 * @param alpha Global blend factor clamped to `[0, 1]`.
 * @param mask Optional per-joint weight mask.
 * @param additive True for additive layering, false for override blending.
 * @param additiveReference Optional reference pose subtracted from @p overlay when @p additive is true.
 * @return Blended pose sharing @p base's joint ordering.
 */
[[nodiscard]] MH_LOTTE_API RigPose blendPoses(const RigPose& base, const RigPose& overlay,
	float alpha, const BoneMask* mask = nullptr, bool additive = false,
	const RigPose* additiveReference = nullptr);

/**
 * @class PoseCrossfade
 * @brief Timed transition state blending smoothly from one pose to another.
 */
class MH_LOTTE_API PoseCrossfade {
public:
	/** @brief Starts a transition lasting @p durationSeconds. */
	void start(double durationSeconds, bool smoothstep = true) noexcept;

	/** @brief Advances the elapsed time by @p deltaSeconds. */
	void advance(double deltaSeconds) noexcept;

	/** @brief Cancels the transition and snaps weight to `1.0f`. */
	void cancel() noexcept;

	/** @brief True while the transition has not yet reached completion. */
	[[nodiscard]] bool active() const noexcept { return active_; }

	/** @brief Current blend weight in `[0, 1]` (`0` at start, `1` when complete). */
	[[nodiscard]] float weight() const noexcept;

	/** @brief Blends @p fromPose into @p toPose using the current crossfade @ref weight. */
	[[nodiscard]] RigPose evaluate(const RigPose& fromPose, const RigPose& toPose,
		const BoneMask* mask = nullptr) const;

private:
	double elapsed_ = 0.0;
	double duration_ = 0.0;
	bool smoothstep_ = true;
	bool active_ = false;
};

/** @brief Extracted root-motion displacement between two sampled poses. */
struct RootMotionDelta {
	glm::dvec3 translationDelta { 0.0 };            ///< Extracted local translation delta.
	glm::dquat rotationDelta { 1.0, 0.0, 0.0, 0.0 }; ///< Extracted yaw rotation delta.
	double yawDeltaRadians = 0.0;                   ///< Signed Y-axis yaw change in radians.
};

/** @brief Controls which root-joint components @ref extractRootMotion pulls out. */
struct RootMotionSettings {
	std::size_t rootJointIndex = 0;       ///< Index of the root joint inside `RigPose`.
	bool extractHorizontalTranslation = true; ///< Extract X and Z translation delta.
	bool extractVerticalTranslation = false;  ///< Extract Y translation delta.
	bool extractYawRotation = true;           ///< Extract Y-axis yaw rotation delta.
	bool zeroExtractedOnPose = true;          ///< Remove extracted components from `currentPose`.
};

/**
 * @brief Extracts root-motion translation and yaw delta from @p previousPose to @p currentPose.
 *
 * When @p wrappedLoop is true and both @p loopEndPose and @p loopStartPose are provided, computes
 * `(loopEnd - previous) + (current - loopStart)` so looping clips never produce a backward jump.
 *
 * @param currentPose Current sampled pose (modified in place when `zeroExtractedOnPose` is true).
 * @param previousPose Previous frame's un-zeroed pose.
 * @param settings Extraction axes and in-place zeroing flag.
 * @param wrappedLoop True when the clip wrapped across its duration boundary this frame.
 * @param loopEndPose Pose at clip duration end (used only when @p wrappedLoop is true).
 * @param loopStartPose Pose at clip time zero (used only when @p wrappedLoop is true).
 * @return Extracted root-motion delta.
 */
[[nodiscard]] MH_LOTTE_API RootMotionDelta extractRootMotion(RigPose& currentPose,
	const RigPose& previousPose, const RootMotionSettings& settings = {},
	bool wrappedLoop = false, const RigPose* loopEndPose = nullptr,
	const RigPose* loopStartPose = nullptr);

/** @brief Input parameters for an analytic two-bone limb IK solve. */
struct TwoBoneIkRequest {
	SceneNodeId rootJoint = InvalidSceneNodeId; ///< Upper limb joint (e.g. shoulder / hip).
	SceneNodeId midJoint = InvalidSceneNodeId;  ///< Hinge joint (e.g. elbow / knee).
	SceneNodeId endJoint = InvalidSceneNodeId;  ///< Effector joint (e.g. wrist / ankle).
	glm::dvec3 targetWorld { 0.0 };             ///< Desired world-space effector position.
	glm::dvec3 poleWorld { 0.0, 0.0, 1.0 };     ///< World-space hint controlling bend plane direction.
	float weight = 1.0f;                        ///< Blend factor `[0, 1]` against current joint pose.
	double maxExtensionRatio = 0.999;           ///< Clamp target distance to avoid full-extension snap.
};

/**
 * @brief Solves analytic law-of-cosines two-bone IK directly on @p graph.
 * @param graph Scene graph containing the three transform nodes.
 * @param request Joint IDs, target, pole hint, and blend weight.
 * @return True when all three transform nodes existed and valid rotations were applied.
 */
MH_LOTTE_API bool solveTwoBoneIk(SceneGraph& graph, const TwoBoneIkRequest& request);

/** @brief Input parameters for a clamped local look-at joint modifier. */
struct LookAtRequest {
	SceneNodeId joint = InvalidSceneNodeId;      ///< Joint transform to aim (e.g. head / neck / turret).
	glm::dvec3 targetWorld { 0.0 };              ///< World-space point to look at.
	glm::dvec3 localForward { 0.0, 0.0, 1.0 };   ///< Forward axis in the joint's local space.
	glm::dvec3 localUp { 0.0, 1.0, 0.0 };        ///< Up axis in the joint's parent space.
	double maxYawRadians = glm::pi<double>();    ///< Symmetric yaw clamp in radians.
	double maxPitchRadians = glm::half_pi<double>(); ///< Symmetric pitch clamp in radians.
	float weight = 1.0f;                         ///< Blend factor `[0, 1]` against current local rotation.
};

/**
 * @brief Rotates @p request.joint toward @p request.targetWorld within yaw/pitch limits.
 * @param graph Scene graph containing the joint transform node.
 * @param request Target, axes, angular clamps, and blend weight.
 * @return True when the transform existed and its rotation was updated.
 */
MH_LOTTE_API bool solveLookAt(SceneGraph& graph, const LookAtRequest& request);

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEPOSE_HPP
