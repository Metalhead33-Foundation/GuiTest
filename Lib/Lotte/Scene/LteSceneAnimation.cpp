#include <Lotte/Scene/LteSceneAnimation.hpp>
#include <glm/gtc/quaternion.hpp>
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
	if (path == SceneAnimationPath::Rotation) {
		glm::dquat lowRotation(low.value.w, low.value.x, low.value.y, low.value.z);
		glm::dquat highRotation(high.value.w, high.value.x, high.value.y, high.value.z);
		const double lowLength = glm::length(lowRotation);
		const double highLength = glm::length(highRotation);
		if (lowLength > 1e-12)
			lowRotation /= lowLength;
		if (highLength > 1e-12)
			highRotation /= highLength;
		const glm::dquat rotation = glm::normalize(glm::slerp(lowRotation, highRotation, t));
		value = glm::dvec4(rotation.x, rotation.y, rotation.z, rotation.w);
	} else {
		value = glm::mix(low.value, high.value, t);
	}
	return true;
}

bool SceneAnimationTrack::sampleWeights(double time, std::vector<float>& weights) const
{
	if (keys.empty())
		return false;
	const auto valuesOf = [](const SceneAnimationKey& key, std::vector<float>& out) {
		if (!key.weights.empty()) {
			out = key.weights;
			return;
		}
		out = { static_cast<float>(key.value.x), static_cast<float>(key.value.y),
			static_cast<float>(key.value.z), static_cast<float>(key.value.w) };
	};
	if (keys.size() == 1u || time <= keys.front().time) {
		valuesOf(keys.front(), weights);
		return true;
	}
	if (time >= keys.back().time) {
		valuesOf(keys.back(), weights);
		return true;
	}
	const auto upper = std::lower_bound(keys.begin(), keys.end(), time,
		[](const SceneAnimationKey& key, double t) { return key.time < t; });
	if (upper == keys.begin()) {
		valuesOf(keys.front(), weights);
		return true;
	}
	const SceneAnimationKey& high = *upper;
	const SceneAnimationKey& low = *(upper - 1);
	if (interpolation == SceneAnimationInterpolation::Step || high.time <= low.time) {
		valuesOf(low, weights);
		return true;
	}
	const double t = (time - low.time) / (high.time - low.time);
	std::vector<float> lowValues;
	std::vector<float> highValues;
	valuesOf(low, lowValues);
	valuesOf(high, highValues);
	const std::size_t count = std::max(lowValues.size(), highValues.size());
	weights.resize(count, 0.0f);
	for (std::size_t index = 0; index < count; ++index) {
		const float a = index < lowValues.size() ? lowValues[index]
			: (index < 4u ? static_cast<float>(low.value[static_cast<int>(index)]) : 0.0f);
		const float b = index < highValues.size() ? highValues[index]
			: (index < 4u ? static_cast<float>(high.value[static_cast<int>(index)]) : 0.0f);
		weights[index] = static_cast<float>(a + (b - a) * t);
	}
	return true;
}

void SceneAnimation::update(SceneGraph& graph, double time) const
{
	const float blend = std::clamp(weight, 0.0f, 1.0f);
	if (!(blend > 0.0f))
		return;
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
			if (auto* transform = dynamic_cast<SceneTransform*>(node)) {
				const glm::dvec3 sampled(value);
				if (additive)
					transform->setPosition(transform->position()
						+ sampled * static_cast<double>(blend));
				else
					transform->setPosition(glm::mix(transform->position(), sampled,
						static_cast<double>(blend)));
			}
			break;
		case SceneAnimationPath::Rotation:
			if (auto* transform = dynamic_cast<SceneTransform*>(node)) {
				glm::dquat rotation(value.w, value.x, value.y, value.z);
				const double length = glm::length(rotation);
				if (length > 1e-12)
					rotation /= length;
				if (additive) {
					// The additive layer's amount, scaled by the weight, multiplies in.
					const glm::dquat scaled = glm::slerp(glm::dquat(1.0, 0.0, 0.0, 0.0),
						rotation, static_cast<double>(blend));
					transform->setRotation(glm::normalize(transform->rotation() * scaled));
				} else {
					transform->setRotation(glm::normalize(glm::slerp(transform->rotation(),
						rotation, static_cast<double>(blend))));
				}
			}
			break;
		case SceneAnimationPath::Scale:
			if (auto* transform = dynamic_cast<SceneTransform*>(node)) {
				const glm::dvec3 sampled(value);
				const glm::dvec3 factor = glm::mix(glm::dvec3(1.0), sampled,
					static_cast<double>(blend));
				if (additive)
					transform->setScale(transform->scale() * factor);
				else
					transform->setScale(glm::mix(transform->scale(), sampled,
						static_cast<double>(blend)));
			}
			break;
		case SceneAnimationPath::Visibility:
			// A discrete property: the weighted sample switches the node once it has the
			// majority, and leaves the node alone below that.
			if (blend >= 0.5f)
				node->setVisible(value.x > 0.5);
			break;
		case SceneAnimationPath::MorphWeights:
			if (auto* morph = dynamic_cast<SceneMorphNode*>(node)) {
				if (const std::shared_ptr<Gfx::MorphTargetSet>& targets = morph->morphTargets()) {
					std::vector<float> weights;
					if (!track.sampleWeights(time, weights))
						break;
					if (weights.empty()) {
						weights = { static_cast<float>(value.x), static_cast<float>(value.y),
							static_cast<float>(value.z), static_cast<float>(value.w) };
					}
					for (std::uint32_t target = 0; target < targets->targetCount(); ++target) {
						const float sampled = target < weights.size() ? weights[target] : 0.0f;
						const float current = targets->weight(target);
						targets->setWeight(target, additive
							? current + sampled * blend
							: current + (sampled - current) * blend);
					}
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
	// Lower priority first, so a higher-priority clip blends over it; the sort is stable, so
	// equal priorities keep the order the clips were added in.
	std::vector<const SceneAnimation*> ordered;
	ordered.reserve(animations_.size());
	for (const std::shared_ptr<SceneAnimation>& animation : animations_) {
		if (animation)
			ordered.push_back(animation.get());
	}
	std::stable_sort(ordered.begin(), ordered.end(),
		[](const SceneAnimation* a, const SceneAnimation* b) {
			return a->priority < b->priority;
		});
	for (const SceneAnimation* animation : ordered)
		animation->update(graph, context.simulationTime);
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
