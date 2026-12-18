#include <Haruka/Core/HrAudioScene.hpp>
#include <algorithm>
#include <cmath>

namespace Hrk {

float audioDot(const AudioVector& left, const AudioVector& right) noexcept
{
	return left.x * right.x + left.y * right.y + left.z * right.z;
}

AudioVector audioCross(const AudioVector& left, const AudioVector& right) noexcept
{
	return AudioVector { left.y * right.z - left.z * right.y,
		left.z * right.x - left.x * right.z, left.x * right.y - left.y * right.x };
}

float audioLength(const AudioVector& value) noexcept
{
	return std::sqrt(audioDot(value, value));
}

std::uint64_t AudioScene::playActorVoice(AudioActorId actor, std::uint32_t sound,
const AudioVector& position, const VoiceParameters& params)
{
	if (actor == 0 || sound == 0 || maxVoices_ == 0)
		return 0;
	while (voices_.size() >= maxVoices_)
		stealOne();
	ActorVoice voice;
	voice.actor = actor;
	voice.sound = sound;
	voice.position = position;
	voice.parameters = params;
	voice.serial = nextSerial_++;
	voices_.push_back(voice);
	return voice.serial;
}

bool AudioScene::moveActor(AudioActorId actor, const AudioVector& position) noexcept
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

std::size_t AudioScene::stopActor(AudioActorId actor) noexcept
{
	const std::size_t before = voices_.size();
	voices_.erase(std::remove_if(voices_.begin(), voices_.end(),
		[actor](const ActorVoice& voice) { return voice.actor == actor; }), voices_.end());
	return before - voices_.size();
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
	if (voice == nullptr || voice->parameters.radius <= 0.0f)
		return 0.0f;
	const AudioVector offset { voice->position.x - listener_.position.x,
		voice->position.y - listener_.position.y, voice->position.z - listener_.position.z };
	const float distance = audioLength(offset);
	const float attenuation = std::clamp(1.0f - distance / voice->parameters.radius, 0.0f, 1.0f);
	return voice->parameters.gain * attenuation;
}

float AudioScene::panOf(std::uint64_t serial) const noexcept
{
	const ActorVoice* voice = findVoice(serial);
	if (voice == nullptr)
		return 0.0f;
	const AudioVector offset { voice->position.x - listener_.position.x,
		voice->position.y - listener_.position.y, voice->position.z - listener_.position.z };
	const float distance = audioLength(offset);
	if (distance <= 1e-6f)
		return 0.0f;
	AudioVector right = audioCross(listener_.forward, listener_.up);
	const float rightLength = audioLength(right);
	if (rightLength <= 1e-6f)
		return 0.0f;
	right.x /= rightLength;
	right.y /= rightLength;
	right.z /= rightLength;
	return std::clamp(audioDot(offset, right) / distance, -1.0f, 1.0f);
}

} // namespace Hrk
