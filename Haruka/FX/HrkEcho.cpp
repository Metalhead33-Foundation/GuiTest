#include "HrkEcho.hpp"

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cmath>

namespace Hrk {
namespace FX {

namespace {

/** @brief Rounds a seconds value to frames, saturating at 0. */
float clampSeconds(float seconds, float fallback) noexcept
{
	if (!std::isfinite(seconds)) return fallback;
	return std::max(seconds, 0.0f);
}

} // namespace

Echo::Echo(ChannelCount channels, SampleRate rate, float maxDelaySeconds,
	std::pmr::memory_resource* memRes)
	: channelCount(channels), sampleRate(rate),
	  lines(memRes), writeIndex(memRes), dampState(memRes)
{
	const double seconds = (std::isfinite(maxDelaySeconds) && maxDelaySeconds > 0.0f)
		? double(maxDelaySeconds) : 2.0;
	const double rateValue = rate.var > 0 ? double(rate.var) : 1.0;
	const double frames = std::ceil(seconds * rateValue) + 2.0;
	capacity = std::max<std::size_t>(2, std::size_t(frames));
	const std::size_t channelsCount = std::size_t(channels.var);
	lines.assign(channelsCount * capacity, 0.0f);
	writeIndex.assign(channelsCount, 0);
	dampState.assign(channelsCount, 0.0f);
}

void Echo::process(const ModificationStream& stream)
{
	if (!stream.frameCount.var) return;
	if (stream.channels != channelCount) throw ChannelCountMismatchError(stream.channels, channelCount);
	if (channelCount.var > 1 && stream.interleaving != InterleavingType::SEPARATE_CHANNELS) {
		throw InterleavingMismatchError(InterleavingType::SEPARATE_CHANNELS, stream.interleaving);
	}
	if (stream.samplerate != SAMPLE_RATE_DONT_CARE && stream.samplerate != sampleRate) {
		throw SamplerateMismatchError(sampleRate, stream.samplerate);
	}
	float* const dst = stream.dst;
	if (!dst) return;
	const float* const src = stream.src ? stream.src : dst;
	const uintptr_t frames = uintptr_t(stream.frameCount.var);
	const std::size_t channels = std::size_t(channelCount.var);
	const double rate = double(sampleRate.var);
	if (rate <= 0.0 || capacity < 2) return;
	const std::size_t baseDelay = std::clamp<std::size_t>(
		std::size_t(std::llround(double(delaySeconds) * rate)), 1, capacity - 1);
	const std::size_t extraDelay = std::clamp<std::size_t>(
		std::size_t(std::llround(double(stereoDelaySeconds) * rate)), 0, capacity - 1);
	for (std::size_t channel = 0; channel < channels; ++channel) {
		const std::size_t delay = (channel == 1 && channels > 1)
			? std::min(capacity - 1, baseDelay + extraDelay) : baseDelay;
		float* const line = lines.data() + channel * capacity;
		std::size_t write = writeIndex[channel];
		float damped = dampState[channel];
		const float* const input = src + channel * frames;
		float* const output = dst + channel * frames;
		for (uintptr_t frame = 0; frame < frames; ++frame) {
			const std::size_t read = (write + capacity - delay) % capacity;
			const float delayed = line[read];
			damped = delayed * (1.0f - damping) + damped * damping;
			const float next = input[frame] + damped * feedback;
			line[write] = next;
			write = (write + 1) % capacity;
			output[frame] = delayed;
		}
		writeIndex[channel] = write;
		dampState[channel] = damped;
	}
}

void Echo::setDelaySeconds(float seconds) noexcept
{
	float clamped = clampSeconds(seconds, delaySeconds);
	if (sampleRate.var > 0) {
		const float maxSeconds = float(capacity > 1 ? capacity - 1 : 1) / float(sampleRate.var);
		clamped = std::min(clamped, maxSeconds);
	}
	delaySeconds = clamped;
}

void Echo::setStereoDelaySeconds(float seconds) noexcept
{
	float clamped = clampSeconds(seconds, stereoDelaySeconds);
	if (sampleRate.var > 0) {
		const float maxSeconds = float(capacity > 1 ? capacity - 1 : 1) / float(sampleRate.var);
		clamped = std::min(clamped, maxSeconds);
	}
	stereoDelaySeconds = clamped;
}

void Echo::setFeedback(float amount) noexcept
{
	if (!std::isfinite(amount)) return;
	feedback = std::clamp(amount, 0.0f, 1.0f);
}

void Echo::setDamping(float amount) noexcept
{
	if (!std::isfinite(amount)) return;
	damping = std::clamp(amount, 0.0f, 0.99f);
}

void Echo::reset() noexcept
{
	std::fill(lines.begin(), lines.end(), 0.0f);
	std::fill(writeIndex.begin(), writeIndex.end(), 0);
	std::fill(dampState.begin(), dampState.end(), 0.0f);
}

} // namespace FX
} // namespace Hrk
