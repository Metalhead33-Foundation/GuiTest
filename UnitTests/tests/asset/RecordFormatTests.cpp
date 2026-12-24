/**
 * @file RecordFormatTests.cpp
 * @brief Checks the four record files: `.lskel`, `.lskin`, `.lmorph` and `.lanim`.
 *
 * The contract is [`docs/BINARY_FORMATS.md`](../../../docs/BINARY_FORMATS.md) §7: a round trip
 * through a memory device and through the zstd proxies, a foreign stream refused by name, every
 * error status, bytes that are deterministic (and, for one record, equal to a hand-written
 * big-endian vector), and - for `.lmorph` - that the reader hands back the same
 * `Gfx::MorphTargetSet` shape the glTF importer builds.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphZstd.hpp>
#include <Lotte/Asset/LteClipFormat.hpp>
#include <Lotte/Asset/LteMorphFormat.hpp>
#include <Lotte/Asset/LteSkeletonFormat.hpp>
#include <Lotte/Asset/LteSkinFormat.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstring>
#include <vector>

namespace {

using namespace Lotte::Asset;

/// @brief Writes something into fresh bytes through @p write.
template <typename Write>
std::vector<std::byte> bytesOf(Write&& write)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	REQUIRE(write(device).ok());
	std::vector<std::byte> bytes;
	device.yield(bytes);
	return bytes;
}

/// @brief A device that reads @p bytes.
Euph::Io::MemoryDevice readerOf(std::vector<std::byte> bytes)
{
	return Euph::Io::MemoryDevice(Elv::Io::Mode::READ, std::move(bytes));
}

/// @brief A tiny two-joint arm with one anchor, the shared skeleton fixture.
SkeletonRecord sampleSkeleton()
{
	SkeletonRecord record;
	record.name = "arm";
	record.rootJoint = 0;
	SkeletonJoint shoulder;
	shoulder.name = "shoulder";
	shoulder.parent = -1;
	shoulder.restTranslation = glm::vec3(0.0f, 1.0f, 0.0f);
	record.joints.push_back(shoulder);
	SkeletonJoint elbow;
	elbow.name = "elbow";
	elbow.parent = 0;
	elbow.restTranslation = glm::vec3(0.0f, 0.0f, -0.5f);
	record.joints.push_back(elbow);
	SkeletonAnchor hand;
	hand.name = "hand";
	hand.joint = 1;
	hand.position = glm::vec3(0.0f, 0.0f, -0.25f);
	record.anchors.push_back(hand);
	return record;
}

/// @brief A skin over the two-joint arm, with one real bind matrix.
SkinRecord sampleSkin()
{
	SkinRecord record;
	record.name = "armSkin";
	record.skeleton = "arm";
	record.joints = { "shoulder", "elbow" };
	record.inverseBindMatrices = {
		glm::mat4(1.0f),
		glm::inverse(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, -0.5f)))
	};
	return record;
}

/// @brief A two-target morph set with names, ranges and a position+normal target.
MorphRecord sampleMorph()
{
	MorphRecord record;
	record.name = "face#0";
	record.meshName = "face";
	record.baseHash = 0x1234ABCDu;
	record.set.setVertexCount(2);
	Lotte::Gfx::MorphTarget jaw;
	jaw.name = "jawOpen";
	jaw.positions = { glm::fvec3(0.0f, -0.25f, 0.0f), glm::fvec3(0.0f, -0.5f, 0.0f) };
	jaw.normals = { glm::fvec3(0.0f, 0.0f, 1.0f), glm::fvec3(0.0f, 0.0f, 1.0f) };
	record.set.addTarget(jaw, 0.25f);
	Lotte::Gfx::MorphTarget smile;
	smile.name = "smile";
	smile.minWeight = -1.0f;
	smile.maxWeight = 2.0f;
	smile.positions = { glm::fvec3(0.1f, 0.0f, 0.0f), glm::fvec3(-0.1f, 0.0f, 0.0f) };
	record.set.addTarget(smile, -0.5f);
	return record;
}

/// @brief A clip with a translation track, a weight track and one notify.
ClipRecord sampleClip()
{
	ClipRecord record;
	record.name = "wave";
	record.duration = 1.0f;
	ClipTrack translation;
	translation.target = "shoulder";
	translation.path = ClipPath::Translation;
	translation.interpolation = ClipInterpolation::Linear;
	ClipKey first;
	first.time = 0.0f;
	first.value = { 0.0f, 1.0f, 0.0f, 0.0f };
	ClipKey second;
	second.time = 1.0f;
	second.value = { 0.0f, 2.0f, 0.0f, 0.0f };
	translation.keys = { first, second };
	record.tracks.push_back(translation);
	ClipTrack weights;
	weights.target = "face#0";
	weights.path = ClipPath::Weights;
	weights.interpolation = ClipInterpolation::Step;
	ClipKey open;
	open.time = 0.5f;
	open.weights = { 0.75f, 0.25f };
	weights.keys = { open };
	record.tracks.push_back(weights);
	record.notifies.push_back({ "footstep", 0.5f });
	return record;
}

} // namespace

TEST_CASE("A skeleton survives the binary round trip", "[record][skeleton]")
{
	const SkeletonRecord original = sampleSkeleton();
	const std::vector<std::byte> bytes
		= bytesOf([&](Elv::Io::Device& d) { return writeSkeletonRecord(d, original); });
	Euph::Io::MemoryDevice reader = readerOf(bytes);
	const SkeletonReadResult result = readSkeletonRecord(reader);
	REQUIRE(result.ok());
	const SkeletonRecord& record = *result.record;
	CHECK(record.name == "arm");
	CHECK(record.rootJoint == 0);
	REQUIRE(record.joints.size() == 2);
	CHECK(record.joints[1].name == "elbow");
	CHECK(record.joints[1].parent == 0);
	CHECK(record.joints[0].restTranslation.y == Catch::Approx(1.0f));
	CHECK(record.joints[1].restTranslation.z == Catch::Approx(-0.5f));
	CHECK(record.joints[0].restRotation.w == Catch::Approx(1.0f));
	REQUIRE(record.anchors.size() == 1);
	CHECK(record.anchors[0].joint == 1);
	CHECK(record.findJoint("elbow") == 1);
	CHECK(record.findJoint("missing") == -1);
	REQUIRE(record.findAnchor("hand") != nullptr);
	CHECK(record.findAnchor("hand")->position.z == Catch::Approx(-0.25f));
}

TEST_CASE("The skeleton's bytes are big-endian, positional and deterministic", "[record][skeleton]")
{
	// A one-joint skeleton whose bytes are also written out by hand: the golden vector pins the
	// field order, the big-endian words and the string form at once.
	SkeletonRecord record;
	record.name = "s";
	SkeletonJoint joint;
	joint.name = "j";
	joint.restTranslation = glm::vec3(1.0f, 0.0f, 0.0f);
	record.joints.push_back(joint);

	const std::vector<std::byte> written
		= bytesOf([&](Elv::Io::Device& d) { return writeSkeletonRecord(d, record); });
	const std::vector<std::uint8_t> expected {
		0x4C, 0x53, 0x4B, 0x4C,                         // 'LSKL'
		0x00, 0x01, 0x00, 0x00, 0x00, 0x00,             // major 1, minor 0, flags 0
		0x00, 0x00, 0x00, 0x02, 's', 0x00,              // "s"
		0xFF, 0xFF, 0xFF, 0xFF,                         // rootJoint -1
		0x00, 0x00, 0x00, 0x01,                         // jointCount
		0x00, 0x00, 0x00, 0x02, 'j', 0x00,              // "j"
		0xFF, 0xFF, 0xFF, 0xFF,                         // parent -1
		0x3F, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // restT (1,0,0)
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // restR (0,0,0,1)
		0x3F, 0x80, 0x00, 0x00,                         // restR w = 1 (the rest of restR is zero)
		0x3F, 0x80, 0x00, 0x00, 0x3F, 0x80, 0x00, 0x00, 0x3F, 0x80, 0x00, 0x00, // restS (1,1,1)
		0x00, 0x00, 0x00, 0x00,                         // anchorCount
	};
	REQUIRE(written.size() == expected.size());
	for (std::size_t index = 0; index < expected.size(); ++index) {
		INFO("byte " << index);
		CHECK(written[index] == static_cast<std::byte>(expected[index]));
	}
	// Two writes are byte-identical: nothing in the record is host- or time-dependent.
	const std::vector<std::byte> again
		= bytesOf([&](Elv::Io::Device& d) { return writeSkeletonRecord(d, record); });
	CHECK(written == again);
}

TEST_CASE("A record header refuses a foreign magic, another major and a flags word", "[record]")
{
	const SkeletonRecord record = sampleSkeleton();
	const std::vector<std::byte> bytes
		= bytesOf([&](Elv::Io::Device& d) { return writeSkeletonRecord(d, record); });

	{
		std::vector<std::byte> foreign = bytes;
		foreign[0] = std::byte { 'X' };
		Euph::Io::MemoryDevice reader = readerOf(std::move(foreign));
		const SkeletonReadResult result = readSkeletonRecord(reader);
		CHECK(result.status == RecordStatus::BadMagic);
		CHECK_FALSE(result.ok());
	}
	{
		std::vector<std::byte> newer = bytes;
		newer[5] = std::byte { 2 };
		Euph::Io::MemoryDevice reader = readerOf(std::move(newer));
		CHECK(readSkeletonRecord(reader).status == RecordStatus::BadVersion);
	}
	{
		std::vector<std::byte> flagged = bytes;
		flagged[9] = std::byte { 1 };
		Euph::Io::MemoryDevice reader = readerOf(std::move(flagged));
		CHECK(readSkeletonRecord(reader).status == RecordStatus::BadFlags);
	}
	{
		// A newer minor is read as far as this reader's fields go: appended bytes are ignored.
		std::vector<std::byte> extended = bytes;
		extended[7] = std::byte { 1 };
		extended.push_back(std::byte { 0x7F });
		Euph::Io::MemoryDevice reader = readerOf(std::move(extended));
		const SkeletonReadResult result = readSkeletonRecord(reader);
		REQUIRE(result.ok());
		CHECK(result.record->joints.size() == 2);
	}
	{
		std::vector<std::byte> cut = bytes;
		cut.resize(16); // inside the name string
		Euph::Io::MemoryDevice reader = readerOf(std::move(cut));
		CHECK(readSkeletonRecord(reader).status == RecordStatus::Truncated);
	}
	{
		Euph::Io::MemoryDevice reader = readerOf({});
		CHECK(readSkeletonRecord(reader).status == RecordStatus::Truncated);
	}
}

TEST_CASE("A skeleton whose parent follows its child is refused", "[record][skeleton]")
{
	SkeletonRecord record = sampleSkeleton();
	record.joints[0].parent = 1;
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const RecordWriteResult result = writeSkeletonRecord(device, record);
	CHECK(result.status == RecordStatus::BadLayout);
	CHECK(result.message.find("precede") != std::string::npos);
}


TEST_CASE("A skin survives the binary round trip with 3x4 affine inverse binds", "[record][skin]")
{
	const SkinRecord original = sampleSkin();
	// The affine helper writes rows: row 1, column 3 of translate(0, 1, -0.5)'s inverse is the
	// y shift, which is -1.
	float affine[SkinAffineFloats] {};
	affineFromMatrix(original.inverseBindMatrices[1], affine);
	CHECK(affine[3] == Catch::Approx(0.0f));
	CHECK(affine[7] == Catch::Approx(-1.0f));
	CHECK(affine[11] == Catch::Approx(0.5f));
	const glm::mat4 rebuilt = matrixFromAffine(affine);
	for (glm::length_t column = 0; column < 4; ++column) {
		for (glm::length_t row = 0; row < 4; ++row) {
			CHECK(rebuilt[column][row]
				== Catch::Approx(original.inverseBindMatrices[1][column][row]));
		}
	}

	const std::vector<std::byte> bytes
		= bytesOf([&](Elv::Io::Device& d) { return writeSkinRecord(d, original); });
	Euph::Io::MemoryDevice reader = readerOf(bytes);
	const SkinReadResult result = readSkinRecord(reader);
	REQUIRE(result.ok());
	const SkinRecord& record = *result.record;
	CHECK(record.name == "armSkin");
	CHECK(record.skeleton == "arm");
	CHECK(record.joints == original.joints);
	CHECK(record.findJoint("elbow") == 1);
	REQUIRE(record.inverseBindMatrices.size() == 2);
	CHECK(record.inverseBind(1)[3].y == Catch::Approx(-1.0f));
	CHECK(record.inverseBind(5)[3].y == Catch::Approx(0.0f)); // past the array: identity

	// An empty bind list is legal and means identity for every joint (glTF's rule).
	SkinRecord identityOnly = sampleSkin();
	identityOnly.inverseBindMatrices.clear();
	const std::vector<std::byte> identityBytes
		= bytesOf([&](Elv::Io::Device& d) { return writeSkinRecord(d, identityOnly); });
	Euph::Io::MemoryDevice identityReader = readerOf(identityBytes);
	const SkinReadResult identityResult = readSkinRecord(identityReader);
	REQUIRE(identityResult.ok());
	CHECK(identityResult.record->inverseBindMatrices.empty());
	CHECK(identityResult.record->inverseBind(0) == glm::mat4(1.0f));
}

TEST_CASE("A skin over the joint channel's budget is refused", "[record][skin]")
{
	SkinRecord record = sampleSkin();
	record.joints.resize(SkinJointLimit + 1, "joint");
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	CHECK(writeSkinRecord(device, record).status == RecordStatus::BadLayout);

	// A matrix that is not affine cannot be written as 3x4.
	SkinRecord projected = sampleSkin();
	projected.inverseBindMatrices[0][3][3] = 2.0f;
	Euph::Io::MemoryDevice other(Elv::Io::Mode::WRITE);
	CHECK(writeSkinRecord(other, projected).status == RecordStatus::BadLayout);
}

TEST_CASE("A morph record round-trips into the MorphTargetSet the importer builds",
		  "[record][morph]")
{
	const MorphRecord original = sampleMorph();
	// The record's weight range is the set's: a negative weight survives.
	CHECK(original.set.weight(0) == Catch::Approx(0.25f));
	CHECK(original.set.weight(1) == Catch::Approx(-0.5f));

	const std::vector<std::byte> bytes
		= bytesOf([&](Elv::Io::Device& d) { return writeMorphRecord(d, original); });
	Euph::Io::MemoryDevice reader = readerOf(bytes);
	const MorphReadResult result = readMorphRecord(reader);
	REQUIRE(result.ok());
	const MorphRecord& record = *result.record;
	CHECK(record.name == "face#0");
	CHECK(record.meshName == "face");
	CHECK(record.baseHash == original.baseHash);
	CHECK(record.set.vertexCount() == 2);
	REQUIRE(record.set.targetCount() == 2);
	CHECK(record.set.targets()[0].name == "jawOpen");
	CHECK(record.set.targets()[1].name == "smile");
	CHECK(record.set.targets()[1].minWeight == Catch::Approx(-1.0f));
	CHECK(record.set.targets()[1].maxWeight == Catch::Approx(2.0f));
	CHECK(record.set.weight(0) == Catch::Approx(0.25f));
	CHECK(record.set.weight(1) == Catch::Approx(-0.5f));
	CHECK(record.set.targets()[0].positions[1].y == Catch::Approx(-0.5f));
	CHECK(record.set.targets()[0].normals[0].z == Catch::Approx(1.0f));
	CHECK(record.set.targets()[1].normals.empty());
	CHECK(record.set.displacement(0).x == Catch::Approx(-0.05f));

	// The set's clamp follows each target's range, not `[0, 1]`.
	Lotte::Gfx::MorphTargetSet clamped = record.set;
	clamped.setWeight(1, -5.0f);
	CHECK(clamped.weight(1) == Catch::Approx(-1.0f));
	clamped.setWeight(1, 9.0f);
	CHECK(clamped.weight(1) == Catch::Approx(2.0f));
}

TEST_CASE("A morph record with an unnamed target is refused", "[record][morph]")
{
	MorphRecord record = sampleMorph();
	record.set = Lotte::Gfx::MorphTargetSet {};
	record.set.setVertexCount(2);
	Lotte::Gfx::MorphTarget unnamed;
	unnamed.positions = { glm::fvec3(0.0f), glm::fvec3(0.0f) };
	record.set.addTarget(unnamed, 0.0f);
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const RecordWriteResult result = writeMorphRecord(device, record);
	CHECK(result.status == RecordStatus::BadLayout);
	CHECK(result.message.find("name") != std::string::npos);
}

TEST_CASE("The morph base hash follows the positions, not their storage", "[record][morph]")
{
	const std::vector<glm::vec3> positions { glm::vec3(0.0f, 0.0f, 0.0f),
											 glm::vec3(1.0f, 0.0f, 0.0f) };
	const std::uint32_t hash = morphBaseHash(std::span<const glm::vec3>(positions));
	CHECK(hash != 0);
	CHECK(morphBaseHash(std::span<const glm::vec3>(positions)) == hash);
	const std::vector<glm::vec3> reordered { positions[1], positions[0] };
	CHECK(morphBaseHash(std::span<const glm::vec3>(reordered)) != hash);
}

TEST_CASE("A morph record whose payload no file could hold is refused before reading it",
		  "[record][morph]")
{
	// A record as small as a header and 16 target headers, but claiming 2^20 vertices with all
	// three channels per target: 16 * 2^20 * 3 * 4 * 3 bytes, over the 512 MiB payload ceiling.
	// The reader must refuse the count before it allocates a single delta.
	std::vector<std::byte> bytes;
	const auto put8 = [&bytes](std::uint8_t value) { bytes.push_back(std::byte { value }); };
	const auto put32 = [&bytes, &put8](std::uint32_t value) {
		put8(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
		put8(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
		put8(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
		put8(static_cast<std::uint8_t>(value & 0xFFu));
	};
	const auto putString = [&put8, &put32](const char* text) {
		const std::size_t length = std::strlen(text);
		put32(static_cast<std::uint32_t>(length + 1));
		for (std::size_t index = 0; index < length; ++index)
			put8(static_cast<std::uint8_t>(text[index]));
		put8(0);
	};
	put8('L');
	put8('M');
	put8('R');
	put8('F');
	put8(0);
	put8(1); // major 1
	put8(0);
	put8(0); // minor 0
	put8(0);
	put8(0); // flags
	putString("record");
	putString("mesh");
	put32(1u << 20); // baseVertexCount
	put32(0);        // baseHash
	put32(16);       // targetCount
	for (int target = 0; target < 16; ++target) {
		putString("t");
		put32(0); // default weight 0.0f
		put32(0); // minWeight 0.0f
		put32(0x3F800000u); // maxWeight 1.0f
		put8(7);   // position | normal | tangent
	}
	Euph::Io::MemoryDevice reader = readerOf(std::move(bytes));
	const MorphReadResult result = readMorphRecord(reader);
	CHECK(result.status == RecordStatus::BadLayout);
	CHECK_FALSE(result.ok());
	CHECK(result.message.find("payload") != std::string::npos);
}


TEST_CASE("A clip survives the binary round trip with named targets and notifies", "[record][clip]")
{
	const ClipRecord original = sampleClip();
	const std::vector<std::byte> bytes
		= bytesOf([&](Elv::Io::Device& d) { return writeClipRecord(d, original); });
	Euph::Io::MemoryDevice reader = readerOf(bytes);
	const ClipReadResult result = readClipRecord(reader);
	REQUIRE(result.ok());
	const ClipRecord& record = *result.record;
	CHECK(record.name == "wave");
	CHECK(record.duration == Catch::Approx(1.0f));
	REQUIRE(record.tracks.size() == 2);
	CHECK(record.tracks[0].target == "shoulder");
	CHECK(record.tracks[0].path == ClipPath::Translation);
	CHECK(record.tracks[0].interpolation == ClipInterpolation::Linear);
	REQUIRE(record.tracks[0].keys.size() == 2);
	CHECK(record.tracks[0].keys[1].time == Catch::Approx(1.0f));
	CHECK(record.tracks[0].keys[1].value[1] == Catch::Approx(2.0f));
	CHECK(record.tracks[1].target == "face#0");
	CHECK(record.tracks[1].path == ClipPath::Weights);
	CHECK(record.tracks[1].interpolation == ClipInterpolation::Step);
	REQUIRE(record.tracks[1].keys.size() == 1);
	REQUIRE(record.tracks[1].keys[0].weights.size() == 2);
	CHECK(record.tracks[1].keys[0].weights[0] == Catch::Approx(0.75f));
	REQUIRE(record.notifies.size() == 1);
	CHECK(record.notifies[0].name == "footstep");
	CHECK(record.notifies[0].normalisedTime == Catch::Approx(0.5f));
}

TEST_CASE("A clip with descending keys or a notify outside [0, 1] is refused", "[record][clip]")
{
	{
		ClipRecord record = sampleClip();
		record.tracks[0].keys[0].time = 0.5f;
		record.tracks[0].keys[1].time = 0.25f;
		Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
		CHECK(writeClipRecord(device, record).status == RecordStatus::BadLayout);
	}
	{
		ClipRecord record = sampleClip();
		record.notifies[0].normalisedTime = 1.5f;
		Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
		CHECK(writeClipRecord(device, record).status == RecordStatus::BadLayout);
	}
	{
		// A scalar track cannot carry a weight vector, and a weights track needs one.
		ClipRecord record = sampleClip();
		record.tracks[0].keys[0].weights = { 1.0f, 0.0f };
		Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
		CHECK(writeClipRecord(device, record).status == RecordStatus::BadLayout);
	}
}

TEST_CASE("A clip's rotation track keeps four components and its target table interned",
		  "[record][clip]")
{
	ClipRecord record;
	record.name = "turn";
	ClipTrack rotation;
	rotation.target = "shoulder";
	rotation.path = ClipPath::Rotation;
	rotation.interpolation = ClipInterpolation::Step;
	ClipKey key;
	key.time = 0.0f;
	key.value = { 0.0f, 0.0f, 0.70710678f, 0.70710678f };
	rotation.keys = { key };
	record.tracks.push_back(rotation);
	// A second track on the same joint: the target table holds the name once.
	ClipTrack scale;
	scale.target = "shoulder";
	scale.path = ClipPath::Scale;
	scale.keys = { ClipKey {} };
	scale.keys[0].value = { 1.0f, 2.0f, 3.0f, 0.0f };
	record.tracks.push_back(scale);

	const std::vector<std::byte> bytes
		= bytesOf([&](Elv::Io::Device& d) { return writeClipRecord(d, record); });
	Euph::Io::MemoryDevice reader = readerOf(bytes);
	const ClipReadResult result = readClipRecord(reader);
	REQUIRE(result.ok());
	CHECK(result.record->tracks.size() == 2);
	CHECK(result.record->tracks[0].keys[0].value[2] == Catch::Approx(0.70710678f));
	CHECK(result.record->tracks[1].keys[0].value[1] == Catch::Approx(2.0f));
	CHECK(clipPathComponents(ClipPath::Rotation) == 4u);
	CHECK(clipPathComponents(ClipPath::Weights) == 0u);
}

TEST_CASE("The record formats compose with the zstd device proxies", "[record]")
{
	const SkeletonRecord original = sampleSkeleton();
	const std::vector<std::byte> plain
		= bytesOf([&](Elv::Io::Device& d) { return writeSkeletonRecord(d, original); });

	std::vector<std::byte> packed;
	{
		Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
		{
			Euph::Io::ZstdCompressor compressor(&device);
			REQUIRE(writeSkeletonRecord(compressor, original).ok());
		}
		device.yield(packed);
	}
	CHECK(packed.size() < plain.size());
	CHECK(packed[0] != std::byte { 'L' }); // a zstd frame, not the magic

	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::move(packed));
	Euph::Io::ZstdDecompressor decompressor(&reader);
	const SkeletonReadResult result = readSkeletonRecord(decompressor);
	REQUIRE(result.ok());
	CHECK(result.record->joints.size() == original.joints.size());
	CHECK(result.record->name == "arm");
}
