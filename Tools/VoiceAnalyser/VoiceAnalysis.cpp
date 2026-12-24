#include "VoiceAnalysis.hpp"
#include <Elvavena/Util/Math/ElvFft.hpp>
#include <Elvavena/Util/Memory/ElvAllocatorBasic.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <Euphemy/Media/Audio/EuphSoundFile.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory_resource>
#include <nlohmann/json.hpp>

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

/// @brief The vowel chart's thresholds, in Hz: `F1` leads (it is the jaw), `F2` refines.
///
/// A deep voice's open vowels sit near 550..750 Hz, so the open boundary is 580 Hz, not the
/// ~750 Hz of an average male /a/.
constexpr float kOpenF1 = 580.0f;    ///< `F1` at or above: the vowel is open (`AA`).
constexpr float kMidF1 = 470.0f;     ///< `F1` at or above: mid-open (`O`, or `E` when `F2` is high).
constexpr float kFrontF1 = 370.0f;   ///< `F1` at or above: closed-ish (`E` when `F2` is high, else `O`).
constexpr float kFrontF2 = 1700.0f;  ///< `F2` at or above: a front vowel (`E`).
constexpr float kLowFrontF2 = 1500.0f; ///< `F2` at or above, with a low `F1`: a front vowel (`E`).
constexpr float kFirstFormantLow = 250.0f;    ///< Bottom of the `F1` search, in Hz.
constexpr float kFirstFormantHigh = 1000.0f;  ///< Top of the `F1` search, in Hz.
constexpr float kSecondFormantHigh = 2800.0f; ///< Top of the `F2` search, in Hz.
/// @brief Frames a new vowel must hold before it replaces the current one.
constexpr unsigned kHysteresisFrames = 2;
/// @brief Frames of lip closure a held vowel survives: a stop or a nasal does not hand the onset
/// of the next syllable a free choice of vowel shape.
constexpr unsigned kOnsetHoldFrames = 5;
/// @brief The width, in Hz, of the boxcar the log envelope ratio is smoothed with before a peak
/// is picked: narrower than the power-domain smoothing, so a single-bin spike cannot win.
constexpr float kPeakSmoothingHz = 75.0f;
/// @brief The floor under the long-term average, as a fraction of its mean. Bins the voice
/// barely uses have a near-zero average, and dividing by it let a noise spike win the peak.
constexpr float kAverageFloorFraction = 0.02f;
/// @brief The share of a Rhubarb shape that a silent frame still shows. Rhubarb's cues are held
/// 2D cel poses; the voice-band level scales the rest - `base + (1 - base) * sqrt(level)` - so
/// a held cue rises and falls with the syllable without a normal speaking volume ever sitting
/// far below full strength (a linear level, and a lower base, made quiet phrases mumble).
constexpr float kRhubarbAmountBase = 0.55f;

/// @brief The vowel chart: `F1` decides how far the jaw opens, `F2` whether the vowel is front.
/// @param first First formant in Hz.
/// @param second Second formant in Hz.
/// @return The viseme name.
const char* classifyVowel(float first, float second) noexcept
{
	if (first >= kOpenF1)
		return OpenViseme;
	if (first >= kMidF1)
		return second >= kFrontF2 ? FrontViseme : RoundViseme;
	if (first >= kFrontF1)
		return second >= kLowFrontF2 ? FrontViseme : RoundViseme;
	return second >= kLowFrontF2 ? FrontViseme : BackViseme;
}

/// @brief Scales per-key levels against the 95th percentile and clamps them to `[0, 1]`.
/// @param levels Raw per-key levels.
/// @return The normalised levels; the 95th percentile so one plosive does not hold the rest of
///         the line under the floor.
std::vector<float> normalisedLevels(const std::vector<float>& levels)
{
	std::vector<float> sorted = levels;
	std::sort(sorted.begin(), sorted.end());
	const float reference = sorted.empty()
		? 1e-6f : std::max(sorted[(sorted.size() - 1) * 95 / 100], 1e-6f);
	std::vector<float> normalised(levels.size(), 0.0f);
	for (std::size_t index = 0; index < levels.size(); ++index)
		normalised[index] = std::clamp(levels[index] / reference, 0.0f, 1.0f);
	return normalised;
}

/// @brief The voice-band level of every key: the square root of the power in
///        `speechBandLow .. speechBandHigh` of a Hann-windowed frame centred on the key.
/// @param monoSamples Mono signal.
/// @param sampleRate Frames per second.
/// @param size FFT frame length (a power of two).
/// @param keyCount Number of keys.
/// @param hop Samples between key centres.
/// @param options Carries the voice band.
/// @return One level per key; 0 for a silent frame.
std::vector<float> voiceBandLevels(std::span<const float> monoSamples, double sampleRate,
		std::size_t size, std::size_t keyCount, std::size_t hop, const AnalysisOptions& options)
{
	const std::size_t bins = size / 2 + 1;
	std::vector<float> levels(keyCount, 0.0f);
	std::vector<float> spectrum;
	for (std::size_t index = 0; index < keyCount; ++index) {
		const long centre = static_cast<long>((static_cast<double>(index) + 0.5)
										* static_cast<double>(hop));
		if (!frameSpectrum(monoSamples, centre, size, spectrum))
			continue;
		float energy = 0.0f;
		for (std::size_t k = 0; k < bins; ++k) {
			const float hz = binFrequency(k, size, sampleRate);
			if (hz >= options.speechBandLow && hz < options.speechBandHigh)
				energy += spectrum[k];
		}
		levels[index] = std::sqrt(energy);
	}
	return levels;
}

/// @brief Reads one key's two formants, in Hz; false when the frame had no trustworthy `F1`.
using FormantReader = std::function<bool(std::size_t index, float& first, float& second)>;

/// @brief The shared driver of the formant paths: gate, vowel chart and hysteresis.
/// @param keyCount Number of keys on the grid.
/// @param hop Samples between key centres.
/// @param sampleRate Frames per second.
/// @param durationSeconds Length of the clip; the track's `duration`.
/// @param trackName Identity of the track.
/// @param audioAsset Name of the audio the track was analysed from.
/// @param normalised Per-key normalised levels (the gate and the amount).
/// @param read Supplies the two formants of a voiced key; false when the frame has none.
/// @param options Carries the gate thresholds and the smoothing weights.
/// @return The track: vocabulary `sil`, `M`, `AA`, `E`, `O`, `U`.
///
/// The two formant paths (`analyseSpectrum` and `analyseLpc`) differ only in @p read, so the two
/// are guaranteed the same grid, the same gates and the same chart - only the reading differs.
Lotte::Asset::VisemeTrack buildFormantTrack(std::size_t keyCount, std::size_t hop,
		double sampleRate, double durationSeconds, const std::string& trackName,
		const std::string& audioAsset, const std::vector<float>& normalised,
		const FormantReader& read, const AnalysisOptions& options)
{
	Lotte::Asset::VisemeTrack track;
	track.name = trackName;
	track.audioAsset = audioAsset;
	track.duration = static_cast<float>(durationSeconds);
	track.vocabulary = spectralVocabulary();
	float smoothedLevel = 0.0f;
	const char* held = nullptr;      // the vowel a hysteresis window keeps
	const char* pending = nullptr;   // the vowel that may replace it
	unsigned pendingCount = 0;
	unsigned closedFrames = 0;       // frames since the last vowel: how long `held` survives
	track.keys.reserve(keyCount);
	for (std::size_t index = 0; index < keyCount; ++index) {
		const float target = normalised[index];
		const float weight = target > smoothedLevel ? options.attack : options.release;
		smoothedLevel += (target - smoothedLevel) * weight;
		Lotte::Asset::VisemeKey key;
		key.time = static_cast<float>((static_cast<double>(index) + 0.5)
										* static_cast<double>(hop) / sampleRate);
		if (smoothedLevel < options.floor || smoothedLevel < options.closedBand) {
			// A closure: the mouth closes now, but the vowel it holds is kept for a few frames so
			// the onset of the next syllable cannot latch onto a transitional formant reading.
			pending = nullptr;
			pendingCount = 0;
			if (++closedFrames > kOnsetHoldFrames)
				held = nullptr;
			if (smoothedLevel < options.floor) {
				key.viseme = SilenceViseme;
				key.amount = 0.0f;
			} else {
				key.viseme = ClosedViseme;
				key.amount = smoothedLevel;
			}
		} else {
			closedFrames = 0;
			float first = 0.0f;
			float second = 0.0f;
			if (!read(index, first, second)) {
				// No resonance where `F1` belongs: a passage between vowels. The mouth keeps the
				// shape it had instead of jumping on a missing reading.
				key.viseme = held != nullptr ? held : ClosedViseme;
				key.amount = std::clamp(smoothedLevel, 0.0f, 1.0f);
			} else {
				const char* raw = classifyVowel(first, second);
				// A vowel replaces the held one only after holding for @ref kHysteresisFrames
				// frames: one stray peak does not flip the mouth into another shape.
				if (held == nullptr) {
					held = raw;
				} else if (raw == held) {
					pending = nullptr;
					pendingCount = 0;
				} else {
					if (pending == raw)
						++pendingCount;
					else {
						pending = raw;
						pendingCount = 1;
					}
					if (pendingCount >= kHysteresisFrames) {
						held = raw;
						pending = nullptr;
						pendingCount = 0;
					}
				}
				key.viseme = held;
				key.amount = std::clamp(smoothedLevel, 0.0f, 1.0f);
			}
		}
		track.keys.push_back(std::move(key));
	}
	return track;
}

} // namespace

Lotte::Asset::VisemeTrack analyseSpectrum(std::span<const float> monoSamples, double sampleRate,
  double durationSeconds, const std::string& trackName, const std::string& audioAsset,
  const AnalysisOptions& options)
{
	const std::size_t size = spectralFrameSize(options, sampleRate);
	const std::size_t hop = std::max<std::size_t>(1, static_cast<std::size_t>(
		std::lround(sampleRate * static_cast<double>(options.windowSeconds))));
	if (monoSamples.empty() || sampleRate <= 0.0 || size == 0)
		return buildFormantTrack(0, hop, sampleRate, durationSeconds, trackName, audioAsset,
				{}, {}, options);

	// The same key grid as the amplitude path: `windowSeconds` per hop, key centred on its hop.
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
		if (total > 0.0f) {
			envelopes[index] = smoothed;
			for (float& value : envelopes[index])
				value /= total;
		}
	}
	const std::vector<float> normalised = normalisedLevels(levels);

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

	// A floor under the average, and a narrow log-domain smoothing of the ratio: a real formant
	// is a broad bump in log-ratio and survives both, a single-bin noise spike where the voice
	// has almost no energy does not.
	float averageMean = 0.0f;
	for (float value : average)
		averageMean += value;
	const float averageFloor = kAverageFloorFraction * (averageMean / static_cast<float>(bins));
	const std::size_t peakSpread = std::max<std::size_t>(1,
		static_cast<std::size_t>(std::lround(kPeakSmoothingHz / binHz)));
	std::vector<float> logRatio(bins, 0.0f);
	std::vector<float> peakScore(bins, 0.0f);

	// Pick the key's peaks from the long-term-average-normalised envelope: `F1` is the strongest
	// point of 250..1000 Hz, `F2` the strongest above `F1 + 200 Hz` to 2800 Hz.
	const auto read = [&](std::size_t index, float& first, float& second) -> bool {
		for (std::size_t k = 0; k < bins; ++k)
			logRatio[k] = std::log((envelopes[index][k] + 1e-9f)
				/(average[k] + averageFloor) + 1e-9f);
		for (std::size_t k = 0; k < bins; ++k) {
			const std::size_t low = k > peakSpread ? k - peakSpread : 0;
			const std::size_t high = std::min(bins - 1, k + peakSpread);
			float sum = 0.0f;
			for (std::size_t j = low; j <= high; ++j)
				sum += logRatio[j];
			peakScore[k] = sum / static_cast<float>(high - low + 1);
		}
		const auto pick = [&](float fromHz, float toHz) -> float {
			float best = -std::numeric_limits<float>::max();
			std::size_t bestBin = 0;
			for (std::size_t k = 1; k < bins; ++k) {
				const float hz = binFrequency(k, size, sampleRate);
				if (hz < fromHz || hz >= toHz)
					continue;
				if (peakScore[k] > best) {
					best = peakScore[k];
					bestBin = k;
				}
			}
			return binFrequency(bestBin, size, sampleRate);
		};
		first = pick(kFirstFormantLow, kFirstFormantHigh);
		second = pick(first + 200.0f, kSecondFormantHigh);
		return true;
	};
	return buildFormantTrack(keyCount, hop, sampleRate, durationSeconds, trackName, audioAsset,
		normalised, read, options);
}

namespace {

/// @brief Resamples @p samples to @p targetRate with a Hamming-windowed sinc low-pass.
/// @param samples Mono signal.
/// @param sampleRate Its rate, in Hz.
/// @param targetRate The wanted rate, in Hz.
/// @return The resampled signal; empty when an argument is degenerate.
std::vector<float> resampleSignal(std::span<const float> samples, double sampleRate,
								 double targetRate)
{
	if (samples.empty() || sampleRate <= 0.0 || targetRate <= 0.0)
		return {};
	const double ratio = targetRate / sampleRate;
	const std::size_t outCount = static_cast<std::size_t>(
		std::floor(static_cast<double>(samples.size()) * ratio));
	std::vector<float> out(outCount, 0.0f);
	if (std::abs(ratio - 1.0) < 1e-9) {
		for (std::size_t n = 0; n < outCount; ++n)
			out[n] = samples[n];
		return out;
	}

	// A 33-tap windowed sinc: the model only looks below `lpcCeilingHz`, so the filter cuts a
	// little under the lower Nyquist - enough to keep the decimation from folding the top half
	// of the band down into the formants.
	constexpr int kHalfTaps = 16;
	const double cutoff = 0.475 * std::min(sampleRate, targetRate);
	const double cutoffNormalised = cutoff / sampleRate;
	const auto sinc = [](double x) -> double {
		if (std::abs(x) < 1e-12)
			return 1.0;
		const double pi = 3.14159265358979323846;
		return std::sin(pi * x) / (pi * x);
	};
	for (std::size_t index = 0; index < outCount; ++index) {
		const double position = static_cast<double>(index) * sampleRate / targetRate;
		const long centre = static_cast<long>(std::floor(position));
		double sum = 0.0;
		double weight = 0.0;
		for (int tap = -kHalfTaps; tap <= kHalfTaps; ++tap) {
			const long source = centre + tap;
			if (source < 0 || source >= static_cast<long>(samples.size()))
				continue;
			const double offset = position - static_cast<double>(source);
			const double window = 0.54 + 0.46 * std::cos(3.14159265358979323846
				* offset / static_cast<double>(kHalfTaps + 1));
			const double gain = 2.0 * cutoffNormalised * sinc(2.0 * cutoffNormalised * offset) * window;
			sum += static_cast<double>(samples[static_cast<std::size_t>(source)]) * gain;
			weight += gain;
		}
		// Normalise by the taps that landed inside the signal: the edges would otherwise fade.
		out[index] = weight > 1e-9 ? static_cast<float>(sum / weight) : 0.0f;
	}
	return out;
}

/// @brief Solves the autocorrelation normal equations with the Levinson-Durbin recursion.
/// @param autocorrelation `r[0..order]`, `r[k] = sum x[n] x[n - k]`.
/// @param order Model order; `r` holds `order + 1` entries.
/// @param coefficients Receives `a[0..order]` with `a[0] = 1` (the predictor polynomial).
/// @return False when the system was not positive definite (a degenerate frame).
bool levinsonDurbin(const std::vector<double>& autocorrelation, std::size_t order,
					std::vector<double>& coefficients)
{
	coefficients.assign(order + 1, 0.0);
	coefficients[0] = 1.0;
	double error = autocorrelation[0];
	if (!(error > 0.0))
		return false;
	std::vector<double> next(order + 1, 0.0);
	for (std::size_t i = 1; i <= order; ++i) {
		double sum = autocorrelation[i];
		for (std::size_t j = 1; j < i; ++j)
			sum += coefficients[j] * autocorrelation[i - j];
		const double reflection = -sum / error;
		std::fill(next.begin(), next.end(), 0.0);
		next[0] = 1.0;
		for (std::size_t j = 1; j < i; ++j)
			next[j] = coefficients[j] + reflection * coefficients[i - j];
		next[i] = reflection;
		coefficients.swap(next);
		error *= 1.0 - reflection * reflection;
		if (!(error > 0.0))
			break;
	}
	return true;
}

/// @brief Samples the all-pole envelope `1 / |A(e^{jw})|^2` on a linear grid.
/// @param coefficients `a[0..order]` of the predictor polynomial.
/// @param size A power of two: the FFT length, so the grid has `size / 2 + 1` bins from 0 Hz
///             to half the analysis rate.
/// @param envelope Receives the envelope values.
void lpcEnvelope(const std::vector<double>& coefficients, std::size_t size,
				 std::vector<double>& envelope)
{
	std::vector<glm::fvec2> scratch(size, glm::fvec2(0.0f, 0.0f));
	for (std::size_t k = 0; k < coefficients.size() && k < size; ++k)
		scratch[k].x = static_cast<float>(coefficients[k]);
	Elv::Util::fft1D(scratch);
	envelope.assign(size / 2 + 1, 0.0);
	for (std::size_t k = 0; k <= size / 2; ++k) {
		const double power = static_cast<double>(scratch[k].x) * scratch[k].x
						   + static_cast<double>(scratch[k].y) * scratch[k].y;
		// A pole sitting on the unit circle divides by zero; cap the peak instead of blowing up.
		envelope[k] = power > 1e-9 ? 1.0 / power : 1e9;
	}
}

/// @brief The first resonance (local maximum) of an envelope inside a frequency range.
/// @param envelope Envelope samples from 0 Hz, @p binHz apart.
/// @param binHz Spacing of the samples, in Hz.
/// @param fromHz Bottom of the range.
/// @param toHz Top of the range.
/// @param hz Receives the frequency of the first local maximum in the range, or of the
///           strongest point when the envelope has no maximum there (a bare slope).
/// @return True when the envelope had a local maximum in the range.
bool firstResonance(const std::vector<double>& envelope, double binHz, double fromHz,
					double toHz, float& hz)
{
	hz = static_cast<float>(fromHz);
	if (envelope.size() < 3)
		return false;
	const std::size_t low = std::max<std::size_t>(1,
		static_cast<std::size_t>(std::ceil(fromHz / binHz)));
	const std::size_t high = std::min<std::size_t>(envelope.size() - 2,
		static_cast<std::size_t>(std::floor(toHz / binHz)));
	if (high <= low)
		return false;
	for (std::size_t k = low; k <= high; ++k) {
		if (envelope[k] >= envelope[k - 1] && envelope[k] > envelope[k + 1]) {
			hz = static_cast<float>(static_cast<double>(k) * binHz);
			return true;
		}
	}
	std::size_t best = low;
	for (std::size_t k = low; k <= high; ++k) {
		if (envelope[k] > envelope[best])
			best = k;
	}
	hz = static_cast<float>(static_cast<double>(best) * binHz);
	return false;
}

/// @brief The LPC path's formant reading of every key.
/// @param monoSamples Mono signal.
/// @param sampleRate Frames per second.
/// @param keyCount Number of keys.
/// @param hop Samples between key centres.
/// @param options Carries the `lpc*` model settings.
/// @return One `{F1, F2}` pair per key in Hz; `{0, 0}` for a key with no frame.
std::vector<std::pair<float, float>> lpcReadings(std::span<const float> monoSamples,
double sampleRate, std::size_t keyCount, std::size_t hop, const AnalysisOptions& options)
{
	std::vector<std::pair<float, float>> readings(keyCount, { 0.0f, 0.0f });
	const double ceiling = std::clamp(static_cast<double>(options.lpcCeilingHz), 1500.0, 8000.0);
	const double targetRate = 2.0 * ceiling;
	const std::vector<float> resampled = resampleSignal(monoSamples, sampleRate, targetRate);
	if (resampled.empty())
		return readings;

	// The +6 dB/oct pre-emphasis: a first-order high pass whose corner is `lpcPreEmphasisHz`.
	// Speech falls about 6 dB per octave; without this the model spends its poles on the tilt.
	const double pi = 3.14159265358979323846;
	const double alpha = std::exp(-2.0 * pi * static_cast<double>(options.lpcPreEmphasisHz) / targetRate);
	std::vector<float> emphasised(resampled.size(), 0.0f);
	for (std::size_t n = 1; n < resampled.size(); ++n)
		emphasised[n] = resampled[n] - static_cast<float>(alpha) * resampled[n - 1];

	const std::size_t order = 2 * std::max<std::uint32_t>(1, options.lpcFormants);
	const std::size_t window = std::max<std::size_t>(32, static_cast<std::size_t>(
		std::lround(static_cast<double>(options.lpcWindowSeconds) * targetRate)));
	// The envelope's grid: 2048 points over the resampled rate, so ~5 Hz per bin at 10 kHz.
	std::size_t fftSize = 512;
	while (fftSize < 2048 && fftSize < window * 8)
		fftSize <<= 1;
	const double envelopeBinHz = targetRate / static_cast<double>(fftSize);
	const double sigma = static_cast<double>(window) / 6.0; // +-3 sigma spans the frame

	std::vector<double> frame(window, 0.0);
	std::vector<double> autocorrelation(order + 1, 0.0);
	std::vector<double> coefficients;
	std::vector<double> envelope;
	for (std::size_t index = 0; index < keyCount; ++index) {
		const double keyTime = (static_cast<double>(index) + 0.5)
							 * static_cast<double>(hop) / sampleRate;
		const long centre = static_cast<long>(std::llround(keyTime * targetRate));
		const long start = centre - static_cast<long>(window / 2);
		bool any = false;
		for (std::size_t n = 0; n < window; ++n) {
			const long source = start + static_cast<long>(n);
			double value = 0.0;
			if (source >= 0 && source < static_cast<long>(emphasised.size()))
				value = emphasised[static_cast<std::size_t>(source)];
			const double offset = static_cast<double>(n) - 0.5 * static_cast<double>(window - 1);
			frame[n] = value * std::exp(-0.5 * (offset / sigma) * (offset / sigma));
			any = any || frame[n] != 0.0;
		}
		if (!any)
			continue;
		for (std::size_t lag = 0; lag <= order; ++lag) {
			double sum = 0.0;
			for (std::size_t n = lag; n < window; ++n)
				sum += frame[n] * frame[n - lag];
			autocorrelation[lag] = sum;
		}
		if (!(autocorrelation[0] > 0.0))
			continue;
		// A hair of white noise: a frame with no high-frequency content leaves the autocorrelation
		// matrix singular, and the recursion would divide by zero.
		autocorrelation[0] *= 1.0001;
		if (!levinsonDurbin(autocorrelation, order, coefficients))
			continue;
		lpcEnvelope(coefficients, fftSize, envelope);
		float first = 0.0f;
		if (!firstResonance(envelope, envelopeBinHz, kFirstFormantLow, kFirstFormantHigh,
							first))
			continue; // no resonance where `F1` belongs: leave the key without a reading
		float second = 0.0f;
		firstResonance(envelope, envelopeBinHz, first + 200.0f, kSecondFormantHigh, second);
		readings[index] = { first, second };
	}
	return readings;
}

} // namespace

Lotte::Asset::VisemeTrack analyseLpc(std::span<const float> monoSamples, double sampleRate,
  double durationSeconds, const std::string& trackName, const std::string& audioAsset,
  const AnalysisOptions& options)
{
	const std::size_t size = spectralFrameSize(options, sampleRate);
	const std::size_t hop = std::max<std::size_t>(1, static_cast<std::size_t>(
		std::lround(sampleRate * static_cast<double>(options.windowSeconds))));
	if (monoSamples.empty() || sampleRate <= 0.0 || size == 0)
		return buildFormantTrack(0, hop, sampleRate, durationSeconds, trackName, audioAsset, {},
								 {}, options);
	const std::size_t keyCount = (monoSamples.size() + hop - 1) / hop;
	const std::vector<float> levels = voiceBandLevels(monoSamples, sampleRate, size, keyCount,
													   hop, options);
	const std::vector<float> normalised = normalisedLevels(levels);
	const std::vector<std::pair<float, float>> readings = lpcReadings(monoSamples, sampleRate,
																	  keyCount, hop, options);
	const auto read = [&readings](std::size_t index, float& first, float& second) -> bool {
		if (readings[index].first <= 0.0f)
			return false;
		first = readings[index].first;
		second = readings[index].second;
		return true;
	};
	return buildFormantTrack(keyCount, hop, sampleRate, durationSeconds, trackName, audioAsset,
							 normalised, read, options);
}

namespace {

/// @brief Quotes a path for the shell the external analyser is launched through.
/// @param text Path or argument.
/// @return The argument wrapped in single quotes, a quote inside it escaped.
std::string shellQuote(std::string_view text)
{
	std::string quoted("'");
	for (const char character : text) {
		if (character == '\'')
			quoted.append("'\\''");
		else
			quoted.push_back(character);
	}
	quoted.push_back('\'');
	return quoted;
}

/// @brief The first line of a command's text output.
/// @param output Combined stdout and stderr.
/// @return The first line, or the whole text when it has no newline.
std::string firstLineOf(const std::string& output)
{
	const std::size_t newline = output.find('\n');
	std::string line = newline == std::string::npos ? output : output.substr(0, newline);
	while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
		line.pop_back();
	return line;
}

} // namespace

std::vector<std::string> rhubarbVocabulary()
{
	return { "A", "B", "C", "D", "E", "F", "G", "H", RestViseme };
}

bool parseRhubarbJson(const std::string& text, std::vector<RhubarbCue>& cues, double& duration,
  std::string& error)
{
	cues.clear();
	duration = 0.0;
	nlohmann::json document;
	try {
		document = nlohmann::json::parse(text);
	} catch (const std::exception& failure) {
		error = std::string("the export is not JSON: ") + failure.what();
		return false;
	}
	if (!document.is_object()) {
		error = "the export is not a JSON object";
		return false;
	}
	const auto cueList = document.find("mouthCues");
	if (cueList == document.end() || !cueList->is_array()) {
		error = "the JSON has no 'mouthCues' array (was rhubarb run with '-f json'?)";
		return false;
	}
	if (const auto metadata = document.find("metadata");
	metadata != document.end() && metadata->is_object()) {
		if (const auto value = metadata->find("duration");
		value != metadata->end() && value->is_number())
			duration = value->get<double>();
	}
	for (const nlohmann::json& entry : *cueList) {
		if (!entry.is_object())
			continue;
		const auto start = entry.find("start");
		const auto end = entry.find("end");
		const auto shape = entry.find("value");
		if (start == entry.end() || end == entry.end() || shape == entry.end())
			continue;
		if (!start->is_number() || !end->is_number() || !shape->is_string())
			continue;
		RhubarbCue cue;
		cue.start = start->get<double>();
		cue.end = end->get<double>();
		cue.shape = shape->get<std::string>();
		if (cue.end <= cue.start || cue.shape.empty())
			continue;
		cues.push_back(std::move(cue));
	}
	if (cues.empty()) {
		error = "the export has no mouth cues";
		return false;
	}
	if (duration <= 0.0)
		duration = cues.back().end;
	return true;
}

Lotte::Asset::VisemeTrack analyseRhubarbCues(std::span<const RhubarbCue> cues,
		std::span<const float> monoSamples, double sampleRate, double durationSeconds,
		const std::string& trackName, const std::string& audioAsset,
		const AnalysisOptions& options)
{
	Lotte::Asset::VisemeTrack track;
	track.name = trackName;
	track.audioAsset = audioAsset;
	track.duration = static_cast<float>(durationSeconds);
	track.vocabulary = rhubarbVocabulary();
	if (cues.empty() || durationSeconds <= 0.0)
		return track;
	const double hopSeconds = std::max(1e-3, static_cast<double>(options.windowSeconds));
	// `0.04f` is a hair under 0.04: the tolerance keeps a 0.72 s clip at 18 keys, not 19.
	const std::size_t keyCount
		= static_cast<std::size_t>(std::ceil(durationSeconds / hopSeconds - 1e-6));

	// The voice level per key, smoothed with the same attack/release the formant paths use: a
	// held cue then rides the syllables instead of standing at full strength from first frame to
	// last. No samples means no level to follow, and every shape gets its full amount.
	std::vector<float> levelValue(keyCount, 1.0f);
	const std::size_t size = spectralFrameSize(options, sampleRate);
	if (!monoSamples.empty() && sampleRate > 0.0 && size != 0) {
		const std::size_t hop = std::max<std::size_t>(1, static_cast<std::size_t>(
			std::lround(sampleRate * static_cast<double>(options.windowSeconds))));
		const std::vector<float> normalised = normalisedLevels(
			voiceBandLevels(monoSamples, sampleRate, size, keyCount, hop, options));
		float smoothed = 0.0f;
		for (std::size_t index = 0; index < keyCount; ++index) {
			const float target = normalised[index];
			smoothed += (target - smoothed) * (target > smoothed ? options.attack : options.release);
			levelValue[index] = smoothed;
		}
	}

	track.keys.reserve(keyCount);
	std::size_t cue = 0;
	for (std::size_t index = 0; index < keyCount; ++index) {
		const double time = (static_cast<double>(index) + 0.5) * hopSeconds;
		while (cue < cues.size() && cues[cue].end <= time)
			++cue;
		Lotte::Asset::VisemeKey key;
		key.time = static_cast<float>(time);
		const bool inside = cue < cues.size() && cues[cue].start <= time && time < cues[cue].end;
		key.viseme = inside ? cues[cue].shape : std::string(RestViseme);
		const float level = std::sqrt(std::clamp(levelValue[index], 0.0f, 1.0f));
		const float amount = kRhubarbAmountBase + (1.0f - kRhubarbAmountBase) * level;
		key.amount = inside && key.viseme != RestViseme ? std::clamp(amount, 0.0f, 1.0f) : 0.0f;
		track.keys.push_back(std::move(key));
	}
	return track;
}

bool runRhubarb(const std::filesystem::path& executable, const std::filesystem::path& soundFile,
		const std::filesystem::path& dialogFile, std::string& jsonText, std::string& error)
{
	jsonText.clear();
	const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
	const std::filesystem::path report
		= std::filesystem::temp_directory_path()
		/ ("voiceanalyser-rhubarb-" + std::to_string(static_cast<long long>(stamp)) + ".json");
	// `-q` keeps rhubarb's own log off the console; `-f json` and `-o` are the export read here.
	// One worker on purpose: rhubarb's default is a worker per core, and two runs on the same
	// 99 s line differed (32 s with every core, 105 s with one). A canonical `.lvis` has to be
	// reproducible, so the extra minute buys a byte-identical record.
	std::string command = shellQuote(executable.string()) + " -q -f json --threads 1 -o "
		+ shellQuote(report.string()) + " " + shellQuote(soundFile.string());
	// `-d <file>`: the line's words. PocketSphinx knows the dictionary and the language model,
	// but the words themselves put far fewer frames in its catch-all shape.
	if (!dialogFile.empty())
		command += " -d " + shellQuote(dialogFile.string());
	std::string output;
	int status = -1;
	if (FILE* pipe = popen((command + " 2>&1").c_str(), "r")) {
		char buffer[512];
		while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr && output.size() < 4096)
			output.append(buffer);
		const int waitStatus = pclose(pipe);
		status = (waitStatus & 0x7F) == 0 ? ((waitStatus >> 8) & 0xFF) : -1;
	}
	if (status != 0 || !std::filesystem::is_regular_file(report)) {
		std::error_code ignored;
		std::filesystem::remove(report, ignored);
		error = "'" + executable.string() + "' "
			+ (status == 0 ? std::string("wrote no export")
			: "failed (exit " + std::to_string(status) + ")")
			+ (output.empty() ? std::string() : ": " + firstLineOf(output));
		if (status == 127)
			error += " - is rhubarb on PATH (or pass --rhubarb <path>)?";
		return false;
	}
	std::ifstream input(report, std::ios::binary);
	jsonText.assign((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
	input.close();
	std::error_code ignored;
	std::filesystem::remove(report, ignored);
	if (jsonText.empty()) {
		error = "'" + executable.string() + "' wrote an empty export";
		return false;
	}
	return true;
}

bool writeWav(const std::filesystem::path& path, std::span<const float> monoSamples,
  double sampleRate, std::string& error)
{
	if (monoSamples.empty() || sampleRate <= 0.0) {
		error = "nothing to write to '" + path.string() + "'";
		return false;
	}
	std::ofstream out(path, std::ios::binary);
	if (!out) {
		error = "cannot write '" + path.string() + "'";
		return false;
	}
	const auto write32 = [&out](std::uint32_t value) {
		out.write(reinterpret_cast<const char*>(&value), 4);
	};
	const auto write16 = [&out](std::uint16_t value) {
		out.write(reinterpret_cast<const char*>(&value), 2);
	};
	const auto rate = static_cast<std::uint32_t>(std::lround(sampleRate));
	const auto dataBytes = static_cast<std::uint32_t>(monoSamples.size() * 2);
	out.write("RIFF", 4);
	write32(36 + dataBytes);
	out.write("WAVEfmt ", 8);
	write32(16);
	write16(1);
	write16(1);
	write32(rate);
	write32(rate * 2);
	write16(2);
	write16(16);
	out.write("data", 4);
	write32(dataBytes);
	for (const float sample : monoSamples) {
		const float clamped = std::clamp(sample, -1.0f, 1.0f);
		const auto value = static_cast<std::int16_t>(std::lround(clamped * 32767.0f));
		out.write(reinterpret_cast<const char*>(&value), 2);
	}
	out.flush();
	if (!out) {
		error = "writing '" + path.string() + "' failed";
		return false;
	}
	return true;
}

} // namespace VoiceAnalysis
