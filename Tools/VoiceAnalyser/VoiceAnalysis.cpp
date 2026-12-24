#include "VoiceAnalysis.hpp"
#include <Elvavena/Util/Math/ElvFft.hpp>
#include <Elvavena/Util/Memory/ElvAllocatorBasic.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <Euphemy/Media/Audio/EuphSoundFile.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory_resource>

namespace VoiceAnalysis {

namespace {

/// @brief Frames the decoder reads per chunk.
constexpr std::uint32_t kDecodeChunkFrames = 4096;

} // namespace

bool decodeToMono(const std::filesystem::path& path, DecodedAudio& audio, std::string& error)
{
	using namespace Euph::Media::Audio;
	audio = DecodedAudio {};
	std::ifstream input(path, std::ios::binary);
	if (!input) {
		error = "cannot read '" + path.string() + "'";
		return false;
	}
	const std::vector<char> raw((std::istreambuf_iterator<char>(input)),
								std::istreambuf_iterator<char>());
	std::vector<std::byte> bytes(raw.size());
	std::memcpy(bytes.data(), raw.data(), raw.size());

	// The same wrapper the tests use: a read-only buffer reports `Mode::READ`, which is the
	// branch `SoundFile` opens with `SFM_READ`.
	auto wrapper = Elv::Util::pmr_make_unique<Euph::Io::ReadOnlyBufferWrapper>(
		std::pmr::get_default_resource(), bytes.data(), bytes.size());
	SoundFile file(Elv::Io::uDevice(std::move(wrapper)));
	const std::uint64_t channels = file.getChannels().var;
	const std::uint64_t rate = file.getFrameRate().var;
	const std::uint64_t frames = file.getFrameNum().var;
	if (channels == 0 || rate == 0 || frames == 0) {
		error = "'" + path.string() + "' has no audio libsndfile can decode";
		return false;
	}
	audio.sampleRate = static_cast<double>(rate);
	audio.durationSeconds = static_cast<double>(frames) / audio.sampleRate;
	audio.samples.reserve(static_cast<std::size_t>(frames));

	std::vector<float> block;
	std::uint64_t done = 0;
	while (done < frames) {
		const std::uint64_t want = std::min<std::uint64_t>(kDecodeChunkFrames, frames - done);
		block.assign(static_cast<std::size_t>(want * channels), 0.0f);
		const std::uint64_t got
			= file.read(block.data(), SampleCount(static_cast<std::uint32_t>(block.size()))).var;
		if (got == 0)
			break;
		const std::uint64_t gotFrames = got / channels;
		for (std::uint64_t frame = 0; frame < gotFrames; ++frame) {
			float sum = 0.0f;
			for (std::uint64_t channel = 0; channel < channels; ++channel)
				sum += block[static_cast<std::size_t>(frame * channels + channel)];
			audio.samples.push_back(sum / static_cast<float>(channels));
		}
		done += gotFrames;
		if (gotFrames < want)
			break;
	}
	if (audio.samples.empty()) {
		error = "'" + path.string() + "' decoded to no samples";
		return false;
	}
	audio.durationSeconds = static_cast<double>(audio.samples.size()) / audio.sampleRate;
	return true;
}

Lotte::Asset::VisemeTrack analyseEnvelope(std::span<const float> monoSamples, double sampleRate,
										  double durationSeconds, const std::string& trackName,
										  const std::string& audioAsset,
										  const AnalysisOptions& options)
{
	Lotte::Asset::VisemeTrack track;
	track.name = trackName;
	track.audioAsset = audioAsset;
	track.duration = static_cast<float>(durationSeconds);
	track.vocabulary = { SilenceViseme, ClosedViseme, OpenViseme };
	if (monoSamples.empty() || sampleRate <= 0.0)
		return track;

	// Round, do not truncate: `0.04f` is a hair under 0.04, and 8000 * 0.04f would otherwise be
	// 319 samples, which shifts every window boundary for the rest of the clip.
	const std::size_t window = std::max<std::size_t>(1,
		static_cast<std::size_t>(std::lround(sampleRate * static_cast<double>(options.windowSeconds))));

	// Pass one: the RMS of every window and the loudest window, for normalisation.
	std::vector<float> levels;
	levels.reserve((monoSamples.size() + window - 1) / window);
	float peak = 0.0f;
	for (std::size_t start = 0; start < monoSamples.size(); start += window) {
		const std::size_t end = std::min(monoSamples.size(), start + window);
		double sum = 0.0;
		for (std::size_t sample = start; sample < end; ++sample)
			sum += static_cast<double>(monoSamples[sample]) * monoSamples[sample];
		const float rms = static_cast<float>(std::sqrt(sum / static_cast<double>(end - start)));
		levels.push_back(rms);
		peak = std::max(peak, rms);
	}
	if (peak <= 0.0f)
		return track;

	// Pass two: normalise against the peak, smooth, and pick the viseme band.
	float smoothed = 0.0f;
	track.keys.reserve(levels.size());
	for (std::size_t index = 0; index < levels.size(); ++index) {
		const float target = levels[index] / peak;
		const float weight = target > smoothed ? options.attack : options.release;
		smoothed += (target - smoothed) * weight;
		Lotte::Asset::VisemeKey key;
		key.time = static_cast<float>((static_cast<double>(index) + 0.5)
									  * static_cast<double>(window) / sampleRate);
		if (smoothed < options.floor) {
			key.viseme = SilenceViseme;
			key.amount = 0.0f;
		} else if (smoothed < options.closedBand) {
			key.viseme = ClosedViseme;
			key.amount = smoothed;
		} else {
			key.viseme = OpenViseme;
			key.amount = std::clamp(smoothed, 0.0f, 1.0f);
		}
		track.keys.push_back(std::move(key));
	}
	return track;
}


std::vector<std::string> spectralVocabulary()
{
	return { SilenceViseme, ClosedViseme, OpenViseme, FrontViseme, RoundViseme, BackViseme };
}

namespace {

/// @brief The spectral frame length for @p options at @p sampleRate.
/// @return A power of two: `options.fftSize` when set, else the next power of two at ~46 ms.
std::size_t spectralFrameSize(const AnalysisOptions& options, double sampleRate) noexcept
{
	std::size_t size = options.fftSize;
	if (size == 0) {
		const double target = sampleRate * 0.046;
		size = 16;
		while (static_cast<double>(size) < target && size < (1u << 16))
			size <<= 1;
	}
	if (size < 16 || (size & (size - 1u)) != 0)
		return 0;
	return size;
}

/// @brief Frequency of bin @p k at @p sampleRate for a frame of @p size.
float binFrequency(std::size_t k, std::size_t size, double sampleRate) noexcept
{
	return static_cast<float>(static_cast<double>(k) * sampleRate / static_cast<double>(size));
}

/// @brief The Hann-windowed power spectrum of the @p size samples centred on @p centre.
/// @param samples Mono signal.
/// @param centre Sample index the frame is centred on.
/// @param size Frame length (a power of two).
/// @param spectrum Receives `size / 2 + 1` power values; cleared when the frame is silent.
/// @return False when the FFT refused the frame size or the frame holds no signal.
bool frameSpectrum(std::span<const float> samples, long centre, std::size_t size,
				   std::vector<float>& spectrum)
{
	std::vector<glm::fvec2> scratch(size, glm::fvec2(0.0f, 0.0f));
	const long half = static_cast<long>(size / 2);
	const float phaseStep = 6.28318530718f / static_cast<float>(size - 1);
	bool any = false;
	for (std::size_t n = 0; n < size; ++n) {
		const long index = centre - half + static_cast<long>(n);
		if (index < 0 || index >= static_cast<long>(samples.size()))
			continue;
		const float window = 0.5f - 0.5f * std::cos(phaseStep * static_cast<float>(n));
		scratch[n].x = samples[static_cast<std::size_t>(index)] * window;
		any = any || scratch[n].x != 0.0f;
	}
	if (!any || !Elv::Util::fft1D(scratch))
		return false;
	spectrum.resize(size / 2 + 1);
	for (std::size_t k = 0; k <= size / 2; ++k)
		spectrum[k] = scratch[k].x * scratch[k].x + scratch[k].y * scratch[k].y;
	return true;
}

/// @brief The radius of a formant peak search, in Hz: the vowel chart's thresholds.
constexpr float kFrontF2 = 1700.0f;  ///< `F2` at or above which the vowel is front (`E`).
constexpr float kOpenF1 = 600.0f;    ///< `F1` at or above which the vowel is open (`AA`).
constexpr float kMidF1 = 420.0f;     ///< `F1` at or above which the vowel is mid-open (`O`).
constexpr float kBackF2 = 1000.0f;   ///< `F2` at or above which the vowel is mid-open (`O`).
constexpr float kFirstFormantLow = 250.0f;   ///< Bottom of the `F1` search, in Hz.
constexpr float kFirstFormantHigh = 1000.0f; ///< Top of the `F1` search, in Hz.
constexpr float kSecondFormantHigh = 2800.0f; ///< Top of the `F2` search, in Hz.

} // namespace

Lotte::Asset::VisemeTrack analyseSpectrum(std::span<const float> monoSamples, double sampleRate,
  double durationSeconds, const std::string& trackName,
  const std::string& audioAsset,
  const AnalysisOptions& options)
{
Lotte::Asset::VisemeTrack track;
track.name = trackName;
track.audioAsset = audioAsset;
track.duration = static_cast<float>(durationSeconds);
track.vocabulary = spectralVocabulary();
const std::size_t size = spectralFrameSize(options, sampleRate);
if (monoSamples.empty() || sampleRate <= 0.0 || size == 0)
return track;

// The same key grid as the amplitude path: `windowSeconds` per hop, key centred on its hop.
const std::size_t hop = std::max<std::size_t>(1,
static_cast<std::size_t>(std::lround(sampleRate * static_cast<double>(options.windowSeconds))));
const std::size_t bins = size / 2 + 1;
const std::size_t keyCount = (monoSamples.size() + hop - 1) / hop;
const float binHz = static_cast<float>(sampleRate) / static_cast<float>(size);
const std::size_t spread = std::max<std::size_t>(1,
static_cast<std::size_t>(std::lround(options.formantSmoothing / binHz)));

std::vector<float> levels(keyCount, 0.0f);
std::vector<std::vector<float>> envelopes(keyCount);
std::vector<float> spectrum;
std::vector<float> smoothed(bins, 0.0f);
for (std::size_t index = 0; index < keyCount; ++index) {
const long centre = static_cast<long>((static_cast<double>(index) + 0.5)
  * static_cast<double>(hop));
envelopes[index].assign(bins, 0.0f);
if (!frameSpectrum(monoSamples, centre, size, spectrum))
continue;
float energy = 0.0f;
for (std::size_t k = 0; k < bins; ++k) {
const float hz = binFrequency(k, size, sampleRate);
if (hz >= options.speechBandLow && hz < options.speechBandHigh)
energy += spectrum[k];
}
levels[index] = std::sqrt(energy);
float total = 0.0f;
for (std::size_t k = 0; k < bins; ++k) {
const std::size_t low = k > spread ? k - spread : 0;
const std::size_t high = std::min(bins - 1, k + spread);
float sum = 0.0f;
for (std::size_t j = low; j <= high; ++j)
sum += spectrum[j];
smoothed[k] = sum / static_cast<float>(high - low + 1);
total += smoothed[k];
}
if (total > 0.0f)
envelopes[index] = smoothed;
if (total > 0.0f) {
for (float& value : envelopes[index])
value /= total;
}
}

// The 95th percentile, so one plosive does not hold the rest of the line under the floor.
std::vector<float> sorted = levels;
std::sort(sorted.begin(), sorted.end());
const float reference = std::max(sorted[(sorted.size() - 1) * 95 / 100], 1e-6f);
std::vector<float> normalised(keyCount, 0.0f);
for (std::size_t index = 0; index < keyCount; ++index)
normalised[index] = std::clamp(levels[index] / reference, 0.0f, 1.0f);

// The long-term average envelope over the voiced frames: dividing by it removes the voice's
	// and the microphone's fixed tilt, leaving how far each frame's formants stand out.
	std::vector<float> average(bins, 0.0f);
	std::size_t voicedCount = 0;
	for (std::size_t index = 0; index < keyCount; ++index) {
		if (normalised[index] < options.floor)
			continue;
		++voicedCount;
		for (std::size_t k = 0; k < bins; ++k)
			average[k] += envelopes[index][k];
	}
	for (float& value : average)
		value = voicedCount == 0 ? 0.0f : value / static_cast<float>(voicedCount);

	float smoothedLevel = 0.0f;
	float firstFormant = 500.0f;
	float secondFormant = 1200.0f;
	track.keys.reserve(keyCount);
	for (std::size_t index = 0; index < keyCount; ++index) {
		const float target = normalised[index];
		const float weight = target > smoothedLevel ? options.attack : options.release;
		smoothedLevel += (target - smoothedLevel) * weight;
		const bool voiced = target >= options.floor && voicedCount != 0;
		if (voiced) {
			const auto pick = [&](float fromHz, float toHz) -> float {
				float best = -1.0f;
				std::size_t bestBin = 0;
				for (std::size_t k = 1; k < bins; ++k) {
					const float hz = binFrequency(k, size, sampleRate);
					if (hz < fromHz || hz >= toHz)
						continue;
					const float value = envelopes[index][k] / (average[k] + 1e-9f);
					if (value > best) {
						best = value;
						bestBin = k;
					}
				}
				return binFrequency(bestBin, size, sampleRate);
			};
			const float first = pick(kFirstFormantLow, kFirstFormantHigh);
			const float second = pick(first + 200.0f, kSecondFormantHigh);
			firstFormant += (first - firstFormant) * weight;
			secondFormant += (second - secondFormant) * weight;
		}
		Lotte::Asset::VisemeKey key;
		key.time = static_cast<float>((static_cast<double>(index) + 0.5) * static_cast<double>(hop)
									  / sampleRate);
		if (smoothedLevel < options.floor) {
			key.viseme = SilenceViseme;
			key.amount = 0.0f;
		} else if (smoothedLevel < options.closedBand) {
			key.viseme = ClosedViseme;
			key.amount = smoothedLevel;
		} else {
			if (secondFormant >= kFrontF2)
				key.viseme = FrontViseme;
			else if (firstFormant >= kOpenF1)
				key.viseme = OpenViseme;
			else if (firstFormant >= kMidF1 || secondFormant >= kBackF2)
				key.viseme = RoundViseme;
			else
				key.viseme = BackViseme;
			key.amount = std::clamp(smoothedLevel, 0.0f, 1.0f);
		}
		track.keys.push_back(std::move(key));
	}
	return track;
}

} // namespace VoiceAnalysis
