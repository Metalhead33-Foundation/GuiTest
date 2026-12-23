#include <Haruka/FX/HrkModulatedDelay.hpp>
#include <Haruka/IO/HrAudioBudget.hpp>

#include <algorithm>
#include <cmath>

namespace Hrk {
namespace FX {

float sampleLfo(LfoWaveform waveform, double phaseTurns) noexcept
{
	const double wrapped = phaseTurns - std::floor(phaseTurns);
	switch (waveform) {
	case LfoWaveform::Sine:
		return float(std::sin(wrapped * 6.28318530717958647692));
	case LfoWaveform::Triangle:
		return float(2.0 * (2.0 * std::abs(wrapped - std::floor(wrapped + 0.5))) - 1.0);
	case LfoWaveform::Saw:
		return float(2.0 * wrapped - 1.0);
	case LfoWaveform::Square:
		return wrapped < 0.5 ? 1.0f : -1.0f;
	}
	return 0.0f;
}

ModulatedDelay::ModulatedDelay(ChannelCount channels, SampleRate rate, float maxDelaySeconds,
	AudioMemoryBudget* budget)
	: channelCount(channels), sampleRate(rate), lines(audioMemoryResource(budget)), writeIndex(audioMemoryResource(budget))
{
	const double seconds = (std::isfinite(maxDelaySeconds) && maxDelaySeconds > 0.0f)
		? double(maxDelaySeconds) : 0.032;
	const double rateValue = rate.var > 0 ? double(rate.var) : 44100.0;
	capacity = std::max<std::size_t>(4, std::size_t(std::ceil(seconds * rateValue)) + 3);
	const std::size_t channelsCount = std::size_t(channels.var);
	lines.assign(channelsCount * capacity, 0.0f);
	writeIndex.assign(channelsCount, 0);
}

void ModulatedDelay::process(const float* input, float* output, FrameCount frames,
	float baseDelaySeconds, float depthSeconds, float rateHz, float phaseDegrees,
	float feedback, LfoWaveform waveform) noexcept
{
	if (!input || !output || !(frames.var > 0) || capacity < 3 || !(sampleRate.var > 0)) return;
	const std::size_t channels = std::size_t(channelCount.var);
	const double rateValue = double(sampleRate.var);
	const double baseDelay = (std::isfinite(baseDelaySeconds) && baseDelaySeconds > 0.0f)
		? double(baseDelaySeconds) : 0.0;
	const double depth = (std::isfinite(depthSeconds) && depthSeconds > 0.0f)
		? double(depthSeconds) : 0.0;
	const double maximumDelay = double(capacity - 2) / rateValue;
	const double modulationRate = (std::isfinite(rateHz) && rateHz > 0.0f) ? double(rateHz) : 0.0;
	const double phaseOffset = double(std::isfinite(phaseDegrees) ? phaseDegrees : 0.0f) / 360.0;
	const float feedbackAmount = std::isfinite(feedback)
		? std::clamp(feedback, -0.999f, 0.999f) : 0.0f;
	const uintptr_t frameCount = uintptr_t(frames.var);
	for (uintptr_t frame = 0; frame < frameCount; ++frame) {
		for (std::size_t channel = 0; channel < channels; ++channel) {
			const double channelPhase = phase + (channel == 1 && channels > 1 ? phaseOffset : 0.0);
			const double lfo = double(sampleLfo(waveform, channelPhase));
			const double delaySeconds = std::clamp(baseDelay + lfo * depth, 0.0, maximumDelay);
			const double delayFrames = std::clamp(delaySeconds * rateValue, 1.0,
				double(capacity - 2));
			float* const line = lines.data() + channel * capacity;
			const std::size_t write = writeIndex[channel];
			double read = double(write) - delayFrames;
			while (read < 0.0) read += double(capacity);
			const double floored = std::floor(read);
			const std::size_t first = std::size_t(floored) % capacity;
			const std::size_t second = (first + 1) % capacity;
			const float blend = float(read - floored);
			const float delayed = line[first] * (1.0f - blend) + line[second] * blend;
			const float sample = input[channel * frameCount + frame];
			line[write] = sample + delayed * feedbackAmount;
			writeIndex[channel] = (write + 1) % capacity;
			output[channel * frameCount + frame] = delayed;
		}
		phase += modulationRate / rateValue;
		if (phase >= 1.0 || phase < 0.0) phase -= std::floor(phase);
	}
}

void ModulatedDelay::reset() noexcept
{
	std::fill(lines.begin(), lines.end(), 0.0f);
	std::fill(writeIndex.begin(), writeIndex.end(), 0);
	phase = 0.0;
}

} // namespace FX
} // namespace Hrk
