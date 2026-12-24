#include <Lotte/Asset/LteSkeletonFormat.hpp>
#include <cmath>
#include <unordered_set>

namespace Lotte {
namespace Asset {

namespace {

/// @brief Whether every component of a vector is finite.
bool finite3(const glm::vec3& value) noexcept
{
	return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

/// @brief Whether every component of a quaternion is finite.
bool finite4(const glm::quat& value) noexcept
{
	return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z)
		&& std::isfinite(value.w);
}

/**
 * @brief The record's own consistency rules; the reader and the writer share them.
 * @param record Record to check.
 * @return An empty string when the record is valid, otherwise the first violation.
 */
std::string invalidReason(const SkeletonRecord& record)
{
	if (record.name.empty())
		return "the skeleton has no name";
	if (record.joints.size() > SkeletonJointLimit)
		return "the skeleton lists more joints than the record allows";
	if (record.anchors.size() > SkeletonAnchorLimit)
		return "the skeleton lists more anchors than the record allows";
	if (record.rootJoint < -1
		|| (record.rootJoint >= 0
			&& static_cast<std::size_t>(record.rootJoint) >= record.joints.size()))
		return "the root joint is out of range";
	std::unordered_set<std::string> jointNames;
	jointNames.reserve(record.joints.size());
	for (std::size_t index = 0; index < record.joints.size(); ++index) {
		const SkeletonJoint& joint = record.joints[index];
		if (joint.name.empty())
			return "a joint has no name";
		if (!jointNames.insert(joint.name).second)
			return "two joints share the name '" + joint.name + "'";
		if (joint.parent < -1
			|| (joint.parent >= 0 && static_cast<std::size_t>(joint.parent) >= index))
			return "the parent of '" + joint.name + "' does not precede it";
		if (!finite3(joint.restTranslation) || !finite4(joint.restRotation)
			|| !finite3(joint.restScale))
			return "the rest pose of '" + joint.name + "' is not finite";
	}
	std::unordered_set<std::string> anchorNames;
	anchorNames.reserve(record.anchors.size());
	for (const SkeletonAnchor& anchor : record.anchors) {
		if (anchor.name.empty())
			return "an anchor has no name";
		if (!anchorNames.insert(anchor.name).second)
			return "two anchors share the name '" + anchor.name + "'";
		if (anchor.joint < -1
			|| (anchor.joint >= 0
				&& static_cast<std::size_t>(anchor.joint) >= record.joints.size()))
			return "anchor '" + anchor.name + "' names a joint that does not exist";
		if (!finite3(anchor.position) || !finite3(anchor.forward) || !finite3(anchor.up))
			return "anchor '" + anchor.name + "' is not finite";
	}
	return {};
}

} // namespace

std::int32_t SkeletonRecord::findJoint(std::string_view jointName) const noexcept
{
	for (std::size_t index = 0; index < joints.size(); ++index) {
		if (joints[index].name == jointName)
			return static_cast<std::int32_t>(index);
	}
	return -1;
}

const SkeletonAnchor* SkeletonRecord::findAnchor(std::string_view anchorName) const noexcept
{
	for (const SkeletonAnchor& anchor : anchors) {
		if (anchor.name == anchorName)
			return &anchor;
	}
	return nullptr;
}

RecordWriteResult writeSkeletonRecord(Elv::Io::Device& device, const SkeletonRecord& record)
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
	RecordStream stream(device);
	writeRecordHeader(stream, SkeletonFileMagic, SkeletonFileMajor, SkeletonFileMinor);
	writeRecordString(stream, record.name);
	stream << record.rootJoint;
	stream << static_cast<std::uint32_t>(record.joints.size());
	for (const SkeletonJoint& joint : record.joints) {
		writeRecordString(stream, joint.name);
		stream << joint.parent;
		stream << joint.restTranslation.x << joint.restTranslation.y << joint.restTranslation.z;
		stream << joint.restRotation.x << joint.restRotation.y << joint.restRotation.z
			   << joint.restRotation.w;
		stream << joint.restScale.x << joint.restScale.y << joint.restScale.z;
	}
	stream << static_cast<std::uint32_t>(record.anchors.size());
	for (const SkeletonAnchor& anchor : record.anchors) {
		writeRecordString(stream, anchor.name);
		stream << anchor.joint;
		stream << anchor.position.x << anchor.position.y << anchor.position.z;
		stream << anchor.forward.x << anchor.forward.y << anchor.forward.z;
		stream << anchor.up.x << anchor.up.y << anchor.up.z;
	}
	if (!device.flush()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

SkeletonReadResult readSkeletonRecord(Elv::Io::Device& device)
{
	SkeletonReadResult result;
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
	if (const RecordStatus status = readRecordHeader(stream, SkeletonFileMagic, SkeletonFileMajor,
													 header, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	SkeletonRecord record;
	if (const RecordStatus status = readRecordString(stream, record.name, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	stream >> record.rootJoint;

	std::uint32_t jointCount = 0;
	if (const RecordStatus status = readRecordCount(stream, jointCount, SkeletonJointLimit, 4u,
													"joints", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.joints.reserve(jointCount);
	for (std::uint32_t index = 0; index < jointCount; ++index) {
		SkeletonJoint joint;
		if (const RecordStatus status = readRecordString(stream, joint.name, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		stream >> joint.parent;
		float tx = 0.0f, ty = 0.0f, tz = 0.0f;
		stream >> tx >> ty >> tz;
		joint.restTranslation = glm::vec3(tx, ty, tz);
		float rx = 0.0f, ry = 0.0f, rz = 0.0f, rw = 1.0f;
		stream >> rx >> ry >> rz >> rw;
		joint.restRotation = glm::quat(rw, rx, ry, rz);
		float sx = 1.0f, sy = 1.0f, sz = 1.0f;
		stream >> sx >> sy >> sz;
		joint.restScale = glm::vec3(sx, sy, sz);
		record.joints.push_back(std::move(joint));
	}

	std::uint32_t anchorCount = 0;
	if (const RecordStatus status = readRecordCount(stream, anchorCount, SkeletonAnchorLimit, 4u,
													"anchors", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.anchors.reserve(anchorCount);
	for (std::uint32_t index = 0; index < anchorCount; ++index) {
		SkeletonAnchor anchor;
		if (const RecordStatus status = readRecordString(stream, anchor.name, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		stream >> anchor.joint;
		float px = 0.0f, py = 0.0f, pz = 0.0f;
		stream >> px >> py >> pz;
		anchor.position = glm::vec3(px, py, pz);
		float fx = 0.0f, fy = 0.0f, fz = 1.0f;
		stream >> fx >> fy >> fz;
		anchor.forward = glm::vec3(fx, fy, fz);
		float ux = 0.0f, uy = 1.0f, uz = 0.0f;
		stream >> ux >> uy >> uz;
		anchor.up = glm::vec3(ux, uy, uz);
		record.anchors.push_back(std::move(anchor));
	}

	if (std::string reason = invalidReason(record); !reason.empty())
		return fail(RecordStatus::BadLayout, std::move(reason));
	result.record = std::move(record);
	return result;
}

} // namespace Asset
} // namespace Lotte
