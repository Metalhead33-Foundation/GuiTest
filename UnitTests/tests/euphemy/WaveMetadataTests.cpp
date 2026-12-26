#include <catch2/catch_test_macros.hpp>

#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Media/Audio/EuphSoundFile.hpp>
#include <Euphemy/Media/Audio/EuphWaveMetadata.hpp>
#include <Haruka/IO/HrkWaveMetadata.hpp>

#include <cstdint>
#include <cstring>
#include <memory>
#include <memory_resource>
#include <string_view>
#include <vector>

using namespace Euph::Media::Audio;

namespace {

void appendU16(std::vector<std::byte>& out, std::uint16_t v)
{
	out.push_back(std::byte{static_cast<unsigned char>(v & 0xFFu)});
	out.push_back(std::byte{static_cast<unsigned char>((v >> 8) & 0xFFu)});
}

void appendU32(std::vector<std::byte>& out, std::uint32_t v)
{
	out.push_back(std::byte{static_cast<unsigned char>(v & 0xFFu)});
	out.push_back(std::byte{static_cast<unsigned char>((v >> 8) & 0xFFu)});
	out.push_back(std::byte{static_cast<unsigned char>((v >> 16) & 0xFFu)});
	out.push_back(std::byte{static_cast<unsigned char>((v >> 24) & 0xFFu)});
}

void appendTag(std::vector<std::byte>& out, const char tag[4])
{
	for (int i = 0; i < 4; ++i) {
		out.push_back(std::byte{static_cast<unsigned char>(tag[i])});
	}
}

void appendChunk(std::vector<std::byte>& out, const char tag[4], const std::vector<std::byte>& payload)
{
	appendTag(out, tag);
	appendU32(out, static_cast<std::uint32_t>(payload.size()));
	out.insert(out.end(), payload.begin(), payload.end());
	if ((payload.size() & 1u) != 0) {
		out.push_back(std::byte{0});
	}
}

std::vector<std::byte> buildSyntheticWav()
{
	// fmt chunk (PCM 16-bit mono 44100 Hz)
	std::vector<std::byte> fmt;
	appendU16(fmt, 1);     // PCM
	appendU16(fmt, 1);     // channels
	appendU32(fmt, 44100); // sample rate
	appendU32(fmt, 88200); // byte rate
	appendU16(fmt, 2);     // block align
	appendU16(fmt, 16);    // bits per sample

	// data chunk (64 frames = 128 bytes)
	std::vector<std::byte> data(128, std::byte{0});
	for (int i = 0; i < 64; ++i) {
		const auto sample = static_cast<std::uint16_t>(i * 100);
		data[static_cast<std::size_t>(i * 2)] = std::byte{static_cast<unsigned char>(sample & 0xFFu)};
		data[static_cast<std::size_t>(i * 2 + 1)] = std::byte{static_cast<unsigned char>((sample >> 8) & 0xFFu)};
	}

	// smpl chunk with 2 loops: forward infinite + alternating finite
	std::vector<std::byte> smpl;
	appendU32(smpl, 0);     // manufacturer
	appendU32(smpl, 0);     // product
	appendU32(smpl, 22675); // sample period ns
	appendU32(smpl, 60);    // midi unity note (C4)
	appendU32(smpl, 0);     // pitch fraction
	appendU32(smpl, 0);     // smpte format
	appendU32(smpl, 0);     // smpte offset
	appendU32(smpl, 2);     // num sample loops
	appendU32(smpl, 0);     // sampler data
	// Loop 0: cue 1, forward, [10, 40] inclusive -> endFrame 41, infinite
	appendU32(smpl, 1);
	appendU32(smpl, 0);
	appendU32(smpl, 10);
	appendU32(smpl, 40);
	appendU32(smpl, 0);
	appendU32(smpl, 0);
	// Loop 1: cue 2, alternating, [20, 50] inclusive -> endFrame 51, playCount 3
	appendU32(smpl, 2);
	appendU32(smpl, 1);
	appendU32(smpl, 20);
	appendU32(smpl, 50);
	appendU32(smpl, 128);
	appendU32(smpl, 3);

	// cue chunk with 2 points
	std::vector<std::byte> cue;
	appendU32(cue, 2);
	// Point 1
	appendU32(cue, 1);
	appendU32(cue, 10);
	appendTag(cue, "data");
	appendU32(cue, 0);
	appendU32(cue, 0);
	appendU32(cue, 10);
	// Point 2
	appendU32(cue, 2);
	appendU32(cue, 20);
	appendTag(cue, "data");
	appendU32(cue, 0);
	appendU32(cue, 0);
	appendU32(cue, 20);

	// LIST/adtl chunk with odd-length labl, note, and ltxt subchunks
	std::vector<std::byte> adtl;
	appendTag(adtl, "adtl");
	{
		std::vector<std::byte> labl;
		appendU32(labl, 1);
		const std::string_view text = "LoopA"; // 5 bytes + NUL = 6 bytes
		for (char c : text) labl.push_back(std::byte{static_cast<unsigned char>(c)});
		labl.push_back(std::byte{0});
		appendChunk(adtl, "labl", labl);
	}
	{
		std::vector<std::byte> note;
		appendU32(note, 2);
		const std::string_view text = "Odd!"; // 4 bytes + NUL = 5 bytes -> tests RIFF padding
		for (char c : text) note.push_back(std::byte{static_cast<unsigned char>(c)});
		note.push_back(std::byte{0});
		appendChunk(adtl, "note", note);
	}
	{
		std::vector<std::byte> ltxt;
		appendU32(ltxt, 1);
		appendU32(ltxt, 31); // sample length
		appendTag(ltxt, "rgn ");
		appendU16(ltxt, 0);
		appendU16(ltxt, 0);
		appendU16(ltxt, 0);
		appendU16(ltxt, 0);
		appendChunk(adtl, "ltxt", ltxt);
	}

	std::vector<std::byte> body;
	appendTag(body, "WAVE");
	appendChunk(body, "fmt ", fmt);
	appendChunk(body, "data", data);
	appendChunk(body, "LIST", adtl); // intentionally before cue to test merge ordering
	appendChunk(body, "cue ", cue);
	appendChunk(body, "smpl", smpl);

	std::vector<std::byte> riff;
	appendTag(riff, "RIFF");
	appendU32(riff, static_cast<std::uint32_t>(body.size()));
	riff.insert(riff.end(), body.begin(), body.end());
	return riff;
}

void verifyParsed(const WaveMetadata& meta)
{
	REQUIRE(meta.hasSmpl);
	REQUIRE(meta.hasCue);
	REQUIRE(meta.samplePeriodNs == 22675);
	REQUIRE(meta.midiUnityNote == 60);

	REQUIRE(meta.loops.size() == 2);
	REQUIRE(meta.loops[0].cuePointId == 1);
	REQUIRE(meta.loops[0].type == WaveLoopType::Forward);
	REQUIRE(meta.loops[0].startFrame == 10);
	REQUIRE(meta.loops[0].endFrame == 41);
	REQUIRE(meta.loops[0].playCount == 0);

	REQUIRE(meta.loops[1].cuePointId == 2);
	REQUIRE(meta.loops[1].type == WaveLoopType::Alternating);
	REQUIRE(meta.loops[1].startFrame == 20);
	REQUIRE(meta.loops[1].endFrame == 51);
	REQUIRE(meta.loops[1].fraction == 128);
	REQUIRE(meta.loops[1].playCount == 3);

	REQUIRE(meta.cues.size() == 2);
	REQUIRE(meta.cues[0].id == 1);
	REQUIRE(meta.cues[0].position == 10);
	REQUIRE(meta.cues[0].sampleOffset == 10);
	REQUIRE(meta.cues[0].sampleLength == 31);
	REQUIRE(meta.cues[0].label == "LoopA");

	REQUIRE(meta.cues[1].id == 2);
	REQUIRE(meta.cues[1].position == 20);
	REQUIRE(meta.cues[1].sampleOffset == 20);
	REQUIRE(meta.cues[1].note == "Odd!");
}

} // namespace

TEST_CASE("parseWaveMetadata reads smpl, cue, and LIST/adtl from bytes and Device", "[euphemy][audio][riff]")
{
	const std::vector<std::byte> wav = buildSyntheticWav();
	verifyParsed(parseWaveMetadata(wav));

	// Device overload skips data and restores stream cursor.
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ, std::vector<std::byte>(wav));
	REQUIRE(dev.seek(17, Elv::Io::SeekOrigin::SET) == 0);
	verifyParsed(parseWaveMetadata(dev));
	REQUIRE(dev.tell() == 17);

	// Parity with Haruka's delegating helper.
	const Hrk::WaveLoopInfo hrk = Hrk::parseWaveLoopInfo(wav);
	REQUIRE(hrk.valid);
	REQUIRE(hrk.loopStart == 10);
	REQUIRE(hrk.loopEnd == 41);
	REQUIRE(hrk.loopCount == 0);
}

TEST_CASE("SoundFile::readWaveMetadata preserves PCM playback and handles malformed input", "[euphemy][audio][riff]")
{
	const std::vector<std::byte> wav = buildSyntheticWav();
	auto dev = Elv::Util::pmr_make_unique<Euph::Io::MemoryDevice>(
		std::pmr::get_default_resource(), Elv::Io::Mode::READ, std::vector<std::byte>(wav));
	SoundFile sf(std::move(dev));
	REQUIRE(sf.getFrameNum().var == 64);

	verifyParsed(sf.readWaveMetadata());

	std::vector<short> samples(64, 0);
	REQUIRE(sf.readf(samples.data(), FrameCount(64)).var == 64);
	REQUIRE(samples[1] == 100);
	REQUIRE(samples[10] == 1000);

	// Truncated/non-RIFF buffers return empty metadata cleanly.
	const std::vector<std::byte> garbage{std::byte{'N'}, std::byte{'O'}, std::byte{'P'}, std::byte{'E'}};
	const WaveMetadata empty = parseWaveMetadata(garbage);
	REQUIRE_FALSE(empty.hasSmpl);
	REQUIRE_FALSE(empty.hasCue);
	REQUIRE(empty.loops.empty());
	REQUIRE(empty.cues.empty());
}
