#include <Haruka/FX/HrkDistortion.hpp>

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace Hrk {
namespace FX {

namespace {

float clampFinite(float value, float fallback, float low, float high) noexcept
{
	if (!std::isfinite(value)) return fallback;
	return std::clamp(value, low, high);
}

float waveshaper(float sample, float edgeCoeff) noexcept
{
	sample = (1.0f + edgeCoeff) * sample / (1.0f + edgeCoeff * std::abs(sample));
	sample = (-1.0f - edgeCoeff) * sample / (1.0f + edgeCoeff * std::abs(sample));
	return (1.0f + edgeCoeff) * sample / (1.0f + edgeCoeff * std::abs(sample));
}

} // namespace

Distortion::Distortion(ChannelCount channels, SampleRate rate, std::pmr::memory_resource* memRes)
	: channelCount(channels), sampleRate(rate),
	  lowpass(channels, rate, BiquadType::Lowpass, SampleRate(8000), 0.70710678f, 0.0f, memRes),
	  bandpass(channels, rate, BiquadType::Bandpass, SampleRate(3600), 1.0f, 0.0f, memRes)
{
	refreshFilters();
}

void Distortion::refreshFilters() noexcept
{
	const float rate = sampleRate.var > 0 ? float(sampleRate.var) : 44100.0f;
	lowpass.setCutoff(SampleRate(clampFinite(lowpassCutoffHz, 8000.0f, 80.0f,
		std::min(24000.0f, rate * 0.49f))));
	const float center = clampFinite(eqCenterHz, 3600.0f, 80.0f, std::min(24000.0f, rate * 0.49f));
	const float bandwidth = clampFinite(eqBandwidthHz, 3600.0f, 80.0f, 24000.0f);
	bandpass.setCutoff(SampleRate(center));
	bandpass.setQ(std::clamp(center / bandwidth, 0.1f, 100.0f));
}

void Distortion::process(const ModificationStream& stream)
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
	ModificationStream local = stream;
	local.src = stream.src ? stream.src : stream.dst;
	lowpass.process(local);
	local.src = local.dst;
	const float edgeAmount = std::min(std::sin(std::numbers::pi_v<float> * 0.5f * edge), 0.99f);
	const float edgeCoeff = 2.0f * edgeAmount / (1.0f - edgeAmount);
	const uintptr_t samples = uintptr_t(framesToSamples(stream.frameCount, channelCount).var);
	for (uintptr_t index = 0; index < samples; ++index) {
		local.dst[index] = waveshaper(local.dst[index], edgeCoeff) * gain;
	}
	bandpass.process(local);
}

void Distortion::setEdge(float amount) noexcept
{
	edge = clampFinite(amount, edge, 0.0f, 1.0f);
}

void Distortion::setGain(float amount) noexcept
{
	gain = clampFinite(amount, gain, 0.01f, 1.0f);
}

void Distortion::setLowpassCutoffHz(float cutoff) noexcept
{
	lowpassCutoffHz = clampFinite(cutoff, lowpassCutoffHz, 80.0f, 24000.0f);
	refreshFilters();
}

void Distortion::setEqCenterHz(float center) noexcept
{
	eqCenterHz = clampFinite(center, eqCenterHz, 80.0f, 24000.0f);
	refreshFilters();
}

void Distortion::setEqBandwidthHz(float bandwidth) noexcept
{
	eqBandwidthHz = clampFinite(bandwidth, eqBandwidthHz, 80.0f, 24000.0f);
	refreshFilters();
}

void Distortion::reset() noexcept
{
	lowpass.reset();
	bandpass.reset();
}

} // namespace FX
} // namespace Hrk
