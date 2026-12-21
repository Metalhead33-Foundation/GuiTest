#include <Lotte/Scene/LteSceneAnimation.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Lotte {
namespace Scene {

bool SceneAnimationTrack::sample(double time, glm::dvec4& value) const noexcept
{
	if (keys.empty())
		return false;
	if (keys.size() == 1u || time <= keys.front().time) {
		value = keys.front().value;
		return true;
	}
	if (time >= keys.back().time) {
		value = keys.back().value;
		return true;
	}
	const auto upper = std::lower_bound(keys.begin(), keys.end(), time,
		[](const SceneAnimationKey& key, double t) { return key.time < t; });
	if (upper == keys.begin()) {
		value = keys.front().value;
		return true;
	}
	const SceneAnimationKey& high = *upper;
	const SceneAnimationKey& low = *(upper - 1);
	if (interpolation == SceneAnimationInterpolation::Step || high.time <= low.time) {
		value = low.value;
		return true;
	}
	const double t = (time - low.time) / (high.time - low.time);
	value = glm::mix(low.value, high.value, t);
	return true;
}

void SceneAnimation::update(SceneGraph& graph, double time) const
{
	if (duration > 0.0 && loop) {
		time = std::fmod(time * speed, duration);
		if (time < 0.0)
			time += duration;
	} else if (duration > 0.0) {
		time = std::clamp(time * speed, 0.0, duration);
	} else {
		time *= speed;
	}
	for (const SceneAnimationTrack& track : tracks) {
		SceneNode* node = graph.findNode(track.target);
		if (node == nullptr)
			continue;
		glm::dvec4 value {};
		if (!track.sample(time, value))
			continue;
		switch (track.path) {
		case SceneAnimationPath::Translation:
			if (auto* transform = dynamic_cast<SceneTransform*>(node))
				transform->setPosition(glm::dvec3(value));
			break;
		case SceneAnimationPath::Rotation:
			if (auto* transform = dynamic_cast<SceneTransform*>(node)) {
				glm::dquat rotation(value.w, value.x, value.y, value.z);
				const double length = glm::length(rotation);
				if (length > 1e-12)
					rotation /= length;
				transform->setRotation(rotation);
			}
			break;
		case SceneAnimationPath::Scale:
			if (auto* transform = dynamic_cast<SceneTransform*>(node))
				transform->setScale(glm::dvec3(value));
			break;
		case SceneAnimationPath::Visibility:
			node->setVisible(value.x > 0.5);
			break;
		case SceneAnimationPath::MorphWeights:
			if (auto* morph = dynamic_cast<SceneMorphNode*>(node)) {
				if (const std::shared_ptr<Gfx::MorphTargetSet>& targets = morph->morphTargets()) {
					targets->setWeight(0u, static_cast<float>(value.x));
					targets->setWeight(1u, static_cast<float>(value.y));
					targets->setWeight(2u, static_cast<float>(value.z));
					targets->setWeight(3u, static_cast<float>(value.w));
				}
			}
			break;
		}
	}
}

std::vector<Asset::FiredNotify> SceneAnimation::advanceNotifies(double previousTime,
		double currentTime) const
{
	if (duration <= 0.0 || notifies.empty())
		return {};
	Asset::AnimationClipMetadata clip;
	clip.clipName = name;
	clip.durationSeconds = static_cast<float>(duration);
	clip.notifies = notifies;
	const auto normalise = [this](double time) {
		double value = time * speed;
		if (loop) {
			value = std::fmod(value, duration);
			if (value < 0.0)
				value += duration;
		} else {
			value = std::clamp(value, 0.0, duration);
		}
		return static_cast<float>(value / duration);
	};
	return Asset::advanceAnimationNotifies(normalise(previousTime), normalise(currentTime),
		clip, loop);
}

void SceneAnimationManager::add(std::shared_ptr<SceneAnimation> animation)
{
	if (animation)
		animations_.push_back(std::move(animation));
}

void SceneAnimationManager::remove(const SceneAnimation* animation)
{
	animations_.erase(std::remove_if(animations_.begin(), animations_.end(),
		[animation](const std::shared_ptr<SceneAnimation>& entry) {
			return entry.get() == animation;
		}), animations_.end());
}

void SceneAnimationManager::update(SceneGraph& graph, const SceneUpdateContext& context) const
{
	for (const std::shared_ptr<SceneAnimation>& animation : animations_) {
		if (animation)
			animation->update(graph, context.simulationTime);
	}
}

std::vector<Asset::FiredNotify> SceneAnimationManager::advanceNotifies(double previousTime,
		double currentTime) const
{
	std::vector<Asset::FiredNotify> fired;
	for (const std::shared_ptr<SceneAnimation>& animation : animations_) {
		if (!animation)
			continue;
		const std::vector<Asset::FiredNotify> clipEvents =
			animation->advanceNotifies(previousTime, currentTime);
		fired.insert(fired.end(), clipEvents.begin(), clipEvents.end());
	}
	return fired;
}

} // namespace Scene
} // namespace Lotte
