#include <Haruka/FX/HrkRingModulator.hpp>

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cmath>

namespace Hrk {
namespace FX {

namespace {

float clampFinite(float value, float fallback, float low, float high) noexcept
{
	if (!std::isfinite(value)) return fallback;
	return std::clamp(value, low, high);
}

} // namespace

RingModulator::RingModulator(ChannelCount channels, SampleRate rate,
	std::pmr::memory_resource* memRes)
	: channelCount(channels), sampleRate(rate),
	  highpass(channels, rate, BiquadType::Highpass, SampleRate(800), 0.70710678f, 0.0f, memRes)
{
}

void RingModulator::process(const ModificationStream& stream)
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
	for (uintptr_t frame = 0; frame < frames; ++frame) {
		const float carrier = sampleLfo(waveform, phase);
		for (std::size_t channel = 0; channel < channels; ++channel) {
			const std::size_t index = channel * frames + frame;
			stream.dst[index] = input[index] * carrier;
		}
		phase += double(frequencyHz) / rate;
		if (phase >= 1.0 || phase < 0.0) phase -= std::floor(phase);
	}
	if (highpassCutoffHz > 0.0f) {
		ModificationStream local = stream;
		local.src = stream.dst;
		highpass.process(local);
	}
}

void RingModulator::setFrequencyHz(float frequency) noexcept
{
	frequencyHz = clampFinite(frequency, frequencyHz, 0.0f, 8000.0f);
}

void RingModulator::setHighpassCutoffHz(float cutoff) noexcept
{
	highpassCutoffHz = clampFinite(cutoff, highpassCutoffHz, 0.0f, 24000.0f);
	highpass.setCutoff(SampleRate(highpassCutoffHz));
}

void RingModulator::reset() noexcept
{
	highpass.reset();
	phase = 0.0;
}

} // namespace FX
} // namespace Hrk
