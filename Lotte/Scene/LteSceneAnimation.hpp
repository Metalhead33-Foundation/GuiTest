#ifndef LTESCENEANIMATION_HPP
#define LTESCENEANIMATION_HPP
/**
 * @file LteSceneAnimation.hpp
 * @brief Small scene animation track/clip/manager seam for transforms and visibility.
 *
 * @section lte_scene_animation_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | animated node identity | `SceneNodeId` (`LteSceneTypes.hpp`) | a second handle type |
 * | transform targets | `SceneTransform` (`LteSceneNode.hpp`) | a second transform node |
 * | clip/notify metadata | `Asset::LteAnimationMetadata` (existing) | a second animation metadata format |
 * | frame/time | `SceneUpdateContext` (`LteSceneTypes.hpp`) | a second clock |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <Lotte/Asset/LteAnimationMetadata.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Property animated by one track. */
enum class SceneAnimationPath : std::uint8_t {
	Translation,
	Rotation,
	Scale,
	Visibility,
	MorphWeights
};

/** @brief Keyframe interpolation mode. */
enum class SceneAnimationInterpolation : std::uint8_t {
	Step,
	Linear
};

/** @brief One keyframe: time in seconds, a four-component value and optional morph weights. */
struct SceneAnimationKey {
	double time = 0.0;
	glm::dvec4 value { 0.0 };
	/// @brief Target weights for a @ref SceneAnimationPath::MorphWeights key; empty uses `value`.
	std::vector<float> weights;
};

/** @brief Samples one property of one scene node. */
class MH_LOTTE_API SceneAnimationTrack {
public:
	SceneNodeId target = InvalidSceneNodeId;
	SceneAnimationPath path = SceneAnimationPath::Translation;
	SceneAnimationInterpolation interpolation = SceneAnimationInterpolation::Linear;
	std::vector<SceneAnimationKey> keys;

	/** @brief Samples the track at @p time; returns false when there are no keys. */
	[[nodiscard]] bool sample(double time, glm::dvec4& value) const noexcept;
	/**
	 * @brief Samples a morph-weight track at @p time into @p weights.
	 * @return False when there are no keys.
	 *
	 * Keys that carry @ref SceneAnimationKey::weights provide their full target list, so more
	 * than four targets interpolate independently; legacy keys fall back to the four components
	 * of @ref SceneAnimationKey::value.
	 */
	[[nodiscard]] bool sampleWeights(double time, std::vector<float>& weights) const;
};

/** @brief Named clip with tracks; applies sampled values to scene nodes. */
class MH_LOTTE_API SceneAnimation {
public:
	std::string name;
	double duration = 0.0;
	double speed = 1.0;
	bool loop = true;
	std::vector<SceneAnimationTrack> tracks;
	/// @brief Optional named notify events at normalised clip times.
	std::vector<Asset::AnimationNotify> notifies;

	/** @brief Applies all tracks at @p time (seconds) to @p graph. */
	void update(SceneGraph& graph, double time) const;
	/**
	 * @brief Reports notifies crossed between two clip times (seconds).
	 *
	 * Times are normalised by @ref duration and passed to the existing
	 * `Asset::advanceAnimationNotifies`, so loop wrap-around and the half-open interval rules are
	 * shared with the asset layer. An empty duration reports nothing.
	 */
	[[nodiscard]] std::vector<Asset::FiredNotify> advanceNotifies(double previousTime,
			double currentTime) const;
};

/** @brief Active animation clips; update after @ref updateScene or before culling. */
class MH_LOTTE_API SceneAnimationManager {
public:
	void add(std::shared_ptr<SceneAnimation> animation);
	void remove(const SceneAnimation* animation);
	void clear() noexcept { animations_.clear(); }
	[[nodiscard]] std::size_t size() const noexcept { return animations_.size(); }
	/** @brief Applies every active clip at the context's simulation time. */
	void update(SceneGraph& graph, const SceneUpdateContext& context) const;
	/** @brief Collects notifies from every active clip between two simulation times. */
	[[nodiscard]] std::vector<Asset::FiredNotify> advanceNotifies(double previousTime,
			double currentTime) const;

private:
	std::vector<std::shared_ptr<SceneAnimation>> animations_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEANIMATION_HPP
