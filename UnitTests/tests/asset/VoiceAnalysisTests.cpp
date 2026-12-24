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
