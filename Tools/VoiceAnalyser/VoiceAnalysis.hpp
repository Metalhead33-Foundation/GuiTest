#ifndef VOICEANALYSIS_HPP
#define VOICEANALYSIS_HPP
/**
 * @file VoiceAnalysis.hpp
 * @brief The lip-sync analysers: decoded audio to a `VisemeTrack`.
 *
 * Four analysers of [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.4's "the analyser
 * is a tool" paragraph, all writing the same `.lvis` record on the same 40 ms key grid:
 *
 * | Path | Reads | Vocabulary |
 * |---|---|---|
 * |  | the envelope (RMS per window) | `sil`, `M`, `AA` |
 * |  | formants from an FFT spectral envelope | `sil`, `M`, `AA`, `E`, `O`, `U` |
 * |  | formants from an LPC all-pole model | `sil`, `M`, `AA`, `E`, `O`, `U` |
 * |  | Rhubarb Lip Sync's mouth cues, run as an external tool | `A`..`H`, `X` |
 *
 * The tool half (`main.cpp`) is a thin wrapper: decode the file, analyse, write `.lvis` through
 * `Lotte::Asset::writeVisemeTrack`. The analysis is a pure function of the samples, so the
 * `[voice]` tests run it on synthetic signals.
 */
#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace VoiceAnalysis {

/// @brief The open-mouth viseme the amplitude path emits for a loud window.
inline constexpr const char* OpenViseme = "AA";
/// @brief The less-open viseme for a quiet but not silent window.
inline constexpr const char* ClosedViseme = "M";
/// @brief Front vowel (`E`, `I`): a low first formant and a high second one.
inline constexpr const char* FrontViseme = "E";
/// @brief Open back vowel (`O`): first and second formants both low.
inline constexpr const char* RoundViseme = "O";
/// @brief Close back vowel (`U`): the lowest second formant of the vowels.
inline constexpr const char* BackViseme = "U";
/// @brief The viseme for a window under the floor; its amount is always 0.
inline constexpr const char* SilenceViseme = "sil";
/// @brief The rest shape of a Rhubarb track (an idle face); its amount is always 0.
inline constexpr const char* RestViseme = "X";

/// @brief The analyser's thresholds and timing.
struct AnalysisOptions {
	/// @brief RMS window in seconds; also the spacing of the keys (40 ms = 25 keys/second).
	float windowSeconds = 0.04f;
	/// @brief Normalised level below which the mouth is silent.
	float floor = 0.10f;
	/// @brief Normalised level below which the viseme is @ref ClosedViseme.
	float closedBand = 0.40f;
	/// @brief Smoothing weight when the level rises (0..1; higher opens faster).
	float attack = 0.65f;
	/// @brief Smoothing weight when the level falls.
	float release = 0.30f;
	/// @brief Spectral frame length; 0 picks the next power of two at about 46 ms.
	std::uint32_t fftSize = 0;
	/// @brief Lower edge of the voice band in Hz (below it is rumble, bass, a music bed).
	float speechBandLow = 350.0f;
	/// @brief Upper edge of the voice band in Hz (above it is air and hiss).
	float speechBandHigh = 5000.0f;
	/// @brief Spectral-envelope half width in Hz; the formant peaks are read from the smoothed
	///        power spectrum, so harmonics blur into one peak per formant.
	float formantSmoothing = 150.0f;
	/// @brief LPC formant ceiling in Hz; the analysis resamples to twice this rate (Praat uses
	///        5000 for an adult male voice, 5500 for an adult female one).
	float lpcCeilingHz = 5000.0f;
	/// @brief The LPC analysis window's effective length in seconds (Praat's default is 25 ms).
	float lpcWindowSeconds = 0.025f;
	/// @brief Formants the LPC model is fitted for; the all-pole model's order is twice this.
	///        Seven, not Praat's five: at a 5 kHz ceiling the extra poles keep the lowest
	///        resonance out of the low-frequency clutter, and a frame whose envelope has no
	///        peak in the `F1` range is a frame the chart must not guess at.
	std::uint32_t lpcFormants = 7;
	/// @brief Corner of the +6 dB/oct pre-emphasis, in Hz (Praat's default is 50 Hz).
	float lpcPreEmphasisHz = 50.0f;
};

/// @brief Decoded audio: mono samples at the file's own sample rate.
struct DecodedAudio {
	std::vector<float> samples; ///< Mono, interleaved channels averaged into one.
	double sampleRate = 0.0;    ///< Frames per second.
	double durationSeconds = 0.0; ///< Length decoded, in seconds.
};

/**
 * @brief Decodes an audio file into mono float samples.
 * @param path Audio file; anything libsndfile reads (MP3, WAV, OGG, FLAC).
 * @param audio Receives the samples and their rate.
 * @param error Receives a one-sentence reason when the decode fails.
 * @return True when at least one frame was decoded.
 */
[[nodiscard]] bool decodeToMono(const std::filesystem::path& path, DecodedAudio& audio,
								std::string& error);

/**
 * @brief Analyses a mono signal's envelope into a viseme track.
 * @param monoSamples Samples in `[-1, 1]`.
 * @param sampleRate Frames per second.
 * @param durationSeconds Length of the clip; the track's `duration`.
 * @param trackName Identity of the track (the `.lvis` `trackName`).
 * @param audioAsset Name of the audio the track was analysed from.
 * @param options Thresholds and window length.
 * @return The track: vocabulary `sil`, `M`, `AA`; one key per window, monotonic in time,
 *         amounts in `[0, 1]`.
 *
 * The first pass finds the loudest window; the second scales every window against it and
 * smooths with @ref AnalysisOptions::attack / @ref AnalysisOptions::release, so a mouth opens
 * with the voice and closes between words instead of flickering per window.
 */
[[nodiscard]] Lotte::Asset::VisemeTrack analyseEnvelope(std::span<const float> monoSamples,
		double sampleRate, double durationSeconds, const std::string& trackName,
		const std::string& audioAsset, const AnalysisOptions& options = {});

/// @brief The viseme vocabulary the spectral path emits, in declaration order.
/// @return `sil`, `M`, `AA`, `E`, `O`, `U`.
[[nodiscard]] std::vector<std::string> spectralVocabulary();

/**
 * @brief Analyses a mono signal's formants into a viseme track (the spectral path).
 * @param monoSamples Samples in `[-1, 1]`.
 * @param sampleRate Frames per second.
 * @param durationSeconds Length of the clip; the track's `duration`.
 * @param trackName Identity of the track (the `.lvis` `trackName`).
 * @param audioAsset Name of the audio the track was analysed from.
 * @param options Thresholds, hop length (`windowSeconds`) and FFT size.
 * @return The track: vocabulary `sil`, `M`, `AA`, `E`, `O`, `U`; one key per hop, the same
 *         grid @ref analyseEnvelope produces so the two paths can be compared key for key.
 *
 * Each key's frame is a Hann-windowed `fftSize` slice of the signal centred on the key
 * (`Elv::Util::fft1D`). The *level* the gate and the amount use is the energy of the voice
 * band only (`speechBandLow .. speechBandHigh`), so a bass-heavy music bed under a pause does
 * not open the mouth.
 *
 * The vowel is read from the **formants**: the power spectrum is smoothed over
 * `formantSmoothing` Hz (harmonics blur into the spectral envelope), every frame's envelope is
 * normalised to a sum of one and divided by the clip's long-term average envelope - the
 * division is what removes the voice's and the microphone's fixed spectral tilt - and then two
 * peaks are picked: `F1` as the strongest point of the 250..1000 Hz range and `F2` as the
 * strongest point above `F1 + 200 Hz` up to 2800 Hz. The average has a floor (2 % of its mean)
 * so a bin the voice barely uses cannot win through a noise spike, and the *logarithm* of the
 * ratio is smoothed over 75 Hz before the peaks are read, so a single-bin spike is averaged
 * away while a formant, which is a broad bump in log-ratio, is not.
 *
 * | Formant reading | Viseme |
 * |---|---|
 * | `F1 >= 580 Hz` | `AA` (open - the jaw drops, whatever the tongue does) |
 * | `F1 >= 470 Hz` | `E` if `F2 >= 1700 Hz`, else `O` |
 * | `F1 >= 370 Hz` | `E` if `F2 >= 1500 Hz`, else `O` |
 * | otherwise | `E` if `F2 >= 1500 Hz`, else `U` |
 *
 * `F1` leads because it is the jaw: a deep voice's open vowel can have an `F2` as high as a
 * front vowel's, and letting `F2` decide first turned open vowels into `E`'s wide, tight-lipped
 * pull. The open boundary is 580 Hz rather than the ~750 Hz of an average male `/a/` for the
 * same reason. A frame between `floor` and `closedBand` is @ref ClosedViseme (`M`), as in the
 * amplitude path. The level is smoothed with `attack` / `release`; the formants are read per
 * frame and a vowel replaces the held one only after holding for two consecutive frames. A
 * closure keeps the held vowel for five frames (200 ms), so the onset of the next syllable -
 * whose first frame is a transitional formant reading - cannot latch onto `E`.
 *
 * This is still a coarse classifier: it reads two formant *frequencies*, not phonemes, and a
 * consonant closure comes out as the level dipping rather than as a stop. It is §2.4's second
 * analyser, and it writes the same `.lvis` record.
 */
[[nodiscard]] Lotte::Asset::VisemeTrack analyseSpectrum(std::span<const float> monoSamples,
		double sampleRate, double durationSeconds, const std::string& trackName,
		const std::string& audioAsset, const AnalysisOptions& options = {});

/**
 * @brief Analyses a mono signal's formants by linear prediction (the LPC path).
 * @param monoSamples Samples in `[-1, 1]`.
 * @param sampleRate Frames per second.
 * @param durationSeconds Length of the clip; the track's `duration`.
 * @param trackName Identity of the track (the `.lvis` `trackName`).
 * @param audioAsset Name of the audio the track was analysed from.
 * @param options Thresholds, key grid and the `lpc*` model settings.
 * @return The track: the same vocabulary and key grid as @ref analyseSpectrum, so the two can
 *         be compared key for key (only the formant reading differs).
 *
 * The same level, gate, vowel chart and hysteresis as @ref analyseSpectrum; what differs is
 * where `F1` and `F2` come from. Instead of peaks of a long-term-normalised spectrum, each key
 * is modelled the way Praat's *To Formant (burg)* does it: the signal is resampled to twice the
 * formant ceiling (`lpcCeilingHz`), pre-emphasised with a +6 dB/oct high pass from
 * `lpcPreEmphasisHz` so the source tilt does not dominate, a Gaussian-windowed `lpcWindowSeconds`
 * frame is autocorrelated, the all-pole model of order `2 x lpcFormants` is solved with
 * Levinson-Durbin, and `F1`/`F2` are the first two local maxima of the envelope `1 / |A|^2`
 * (the strongest point of the range when the envelope has no maximum there).
 */
[[nodiscard]] Lotte::Asset::VisemeTrack analyseLpc(std::span<const float> monoSamples,
		double sampleRate, double durationSeconds, const std::string& trackName,
		const std::string& audioAsset, const AnalysisOptions& options = {});

/// @brief One mouth cue of a Rhubarb Lip Sync JSON export: a shape held over `[start, end)`.
struct RhubarbCue {
	double start = 0.0; ///< Seconds, inclusive.
	double end = 0.0;   ///< Seconds, exclusive.
	std::string shape;  ///< `A`..`H` for a mouth, `X` for a rest pose.
};

/// @brief The viseme vocabulary a Rhubarb track carries, in declaration order.
/// @return `A`..`H`, `X`.
[[nodiscard]] std::vector<std::string> rhubarbVocabulary();

/**
 * @brief Parses a Rhubarb Lip Sync JSON export (`rhubarb -f json`) into its mouth cues.
 * @param text The export's text, as the tool wrote it.
 * @param cues Receives the cues in file order.
 * @param duration Receives `metadata.duration`.
 * @param error Receives a one-sentence reason when @p text is not a Rhubarb export.
 * @return True when at least one cue was read.
 */
[[nodiscard]] bool parseRhubarbJson(const std::string& text, std::vector<RhubarbCue>& cues,
		double& duration, std::string& error);

/**
 * @brief Resamples Rhubarb Lip Sync's mouth cues onto the analyser's key grid.
 * @param cues Cues in time order, as @ref parseRhubarbJson returns them.
 * @param monoSamples Mono signal of the line; empty for a track with flat amounts.
 * @param sampleRate Frames per second.
 * @param durationSeconds Length of the clip; the track's `duration`.
 * @param trackName Identity of the track (the `.lvis` `trackName`).
 * @param audioAsset Name of the audio the cues were produced for.
 * @param options The key grid (`windowSeconds`), the gate band and the smoothing weights.
 * @return The track: vocabulary `A`..`H`, `X`; one key per hop, the viseme being the shape held
 *         at the key's time, the amount scaled by the voice level (see below) and 0 for `X`.
 *
 * Rhubarb hands out variable-length cues (a syllable each); the pipeline wants the same fixed
 * grid as every other analyser (`expandVisemeTrack` writes one weight vector per key and the
 * sampler interpolates between keys), so a cue is sampled at the key times that fall inside it.
 * A key outside every cue is `X`.
 *
 * Rhubarb's cues are *held* 2D cel poses: a cue is at full strength from its first frame to its
 * last. A key's amount is therefore scaled by the same `attack`/`release`-smoothed voice-band
 * level the formant paths use - `0.55 + 0.45 * sqrt(level)`, so a consonant between two vowels
 * dips instead of popping to 100 % while a normal speaking volume still sits near full strength
 * (a low base and a linear level made quiet phrases mumble). Without samples the amount is 1.
 */
[[nodiscard]] Lotte::Asset::VisemeTrack analyseRhubarbCues(std::span<const RhubarbCue> cues,
		std::span<const float> monoSamples, double sampleRate, double durationSeconds,
		const std::string& trackName, const std::string& audioAsset,
		const AnalysisOptions& options = {});

/**
 * @brief Runs Rhubarb Lip Sync on a WAVE file and returns its JSON export.
 * @param executable The `rhubarb` binary; a bare name is looked up on `PATH`.
 * @param soundFile A WAVE file (`rhubarb` reads WAVE only - use @ref writeWav for the rest).
 * @param dialogFile The line's text; empty to let rhubarb work without it. With words to
 *                   align against, PocketSphinx puts fewer frames in its catch-all shape.
 * @param jsonText Receives the export's text.
 * @param error Receives a one-sentence reason when the tool could not run or failed.
 * @return True when the tool exited zero and wrote a non-empty export.
 *
 * The tool is invoked as `rhubarb -q -f json --threads 1 -o <temp.json> <soundFile>`, with
 * `-d <dialogFile>` when one was given: an external binary on the tool side of
 * [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3.2, never linked. One worker is
 * deliberate - rhubarb's default is a worker per core and two such runs differ, while the
 * `.lvis` it feeds is a canonical file.
 */
[[nodiscard]] bool runRhubarb(const std::filesystem::path& executable,
		const std::filesystem::path& soundFile, const std::filesystem::path& dialogFile,
		std::string& jsonText, std::string& error);

/**
 * @brief Writes mono samples as a 16-bit PCM WAVE file.
 * @param path File to write.
 * @param monoSamples Samples in `[-1, 1]`; clamped to that range.
 * @param sampleRate Frames per second.
 * @param error Receives a one-sentence reason when the write fails.
 * @return True when the file was written and closed.
 */
[[nodiscard]] bool writeWav(const std::filesystem::path& path,
		std::span<const float> monoSamples, double sampleRate, std::string& error);

} // namespace VoiceAnalysis

#endif // VOICEANALYSIS_HPP
