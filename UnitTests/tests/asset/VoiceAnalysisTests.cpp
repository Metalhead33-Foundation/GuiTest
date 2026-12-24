/**
 * @file VoiceAnalysisTests.cpp
 * @brief Checks the amplitude-path lip-sync analyser (`Tools/VoiceAnalyser/VoiceAnalysis.*`).
 *
 * [`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md) §2.4: the amplitude path sees
 * loudness, not articulation, so what can be tested is the contract - a loud window is `AA`, a
 * quiet one `M`, silence is `sil` with amount 0, the keys are monotonic and everything lands in
 * a `.lvis` the writer accepts. The audio fixture is written by libsndfile itself
 * (`Euph::Media::Audio::SoundFile` over a `Euph::Io::Filesystem` device), so the test never
 * spells a RIFF header by hand.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "VoiceAnalysis.hpp"
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Util/Memory/ElvAllocatorBasic.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <Euphemy/Io/EuphFile.hpp>
#include <Euphemy/Media/Audio/EuphSoundFile.hpp>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory_resource>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// @brief A source-filter vowel: a 120 Hz harmonic series shaped by two formant peaks.
/// @param f1 First formant in Hz.
/// @param f2 Second formant in Hz.
/// @param seconds Length in seconds.
/// @param rate Sample rate.
/// @return The mono signal.
std::vector<float> vowel(double f1, double f2, double seconds, double rate = 16000.0)
{
std::vector<float> samples(static_cast<std::size_t>(seconds * rate), 0.0f);
for (std::size_t index = 0; index < samples.size(); ++index) {
const double time = static_cast<double>(index) / rate;
double value = 0.0;
for (int harmonic = 1; harmonic * 120.0 < 5000.0; ++harmonic) {
const double frequency = harmonic * 120.0;
const double peak1 = 1.0 / (1.0 + std::pow((frequency - f1) / 120.0, 2.0));
const double peak2 = 0.7 / (1.0 + std::pow((frequency - f2) / 200.0, 2.0));
value += 0.15 * (peak1 + peak2) * std::sin(6.28318530718 * frequency * time);
}
samples[index] = static_cast<float>(value);
}
return samples;
}

/// @brief One second at 8 kHz: silence, 0.3 s loud, then 0.3 s quiet.
std::vector<float> speechLikeEnvelope()
{
	std::vector<float> samples(8000, 0.0f);
	for (std::size_t index = 0; index < samples.size(); ++index) {
		const float time = float(index) / 8000.0f;
		const float carrier = std::sin(6.2831853f * 220.0f * time);
		if (time >= 0.4f && time < 0.7f)
			samples[index] = 0.8f * carrier;
		else if (time >= 0.7f)
			samples[index] = 0.1f * carrier;
	}
	return samples;
}

} // namespace

TEST_CASE("The amplitude path opens the mouth with the voice and closes it in silence",
		  "[voice][asset]")
{
	const std::vector<float> samples = speechLikeEnvelope();
	const Lotte::Asset::VisemeTrack track = VoiceAnalysis::analyseEnvelope(samples, 8000.0, 1.0,
																		   "line_01", "line_01.wav");
	CHECK(track.name == "line_01");
	CHECK(track.audioAsset == "line_01.wav");
	CHECK(track.duration == Catch::Approx(1.0f));
	REQUIRE(track.vocabulary.size() == 3);
	CHECK(track.vocabulary[0] == "sil");
	CHECK(track.vocabulary[1] == "M");
	CHECK(track.vocabulary[2] == "AA");
	// 40 ms windows over one second: 25 keys.
	REQUIRE(track.keys.size() == 25);
	float previous = -1.0f;
	for (const Lotte::Asset::VisemeKey& key : track.keys) {
		CHECK(key.time > previous);
		CHECK(key.amount >= 0.0f);
		CHECK(key.amount <= 1.0f);
		previous = key.time;
	}
	// Window 2 (t = 0.1 s) is in the silent lead-in.
	CHECK(track.keys[2].viseme == "sil");
	CHECK(track.keys[2].amount == Catch::Approx(0.0f));
	// Window 12 (t = 0.5 s) is in the loud span: open, and strongly.
	CHECK(track.keys[12].viseme == "AA");
	CHECK(track.keys[12].amount > 0.4f);
	// Window 21 (t = 0.86 s): the level has fallen and the smoother has followed it down.
	CHECK(track.keys[21].viseme == "M");
	CHECK(track.keys[21].amount > 0.0f);
	CHECK(track.keys[21].amount < 0.4f);

	// An empty signal is an empty track, not a crash.
	const Lotte::Asset::VisemeTrack empty
		= VoiceAnalysis::analyseEnvelope({}, 8000.0, 0.0, "empty", "");
	CHECK(empty.keys.empty());
	CHECK(empty.name == "empty");
}

TEST_CASE("The spectral path tells an open vowel from a front vowel", "[voice][asset]")
{
// 0.2 s silence, 0.3 s of an /a/-like vowel (F1 750, F2 1150), 0.3 s of an /e/-like one
// (F1 400, F2 2200), at 16 kHz. The vowel chart's two formants are what separates them:
	// `F1` open and `F2` low is `AA`, `F2` high is `E`.
	std::vector<float> samples(static_cast<std::size_t>(0.2 * 16000.0), 0.0f);
	const std::vector<float> open = vowel(750.0, 1150.0, 0.3);
	const std::vector<float> front = vowel(400.0, 2200.0, 0.3);
	samples.insert(samples.end(), open.begin(), open.end());
	samples.insert(samples.end(), front.begin(), front.end());

	const Lotte::Asset::VisemeTrack track = VoiceAnalysis::analyseSpectrum(
samples, 16000.0, 0.8, "vowels", "vowels.wav");
	CHECK(track.vocabulary == VoiceAnalysis::spectralVocabulary());
	REQUIRE(track.vocabulary.size() == 6);
	CHECK(track.name == "vowels");
	REQUIRE(track.keys.size() == 20);
	float previous = -1.0f;
	for (const Lotte::Asset::VisemeKey& key : track.keys) {
		CHECK(key.time > previous);
		CHECK(key.amount >= 0.0f);
		CHECK(key.amount <= 1.0f);
		previous = key.time;
	}
	// Keys 0-4 are the lead-in.
	for (std::size_t index = 0; index < 4; ++index) {
		CHECK(track.keys[index].viseme == "sil");
		CHECK(track.keys[index].amount == Catch::Approx(0.0f));
	}
	// Keys 8-11 sit inside the open vowel (0.32-0.48 s).
	std::size_t openCount = 0;
	for (std::size_t index = 8; index <= 11; ++index)
		openCount += track.keys[index].viseme == "AA" ? 1u : 0u;
	CHECK(openCount >= 3);
	// Keys 15-18 sit inside the front vowel (0.60-0.76 s).
	std::size_t frontCount = 0;
	for (std::size_t index = 15; index <= 18; ++index)
		frontCount += track.keys[index].viseme == "E" ? 1u : 0u;
	CHECK(frontCount >= 3);

	// An empty signal and an impossible frame size are empty tracks, not crashes.
	CHECK(VoiceAnalysis::analyseSpectrum({}, 16000.0, 0.0, "empty", "").keys.empty());
	VoiceAnalysis::AnalysisOptions odd;
	odd.fftSize = 1000;
	CHECK(VoiceAnalysis::analyseSpectrum(samples, 16000.0, 0.8, "odd", "", odd).keys.empty());
}

TEST_CASE("The spectral path reads a baritone's open vowel as open, not front", "[voice][asset]")
{
	// `F1` is the jaw and leads the chart: a deep voice's open vowel can still have an `F2` as
	// high as a front vowel's (F1 700, F2 1800). A chart that tests `F2` first calls that `E` -
	// a wide, tight-lipped pull - instead of a dropped jaw. A mid-open back vowel (F1 520,
	// F2 1250) stays jaw-open (`AA` or `O`, never `E`) and a closed front one (F1 330,
	// F2 1950) is `E`.
	const auto analyse = [](double first, double second) {
		std::vector<float> samples(static_cast<std::size_t>(0.2 * 16000.0), 0.0f);
		const std::vector<float> tone = vowel(first, second, 0.3);
		samples.insert(samples.end(), tone.begin(), tone.end());
		return VoiceAnalysis::analyseSpectrum(samples, 16000.0, 0.5, "vowel", "vowel.wav");
	};
	// Keys 8..11 are the steady part of the vowel (0.32-0.48 s), clear of both edges.
	const auto countKeys = [](const Lotte::Asset::VisemeTrack& track, const char* viseme) {
		std::size_t count = 0;
		for (std::size_t index = 8; index <= 11 && index < track.keys.size(); ++index)
			count += track.keys[index].viseme == viseme ? 1u : 0u;
		return count;
	};
	const Lotte::Asset::VisemeTrack open = analyse(700.0, 1800.0);
	REQUIRE(open.keys.size() == 13);
	CHECK(countKeys(open, "AA") >= 3);
	const Lotte::Asset::VisemeTrack mid = analyse(520.0, 1250.0);
	CHECK(countKeys(mid, "AA") + countKeys(mid, "O") >= 3);
	CHECK(countKeys(mid, "E") == 0);
	const Lotte::Asset::VisemeTrack front = analyse(330.0, 1950.0);
	CHECK(countKeys(front, "E") >= 3);
}

TEST_CASE("The LPC path reads the same vowels as the spectral one", "[voice][asset]")
{
	// The same two synthesised vowels the spectral test uses: /a/-like (F1 750, F2 1150) then
	// /e/-like (F1 400, F2 2200). The LPC path fits an all-pole model to each 25 ms frame and
	// takes the first two resonances of its envelope, so it has to land on the same visemes on
	// the same key grid as the spectral path.
	std::vector<float> samples(static_cast<std::size_t>(0.2 * 16000.0), 0.0f);
	const std::vector<float> open = vowel(750.0, 1150.0, 0.3);
	const std::vector<float> front = vowel(400.0, 2200.0, 0.3);
	samples.insert(samples.end(), open.begin(), open.end());
	samples.insert(samples.end(), front.begin(), front.end());
	const Lotte::Asset::VisemeTrack track
		= VoiceAnalysis::analyseLpc(samples, 16000.0, 0.8, "vowels", "vowels.wav");
	const Lotte::Asset::VisemeTrack spectral
		= VoiceAnalysis::analyseSpectrum(samples, 16000.0, 0.8, "vowels", "vowels.wav");
	REQUIRE(track.vocabulary == VoiceAnalysis::spectralVocabulary());
	REQUIRE(track.keys.size() == 20);
	// The same grid as the spectral path: a key per 40 ms, the same times.
	REQUIRE(spectral.keys.size() == track.keys.size());
	for (std::size_t index = 0; index < track.keys.size(); ++index) {
		CHECK(track.keys[index].time == Catch::Approx(spectral.keys[index].time));
		CHECK(track.keys[index].amount >= 0.0f);
		CHECK(track.keys[index].amount <= 1.0f);
	}
	// Keys 0-3 are the lead-in, keys 8-11 the open vowel, keys 15-18 the front one.
	for (std::size_t index = 0; index < 4; ++index)
		CHECK(track.keys[index].viseme == "sil");
	std::size_t openCount = 0;
	for (std::size_t index = 8; index <= 11; ++index)
		openCount += track.keys[index].viseme == "AA" ? 1u : 0u;
	CHECK(openCount >= 3);
	std::size_t frontCount = 0;
	for (std::size_t index = 15; index <= 18; ++index)
		frontCount += track.keys[index].viseme == "E" ? 1u : 0u;
	CHECK(frontCount >= 3);

	// A baritone's open vowel (F1 700 with an F2 as high as a front vowel's): open, not front.
	std::vector<float> baritone(static_cast<std::size_t>(0.2 * 16000.0), 0.0f);
	const std::vector<float> low = vowel(700.0, 1800.0, 0.3);
	baritone.insert(baritone.end(), low.begin(), low.end());
	const Lotte::Asset::VisemeTrack deep
		= VoiceAnalysis::analyseLpc(baritone, 16000.0, 0.5, "deep", "deep.wav");
	REQUIRE(deep.keys.size() == 13);
	std::size_t deepCount = 0;
	for (std::size_t index = 8; index <= 11; ++index)
		deepCount += deep.keys[index].viseme == "AA" ? 1u : 0u;
	CHECK(deepCount >= 3);

	// Degenerate input is an empty track, not a crash.
	CHECK(VoiceAnalysis::analyseLpc({}, 16000.0, 0.0, "empty", "").keys.empty());
}

TEST_CASE("Rhubarb's JSON export becomes a viseme track on the key grid", "[voice][asset]")
{
	// The shape of `rhubarb -f json` (JsonExporter.cpp): a metadata block and mouthCues.
	const std::string json = R"({
  "metadata": {
    "soundFile": "/home/legacy/voices/line.wav",
    "duration": 0.72
  },
  "mouthCues": [
    { "start": 0.00, "end": 0.20, "value": "X" },
    { "start": 0.20, "end": 0.44, "value": "D" },
    { "start": 0.44, "end": 0.60, "value": "A" },
    { "start": 0.60, "end": 0.72, "value": "X" }
  ]
}
)";
	std::vector<VoiceAnalysis::RhubarbCue> cues;
	double duration = 0.0;
	std::string error;
	REQUIRE(VoiceAnalysis::parseRhubarbJson(json, cues, duration, error));
	REQUIRE(cues.size() == 4);
	CHECK(cues[1].start == Catch::Approx(0.20));
	CHECK(cues[1].end == Catch::Approx(0.44));
	CHECK(cues[1].shape == "D");
	CHECK(duration == Catch::Approx(0.72));

	const Lotte::Asset::VisemeTrack track
		= VoiceAnalysis::analyseRhubarbCues(cues, {}, 0.0, duration, "line", "line.wav");
	CHECK(track.vocabulary == VoiceAnalysis::rhubarbVocabulary());
	CHECK(track.vocabulary.size() == 9);
	CHECK(track.vocabulary[8] == "X");
	REQUIRE(track.keys.size() == 18); // 0.72 s on the 40 ms grid
	CHECK(track.keys[1].viseme == "X");      // 0.06 s
	CHECK(track.keys[1].amount == Catch::Approx(0.0f));
	CHECK(track.keys[7].viseme == "D");      // 0.30 s
	CHECK(track.keys[7].amount == Catch::Approx(1.0f));
	CHECK(track.keys[12].viseme == "A");     // 0.50 s
	CHECK(track.keys[16].viseme == "X");     // 0.66 s
	CHECK(track.keys.back().viseme == "X");  // 0.70 s

	// With the line's audio in hand a cue's amount follows the voice level - `0.55 + 0.45 *
	// sqrt(level)` - instead of standing at 1 for the whole cue. A steady tone takes the
	// smoothed level up towards 1; the rest pose stays at 0 either way.
	std::vector<float> tone(static_cast<std::size_t>(0.72 * 8000.0));
	for (std::size_t index = 0; index < tone.size(); ++index)
		tone[index] = 0.5f * std::sin(6.2831853f * 600.0f * static_cast<float>(index) / 8000.0f);
	const Lotte::Asset::VisemeTrack voiced
		= VoiceAnalysis::analyseRhubarbCues(cues, tone, 8000.0, duration, "line", "line.wav");
	REQUIRE(voiced.keys.size() == track.keys.size());
	CHECK(voiced.keys[1].amount == Catch::Approx(0.0f));
	CHECK(voiced.keys[7].amount > 0.6f);
	CHECK(voiced.keys[7].amount <= 1.0f);
	CHECK(voiced.keys.back().amount == Catch::Approx(0.0f));

	// A JSON that is not a Rhubarb export says so instead of writing an empty track.
	std::string reason;
	CHECK_FALSE(VoiceAnalysis::parseRhubarbJson("{\n  \"metadata\": {}\n}", cues, duration, reason));
	CHECK(reason.find("mouthCues") != std::string::npos);
	CHECK_FALSE(VoiceAnalysis::parseRhubarbJson("not json", cues, duration, reason));
	CHECK_FALSE(VoiceAnalysis::parseRhubarbJson("{ \"mouthCues\": [] }", cues, duration, reason));

	// A 16-bit mono WAVE written for the external tool parses back to the same length.
	const std::filesystem::path wav = std::filesystem::temp_directory_path() / "voiceanalyser-test.wav";
	std::vector<float> samples(1600, 0.25f);
	REQUIRE(VoiceAnalysis::writeWav(wav, samples, 8000.0, error));
	VoiceAnalysis::DecodedAudio decoded;
	REQUIRE(VoiceAnalysis::decodeToMono(wav, decoded, error));
	CHECK(decoded.sampleRate == Catch::Approx(8000.0));
	CHECK(decoded.samples.size() == samples.size());
	CHECK(decoded.samples[100] == Catch::Approx(0.25f).margin(0.001f));
	// A rhubarb that does not exist is a reported failure that points at PATH, not a crash.
	std::string exportText;
	std::string failure;
	CHECK_FALSE(VoiceAnalysis::runRhubarb("voiceanalyser-no-such-rhubarb", wav, {}, exportText,
										  failure));
	CHECK(failure.find("PATH") != std::string::npos);
	std::error_code ignored;
	std::filesystem::remove(wav, ignored);
}

TEST_CASE("The spectral path keeps the mouth closed under a bass-only bed", "[voice][asset]")
{
	// 0.3 s vowel (/a/), then 0.3 s of a low hum: 110 + 220 + 330 Hz, the band a music bed's
// bass lives in. The spectral path measures its level in the voice band (350-5000 Hz), so
// the hum is silence even though its RMS is comparable to the vowel's - the amplitude path
	// would open the mouth on it.
	std::vector<float> samples = vowel(750.0, 1150.0, 0.3);
	const std::size_t humStart = samples.size();
	samples.resize(samples.size() + static_cast<std::size_t>(0.3 * 16000.0), 0.0f);
	for (std::size_t index = humStart; index < samples.size(); ++index) {
		const double time = static_cast<double>(index - humStart) / 16000.0;
		samples[index] = static_cast<float>(0.3 * (std::sin(6.28318530718 * 110.0 * time)
   + std::sin(6.28318530718 * 220.0 * time)
   + std::sin(6.28318530718 * 330.0 * time)) / 3.0);
	}
	const Lotte::Asset::VisemeTrack spectral = VoiceAnalysis::analyseSpectrum(
samples, 16000.0, 0.6, "hum", "hum.wav");
	const Lotte::Asset::VisemeTrack amplitude = VoiceAnalysis::analyseEnvelope(
samples, 16000.0, 0.6, "hum", "hum.wav");
	REQUIRE(spectral.keys.size() == 15);
	REQUIRE(amplitude.keys.size() == 15);
	// The vowel half opens in both paths.
	CHECK(spectral.keys[3].viseme != "sil");
	// The hum half is the closed viseme or silence in the spectral path, and only barely open:
	// the 330 Hz harmonic leaks into the voice band, so its level is a small fraction of the
	// vowel's rather than the vowel's own.
	for (std::size_t index = 10; index < 15; ++index) {
		CHECK(spectral.keys[index].viseme != "AA");
		CHECK(spectral.keys[index].viseme != "E");
		CHECK(spectral.keys[index].viseme != "O");
		CHECK(spectral.keys[index].viseme != "U");
	}
	CHECK(spectral.keys[12].amount < 0.25f);
	// The amplitude path has no way to tell the hum from voice: its mouth is still wide open.
	CHECK(amplitude.keys[12].amount > 0.25f);
	CHECK(amplitude.keys[12].amount > spectral.keys[12].amount * 2.0f);
}

TEST_CASE("decodeToMono reads a WAV into mono float samples", "[voice][asset]")
{
	// libsndfile writes the fixture through the same SoundFile class the tool reads with: a
	// stereo 16-bit WAV of 400 frames at 8 kHz, so the mono mixdown has something to average.
	const fs::path scratch = fs::temp_directory_path() / "mhlib-voice-analysis-decode.wav";
	{
		constexpr std::size_t frames = 400;
		Euph::Io::Filesystem filesystem;
		Elv::Io::uDevice device = filesystem.openUnique(scratch.string().c_str(),
														Elv::Io::Mode::WRITE,
														std::pmr::get_default_resource());
		REQUIRE(device != nullptr);
		SF_INFO info {};
		info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
		info.samplerate = 8000;
		info.channels = 2;
		Euph::Media::Audio::SoundFile file(std::move(device), &info);
		std::vector<float> interleaved(frames * 2u);
		for (std::size_t frame = 0; frame < frames; ++frame) {
			const float value = std::sin(float(frame) / 16.0f) * 0.5f;
			interleaved[frame * 2u] = value;
			interleaved[frame * 2u + 1u] = value;
		}
		const Euph::Media::Audio::FrameCount written
			= file.writef(interleaved.data(), Euph::Media::Audio::FrameCount(
												  static_cast<std::uint32_t>(frames)));
		REQUIRE(written.var == frames);
	}
	REQUIRE(fs::is_regular_file(scratch));

	VoiceAnalysis::DecodedAudio audio;
	std::string error;
	REQUIRE(VoiceAnalysis::decodeToMono(scratch, audio, error));
	CHECK(audio.sampleRate == Catch::Approx(8000.0));
	CHECK(audio.samples.size() == 400);
	CHECK(audio.durationSeconds == Catch::Approx(0.05).margin(0.001));
	bool nonZero = false;
	for (const float sample : audio.samples)
		nonZero = nonZero || std::abs(sample) > 0.01f;
	CHECK(nonZero);

	// libsndfile's virtual I/O seeks through `Elv::Io::Device::seek`, which returns 0 on success;
	// a decoder that has to seek before its first frame (every MP3) depends on that being read
	// the right way round. Read the same file through a buffer device and seek to frame 200.
	{
		std::ifstream input(scratch, std::ios::binary);
		const std::vector<char> raw((std::istreambuf_iterator<char>(input)),
																	std::istreambuf_iterator<char>());
		std::vector<std::byte> bytes(raw.size());
		std::memcpy(bytes.data(), raw.data(), raw.size());
		auto wrapper = Elv::Util::pmr_make_unique<Euph::Io::ReadOnlyBufferWrapper>(
			std::pmr::get_default_resource(), bytes.data(), bytes.size());
		Euph::Media::Audio::SoundFile file(Elv::Io::uDevice(std::move(wrapper)));
		REQUIRE(file.getFrameNum().var == 400);
		file.seekSet(Euph::Media::Audio::FrameCount(200));
		std::vector<float> frame(2, 0.0f);
		REQUIRE(file.readf(frame.data(), Euph::Media::Audio::FrameCount(1)).var == 1);
		CHECK(frame[0] == Catch::Approx(std::sin(200.0f / 16.0f) * 0.5f).margin(0.001f));
	}

	// A file that is not audio is refused with a reason, not a crash.
	const fs::path junk = fs::temp_directory_path() / "mhlib-voice-analysis-junk.bin";
	{
		std::ofstream stream(junk, std::ios::binary | std::ios::trunc);
		stream << "not audio at all";
	}
	VoiceAnalysis::DecodedAudio rejected;
	CHECK_FALSE(VoiceAnalysis::decodeToMono(junk, rejected, error));
	CHECK_FALSE(error.empty());
	CHECK(rejected.samples.empty());
	std::error_code ignored;
	fs::remove(scratch, ignored);
	fs::remove(junk, ignored);
}
