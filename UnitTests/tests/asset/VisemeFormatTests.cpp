/**
 * @file VisemeFormatTests.cpp
 * @brief Checks the `.lvis` / `.lvmap` drafts: the types exist, and every entry point says so.
 *
 * No layout is frozen for the lip-sync pair ([`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md)
 * §2.4), so the contract these tests hold is the honest one: the record types, the magic, the
 * vocabulary and the map lookup are in the tree, and the reader, the writer, the map parser, the
 * map writer and the expansion report that they are not written rather than returning a silent
 * empty result that would look like a face whose map was read.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Asset;

/// @brief A one-line track: silence, "AA", then a closed "M".
VisemeTrack sampleTrack()
{
	VisemeTrack track;
	track.name = "line_01";
	track.audioAsset = "voice/line_01.wav";
	track.duration = 1.25f;
	track.vocabulary = { "AA", "M", "sil" };
	track.keys.push_back({ 0.0f, "sil", 0.0f });
	track.keys.push_back({ 0.2f, "AA", 0.8f });
	track.keys.push_back({ 0.6f, "M", 1.0f });
	return track;
}

/// @brief A map for the face the track drives.
VisemeMap sampleMap()
{
	VisemeMap map;
	map.face = "face#0";
	VisemeBinding aa;
	aa.viseme = "AA";
	aa.weights = { { "jawOpen", 0.8f }, { "mouthStretch", 0.2f } };
	map.visemes.push_back(aa);
	VisemeBinding closed;
	closed.viseme = "M";
	closed.weights = { { "mouthClose", 1.0f } };
	map.visemes.push_back(closed);
	return map;
}

} // namespace

TEST_CASE("The lip-sync drafts exist with their magics and vocabularies", "[viseme][asset]")
{
	// 'LVIS', four non-palindromic ASCII bytes, the shape BINARY_FORMATS §2 asks of a magic.
	const std::uint32_t expected = (std::uint32_t('L') << 24) | (std::uint32_t('V') << 16)
		| (std::uint32_t('I') << 8) | std::uint32_t('S');
	CHECK(VisemeFileMagic == expected);
	CHECK(VisemeFileMajor == 1);
	CHECK(VisemeVocabularyLimit >= 16);

	const VisemeTrack track = sampleTrack();
	REQUIRE(track.keys.size() == 3);
	CHECK(track.audioAsset == "voice/line_01.wav");
	CHECK(track.duration == Catch::Approx(1.25f));
	CHECK(track.keys[1].viseme == "AA");
	CHECK(track.keys[1].time == Catch::Approx(0.2f));
	CHECK(track.keys[1].amount == Catch::Approx(0.8f));
	CHECK(track.vocabulary.size() == 3);

	const VisemeMap map = sampleMap();
	REQUIRE(map.find("AA") != nullptr);
	REQUIRE(map.find("AA")->weights.size() == 2);
	CHECK(map.find("AA")->weights[0].target == "jawOpen");
	CHECK(map.find("AA")->weights[0].weight == Catch::Approx(0.8f));
	CHECK(map.find("M") != nullptr);
	// A viseme the map does not name is not an error: it resolves to zeros when expanding.
	CHECK(map.find("sil") == nullptr);
}

TEST_CASE("The lip-sync entry points report NotImplemented instead of pretending",
		  "[viseme][asset]")
{
	// A stream that *is* an LVIS header: the reader still says the reader is not written.
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const std::uint8_t header[10] { 'L', 'V', 'I', 'S', 0x00, 0x01, 0x00, 0x00, 0x00, 0x00 };
	device.write(header, 1, sizeof(header));
	std::vector<std::byte> bytes;
	device.yield(bytes);
	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::move(bytes));
	const VisemeTrackReadResult read = readVisemeTrack(reader);
	CHECK(read.status == RecordStatus::NotImplemented);
	CHECK_FALSE(read.ok());
	CHECK_FALSE(read.track.has_value());
	CHECK_FALSE(read.message.empty());

	Euph::Io::MemoryDevice sink(Elv::Io::Mode::WRITE);
	const RecordWriteResult written = writeVisemeTrack(sink, sampleTrack());
	CHECK(written.status == RecordStatus::NotImplemented);
	CHECK_FALSE(written.ok());
	CHECK_FALSE(written.message.empty());

	// The `.lvmap` parser and writer: false with a diagnostic, not an empty map that looks read.
	std::istringstream text("face \"face#0\"\nviseme \"AA\" { jawOpen 0.8; }\n");
	VisemeMap parsed;
	std::vector<Lotte::Material::ScriptDiagnostic> diagnostics;
	CHECK_FALSE(parseVisemeMap(text, parsed, &diagnostics));
	REQUIRE(diagnostics.size() == 1);
	CHECK(diagnostics[0].message.find(".lvmap") != std::string::npos);
	std::ostringstream output;
	CHECK_FALSE(writeVisemeMap(output, sampleMap()));
	CHECK(output.str().empty());

	// The expansion seam returns an empty clip that carries the name it was given.
	const Lotte::Gfx::MorphTargetSet morphs;
	const ClipRecord clip = expandVisemeTrack(sampleTrack(), sampleMap(), morphs, "line_01_face");
	CHECK(clip.name == "line_01_face");
	CHECK(clip.tracks.empty());
	CHECK(clip.duration == Catch::Approx(0.0f));
	const ClipRecord named = expandVisemeTrack(sampleTrack(), sampleMap(), morphs);
	CHECK(named.name == "line_01");
	CHECK(named.tracks.empty());
}
