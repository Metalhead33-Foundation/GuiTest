#include "HrkBiquadFilter.hpp"
#include <Haruka/IO/HrAudioBudget.hpp>

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace Hrk {
namespace FX {

namespace {

/** @brief Returns the identity response. */
BiquadCoefficients identity() noexcept
{
	return BiquadCoefficients {};
}

/** @brief Normalises by @p a0, returning the identity for a degenerate denominator. */
BiquadCoefficients normalise(const BiquadCoefficients& raw, double a0) noexcept
{
	if (!(std::abs(a0) > 1e-12) || !std::isfinite(a0)) return identity();
	BiquadCoefficients result;
	result.b0 = float(double(raw.b0) / a0);
	result.b1 = float(double(raw.b1) / a0);
	result.b2 = float(double(raw.b2) / a0);
	result.a1 = float(double(raw.a1) / a0);
	result.a2 = float(double(raw.a2) / a0);
	if (!std::isfinite(result.b0) || !std::isfinite(result.b1) || !std::isfinite(result.b2)
		|| !std::isfinite(result.a1) || !std::isfinite(result.a2)) {
		return identity();
	}
	return result;
}

} // namespace

BiquadCoefficients makeBiquad(BiquadType type, SampleRate sampleRate, SampleRate cutoff,
	float q, float gainDecibels) noexcept
{
	if (!(sampleRate.var > 0) || !(cutoff.var > 0) || !std::isfinite(double(cutoff.var)))
		return identity();
	const double fs = double(sampleRate.var);
	const double frequency = std::clamp(double(cutoff.var), 1.0, fs * 0.499);
	const double quality = (std::isfinite(q) && q > 0.0f) ? double(q) : 0.7071067811865476;
	const double w0 = 2.0 * std::numbers::pi * frequency / fs;
	const double cosine = std::cos(w0);
	const double sine = std::sin(w0);
	const double alpha = sine / (2.0 * quality);
	const double gain = std::isfinite(gainDecibels) ? std::pow(10.0, double(gainDecibels) / 40.0) : 1.0;
	const double rootGain = std::sqrt(gain);
	BiquadCoefficients raw;
	double a0 = 1.0;
	switch (type) {
	case BiquadType::Lowpass:
		raw.b0 = float((1.0 - cosine) * 0.5);
		raw.b1 = float(1.0 - cosine);
		raw.b2 = float((1.0 - cosine) * 0.5);
		raw.a1 = float(-2.0 * cosine);
		raw.a2 = float(1.0 - alpha);
		a0 = 1.0 + alpha;
		break;
	case BiquadType::Highpass:
		raw.b0 = float((1.0 + cosine) * 0.5);
		raw.b1 = float(-(1.0 + cosine));
		raw.b2 = float((1.0 + cosine) * 0.5);
		raw.a1 = float(-2.0 * cosine);
		raw.a2 = float(1.0 - alpha);
		a0 = 1.0 + alpha;
		break;
	case BiquadType::Bandpass:
		raw.b0 = float(alpha);
		raw.b1 = 0.0f;
		raw.b2 = float(-alpha);
		raw.a1 = float(-2.0 * cosine);
		raw.a2 = float(1.0 - alpha);
		a0 = 1.0 + alpha;
		break;
	case BiquadType::Bandreject:
		raw.b0 = 1.0f;
		raw.b1 = float(-2.0 * cosine);
		raw.b2 = 1.0f;
		raw.a1 = float(-2.0 * cosine);
		raw.a2 = float(1.0 - alpha);
		a0 = 1.0 + alpha;
		break;
	case BiquadType::Allpass:
		raw.b0 = float(1.0 - alpha);
		raw.b1 = float(-2.0 * cosine);
		raw.b2 = float(1.0 + alpha);
		raw.a1 = float(-2.0 * cosine);
		raw.a2 = float(1.0 - alpha);
		a0 = 1.0 + alpha;
		break;
	case BiquadType::Peak:
		raw.b0 = float(1.0 + alpha * gain);
		raw.b1 = float(-2.0 * cosine);
		raw.b2 = float(1.0 - alpha * gain);
		raw.a1 = float(-2.0 * cosine);
		raw.a2 = float(1.0 - alpha / gain);
		a0 = 1.0 + alpha / gain;
		break;
	case BiquadType::LowShelf: {
		const double shelfAlpha = sine * 0.7071067811865476;
		raw.b0 = float(gain * ((gain + 1.0) - (gain - 1.0) * cosine + 2.0 * rootGain * shelfAlpha));
		raw.b1 = float(2.0 * gain * ((gain - 1.0) - (gain + 1.0) * cosine));
		raw.b2 = float(gain * ((gain + 1.0) - (gain - 1.0) * cosine - 2.0 * rootGain * shelfAlpha));
		raw.a1 = float(-2.0 * ((gain - 1.0) + (gain + 1.0) * cosine));
		raw.a2 = float((gain + 1.0) + (gain - 1.0) * cosine - 2.0 * rootGain * shelfAlpha);
		a0 = (gain + 1.0) + (gain - 1.0) * cosine + 2.0 * rootGain * shelfAlpha;
		break;
	}
	case BiquadType::HighShelf: {
		const double shelfAlpha = sine * 0.7071067811865476;
		raw.b0 = float(gain * ((gain + 1.0) + (gain - 1.0) * cosine + 2.0 * rootGain * shelfAlpha));
		raw.b1 = float(-2.0 * gain * ((gain - 1.0) + (gain + 1.0) * cosine));
		raw.b2 = float(gain * ((gain + 1.0) + (gain - 1.0) * cosine - 2.0 * rootGain * shelfAlpha));
		raw.a1 = float(2.0 * ((gain - 1.0) - (gain + 1.0) * cosine));
		raw.a2 = float((gain + 1.0) - (gain - 1.0) * cosine - 2.0 * rootGain * shelfAlpha);
		a0 = (gain + 1.0) - (gain - 1.0) * cosine + 2.0 * rootGain * shelfAlpha;
		break;
	}
	}
	return normalise(raw, a0);
}

BiquadFilter::BiquadFilter(ChannelCount channels, SampleRate rate, BiquadType initialType,
	SampleRate initialCutoff, float initialQ, float initialGainDecibels,
	AudioMemoryBudget* budget, bool doublePrecisionState)
	: channelCount(channels), sampleRate(rate), type(initialType), cutoff(initialCutoff),
	  q(initialQ), gainDecibels(initialGainDecibels),
	  state1(uintptr_t(channels.var), 0.0f, audioMemoryResource(budget)),
	  state2(uintptr_t(channels.var), 0.0f, audioMemoryResource(budget)),
	  doubleState1(uintptr_t(channels.var), 0.0, audioMemoryResource(budget)),
	  doubleState2(uintptr_t(channels.var), 0.0, audioMemoryResource(budget)),
	  doublePrecision(doublePrecisionState)
{
	updateCoefficients();
}

void BiquadFilter::updateCoefficients() noexcept
{
	coefficients = makeBiquad(type, sampleRate, cutoff, q, gainDecibels);
}

void BiquadFilter::process(const ModificationStream& stream)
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
	const uintptr_t channels = uintptr_t(channelCount.var);
	const BiquadCoefficients c = coefficients;
	if (doublePrecision) {
		const double b0 = double(c.b0), b1 = double(c.b1), b2 = double(c.b2);
		const double a1 = double(c.a1), a2 = double(c.a2);
		for (uintptr_t channel = 0; channel < channels; ++channel) {
			const float* input = src + channel * frames;
			float* output = dst + channel * frames;
			double z1 = doubleState1[channel];
			double z2 = doubleState2[channel];
			for (uintptr_t frame = 0; frame < frames; ++frame) {
				const double x = double(input[frame]);
				const double y = b0 * x + z1;
				z1 = b1 * x - a1 * y + z2;
				z2 = b2 * x - a2 * y;
				output[frame] = float(y);
			}
			doubleState1[channel] = z1;
			doubleState2[channel] = z2;
		}
		return;
	}
	for (uintptr_t channel = 0; channel < channels; ++channel) {
		const float* input = src + channel * frames;
		float* output = dst + channel * frames;
		float z1 = state1[channel];
		float z2 = state2[channel];
		for (uintptr_t frame = 0; frame < frames; ++frame) {
			const float x = input[frame];
			const float y = c.b0 * x + z1;
			z1 = c.b1 * x - c.a1 * y + z2;
			z2 = c.b2 * x - c.a2 * y;
			output[frame] = y;
		}
		state1[channel] = z1;
		state2[channel] = z2;
	}
}

void BiquadFilter::setType(BiquadType newType) noexcept
{
	if (type == newType) return;
	type = newType;
	updateCoefficients();
}

void BiquadFilter::setCutoff(SampleRate newCutoff) noexcept
{
	if (cutoff == newCutoff) return;
	cutoff = newCutoff;
	updateCoefficients();
}

void BiquadFilter::setQ(float newQ) noexcept
{
	q = newQ;
	updateCoefficients();
}

void BiquadFilter::setGainDecibels(float newGainDecibels) noexcept
{
	gainDecibels = newGainDecibels;
	updateCoefficients();
}

void BiquadFilter::setCoefficients(const BiquadCoefficients& newCoefficients) noexcept
{
	coefficients = newCoefficients;
}

void BiquadFilter::reset() noexcept
{
	std::fill(state1.begin(), state1.end(), 0.0f);
	std::fill(state2.begin(), state2.end(), 0.0f);
	std::fill(doubleState1.begin(), doubleState1.end(), 0.0);
	std::fill(doubleState2.begin(), doubleState2.end(), 0.0);
}

void BiquadFilter::setDoublePrecision(bool enabled) noexcept
{
	if (doublePrecision == enabled) return;
	doublePrecision = enabled;
	reset();
}

} // namespace FX
} // namespace Hrk

