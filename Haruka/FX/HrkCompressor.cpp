#include <Haruka/FX/HrkCompressor.hpp>

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cmath>

namespace Hrk {
namespace FX {

namespace {

float clampFinite(float value, float fallback) noexcept
{
	return std::isfinite(value) ? value : fallback;
}

float smoothCoefficient(float seconds, double rate) noexcept
{
	if (!(seconds > 0.0f) || !(rate > 0.0)) return 0.0f;
	return float(std::exp(-1.0 / (double(seconds) * rate)));
}

float gainReductionDb(float levelDb, float thresholdDb, float ratio, float kneeDb) noexcept
{
	const float over = levelDb - thresholdDb;
	if (over <= 0.0f) return 0.0f;
	const float slope = 1.0f - 1.0f / std::max(ratio, 1.0f);
	if (kneeDb > 0.0f && over < kneeDb * 0.5f) {
		const float x = over + kneeDb * 0.5f;
		return slope * x * x / (2.0f * kneeDb);
	}
	return slope * over;
}

} // namespace

Compressor::Compressor(ChannelCount channels, SampleRate rate, std::pmr::memory_resource* memRes)
	: channelCount(channels), sampleRate(rate)
{
	(void)memRes;
}

void Compressor::process(const ModificationStream& stream)
{
	if (!stream.frameCount.var) return;
	if (stream.channels != channelCount) throw ChannelCountMismatchError(stream.channels, channelCount);
	if (channelCount.var > 1 && stream.interleaving != InterleavingType::SEPARATE_CHANNELS) {
		throw InterleavingMismatchError(InterleavingType::SEPARATE_CHANNELS, stream.interleaving);
	}
	if (stream.samplerate != SAMPLE_RATE_DONT_CARE && stream.samplerate != sampleRate) {
		throw SamplerateMismatchError(sampleRate, stream.samplerate);
	}
	if (!stream.dst) return;
	const float* const input = stream.src ? stream.src : stream.dst;
	const uintptr_t frames = uintptr_t(stream.frameCount.var);
	const std::size_t channels = std::size_t(channelCount.var);
	const double rate = sampleRate.var > 0 ? double(sampleRate.var) : 48000.0;
	const float attack = smoothCoefficient(attackSeconds, rate);
	const float release = smoothCoefficient(releaseSeconds, rate);
	for (uintptr_t frame = 0; frame < frames; ++frame) {
		float peak = 0.0f;
		for (std::size_t channel = 0; channel < channels; ++channel) {
			peak = std::max(peak, std::abs(input[channel * frames + frame]));
		}
		const float levelDb = 20.0f * std::log10(std::max(peak, 1e-9f));
		const float reduction = gainReductionDb(levelDb, thresholdDb, ratio, kneeDb);
		const float target = std::pow(10.0f, -reduction / 20.0f);
		const float coefficient = target < gainState ? attack : release;
		gainState = coefficient * gainState + (1.0f - coefficient) * target;
		if (!std::isfinite(gainState)) gainState = 1.0f;
		const float gain = gainState * makeupGain;
		for (std::size_t channel = 0; channel < channels; ++channel) {
			const std::size_t index = channel * frames + frame;
			stream.dst[index] = input[index] * gain;
		}
	}
}

void Compressor::setThresholdDb(float decibels) noexcept
{
	thresholdDb = std::clamp(clampFinite(decibels, thresholdDb), -96.0f, 0.0f);
}

void Compressor::setRatio(float newRatio) noexcept
{
	ratio = std::clamp(clampFinite(newRatio, ratio), 1.0f, 100.0f);
}

void Compressor::setAttackSeconds(float seconds) noexcept
{
	attackSeconds = std::clamp(clampFinite(seconds, attackSeconds), 0.0f, 1.0f);
}

void Compressor::setReleaseSeconds(float seconds) noexcept
{
	releaseSeconds = std::clamp(clampFinite(seconds, releaseSeconds), 0.0f, 1.0f);
}

void Compressor::setKneeDb(float decibels) noexcept
{
	kneeDb = std::clamp(clampFinite(decibels, kneeDb), 0.0f, 24.0f);
}

void Compressor::setMakeupGain(float gain) noexcept
{
	makeupGain = std::clamp(clampFinite(gain, makeupGain), 0.0f, 16.0f);
}

void Compressor::reset() noexcept
{
	gainState = 1.0f;
}

} // namespace FX
} // namespace Hrk
