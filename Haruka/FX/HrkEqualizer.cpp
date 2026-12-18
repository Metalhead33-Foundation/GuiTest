#include <Haruka/FX/HrkEqualizer.hpp>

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

Equalizer::Equalizer(ChannelCount channels, SampleRate rate, std::pmr::memory_resource* memRes)
	: channelCount(channels), sampleRate(rate),
	  lowShelf(channels, rate, BiquadType::LowShelf, SampleRate(200), 0.70710678f, 0.0f, memRes),
	  mid1(channels, rate, BiquadType::Peak, SampleRate(500), 1.0f, 0.0f, memRes),
	  mid2(channels, rate, BiquadType::Peak, SampleRate(3000), 1.0f, 0.0f, memRes),
	  highShelf(channels, rate, BiquadType::HighShelf, SampleRate(6000), 0.70710678f, 0.0f, memRes)
{
}

void Equalizer::process(const ModificationStream& stream)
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
	lowShelf.process(local);
	local.src = local.dst;
	mid1.process(local);
	mid2.process(local);
	highShelf.process(local);
}

EqualizerParameters Equalizer::getParameters() const noexcept
{
	EqualizerParameters parameters;
	parameters.lowGainDb = lowShelf.getGainDecibels();
	parameters.lowCutoffHz = float(lowShelf.getCutoff().var);
	parameters.mid1GainDb = mid1.getGainDecibels();
	parameters.mid1CenterHz = float(mid1.getCutoff().var);
	parameters.mid1Q = mid1.getQ();
	parameters.mid2GainDb = mid2.getGainDecibels();
	parameters.mid2CenterHz = float(mid2.getCutoff().var);
	parameters.mid2Q = mid2.getQ();
	parameters.highGainDb = highShelf.getGainDecibels();
	parameters.highCutoffHz = float(highShelf.getCutoff().var);
	return parameters;
}

void Equalizer::setParameters(const EqualizerParameters& parameters) noexcept
{
	lowShelf.setGainDecibels(std::clamp(clampFinite(parameters.lowGainDb, 0.0f, -18.0f, 18.0f),
		-18.0f, 18.0f));
	lowShelf.setCutoff(SampleRate(std::clamp(clampFinite(parameters.lowCutoffHz, 200.0f, 50.0f, 800.0f),
		50.0f, 800.0f)));
	mid1.setGainDecibels(std::clamp(clampFinite(parameters.mid1GainDb, 0.0f, -18.0f, 18.0f),
		-18.0f, 18.0f));
	mid1.setCutoff(SampleRate(std::clamp(clampFinite(parameters.mid1CenterHz, 500.0f, 200.0f, 3000.0f),
		200.0f, 3000.0f)));
	mid1.setQ(std::clamp(clampFinite(parameters.mid1Q, 1.0f, 0.1f, 10.0f), 0.1f, 10.0f));
	mid2.setGainDecibels(std::clamp(clampFinite(parameters.mid2GainDb, 0.0f, -18.0f, 18.0f),
		-18.0f, 18.0f));
	mid2.setCutoff(SampleRate(std::clamp(clampFinite(parameters.mid2CenterHz, 3000.0f, 1000.0f, 8000.0f),
		1000.0f, 8000.0f)));
	mid2.setQ(std::clamp(clampFinite(parameters.mid2Q, 1.0f, 0.1f, 10.0f), 0.1f, 10.0f));
	highShelf.setGainDecibels(std::clamp(clampFinite(parameters.highGainDb, 0.0f, -18.0f, 18.0f),
		-18.0f, 18.0f));
	highShelf.setCutoff(SampleRate(std::clamp(clampFinite(parameters.highCutoffHz, 6000.0f, 4000.0f, 16000.0f),
		4000.0f, 16000.0f)));
}

void Equalizer::setLowBand(float gainDb, float cutoffHz) noexcept
{
	EqualizerParameters parameters = getParameters();
	parameters.lowGainDb = gainDb;
	parameters.lowCutoffHz = cutoffHz;
	setParameters(parameters);
}

void Equalizer::setMid1Band(float gainDb, float centerHz, float q) noexcept
{
	EqualizerParameters parameters = getParameters();
	parameters.mid1GainDb = gainDb;
	parameters.mid1CenterHz = centerHz;
	parameters.mid1Q = q;
	setParameters(parameters);
}

void Equalizer::setMid2Band(float gainDb, float centerHz, float q) noexcept
{
	EqualizerParameters parameters = getParameters();
	parameters.mid2GainDb = gainDb;
	parameters.mid2CenterHz = centerHz;
	parameters.mid2Q = q;
	setParameters(parameters);
}

void Equalizer::setHighBand(float gainDb, float cutoffHz) noexcept
{
	EqualizerParameters parameters = getParameters();
	parameters.highGainDb = gainDb;
	parameters.highCutoffHz = cutoffHz;
	setParameters(parameters);
}

void Equalizer::reset() noexcept
{
	lowShelf.reset();
	mid1.reset();
	mid2.reset();
	highShelf.reset();
}

} // namespace FX
} // namespace Hrk
