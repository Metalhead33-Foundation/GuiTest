#include <Haruka/FX/HrkFlanger.hpp>

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cmath>

namespace Hrk {
namespace FX {

namespace {

constexpr float flangerMaxModulationSeconds = 0.004f;

float clampFinite(float value, float fallback) noexcept
{
	return std::isfinite(value) ? value : fallback;
}

} // namespace

Flanger::Flanger(ChannelCount channels, SampleRate rate, std::pmr::memory_resource* memRes)
	: channelCount(channels), sampleRate(rate), delayLine(channels, rate, 0.016f, memRes)
{
}

void Flanger::process(const ModificationStream& stream)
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
	delayLine.process(input, stream.dst, stream.frameCount, delaySeconds,
		depth * flangerMaxModulationSeconds, rateHz, phaseDegrees, feedback, waveform);
}

void Flanger::setPhaseDegrees(float degrees) noexcept
{
	phaseDegrees = std::clamp(clampFinite(degrees, phaseDegrees), -180.0f, 180.0f);
}

void Flanger::setRateHz(float rate) noexcept
{
	rateHz = std::clamp(clampFinite(rate, rateHz), 0.0f, 10.0f);
}

void Flanger::setDepth(float amount) noexcept
{
	depth = std::clamp(clampFinite(amount, depth), 0.0f, 1.0f);
}

void Flanger::setFeedback(float amount) noexcept
{
	feedback = std::clamp(clampFinite(amount, feedback), -1.0f, 1.0f);
}

void Flanger::setDelaySeconds(float seconds) noexcept
{
	delaySeconds = std::clamp(clampFinite(seconds, delaySeconds), 0.0f, 0.004f);
}

void Flanger::reset() noexcept
{
	delayLine.reset();
}

} // namespace FX
} // namespace Hrk
