#include "HrkReverb.hpp"
#include <Haruka/IO/HrAudioBudget.hpp>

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
	result.density = clampParameter(source.density, 1.0f, 0.0f, 1.0f);
	result.lateReverbGain = clampParameter(source.lateReverbGain, 1.0f, 0.0f, 10.0f);
	result.reflectionsDelaySeconds = clampParameter(source.reflectionsDelaySeconds, 0.0f, 0.0f, 0.3f);
	result.lateReverbDelaySeconds = clampParameter(source.lateReverbDelaySeconds, 0.0f, 0.0f, 0.1f);
	result.decayHfRatio = clampParameter(source.decayHfRatio, 1.0f, 0.1f, 2.0f);
	result.decayLfRatio = clampParameter(source.decayLfRatio, 1.0f, 0.1f, 2.0f);
	result.hfReferenceHz = clampParameter(source.hfReferenceHz, 5000.0f, 1000.0f, 20000.0f);
	result.lfReferenceHz = clampParameter(source.lfReferenceHz, 250.0f, 20.0f, 1000.0f);
	result.modulationDepth = clampParameter(source.modulationDepth, 0.0f, 0.0f, 1.0f);
	result.modulationTimeSeconds = clampParameter(source.modulationTimeSeconds, 0.25f, 0.004f, 4.0f);
	result.echoDepth = clampParameter(source.echoDepth, 0.0f, 0.0f, 1.0f);
	result.echoTimeSeconds = clampParameter(source.echoTimeSeconds, 0.25f, 0.075f, 0.25f);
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
	const std::size_t reflectionFrames = std::size_t(std::llround(
		double(shape.reflectionsDelaySeconds + shape.lateReverbDelaySeconds) * rate));
	const std::size_t tailFrames = std::size_t(std::ceil(double(shape.decaySeconds) * rate * 1.05)) + 1;
	const std::size_t totalFrames = preFrames + reflectionFrames + tailFrames;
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
		const std::size_t lateStart = preFrames + reflectionFrames;
		for (std::size_t frame = 0; frame < tailFrames; ++frame) {
			const double time = double(frame) / rate;
			const float envelope = float(std::exp(-6.907755278982137 * time / double(shape.decaySeconds)));
			const float noise = randomBipolar(rng);
			const float damping = std::clamp(1.0f - (1.0f - shape.damping) * shape.decayHfRatio,
				0.0f, 0.99f);
			lowpassState = noise * (1.0f - damping) + lowpassState * damping;
			plane[lateStart + frame] = lowpassState * envelope * shape.lateReverbGain
				* (0.5f + 0.5f * shape.diffusion) * (0.75f + 0.25f * shape.density);
		}
		if (shape.earlyReflectionGain > 0.0f) {
			for (std::size_t tap = 0; tap < 4; ++tap) {
				const double delay = shape.reflectionsDelaySeconds + 0.005
					+ 0.011 * double(tap + 1) * (0.5 + double(shape.roomSize));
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
	AudioMemoryBudget* budget)
	: channelCount(channelsCount), sampleRate(rate), parameters(reverbPresetParameters(preset)),
	  channels(audioMemoryResource(budget))
{
	const double rateValue = rate.var > 0 ? double(rate.var) : 44100.0;
	const std::size_t maxComb = std::size_t(std::ceil(double(combBase[combCount - 1]) * 1.5
		* rateValue / 44100.0)) + std::size_t(std::ceil(rateValue * 0.012)) + 4;
	const std::size_t maxAllpass = std::size_t(std::ceil(double(allpassBase[1])
		* rateValue / 44100.0)) + 4;
	const std::size_t maxPreDelay = std::size_t(std::ceil(rateValue * 2.0)) + 4;
	maxEchoFrames = std::size_t(std::ceil(rateValue * 0.30)) + 4;
	channels.reserve(std::size_t(channelsCount.var));
	for (std::size_t channel = 0; channel < std::size_t(channelsCount.var); ++channel) {
		ChannelState state;
		state.combs = std::pmr::vector<CombFilter>(audioMemoryResource(budget));
		state.combs.reserve(combCount);
		for (std::size_t index = 0; index < combCount; ++index) {
			CombFilter comb;
			comb.buffer = std::pmr::vector<float>(maxComb, 0.0f, audioMemoryResource(budget));
			state.combs.push_back(std::move(comb));
		}
		state.allpasses = std::pmr::vector<AllpassFilter>(audioMemoryResource(budget));
		state.allpasses.reserve(allpassCount);
		for (std::size_t index = 0; index < allpassCount; ++index) {
			AllpassFilter allpass;
			allpass.buffer = std::pmr::vector<float>(maxAllpass, 0.0f, audioMemoryResource(budget));
			state.allpasses.push_back(std::move(allpass));
		}
		state.preDelay = std::pmr::vector<float>(maxPreDelay, 0.0f, audioMemoryResource(budget));
		state.echoLine = std::pmr::vector<float>(maxEchoFrames, 0.0f, audioMemoryResource(budget));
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
	const std::size_t remainingPre = maximumPreDelay > preDelayFrames
		? maximumPreDelay - preDelayFrames : 0;
	reflectionsDelayFrames = std::min<std::size_t>(
		std::size_t(std::llround(double(parameters.reflectionsDelaySeconds) * rate)), remainingPre);
	lateDelayFrames = std::min<std::size_t>(
		std::size_t(std::llround(double(parameters.lateReverbDelaySeconds) * rate)), remainingPre);
	echoDelayFrames = maxEchoFrames > 1
		? std::min<std::size_t>(std::size_t(std::llround(double(parameters.echoTimeSeconds) * rate)),
			maxEchoFrames - 1)
		: 0;
	lowSplitAlpha = float(std::exp(-6.28318530717958647692 * double(parameters.lfReferenceHz) / rate));
	highSplitAlpha = float(std::exp(-6.28318530717958647692 * double(parameters.hfReferenceHz) / rate));
	effectiveDamping = std::clamp(1.0f - (1.0f - parameters.damping) * parameters.decayHfRatio,
		0.0f, 0.99f);
	const float allpassFeedback = parameters.diffusion * (0.35f + 0.15f * parameters.density);
	for (ChannelState& state : channels) {
		for (std::size_t index = 0; index < state.combs.size(); ++index) {
			CombFilter& comb = state.combs[index];
			const std::size_t maximum = comb.buffer.empty() ? 2 : comb.buffer.size();
			const std::size_t modulationMargin = std::size_t(std::ceil(rate * 0.012));
			comb.length = std::clamp<std::size_t>(
				std::size_t(std::llround(double(combBase[index]) * delayScale)), 2,
				maximum > modulationMargin ? maximum - modulationMargin : maximum);
			const double delaySeconds = double(comb.length) / rate;
			const double feedback = std::pow(10.0, -3.0 * delaySeconds
				/ double(parameters.decaySeconds));
			comb.feedback = float(std::clamp(feedback, 0.0, 0.9995));
			comb.feedbackLow = float(std::clamp(
				std::pow(feedback, 1.0 / std::max(double(parameters.decayLfRatio), 0.05)),
				0.0, 0.9995));
			comb.feedbackHigh = float(std::clamp(
				std::pow(feedback, 1.0 / std::max(double(parameters.decayHfRatio), 0.05)),
				0.0, 0.9995));
		}
		for (std::size_t index = 0; index < state.allpasses.size(); ++index) {
			AllpassFilter& allpass = state.allpasses[index];
			const std::size_t maximum = allpass.buffer.empty() ? 2 : allpass.buffer.size();
			allpass.length = std::clamp<std::size_t>(
				std::size_t(std::llround(double(allpassBase[index]) * rate / 44100.0)), 2, maximum);
			allpass.feedback = allpassFeedback;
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
	const float gain = parameters.gain;
	const float earlyGain = parameters.earlyReflectionGain;
	const float lateGain = parameters.lateReverbGain;
	const float density = parameters.density;
	const float echoDepth = parameters.echoDepth;
	const float modulationDepth = parameters.modulationDepth;
	const double rate = sampleRate.var > 0 ? double(sampleRate.var) : 44100.0;
	const double modulationIncrement = parameters.modulationTimeSeconds > 0.0f
		? 1.0 / (double(parameters.modulationTimeSeconds) * rate) : 0.0;
	for (std::size_t channel = 0; channel < channelTotal; ++channel) {
		ChannelState& state = channels[channel];
		const float* const input = src + channel * frames;
		float* const output = dst + channel * frames;
		const std::size_t preSize = state.preDelay.size();
		for (uintptr_t frame = 0; frame < frames; ++frame) {
			const float inputSample = input[frame];
			auto readPreDelay = [&](std::size_t offset) -> float {
				if (offset == 0 || preSize == 0) return inputSample;
				const std::size_t clamped = std::min(offset, preSize - 1);
				return state.preDelay[(state.preWrite + preSize - clamped) % preSize];
			};
			const float lateInput = readPreDelay(preDelayFrames + lateDelayFrames);
			float earlySum = 0.0f;
			if (earlyGain > 0.0f) {
				for (std::size_t tap = 0; tap < 4; ++tap) {
					const double delay = 0.005 + 0.011 * double(tap + 1)
						* (0.5 + double(parameters.roomSize));
					const std::size_t offset = preDelayFrames + reflectionsDelayFrames
						+ std::size_t(std::llround(delay * rate));
					const float sign = (tap & 1u) ? -1.0f : 1.0f;
					earlySum += readPreDelay(offset) * sign * std::pow(0.7f, float(tap));
				}
			}
			if (preSize > 0) {
				state.preDelay[state.preWrite] = inputSample;
				state.preWrite = (state.preWrite + 1) % preSize;
			}

			float sum = 0.0f;
			const std::size_t combTotal = state.combs.size();
			for (std::size_t index = 0; index < combTotal; ++index) {
				CombFilter& comb = state.combs[index];
				const std::size_t bufferSize = comb.buffer.size();
				if (bufferSize < 3) continue;
				float modulationFrames = 0.0f;
				if (modulationDepth > 0.0f) {
					const double lfo = std::sin(6.28318530717958647692 * state.modulationPhase);
					const std::size_t margin = std::min<std::size_t>(
						std::size_t(std::ceil(rate * 0.010)),
						bufferSize > comb.length + 2 ? bufferSize - comb.length - 2 : 0);
					modulationFrames = modulationDepth * float(margin)
						* float(0.5 + 0.5 * lfo);
				}
				double read = double(comb.write) - double(comb.length)
					- double(modulationFrames);
				while (read < 0.0) read += double(bufferSize);
				const double floored = std::floor(read);
				const std::size_t first = std::size_t(floored) % bufferSize;
				const std::size_t second = (first + 1) % bufferSize;
				const float blend = float(read - floored);
				const float delayed = comb.buffer[first] * (1.0f - blend)
					+ comb.buffer[second] * blend;
				const float damped = delayed * (1.0f - effectiveDamping)
					+ comb.filterState * effectiveDamping;
				comb.filterState = damped;
				const float low = comb.lowBandState
					+ (1.0f - lowSplitAlpha) * (damped - comb.lowBandState);
				comb.lowBandState = low;
				const float lowpassHigh = comb.highBandState
					+ (1.0f - highSplitAlpha) * (damped - comb.highBandState);
				comb.highBandState = lowpassHigh;
				const float high = damped - lowpassHigh;
				const float mid = lowpassHigh - low;
				const float feedbackSignal = low * comb.feedbackLow
					+ mid * comb.feedback + high * comb.feedbackHigh;
				comb.buffer[comb.write] = lateInput + feedbackSignal;
				comb.write = (comb.write + 1) % bufferSize;
				const float densityWeight = 1.0f - (1.0f - density)
					* ((index & 1u) ? 0.5f : 0.0f);
				sum += delayed * densityWeight;
			}
			for (AllpassFilter& allpass : state.allpasses) {
				const float delayed = allpass.buffer[allpass.write];
				const float next = -sum + delayed;
				allpass.buffer[allpass.write] = sum + delayed * allpass.feedback;
				allpass.write = (allpass.write + 1) % allpass.length;
				sum = next;
			}
			if (modulationIncrement > 0.0) {
				state.modulationPhase += modulationIncrement;
				if (state.modulationPhase >= 1.0 || state.modulationPhase < 0.0) {
					state.modulationPhase -= std::floor(state.modulationPhase);
				}
			}
			float late = sum;
			if (echoDepth > 0.0f && echoDelayFrames > 0 && !state.echoLine.empty()) {
				const std::size_t echoSize = state.echoLine.size();
				const std::size_t read = (state.echoWrite + echoSize - echoDelayFrames) % echoSize;
				const float echo = state.echoLine[read];
				const float echoAmount = echoDepth * 0.5f;
				state.echoLine[state.echoWrite] = late + echo * echoAmount;
				state.echoWrite = (state.echoWrite + 1) % echoSize;
				late += echo * echoAmount;
			}
			output[frame] = (earlySum * earlyGain + late * lateGain) * gain;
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
			comb.lowBandState = 0.0f;
			comb.highBandState = 0.0f;
		}
		for (AllpassFilter& allpass : state.allpasses) {
			std::fill(allpass.buffer.begin(), allpass.buffer.end(), 0.0f);
			allpass.write = 0;
		}
		std::fill(state.preDelay.begin(), state.preDelay.end(), 0.0f);
		state.preWrite = 0;
		std::fill(state.echoLine.begin(), state.echoLine.end(), 0.0f);
		state.echoWrite = 0;
		state.modulationPhase = 0.0;
	}
	refreshDerived();
}

} // namespace FX
} // namespace Hrk

