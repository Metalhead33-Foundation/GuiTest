#include <Lotte/Asset/LteRecordFormat.hpp>

namespace Lotte {
namespace Asset {

namespace {

/// @brief Reads exactly @p bytes into @p target, whatever the device returns per call.
/// @param device Device to read from.
/// @param target Buffer to fill.
/// @param bytes Byte count to read.
/// @return True when every byte arrived.
bool readExact(Elv::Io::Device& device, void* target, std::size_t bytes)
{
	auto* cursor = static_cast<std::byte*>(target);
	std::size_t remaining = bytes;
	while (remaining != 0) {
		const std::size_t got = device.read(cursor, 1, remaining);
		if (got == 0)
			return false;
		cursor += got;
		remaining -= got;
	}
	return true;
}

/// @brief One big-endian 32-bit word from a byte buffer.
/// @param bytes Four bytes.
/// @return The word.
std::uint32_t bigEndianWord(const std::byte* bytes) noexcept
{
	return (static_cast<std::uint32_t>(bytes[0]) << 24)
		| (static_cast<std::uint32_t>(bytes[1]) << 16)
		| (static_cast<std::uint32_t>(bytes[2]) << 8)
		| static_cast<std::uint32_t>(bytes[3]);
}

} // namespace

RecordStatus readRecordHeader(RecordStream& stream, std::uint32_t magic, std::uint16_t major,
							  RecordHeader& header, std::string& message)
{
	if (!stream.device.isValid()) {
		message = "the device is not open";
		return RecordStatus::DeviceError;
	}
	std::byte raw[10] {};
	if (!readExact(stream.device, raw, sizeof(raw))) {
		message = "the stream ended inside the record header";
		return RecordStatus::Truncated;
	}
	header.magic = bigEndianWord(raw);
	header.major = static_cast<std::uint16_t>((static_cast<std::uint16_t>(raw[4]) << 8)
		| static_cast<std::uint16_t>(raw[5]));
	header.minor = static_cast<std::uint16_t>((static_cast<std::uint16_t>(raw[6]) << 8)
		| static_cast<std::uint16_t>(raw[7]));
	header.flags = static_cast<std::uint16_t>((static_cast<std::uint16_t>(raw[8]) << 8)
		| static_cast<std::uint16_t>(raw[9]));
	if (header.magic != magic) {
		message = "the stream is not this record's file";
		return RecordStatus::BadMagic;
	}
	if (header.major != major) {
		message = "unsupported record major " + std::to_string(header.major) + " (this build reads "
			+ std::to_string(major) + ")";
		return RecordStatus::BadVersion;
	}
	if (header.flags != 0) {
		message = "the record's reserved flags word is not zero";
		return RecordStatus::BadFlags;
	}
	return RecordStatus::Ok;
}

void writeRecordHeader(RecordStream& stream, std::uint32_t magic, std::uint16_t major,
					   std::uint16_t minor)
{
	stream << magic << major << minor << std::uint16_t { 0 };
}

RecordStatus readRecordString(RecordStream& stream, std::string& text, std::string& message)
{
	std::byte rawCount[4] {};
	if (!readExact(stream.device, rawCount, sizeof(rawCount))) {
		message = "a string's length prefix ended early";
		return RecordStatus::Truncated;
	}
	const std::uint32_t count = bigEndianWord(rawCount);
	if (count == 0 || count > RecordPayloadLimit) {
		message = "a string count is outside the record's payload limit";
		return RecordStatus::BadLayout;
	}
	const std::size_t bytes = static_cast<std::size_t>(count) - 1u;
	text.assign(bytes, '\0');
	std::byte terminator = std::byte { 1 };
	if (bytes != 0 && !readExact(stream.device, text.data(), bytes)) {
		message = "a string ended before its count";
		return RecordStatus::Truncated;
	}
	if (!readExact(stream.device, &terminator, 1u) || terminator != std::byte { 0 }) {
		message = "a string is not null-terminated";
		return RecordStatus::Truncated;
	}
	return RecordStatus::Ok;
}

bool writeRecordString(RecordStream& stream, std::string_view text)
{
	if (text.size() + 1u > RecordPayloadLimit)
		return false;
	stream << text;
	return true;
}

RecordStatus readRecordCount(RecordStream& stream, std::uint32_t& count, std::uint32_t limit,
							 std::size_t minimumBytes, const char* what, std::string& message)
{
	stream >> count;
	if (count > limit) {
		message = std::string("the file declares more ") + what + " than the record allows";
		return RecordStatus::BadLayout;
	}
	if (minimumBytes != 0
		&& static_cast<std::uint64_t>(count) * minimumBytes > RecordPayloadLimit) {
		message = std::string("the file declares an implausible ") + what + " count";
		return RecordStatus::BadLayout;
	}
	return RecordStatus::Ok;
}

} // namespace Asset
} // namespace Lotte
