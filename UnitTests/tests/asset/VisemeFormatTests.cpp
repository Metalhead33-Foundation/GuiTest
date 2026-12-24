/**
 * @file VisemeFormatTests.cpp
 * @brief Checks the lip-sync pair: the `.lvis` record, the `.lvmap` text and the expansion.
 *
 * [`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md) §2.4:
 * `VisemeTrack` + `VisemeMap` -> `expandVisemeTrack` -> an ordinary `ClipRecord` whose `Weights`
 * track the existing sampler already plays. The tests check the record's round trip, the map's
 * text in both directions and its diagnostics, and the weight vector the expansion scatters.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Lotte/Asset/LteClipFormat.hpp>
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
	track.vocabulary = { "sil", "M", "AA" };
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
	closed.weights = { { "mouthClose", 0.6f } };
	map.visemes.push_back(closed);
	return map;
}

/// @brief A morph set with the three named targets the sample map binds.
Lotte::Gfx::MorphTargetSet sampleMorphs()
{
	Lotte::Gfx::MorphTargetSet set;
	set.setVertexCount(2);
	for (const char* name : { "mouthClose", "jawOpen", "mouthStretch" }) {
		Lotte::Gfx::MorphTarget target;
		target.name = name;
		target.positions = { glm::fvec3(0.0f), glm::fvec3(0.0f) };
		REQUIRE(set.addTarget(target, 0.0f));
	}
	return set;
}

} // namespace

TEST_CASE("A viseme track survives the binary round trip", "[viseme][record]")
{
	const VisemeTrack original = sampleTrack();
	Euph::Io::MemoryDevice writer(Elv::Io::Mode::WRITE);
	REQUIRE(writeVisemeTrack(writer, original).ok());
	std::vector<std::byte> bytes;
	writer.yield(bytes);
	REQUIRE(bytes.size() > 16);
	// The first four bytes are the magic, big-endian: 'LVIS'.
	CHECK(bytes[0] == std::byte { 'L' });
	CHECK(bytes[1] == std::byte { 'V' });
	CHECK(bytes[2] == std::byte { 'I' });
	CHECK(bytes[3] == std::byte { 'S' });

	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::move(bytes));
	const VisemeTrackReadResult result = readVisemeTrack(reader);
	REQUIRE(result.ok());
	const VisemeTrack& track = *result.track;
	CHECK(track.name == "line_01");
	CHECK(track.audioAsset == "voice/line_01.wav");
	CHECK(track.duration == Catch::Approx(1.25f));
	CHECK(track.vocabulary == original.vocabulary);
	REQUIRE(track.keys.size() == 3);
	CHECK(track.keys[1].viseme == "AA");
	CHECK(track.keys[1].time == Catch::Approx(0.2f));
	CHECK(track.keys[1].amount == Catch::Approx(0.8f));
	CHECK(track.keys[2].viseme == "M");

	// A foreign stream is refused by name.
	std::vector<std::byte> junk(32, std::byte { 0x5A });
	Euph::Io::MemoryDevice foreign(Elv::Io::Mode::READ, std::move(junk));
	CHECK(readVisemeTrack(foreign).status == RecordStatus::BadMagic);
}

TEST_CASE("A viseme track that breaks its own rules is refused on write", "[viseme][record]")
{
	{
		VisemeTrack track = sampleTrack();
		track.keys[1].amount = 1.5f;
		Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
		CHECK(writeVisemeTrack(device, track).status == RecordStatus::BadLayout);
	}
	{
		VisemeTrack track = sampleTrack();
		track.keys[1].viseme = "unknown";
		Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
		CHECK(writeVisemeTrack(device, track).status == RecordStatus::BadLayout);
	}
	{
		VisemeTrack track = sampleTrack();
		track.keys[0].time = 0.5f;
		track.keys[1].time = 0.25f;
		Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
		CHECK(writeVisemeTrack(device, track).status == RecordStatus::BadLayout);
	}
}

TEST_CASE("An .lvmap parses, writes and parses back", "[viseme]")
{
	const std::string text = "# the face rig's map\n"
							 "face \"face#0\"\n"
							 "viseme \"AA\"\n{\n"
							 "\tjawOpen 0.8;\n"
							 "\tmoutStretch 0.2;\n"
							 "}\n"
							 "viseme \"M\" { mouthClose 0.6; }\n";
	VisemeMap map;
	std::vector<Lotte::Material::ScriptDiagnostic> diagnostics;
	std::istringstream input(text);
	REQUIRE(parseVisemeMap(input, map, &diagnostics));
	CHECK(diagnostics.empty());
	CHECK(map.face == "face#0");
	REQUIRE(map.visemes.size() == 2);
	REQUIRE(map.find("AA") != nullptr);
	REQUIRE(map.find("AA")->weights.size() == 2);
	CHECK(map.find("AA")->weights[0].target == "jawOpen");
	CHECK(map.find("AA")->weights[0].weight == Catch::Approx(0.8f));
	CHECK(map.find("AA")->weights[1].target == "moutStretch");
	CHECK(map.find("M") != nullptr);
	CHECK(map.find("M")->weights.size() == 1);
	CHECK(map.find("sil") == nullptr);

	std::ostringstream written;
	REQUIRE(writeVisemeMap(written, map));
	VisemeMap again;
	std::istringstream reread(written.str());
	REQUIRE(parseVisemeMap(reread, again, &diagnostics));
	CHECK(again.face == map.face);
	REQUIRE(again.visemes.size() == map.visemes.size());
	CHECK(again.visemes[0].weights[0].target == "jawOpen");
	CHECK(again.visemes[0].weights[0].weight == Catch::Approx(0.8f));
	CHECK(again.visemes[1].weights[0].weight == Catch::Approx(0.6f));

	// Malformed text is one diagnostic with a line, not a half-filled map.
	{
		std::istringstream broken("face \"face#0\"\nviseme \"AA\"\n{\n\tjawOpen;\n}\n");
		VisemeMap rejected;
		std::vector<Lotte::Material::ScriptDiagnostic> errors;
		CHECK_FALSE(parseVisemeMap(broken, rejected, &errors));
		REQUIRE(errors.size() == 1);
		CHECK(errors[0].line == 4);
		CHECK(rejected.visemes.empty());
	}
	{
		std::istringstream broken("nonsense \"x\"\n");
		VisemeMap rejected;
		std::vector<Lotte::Material::ScriptDiagnostic> errors;
		CHECK_FALSE(parseVisemeMap(broken, rejected, &errors));
		REQUIRE(errors.size() == 1);
		CHECK(errors[0].message.find("unknown keyword") != std::string::npos);
	}
}

TEST_CASE("expandVisemeTrack scatters the map into a weights clip", "[viseme]")
{
	const Lotte::Gfx::MorphTargetSet morphs = sampleMorphs();
	REQUIRE(morphs.targetCount() == 3);
	const ClipRecord clip = expandVisemeTrack(sampleTrack(), sampleMap(), morphs, "line_01_face");
	REQUIRE(clip.name == "line_01_face");
	CHECK(clip.duration == Catch::Approx(1.25f));
	REQUIRE(clip.tracks.size() == 1);
	const ClipTrack& track = clip.tracks[0];
	CHECK(track.target == "face#0");
	CHECK(track.path == ClipPath::Weights);
	CHECK(track.interpolation == ClipInterpolation::Linear);
	REQUIRE(track.keys.size() == 3);

	// The raw scatter is sil (zeros), "AA" at 0.8 (jawOpen 0.64, mouthStretch 0.16) and "M" at
	// 1.0 (mouthClose 0.6). The expansion gives each shape a `[0.15, 0.70, 0.15]` shoulder in the
	// keys beside it where that raises the weight, and never lowers a key: the shapes keep their
	// full height and the clip still starts and ends at rest.
	REQUIRE(track.keys[0].weights.size() == 3);
	CHECK(track.keys[0].weights[0] == Catch::Approx(0.0f));
	CHECK(track.keys[0].weights[1] == Catch::Approx(0.096f));
	CHECK(track.keys[0].weights[2] == Catch::Approx(0.024f));

	CHECK(track.keys[1].weights[0] == Catch::Approx(0.09f));
	CHECK(track.keys[1].weights[1] == Catch::Approx(0.64f));
	CHECK(track.keys[1].weights[2] == Catch::Approx(0.16f));

	CHECK(track.keys[2].weights[0] == Catch::Approx(0.6f));
	CHECK(track.keys[2].weights[1] == Catch::Approx(0.096f));
	CHECK(track.keys[2].weights[2] == Catch::Approx(0.024f));

	// The expansion's product is an ordinary clip record: it serialises like any other.
	Euph::Io::MemoryDevice writer(Elv::Io::Mode::WRITE);
	REQUIRE(writeClipRecord(writer, clip).ok());
	std::vector<std::byte> bytes;
	writer.yield(bytes);
	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::move(bytes));
	const ClipReadResult reread = readClipRecord(reader);
	REQUIRE(reread.ok());
	REQUIRE(reread.record->tracks.size() == 1);
	REQUIRE(reread.record->tracks[0].keys.size() == 3);
	CHECK(reread.record->tracks[0].keys[1].weights[1] == Catch::Approx(0.64f));

	// No keys or no targets: an empty clip, not a crash.
	VisemeTrack emptyTrack = sampleTrack();
	emptyTrack.keys.clear();
	CHECK(expandVisemeTrack(emptyTrack, sampleMap(), morphs).tracks.empty());
	CHECK(expandVisemeTrack(sampleTrack(), sampleMap(), Lotte::Gfx::MorphTargetSet {})
			  .tracks.empty());
	// The empty name keeps the track's own.
	CHECK(expandVisemeTrack(sampleTrack(), sampleMap(), morphs).name == "line_01");
}
