#ifndef VOICEANALYSIS_HPP
#define VOICEANALYSIS_HPP
/**
 * @file VoiceAnalysis.hpp
 * @brief The amplitude-path lip-sync analyser: decoded audio to a `VisemeTrack`.
 *
 * This is the first analyser of [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.4's
 * "the analyser is a tool" paragraph, and deliberately the cheap path: average absolute
 * amplitude in short windows, normalised against the clip's own peak, a few amplitude bands
 * mapped to mouth-openness visemes. No FFT, no phoneme classification - it moves the mouth in
 * time with the voice, which is what a first pass needs. The spectral path and speech-synth
 * timings write the same record later.
 *
 * The tool half (`main.cpp`) is a thin wrapper: decode the file, analyse, write `.lvis` through
 * `Lotte::Asset::writeVisemeTrack`. The analysis is a pure function of the samples, so the
 * `[voice]` tests run it on a synthetic envelope.
 */
#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace VoiceAnalysis {

/// @brief The open-mouth viseme the amplitude path emits for a loud window.
inline constexpr const char* OpenViseme = "AA";
/// @brief The less-open viseme for a quiet but not silent window.
inline constexpr const char* ClosedViseme = "M";
/// @brief The viseme for a window under the floor; its amount is always 0.
inline constexpr const char* SilenceViseme = "sil";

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

} // namespace VoiceAnalysis

#endif // VOICEANALYSIS_HPP
