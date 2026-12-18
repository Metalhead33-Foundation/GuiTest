#include <Haruka/Advanced/HrAudioScene.hpp>
#include <Haruka/Advanced/HrkAcousticDsp.hpp>
#include <Haruka/Advanced/HrkDoppler.hpp>
#include <algorithm>
#include <cmath>

namespace Hrk {

namespace {

/** @brief Clamps a value to a finite range, mapping non-finite input to @p fallback. */
float finiteOr(float value, float fallback) noexcept
{
	return std::isfinite(value) ? value : fallback;
}

/** @brief Returns a valid range with the smaller endpoint first. */
void normaliseRange(float& low, float& high) noexcept
{
	low = finiteOr(low, 0.0f);
	high = finiteOr(high, 1.0f);
	if (low > high) std::swap(low, high);
}

/** @brief Cone directivity gain for one voice. */
float coneGain(const ActorVoice& voice, const glm::vec3& listenerPosition) noexcept
{
	const VoiceParameters& params = voice.parameters;
	const float inner = std::clamp(finiteOr(params.coneInnerAngle, 360.0f), 0.0f, 360.0f);
	const float outer = std::clamp(finiteOr(params.coneOuterAngle, 360.0f), 0.0f, 360.0f);
	if (inner >= 360.0f && outer >= 360.0f) return 1.0f;
	const glm::vec3 toListener = listenerPosition - voice.position;
	const float distance = glm::length(toListener);
	const float directionLength = glm::length(params.direction);
	if (distance <= 1e-6f || directionLength <= 1e-6f) return 1.0f;
	const float cosine = std::clamp(glm::dot(toListener / distance, params.direction / directionLength),
		-1.0f, 1.0f);
	const float angle = std::acos(cosine) * (180.0f / 3.14159265358979323846f);
	const float low = std::min(inner, outer);
	const float high = std::max(inner, outer);
	if (angle <= low * 0.5f) return 1.0f;
	if (angle >= high * 0.5f || high <= low) return std::clamp(finiteOr(params.coneOuterGain, 0.0f), 0.0f, 1.0f);
	const float t = (angle - low * 0.5f) / (high * 0.5f - low * 0.5f);
	return 1.0f + (std::clamp(finiteOr(params.coneOuterGain, 0.0f), 0.0f, 1.0f) - 1.0f) * t;
}

} // namespace

float distanceGain(float distance, const VoiceParameters& params) noexcept
{
	if (!std::isfinite(distance)) return 0.0f;
	const float d = std::max(distance, 0.0f);
	switch (params.distanceModel) {
	case DistanceModel::None:
		return 1.0f;
	case DistanceModel::LegacyLinearRadius:
		if (!(params.radius > 0.0f)) return 0.0f;
		return std::clamp(1.0f - d / params.radius, 0.0f, 1.0f);
	case DistanceModel::Inverse:
	case DistanceModel::InverseClamped: {
		const float reference = finiteOr(params.referenceDistance, 1.0f);
		if (!(reference > 0.0f)) return 0.0f;
		float clamped = d;
		if (params.distanceModel == DistanceModel::InverseClamped) {
			const float maximum = std::max(reference, finiteOr(params.maxDistance, reference));
			clamped = std::clamp(clamped, reference, maximum);
		}
		const float rolloff = std::max(0.0f, finiteOr(params.rolloffFactor, 1.0f));
		const float denominator = reference + rolloff * (clamped - reference);
		if (denominator <= 1e-6f) return 1.0f;
		const float value = reference / denominator;
		return std::isfinite(value) ? value : 0.0f;
	}
	case DistanceModel::Linear:
	case DistanceModel::LinearClamped: {
		const float reference = finiteOr(params.referenceDistance, 1.0f);
		const float maximum = finiteOr(params.maxDistance, reference);
		if (!(maximum > reference)) return reference <= 0.0f && d > 0.0f ? 0.0f : 1.0f;
		float clamped = d;
		if (params.distanceModel == DistanceModel::LinearClamped) {
			clamped = std::clamp(clamped, reference, maximum);
		} else {
			clamped = std::min(clamped, maximum);
		}
		const float rolloff = std::max(0.0f, finiteOr(params.rolloffFactor, 1.0f));
		return std::max(0.0f, 1.0f - rolloff * (clamped - reference) / (maximum - reference));
	}
	case DistanceModel::Exponent:
	case DistanceModel::ExponentClamped: {
		const float reference = finiteOr(params.referenceDistance, 1.0f);
		if (!(reference > 0.0f)) return 0.0f;
		float clamped = std::max(d, 1e-6f);
		if (params.distanceModel == DistanceModel::ExponentClamped) {
			const float maximum = std::max(reference, finiteOr(params.maxDistance, reference));
			clamped = std::clamp(clamped, reference, maximum);
		}
		const float rolloff = std::max(0.0f, finiteOr(params.rolloffFactor, 1.0f));
		const float value = std::pow(clamped / reference, -rolloff);
		return std::isfinite(value) ? value : 0.0f;
	}
	}
	return 0.0f;
}

std::uint64_t AudioScene::playActorVoice(AudioActorId actor, std::uint32_t sound,
	const glm::vec3& position, const VoiceParameters& params)
{
	return playActorVoice(actor, sound, position, glm::vec3 { 0.0f }, params);
}

std::uint64_t AudioScene::playActorVoice(AudioActorId actor, std::uint32_t sound,
	const glm::vec3& position, const glm::vec3& velocity, const VoiceParameters& params)
{
	if (actor == 0 || sound == 0 || maxVoices_ == 0)
		return 0;
	while (voices_.size() >= maxVoices_)
		stealOne();
	ActorVoice voice;
	voice.actor = actor;
	voice.sound = sound;
	voice.position = position;
	voice.velocity = velocity;
	voice.parameters = params;
	voice.serial = nextSerial_++;
	voices_.push_back(voice);
	return voice.serial;
}

bool AudioScene::moveActor(AudioActorId actor, const glm::vec3& position) noexcept
{
	bool moved = false;
	for (ActorVoice& voice : voices_) {
		if (voice.actor != actor)
			continue;
		voice.position = position;
		moved = true;
	}
	return moved;
}

bool AudioScene::moveActor(AudioActorId actor, const glm::vec3& position, const glm::vec3& velocity) noexcept
{
	bool moved = false;
	for (ActorVoice& voice : voices_) {
		if (voice.actor != actor)
			continue;
		voice.position = position;
		voice.velocity = velocity;
		moved = true;
	}
	return moved;
}

bool AudioScene::setActorVelocity(AudioActorId actor, const glm::vec3& velocity) noexcept
{
	bool moved = false;
	for (ActorVoice& voice : voices_) {
		if (voice.actor != actor)
			continue;
		voice.velocity = velocity;
		moved = true;
	}
	return moved;
}

std::size_t AudioScene::stopActor(AudioActorId actor) noexcept
{
	const std::size_t before = voices_.size();
	voices_.erase(std::remove_if(voices_.begin(), voices_.end(),
		[actor](const ActorVoice& voice) { return voice.actor == actor; }), voices_.end());
	return before - voices_.size();
}

void AudioScene::advance(float deltaSeconds) noexcept
{
	if (!(deltaSeconds > 0.0f) || !std::isfinite(deltaSeconds)) return;
	listener_.position += listener_.velocity * deltaSeconds;
	for (ActorVoice& voice : voices_) {
		voice.position += voice.velocity * deltaSeconds;
	}
}

const ActorVoice* AudioScene::findVoice(std::uint64_t serial) const noexcept
{
	for (const ActorVoice& voice : voices_)
		if (voice.serial == serial)
			return &voice;
	return nullptr;
}

void AudioScene::stealOne()
{
	if (voices_.empty())
		return;
	const auto victim = std::min_element(voices_.begin(), voices_.end(),
		[](const ActorVoice& left, const ActorVoice& right) {
			if (left.parameters.priority != right.parameters.priority)
				return left.parameters.priority < right.parameters.priority;
			return left.serial < right.serial;
		});
	if (victim != voices_.end())
		voices_.erase(victim);
}

void AudioScene::setMaxVoices(std::size_t maxVoices) noexcept
{
	maxVoices_ = maxVoices;
	while (voices_.size() > maxVoices_)
		stealOne();
}

float AudioScene::gainOf(std::uint64_t serial) const noexcept
{
	const ActorVoice* voice = findVoice(serial);
	if (voice == nullptr)
		return 0.0f;
	const float distance = glm::length(voice->position - listener_.position);
	const float attenuation = distanceGain(distance, voice->parameters);
	const float cone = coneGain(*voice, listener_.position);
	const float base = voice->parameters.gain * attenuation * cone;
	if (voice->parameters.distanceModel == DistanceModel::LegacyLinearRadius) {
		return std::isfinite(base) ? base : 0.0f;
	}
	float minimum = voice->parameters.minGain;
	float maximum = voice->parameters.maxGain;
	normaliseRange(minimum, maximum);
	return std::clamp(std::isfinite(base) ? base : 0.0f, minimum, maximum);
}

float AudioScene::panOf(std::uint64_t serial) const noexcept
{
	const ActorVoice* voice = findVoice(serial);
	if (voice == nullptr)
		return 0.0f;
	const glm::vec3 offset = voice->position - listener_.position;
	const float distance = glm::length(offset);
	if (distance <= 1e-6f)
		return 0.0f;
	const glm::vec3 right = glm::cross(listener_.forward, listener_.up);
	const float rightLength = glm::length(right);
	if (rightLength <= 1e-6f)
		return 0.0f;
	return std::clamp(glm::dot(offset, right / rightLength) / distance, -1.0f, 1.0f);
}

float AudioScene::coneGainOf(std::uint64_t serial) const noexcept
{
	const ActorVoice* voice = findVoice(serial);
	return voice == nullptr ? 0.0f : coneGain(*voice, listener_.position);
}

float AudioScene::distanceOf(std::uint64_t serial) const noexcept
{
	const ActorVoice* voice = findVoice(serial);
	return voice == nullptr ? 0.0f : glm::length(voice->position - listener_.position);
}

float AudioScene::dopplerPitchOf(std::uint64_t serial) const noexcept
{
	const ActorVoice* voice = findVoice(serial);
	if (voice == nullptr)
		return 1.0f;
	const DopplerConfig config { speedOfSound_, dopplerFactor_ * voice->parameters.dopplerFactor };
	return dopplerPitch(voice->position, voice->velocity, listener_.position, listener_.velocity,
		config);
}

float AudioScene::pitchOf(std::uint64_t serial) const noexcept
{
	const ActorVoice* voice = findVoice(serial);
	if (voice == nullptr)
		return 1.0f;
	return voice->parameters.pitch * dopplerPitchOf(serial);
}

void AudioScene::setSpeedOfSound(float metresPerSecond) noexcept
{
	if (std::isfinite(metresPerSecond) && metresPerSecond > 0.0f) {
		speedOfSound_ = metresPerSecond;
	}
}

void AudioScene::setDopplerFactor(float factor) noexcept
{
	if (std::isfinite(factor)) {
		dopplerFactor_ = std::max(0.0f, factor);
	}
}

AcousticResponse AudioScene::acousticOf(std::uint64_t serial) const
{
	if (acousticSolver_ == nullptr || findVoice(serial) == nullptr) return AcousticResponse {};
	return acousticSolver_->evaluate(makeAcousticQuery(*this, serial));
}

} // namespace Hrk
