#include "HrkEcho.hpp"
#include <Haruka/IO/HrAudioBudget.hpp>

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
	AudioMemoryBudget* budget)
	: channelCount(channels), sampleRate(rate),
	  lines(audioMemoryResource(budget)), writeIndex(audioMemoryResource(budget)), dampState(audioMemoryResource(budget))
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
	if (twoTap) {
		const std::size_t lrDelay = std::clamp<std::size_t>(
			std::size_t(std::llround(double(lrDelaySeconds) * rate)), 0, capacity - 1);
		const std::size_t secondDelay = std::min(capacity - 1, baseDelay + lrDelay);
		const float pan = std::clamp(spread, -1.0f, 1.0f);
		const float firstLeft = 0.5f * (1.0f + pan);
		const float firstRight = 0.5f * (1.0f - pan);
		const float secondLeft = 0.5f * (1.0f - pan);
		const float secondRight = 0.5f * (1.0f + pan);
		for (uintptr_t frame = 0; frame < frames; ++frame) {
			float left = 0.0f;
			float right = 0.0f;
			float mono = 0.0f;
			for (std::size_t channel = 0; channel < channels; ++channel) {
				float* const line = lines.data() + channel * capacity;
				std::size_t write = writeIndex[channel];
				const std::size_t readFirst = (write + capacity - baseDelay) % capacity;
				const std::size_t readSecond = (write + capacity - secondDelay) % capacity;
				const float first = line[readFirst];
				const float second = line[readSecond];
				float damped = first * (1.0f - damping) + dampState[channel] * damping;
				dampState[channel] = damped;
				line[write] = src[channel * frames + frame] + damped * feedback;
				writeIndex[channel] = (write + 1) % capacity;
				mono += first + second;
				left += first * firstLeft + second * secondLeft;
				right += first * firstRight + second * secondRight;
			}
			if (channels == 1) {
				dst[frame] = mono;
			} else {
				const float scale = 1.0f / float(channels);
				dst[frame] = left * scale;
				if (channels > 1) dst[frames + frame] = right * scale;
			}
		}
		return;
	}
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

void Echo::setLrDelaySeconds(float seconds) noexcept
{
	float clamped = clampSeconds(seconds, lrDelaySeconds);
	clamped = std::clamp(clamped, 0.0f, 0.404f);
	if (sampleRate.var > 0) {
		const float maxSeconds = float(capacity > 1 ? capacity - 1 : 1) / float(sampleRate.var);
		clamped = std::min(clamped, maxSeconds);
	}
	lrDelaySeconds = clamped;
}

void Echo::setSpread(float amount) noexcept
{
	if (!std::isfinite(amount)) return;
	spread = std::clamp(amount, -1.0f, 1.0f);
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
