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
#include <limits>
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

} // namespace

Lotte::Asset::VisemeTrack analyseSpectrum(std::span<const float> monoSamples, double sampleRate,
  double durationSeconds, const std::string& trackName, const std::string& audioAsset,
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
	const std::size_t hop = std::max<std::size_t>(1, static_cast<std::size_t>(
		std::lround(sampleRate * static_cast<double>(options.windowSeconds))));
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
			// Pick this frame's peaks from the long-term-average-normalised envelope: `F1` is the
			// strongest point of 250..1000 Hz, `F2` the strongest above `F1 + 200 Hz` to 2800 Hz.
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
			const float first = pick(kFirstFormantLow, kFirstFormantHigh);
			const float second = pick(first + 200.0f, kSecondFormantHigh);
			const char* raw = classifyVowel(first, second);
			// A vowel replaces the held one only after holding for @ref kHysteresisFrames frames: one
			// stray peak does not flip the mouth into another shape.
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
		track.keys.push_back(std::move(key));
	}
	return track;
}

} // namespace VoiceAnalysis
