#include "HrkReverb.hpp"

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace Hrk {
namespace FX {

namespace {

constexpr std::size_t combCount = 8;
constexpr std::size_t allpassCount = 4;
constexpr std::size_t combBase[combCount] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
constexpr std::size_t allpassBase[allpassCount] = { 225, 556, 441, 341 };

/** @brief Clamps a finite parameter, falling back to @p fallback for non-finite input. */
float clampParameter(float value, float fallback, float low, float high) noexcept
{
	if (!std::isfinite(value)) return fallback;
	return std::clamp(value, low, high);
}

/** @brief Deterministic xorshift32 used by the offline IR generator. */
std::uint32_t nextRandom(std::uint32_t& state) noexcept
{
	if (state == 0) state = 0x1234567u;
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	return state;
}

/** @brief Maps the generator output to `[-1, 1)`. */
float randomBipolar(std::uint32_t& state) noexcept
{
	const std::uint32_t value = nextRandom(state) >> 8;
	return float(value) * (2.0f / 16777216.0f) - 1.0f;
}

/** @brief Returns sanitised reverb parameters. */
ReverbParameters sanitise(const ReverbParameters& source) noexcept
{
	ReverbParameters result;
	result.preDelaySeconds = clampParameter(source.preDelaySeconds, 0.01f, 0.0f, 1.0f);
	result.decaySeconds = clampParameter(source.decaySeconds, 1.5f, 0.05f, 20.0f);
	result.damping = clampParameter(source.damping, 0.5f, 0.0f, 0.99f);
	result.roomSize = clampParameter(source.roomSize, 0.5f, 0.0f, 1.0f);
	result.diffusion = clampParameter(source.diffusion, 0.8f, 0.0f, 1.0f);
	result.gain = clampParameter(source.gain, 1.0f, 0.0f, 10.0f);
	result.earlyReflectionGain = clampParameter(source.earlyReflectionGain, 0.25f, 0.0f, 1.0f);
	return result;
}

} // namespace

ReverbParameters reverbPresetParameters(ReverbPreset preset) noexcept
{
	ReverbParameters result;
	switch (preset) {
	case ReverbPreset::SmallRoom:
		result.preDelaySeconds = 0.002f;
		result.decaySeconds = 0.4f;
		result.damping = 0.65f;
		result.roomSize = 0.2f;
		result.diffusion = 0.7f;
		break;
	case ReverbPreset::Room:
		result.preDelaySeconds = 0.01f;
		result.decaySeconds = 1.2f;
		result.damping = 0.5f;
		result.roomSize = 0.45f;
		result.diffusion = 0.85f;
		break;
	case ReverbPreset::Hall:
		result.preDelaySeconds = 0.02f;
		result.decaySeconds = 2.5f;
		result.damping = 0.4f;
		result.roomSize = 0.7f;
		result.diffusion = 0.9f;
		break;
	case ReverbPreset::Cathedral:
		result.preDelaySeconds = 0.03f;
		result.decaySeconds = 5.0f;
		result.damping = 0.3f;
		result.roomSize = 1.0f;
		result.diffusion = 0.95f;
		break;
	case ReverbPreset::Plate:
		result.preDelaySeconds = 0.001f;
		result.decaySeconds = 1.8f;
		result.damping = 0.2f;
		result.roomSize = 0.5f;
		result.diffusion = 1.0f;
		break;
	case ReverbPreset::Spring:
		result.preDelaySeconds = 0.002f;
		result.decaySeconds = 1.0f;
		result.damping = 0.7f;
		result.roomSize = 0.3f;
		result.diffusion = 0.4f;
		break;
	}
	return result;
}

sImpulseResponse createReverbImpulseResponse(SampleRate inputSampleRate,
	const ReverbParameters& parameters, ChannelCount channels, std::uint32_t seed)
{
	if (!(inputSampleRate.var > 0) || channels.var == 0) return nullptr;
	const ReverbParameters shape = sanitise(parameters);
	const double rate = double(inputSampleRate.var);
	const std::size_t preFrames = std::size_t(std::llround(double(shape.preDelaySeconds) * rate));
	const std::size_t tailFrames = std::size_t(std::ceil(double(shape.decaySeconds) * rate * 1.05)) + 1;
	const std::size_t totalFrames = preFrames + tailFrames;
	if (totalFrames == 0 || totalFrames > std::size_t(60.0 * 192000.0)) return nullptr;
	auto response = std::make_shared<ImpulseResponse>(channels, FrameCount(totalFrames),
		inputSampleRate);
	const std::size_t channelCount = std::size_t(channels.var);
	float globalPeak = 0.0f;
	for (std::size_t channel = 0; channel < channelCount; ++channel) {
		float* const plane = response->data() + channel * totalFrames;
		std::fill(plane, plane + totalFrames, 0.0f);
		std::uint32_t rng = seed ^ (0x9E3779B9u * std::uint32_t(channel + 1u));
		float lowpassState = 0.0f;
		for (std::size_t frame = 0; frame < tailFrames; ++frame) {
			const double time = double(frame) / rate;
			const float envelope = float(std::exp(-6.907755278982137 * time / double(shape.decaySeconds)));
			const float noise = randomBipolar(rng);
			lowpassState = noise * (1.0f - shape.damping) + lowpassState * shape.damping;
			plane[preFrames + frame] = lowpassState * envelope * (0.5f + 0.5f * shape.diffusion);
		}
		if (shape.earlyReflectionGain > 0.0f) {
			for (std::size_t tap = 0; tap < 4; ++tap) {
				const double delay = 0.005 + 0.011 * double(tap + 1) * (0.5 + double(shape.roomSize));
				const std::size_t index = preFrames + std::size_t(std::llround(delay * rate));
				if (index >= totalFrames) continue;
				const float sign = (tap & 1u) ? -1.0f : 1.0f;
				plane[index] += sign * shape.earlyReflectionGain * (0.5f + 0.5f * shape.diffusion)
					* std::pow(0.7f, float(tap)) * (1.0f - shape.damping);
			}
		}
		for (std::size_t frame = 0; frame < totalFrames; ++frame) {
			globalPeak = std::max(globalPeak, std::abs(plane[frame]));
		}
	}
	if (globalPeak > 1e-9f && std::isfinite(globalPeak)) {
		const float scale = shape.gain / globalPeak;
		for (std::size_t channel = 0; channel < channelCount; ++channel) {
			float* const plane = response->data() + channel * totalFrames;
			for (std::size_t frame = 0; frame < totalFrames; ++frame) plane[frame] *= scale;
		}
	}
	return response;
}

sImpulseResponse createReverbImpulseResponse(SampleRate inputSampleRate, ReverbPreset preset,
	ChannelCount channels, std::uint32_t seed)
{
	return createReverbImpulseResponse(inputSampleRate, reverbPresetParameters(preset), channels, seed);
}


Reverb::Reverb(ChannelCount channelsCount, SampleRate rate, ReverbPreset preset,
	std::pmr::memory_resource* memRes)
	: channelCount(channelsCount), sampleRate(rate), parameters(reverbPresetParameters(preset)),
	  channels(memRes)
{
	const double rateValue = rate.var > 0 ? double(rate.var) : 44100.0;
	const std::size_t maxComb = std::size_t(std::ceil(double(combBase[combCount - 1]) * 1.5
		* rateValue / 44100.0)) + 4;
	const std::size_t maxAllpass = std::size_t(std::ceil(double(allpassBase[1])
		* rateValue / 44100.0)) + 4;
	const std::size_t maxPreDelay = std::size_t(std::ceil(rateValue)) + 4;
	channels.reserve(std::size_t(channelsCount.var));
	for (std::size_t channel = 0; channel < std::size_t(channelsCount.var); ++channel) {
		ChannelState state;
		state.combs = std::pmr::vector<CombFilter>(memRes);
		state.combs.reserve(combCount);
		for (std::size_t index = 0; index < combCount; ++index) {
			CombFilter comb;
			comb.buffer = std::pmr::vector<float>(maxComb, 0.0f, memRes);
			state.combs.push_back(std::move(comb));
		}
		state.allpasses = std::pmr::vector<AllpassFilter>(memRes);
		state.allpasses.reserve(allpassCount);
		for (std::size_t index = 0; index < allpassCount; ++index) {
			AllpassFilter allpass;
			allpass.buffer = std::pmr::vector<float>(maxAllpass, 0.0f, memRes);
			state.allpasses.push_back(std::move(allpass));
		}
		state.preDelay = std::pmr::vector<float>(maxPreDelay, 0.0f, memRes);
		channels.push_back(std::move(state));
	}
	refreshDerived();
}

void Reverb::refreshDerived() noexcept
{
	parameters = sanitise(parameters);
	const double rate = sampleRate.var > 0 ? double(sampleRate.var) : 44100.0;
	const double delayScale = (0.6 + 0.8 * double(parameters.roomSize)) * rate / 44100.0;
	const std::size_t maximumPreDelay = channels.empty() || channels.front().preDelay.size() <= 1
		? 0 : channels.front().preDelay.size() - 1;
	preDelayFrames = std::min<std::size_t>(
		std::size_t(std::llround(double(parameters.preDelaySeconds) * rate)), maximumPreDelay);
	for (ChannelState& state : channels) {
		for (std::size_t index = 0; index < state.combs.size(); ++index) {
			CombFilter& comb = state.combs[index];
			const std::size_t maximum = comb.buffer.empty() ? 2 : comb.buffer.size();
			comb.length = std::clamp<std::size_t>(
				std::size_t(std::llround(double(combBase[index]) * delayScale)), 2, maximum);
			const double delaySeconds = double(comb.length) / rate;
			const double feedback = std::pow(10.0, -3.0 * delaySeconds
				/ double(parameters.decaySeconds));
			comb.feedback = float(std::clamp(feedback, 0.0, 0.9995));
		}
		for (std::size_t index = 0; index < state.allpasses.size(); ++index) {
			AllpassFilter& allpass = state.allpasses[index];
			const std::size_t maximum = allpass.buffer.empty() ? 2 : allpass.buffer.size();
			allpass.length = std::clamp<std::size_t>(
				std::size_t(std::llround(double(allpassBase[index]) * rate / 44100.0)), 2, maximum);
			allpass.feedback = parameters.diffusion * 0.5f;
		}
	}
}

void Reverb::process(const ModificationStream& stream)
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
	const std::size_t channelTotal = channels.size();
	const float damping = parameters.damping;
	const float gain = parameters.gain;
	const std::size_t preFrames = preDelayFrames;
	for (std::size_t channel = 0; channel < channelTotal; ++channel) {
		ChannelState& state = channels[channel];
		const float* const input = src + channel * frames;
		float* const output = dst + channel * frames;
		for (uintptr_t frame = 0; frame < frames; ++frame) {
			const float inputSample = input[frame];
			float delayedInput = inputSample;
			if (preFrames > 0 && !state.preDelay.empty()) {
				const std::size_t size = state.preDelay.size();
				const std::size_t read = (state.preWrite + size - preFrames) % size;
				delayedInput = state.preDelay[read];
				state.preDelay[state.preWrite] = inputSample;
				state.preWrite = (state.preWrite + 1) % size;
			}
			float sum = 0.0f;
			for (CombFilter& comb : state.combs) {
				const float delayed = comb.buffer[comb.write];
				comb.filterState = delayed * (1.0f - damping) + comb.filterState * damping;
				comb.buffer[comb.write] = delayedInput + comb.filterState * comb.feedback;
				comb.write = (comb.write + 1) % comb.length;
				sum += delayed;
			}
			for (AllpassFilter& allpass : state.allpasses) {
				const float delayed = allpass.buffer[allpass.write];
				const float next = -sum + delayed;
				allpass.buffer[allpass.write] = sum + delayed * allpass.feedback;
				allpass.write = (allpass.write + 1) % allpass.length;
				sum = next;
			}
			output[frame] = sum * gain;
		}
	}
}

void Reverb::setParameters(const ReverbParameters& newParameters) noexcept
{
	parameters = newParameters;
	refreshDerived();
}

void Reverb::applyPreset(ReverbPreset preset) noexcept
{
	parameters = reverbPresetParameters(preset);
	refreshDerived();
}

void Reverb::reset() noexcept
{
	for (ChannelState& state : channels) {
		for (CombFilter& comb : state.combs) {
			std::fill(comb.buffer.begin(), comb.buffer.end(), 0.0f);
			comb.write = 0;
			comb.filterState = 0.0f;
		}
		for (AllpassFilter& allpass : state.allpasses) {
			std::fill(allpass.buffer.begin(), allpass.buffer.end(), 0.0f);
			allpass.write = 0;
		}
		std::fill(state.preDelay.begin(), state.preDelay.end(), 0.0f);
		state.preWrite = 0;
	}
	refreshDerived();
}

} // namespace FX
} // namespace Hrk

