#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Media/Audio/EuphSoundFile.hpp>
#include <Euphemy/Media/Audio/EuphWaveMetadata.hpp>
#include <Haruka/IO/HrkWaveMetadata.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

using namespace Euph::Media::Audio;

namespace {

using LeMemoryStream = Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice>;

std::vector<std::byte> buildChunk(std::array<char, 4> tag, const std::vector<std::byte>& payload)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream stream(dev);
	stream << tag << static_cast<std::uint32_t>(payload.size())
		   << std::span<const std::byte>(payload.data(), payload.size());
	if ((payload.size() & 1u) != 0) {
		stream << std::uint8_t{0};
	}
	return dev.getBuffer();
}

void writeChunk(LeMemoryStream& stream, std::array<char, 4> tag, const std::vector<std::byte>& payload)
{
	const std::vector<std::byte> chunk = buildChunk(tag, payload);
	stream << std::span<const std::byte>(chunk.data(), chunk.size());
}

std::vector<std::byte> buildSyntheticWav()
{
	// fmt chunk (PCM 16-bit mono 44100 Hz)
	Euph::Io::MemoryDevice fmtDev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream fmt(fmtDev);
	fmt << std::uint16_t{1}     // PCM
		<< std::uint16_t{1}     // channels
		<< std::uint32_t{44100} // sample rate
		<< std::uint32_t{88200} // byte rate
		<< std::uint16_t{2}     // block align
		<< std::uint16_t{16};   // bits per sample

	// data chunk (64 frames = 128 bytes)
	Euph::Io::MemoryDevice dataDev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream data(dataDev);
	for (int i = 0; i < 64; ++i) {
		data << static_cast<std::uint16_t>(i * 100);
	}

	// smpl chunk with 2 loops: forward infinite + alternating finite
	Euph::Io::MemoryDevice smplDev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream smpl(smplDev);
	smpl << std::uint32_t{0}     // manufacturer
		 << std::uint32_t{0}     // product
		 << std::uint32_t{22675} // sample period ns
		 << std::uint32_t{60}    // midi unity note (C4)
		 << std::uint32_t{0}     // pitch fraction
		 << std::uint32_t{0}     // smpte format
		 << std::uint32_t{0}     // smpte offset
		 << std::uint32_t{2}     // num sample loops
		 << std::uint32_t{0}     // sampler data
		 // Loop 0: cue 1, forward, [10, 40] inclusive -> endFrame 41, infinite
		 << std::uint32_t{1} << std::uint32_t{0} << std::uint32_t{10}
		 << std::uint32_t{40} << std::uint32_t{0} << std::uint32_t{0}
		 // Loop 1: cue 2, alternating, [20, 50] inclusive -> endFrame 51, playCount 3
		 << std::uint32_t{2} << std::uint32_t{1} << std::uint32_t{20}
		 << std::uint32_t{50} << std::uint32_t{128} << std::uint32_t{3};

	// cue chunk with 2 points
	Euph::Io::MemoryDevice cueDev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream cue(cueDev);
	cue << std::uint32_t{2}
		// Point 1
		<< std::uint32_t{1} << std::uint32_t{10} << std::array<char, 4>{'d', 'a', 't', 'a'}
		<< std::uint32_t{0} << std::uint32_t{0} << std::uint32_t{10}
		// Point 2
		<< std::uint32_t{2} << std::uint32_t{20} << std::array<char, 4>{'d', 'a', 't', 'a'}
		<< std::uint32_t{0} << std::uint32_t{0} << std::uint32_t{20};

	// LIST/adtl chunk with odd-length labl, note, and ltxt subchunks
	Euph::Io::MemoryDevice adtlDev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream adtl(adtlDev);
	adtl << std::array<char, 4>{'a', 'd', 't', 'l'};
	{
		Euph::Io::MemoryDevice lablDev(Elv::Io::Mode::READ_WRITE);
		LeMemoryStream labl(lablDev);
		const std::string_view text = "LoopA"; // 5 bytes + NUL = 6 bytes
		labl << std::uint32_t{1}
			 << std::as_bytes(std::span<const char>(text.data(), text.size()))
			 << std::uint8_t{0};
		writeChunk(adtl, {'l', 'a', 'b', 'l'}, lablDev.getBuffer());
	}
	{
		Euph::Io::MemoryDevice noteDev(Elv::Io::Mode::READ_WRITE);
		LeMemoryStream note(noteDev);
		const std::string_view text = "Odd!"; // 4 bytes + NUL = 5 bytes -> tests RIFF padding
		note << std::uint32_t{2}
			 << std::as_bytes(std::span<const char>(text.data(), text.size()))
			 << std::uint8_t{0};
		writeChunk(adtl, {'n', 'o', 't', 'e'}, noteDev.getBuffer());
	}
	{
		Euph::Io::MemoryDevice ltxtDev(Elv::Io::Mode::READ_WRITE);
		LeMemoryStream ltxt(ltxtDev);
		ltxt << std::uint32_t{1}
			 << std::uint32_t{31} // sample length
			 << std::array<char, 4>{'r', 'g', 'n', ' '}
			 << std::uint16_t{0} << std::uint16_t{0}
			 << std::uint16_t{0} << std::uint16_t{0};
		writeChunk(adtl, {'l', 't', 'x', 't'}, ltxtDev.getBuffer());
	}

	Euph::Io::MemoryDevice bodyDev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream body(bodyDev);
	body << std::array<char, 4>{'W', 'A', 'V', 'E'};
	writeChunk(body, {'f', 'm', 't', ' '}, fmtDev.getBuffer());
	writeChunk(body, {'d', 'a', 't', 'a'}, dataDev.getBuffer());
	writeChunk(body, {'L', 'I', 'S', 'T'}, adtlDev.getBuffer()); // intentionally before cue
	writeChunk(body, {'c', 'u', 'e', ' '}, cueDev.getBuffer());
	writeChunk(body, {'s', 'm', 'p', 'l'}, smplDev.getBuffer());

	const std::vector<std::byte>& bodyBytes = bodyDev.getBuffer();
	Euph::Io::MemoryDevice riffDev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream riff(riffDev);
	riff << std::array<char, 4>{'R', 'I', 'F', 'F'}
		 << static_cast<std::uint32_t>(bodyBytes.size())
		 << std::span<const std::byte>(bodyBytes.data(), bodyBytes.size());
	return riffDev.getBuffer();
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
