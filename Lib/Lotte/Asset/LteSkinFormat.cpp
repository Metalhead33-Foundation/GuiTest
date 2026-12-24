#include <Lotte/Asset/LteSkinFormat.hpp>
#include <cmath>
#include <unordered_set>

namespace Lotte {
namespace Asset {

namespace {

/// @brief Whether the matrix's last row is `(0, 0, 0, 1)`, i.e. it can be written as 3x4.
bool isAffine(const glm::mat4& matrix) noexcept
{
	return std::abs(matrix[0][3]) < 1e-6f && std::abs(matrix[1][3]) < 1e-6f
		&& std::abs(matrix[2][3]) < 1e-6f && std::abs(matrix[3][3] - 1.0f) < 1e-6f;
}

/// @brief The record's own consistency rules; the reader and the writer share them.
/// @return An empty string when the record is valid, otherwise the first violation.
std::string invalidReason(const SkinRecord& record)
{
	if (record.name.empty())
		return "the skin has no name";
	if (record.skeleton.empty())
		return "the skin names no master skeleton";
	if (record.joints.size() > SkinJointLimit)
		return "the skin lists more joints than its joint channel can index";
	std::unordered_set<std::string> names;
	names.reserve(record.joints.size());
	for (const std::string& joint : record.joints) {
		if (joint.empty())
			return "a joint entry has no name";
		if (!names.insert(joint).second)
			return "two joint entries share the name '" + joint + "'";
	}
	if (!record.inverseBindMatrices.empty()
		&& record.inverseBindMatrices.size() != record.joints.size())
		return "the inverse bind count is neither zero nor the joint count";
	for (const glm::mat4& matrix : record.inverseBindMatrices) {
		if (!isAffine(matrix))
			return "an inverse bind matrix is not affine";
		for (glm::length_t column = 0; column < 4; ++column) {
			for (glm::length_t row = 0; row < 3; ++row) {
				if (!std::isfinite(matrix[column][row]))
					return "an inverse bind matrix is not finite";
			}
		}
	}
	return {};
}

} // namespace

void affineFromMatrix(const glm::mat4& matrix, float affine[SkinAffineFloats]) noexcept
{
	for (glm::length_t row = 0; row < 3; ++row) {
		for (glm::length_t column = 0; column < 4; ++column)
			affine[row * 4 + column] = matrix[column][row];
	}
}

glm::mat4 matrixFromAffine(const float affine[SkinAffineFloats]) noexcept
{
	glm::mat4 matrix(1.0f);
	for (glm::length_t row = 0; row < 3; ++row) {
		for (glm::length_t column = 0; column < 4; ++column)
			matrix[column][row] = affine[row * 4 + column];
	}
	return matrix;
}

std::int32_t SkinRecord::findJoint(std::string_view jointName) const noexcept
{
	for (std::size_t index = 0; index < joints.size(); ++index) {
		if (joints[index] == jointName)
			return static_cast<std::int32_t>(index);
	}
	return -1;
}

glm::mat4 SkinRecord::inverseBind(std::uint32_t joint) const noexcept
{
	if (joint >= inverseBindMatrices.size())
		return glm::mat4(1.0f);
	return inverseBindMatrices[joint];
}

RecordWriteResult writeSkinRecord(Elv::Io::Device& device, const SkinRecord& record)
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
	writeRecordHeader(stream, SkinFileMagic, SkinFileMajor, SkinFileMinor);
	writeRecordString(stream, record.name);
	writeRecordString(stream, record.skeleton);
	stream << static_cast<std::uint32_t>(record.joints.size());
	for (const std::string& joint : record.joints)
		writeRecordString(stream, joint);
	stream << static_cast<std::uint32_t>(record.inverseBindMatrices.size());
	for (const glm::mat4& matrix : record.inverseBindMatrices) {
		float affine[SkinAffineFloats] {};
		affineFromMatrix(matrix, affine);
		for (const float value : affine)
			stream << value;
	}
	if (!device.flush()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

SkinReadResult readSkinRecord(Elv::Io::Device& device)
{
	SkinReadResult result;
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
	if (const RecordStatus status = readRecordHeader(stream, SkinFileMagic, SkinFileMajor, header,
													 message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	SkinRecord record;
	if (const RecordStatus status = readRecordString(stream, record.name, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	if (const RecordStatus status = readRecordString(stream, record.skeleton, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	std::uint32_t jointCount = 0;
	if (const RecordStatus status = readRecordCount(stream, jointCount, SkinJointLimit, 4u,
													"joints", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.joints.reserve(jointCount);
	for (std::uint32_t index = 0; index < jointCount; ++index) {
		std::string joint;
		if (const RecordStatus status = readRecordString(stream, joint, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		record.joints.push_back(std::move(joint));
	}

	std::uint32_t inverseBindCount = 0;
	if (const RecordStatus status = readRecordCount(stream, inverseBindCount, SkinJointLimit,
													SkinAffineFloats * sizeof(float), "inverse binds",
													message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.inverseBindMatrices.reserve(inverseBindCount);
	for (std::uint32_t index = 0; index < inverseBindCount; ++index) {
		float affine[SkinAffineFloats] {};
		for (float& value : affine)
			stream >> value;
		record.inverseBindMatrices.push_back(matrixFromAffine(affine));
	}

	if (std::string reason = invalidReason(record); !reason.empty())
		return fail(RecordStatus::BadLayout, std::move(reason));
	result.record = std::move(record);
	return result;
}

} // namespace Asset
} // namespace Lotte
