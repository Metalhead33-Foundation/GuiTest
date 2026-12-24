#include <Lotte/Asset/LteMorphFormat.hpp>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace Lotte {
namespace Asset {

namespace {

/// @brief The `channels` byte of one target: which delta arrays it carries.
std::uint8_t targetChannels(const Gfx::MorphTarget& target) noexcept
{
	return static_cast<std::uint8_t>((target.positions.empty() ? 0u : MorphChannelPosition)
		| (target.normals.empty() ? 0u : MorphChannelNormal)
		| (target.tangents.empty() ? 0u : MorphChannelTangent));
}

/// @brief Whether every delta in an array is finite.
bool finiteDeltas(const std::vector<glm::fvec3>& deltas) noexcept
{
	for (const glm::fvec3& delta : deltas) {
		if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z))
			return false;
	}
	return true;
}

/// @brief Bytes one target's delta arrays occupy on the wire.
/// @param vertexCount Base vertices.
/// @param channels Number of set channel bits (1..3).
/// @return `vertexCount * 3 * 4 * channels`.
std::uint64_t deltaPayloadBytes(std::uint32_t vertexCount, unsigned channels) noexcept
{
	return std::uint64_t(vertexCount) * 3u * 4u * channels;
}

/// @brief Bytes all the delta arrays of @p record occupy on the wire.
/// @param record Record to measure.
/// @return The sum over the targets; the writer refuses what @ref RecordPayloadLimit exceeds
///         and the reader checks the same bound before reading.
std::uint64_t morphPayloadBytes(const MorphRecord& record) noexcept
{
	std::uint64_t total = 0;
	for (const Gfx::MorphTarget& target : record.set.targets()) {
		const unsigned channels = (target.positions.empty() ? 0u : 1u)
			+ (target.normals.empty() ? 0u : 1u) + (target.tangents.empty() ? 0u : 1u);
		total += deltaPayloadBytes(record.set.vertexCount(), channels);
	}
	return total;
}

/// @brief The record's own consistency rules; the reader and the writer share them.
/// @return An empty string when the record is valid, otherwise the first violation.
std::string invalidReason(const MorphRecord& record)
{
	if (record.name.empty())
		return "the morph record has no name";
	if (record.meshName.empty())
		return "the morph record names no mesh";
	const Gfx::MorphTargetSet& set = record.set;
	if (set.vertexCount() > MorphVertexLimit)
		return "the morph target moves more base vertices than the record allows";
	if (set.targetCount() > MorphTargetLimit)
		return "the record lists more targets than the record allows";
	if (set.targetCount() != 0 && set.vertexCount() == 0)
		return "the record has targets but no base vertex count";
	if (morphPayloadBytes(record) > RecordPayloadLimit)
		return "the record's delta payload exceeds the payload limit";
	std::unordered_set<std::string> names;
	names.reserve(set.targetCount());
	for (const Gfx::MorphTarget& target : set.targets()) {
		if (target.name.empty())
			return "a morph target has no name";
		if (!names.insert(target.name).second)
			return "two morph targets share the name '" + target.name + "'";
		if (!std::isfinite(target.minWeight) || !std::isfinite(target.maxWeight)
			|| target.minWeight > target.maxWeight)
			return "the weight range of '" + target.name + "' is empty or not finite";
		const auto valid = [&set](const std::vector<glm::fvec3>& deltas) {
			return deltas.empty() || deltas.size() == set.vertexCount();
		};
		if (!valid(target.positions) || !valid(target.normals) || !valid(target.tangents))
			return "the deltas of '" + target.name + "' do not match the base vertex count";
		if (!finiteDeltas(target.positions) || !finiteDeltas(target.normals)
			|| !finiteDeltas(target.tangents))
			return "the deltas of '" + target.name + "' are not finite";
	}
	return {};
}

/// @brief Writes one dense delta array, `vertexCount` vectors of three floats.
void writeDeltas(RecordStream& stream, const std::vector<glm::fvec3>& deltas)
{
	for (const glm::fvec3& delta : deltas)
		stream << delta.x << delta.y << delta.z;
}

/// @brief Reads one dense delta array.
void readDeltas(RecordStream& stream, std::uint32_t vertexCount, std::vector<glm::fvec3>& deltas)
{
	deltas.resize(vertexCount);
	for (glm::fvec3& delta : deltas) {
		float x = 0.0f, y = 0.0f, z = 0.0f;
		stream >> x >> y >> z;
		delta = glm::fvec3(x, y, z);
	}
}

} // namespace

std::uint32_t morphBaseHash(std::span<const glm::vec3> positions) noexcept
{
	std::uint32_t hash = 2166136261u;
	const auto feed = [&hash](float value) {
		std::uint32_t bits = 0;
		std::memcpy(&bits, &value, sizeof(bits));
		for (int shift = 24; shift >= 0; shift -= 8) {
			hash ^= (bits >> shift) & 0xFFu;
			hash *= 16777619u;
		}
	};
	for (const glm::vec3& position : positions) {
		feed(position.x);
		feed(position.y);
		feed(position.z);
	}
	return hash;
}

std::uint32_t morphBaseHash(const Gfx::MeshData& mesh) noexcept
{
	std::vector<glm::vec3> positions(mesh.vertexCount());
	float scratch[4] {};
	for (std::uint32_t vertex = 0; vertex < mesh.vertexCount(); ++vertex) {
		const std::size_t count = mesh.vertexChannel(vertex, Gfx::VertexChannel::Position,
													 std::span<float>(scratch, 4));
		if (count == 3)
			positions[vertex] = glm::vec3(scratch[0], scratch[1], scratch[2]);
	}
	return morphBaseHash(positions);
}

RecordWriteResult writeMorphRecord(Elv::Io::Device& device, const MorphRecord& record)
{
	RecordWriteResult result;
	if (!device.isValid()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device is not open";
		return result;
	}
	if (std::string reason = invalidReason(record); !reason.empty()) {
		result.status = RecordStatus::BadLayout;
		result.message = std::move(reason);
		return result;
	}
	const Gfx::MorphTargetSet& set = record.set;
	const std::span<const float> weights = set.weights();
	RecordStream stream(device);
	writeRecordHeader(stream, MorphFileMagic, MorphFileMajor, MorphFileMinor);
	writeRecordString(stream, record.name);
	writeRecordString(stream, record.meshName);
	stream << set.vertexCount() << record.baseHash;
	stream << set.targetCount();
	for (std::uint32_t index = 0; index < set.targetCount(); ++index) {
		const Gfx::MorphTarget& target = set.targets()[index];
		writeRecordString(stream, target.name);
		stream << weights[index] << target.minWeight << target.maxWeight;
		stream << targetChannels(target);
	}
	for (const Gfx::MorphTarget& target : set.targets()) {
		if (!target.positions.empty())
			writeDeltas(stream, target.positions);
		if (!target.normals.empty())
			writeDeltas(stream, target.normals);
		if (!target.tangents.empty())
			writeDeltas(stream, target.tangents);
	}
	if (!device.flush()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

MorphReadResult readMorphRecord(Elv::Io::Device& device)
{
	MorphReadResult result;
	const auto fail = [&result](RecordStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		result.record.reset();
		return result;
	};
	if (!device.isValid())
		return fail(RecordStatus::DeviceError, "the device is not open");

	RecordStream stream(device);
	RecordHeader header;
	std::string message;
	if (const RecordStatus status = readRecordHeader(stream, MorphFileMagic, MorphFileMajor, header,
													 message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	MorphRecord record;
	if (const RecordStatus status = readRecordString(stream, record.name, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	if (const RecordStatus status = readRecordString(stream, record.meshName, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	std::uint32_t baseVertexCount = 0;
	stream >> baseVertexCount >> record.baseHash;
	if (baseVertexCount > MorphVertexLimit)
		return fail(RecordStatus::BadLayout,
					"the record moves more base vertices than a record allows");

	std::uint32_t targetCount = 0;
	if (const RecordStatus status = readRecordCount(stream, targetCount, MorphTargetLimit, 4u,
													"targets", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	struct TargetHeader {
		std::string name;
		float defaultWeight = 0.0f;
		float minWeight = 0.0f;
		float maxWeight = 1.0f;
		std::uint8_t channels = 0;
	};
	std::vector<TargetHeader> headers(targetCount);
	std::uint64_t payloadBytes = 0;
	for (TargetHeader& targetHeader : headers) {
		if (const RecordStatus status = readRecordString(stream, targetHeader.name, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		stream >> targetHeader.defaultWeight >> targetHeader.minWeight >> targetHeader.maxWeight;
		stream >> targetHeader.channels;
		if ((targetHeader.channels & static_cast<std::uint8_t>(~7u)) != 0)
			return fail(RecordStatus::BadLayout,
						"a morph target sets a channel bit this record does not define");
		const unsigned channels = (targetHeader.channels & MorphChannelPosition ? 1u : 0u)
			+ (targetHeader.channels & MorphChannelNormal ? 1u : 0u)
			+ (targetHeader.channels & MorphChannelTangent ? 1u : 0u);
		payloadBytes += deltaPayloadBytes(baseVertexCount, channels);
	}
	if (payloadBytes > RecordPayloadLimit)
		return fail(RecordStatus::BadLayout, "the record's delta payload is implausibly large");

	record.set.setVertexCount(baseVertexCount);
	for (std::uint32_t index = 0; index < targetCount; ++index) {
		const TargetHeader& targetHeader = headers[index];
		Gfx::MorphTarget target;
		target.name = targetHeader.name;
		target.minWeight = targetHeader.minWeight;
		target.maxWeight = targetHeader.maxWeight;
		if ((targetHeader.channels & MorphChannelPosition) != 0)
			readDeltas(stream, baseVertexCount, target.positions);
		if ((targetHeader.channels & MorphChannelNormal) != 0)
			readDeltas(stream, baseVertexCount, target.normals);
		if ((targetHeader.channels & MorphChannelTangent) != 0)
			readDeltas(stream, baseVertexCount, target.tangents);
		if (!record.set.addTarget(std::move(target), targetHeader.defaultWeight))
			return fail(RecordStatus::BadLayout,
						"a morph target contradicts its own vertex count or weight range");
	}

	if (std::string reason = invalidReason(record); !reason.empty())
		return fail(RecordStatus::BadLayout, std::move(reason));
	result.record = std::move(record);
	return result;
}

} // namespace Asset
} // namespace Lotte
