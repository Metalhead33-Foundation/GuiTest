#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <algorithm>
#include <cstring>

namespace Elv {
namespace Io {

namespace {

using ArchiveStream = Elv::Io::DataStream<Elv::Util::Endian::Big>;
constexpr std::uint8_t kTypeBool = 0;
constexpr std::uint8_t kTypeInt = 1;
constexpr std::uint8_t kTypeFloat = 2;
constexpr std::uint8_t kTypeString = 3;
constexpr std::uint8_t kTypeBytes = 4;
constexpr std::uint32_t kMaxCount = 1u << 20;
constexpr std::uint32_t kMaxPayload = 64u << 20;

std::size_t remaining(Elv::Io::Device& device)
{
	const long position = device.tell();
	if (position < 0)
		return 0;
	const std::size_t total = device.size();
	const std::size_t done = static_cast<std::size_t>(position);
	return total > done ? total - done : 0;
}

struct ByteVectorSink {
	std::vector<std::byte>& out;

	std::size_t read(void*, std::size_t, std::size_t) noexcept { return 0; }
	std::size_t write(const void* buffer, std::size_t size, std::size_t count)
	{
		const std::size_t total = size * count;
		if (total == 0)
			return 0;
		const auto* bytes = static_cast<const std::byte*>(buffer);
		out.insert(out.end(), bytes, bytes + total);
		return count;
	}
	int seek(long, SeekOrigin) noexcept { return -1; }
	long tell() const noexcept { return static_cast<long>(out.size()); }
	std::size_t size() const noexcept { return out.size(); }
	bool eof() const noexcept { return true; }
	bool flush() noexcept { return true; }
	bool isValid() const noexcept { return true; }
};

struct ByteSpanSource {
	std::span<const std::byte> data;
	std::size_t offset = 0;

	std::size_t read(void* buffer, std::size_t size, std::size_t count) noexcept
	{
		if (size == 0 || count == 0 || offset >= data.size())
			return 0;
		const std::size_t avail = data.size() - offset;
		const std::size_t items = std::min(count, avail / size);
		const std::size_t bytes = items * size;
		if (bytes > 0) {
			std::memcpy(buffer, data.data() + offset, bytes);
			offset += bytes;
		}
		return items;
	}
	std::size_t write(const void*, std::size_t, std::size_t) noexcept { return 0; }
	int seek(long pos, SeekOrigin origin) noexcept
	{
		long target = pos;
		if (origin == SeekOrigin::CUR)
			target = static_cast<long>(offset) + pos;
		else if (origin == SeekOrigin::END)
			target = static_cast<long>(data.size()) + pos;
		if (target < 0 || static_cast<std::size_t>(target) > data.size())
			return -1;
		offset = static_cast<std::size_t>(target);
		return 0;
	}
	long tell() const noexcept { return static_cast<long>(offset); }
	std::size_t size() const noexcept { return data.size(); }
	bool eof() const noexcept { return offset >= data.size(); }
	bool flush() noexcept { return true; }
	bool isValid() const noexcept { return true; }
};

std::vector<std::byte> encodeValue(const ArchiveValue& value)
{
	std::vector<std::byte> out;
	ByteVectorSink sink { out };
	DataStream<Util::Endian::Big, ByteVectorSink> stream(sink);
	if (const auto* boolean = std::get_if<bool>(&value)) {
		stream << static_cast<std::uint8_t>(*boolean ? 1 : 0);
	} else if (const auto* integer = std::get_if<std::int64_t>(&value)) {
		stream << static_cast<std::uint64_t>(*integer);
	} else if (const auto* floating = std::get_if<double>(&value)) {
		std::uint64_t bits = 0;
		std::memcpy(&bits, floating, sizeof(bits));
		stream << bits;
	} else if (const auto* text = std::get_if<std::string>(&value)) {
		stream << static_cast<std::uint32_t>(text->size());
		stream << std::as_bytes(std::span<const char>(text->data(), text->size()));
	} else {
		const auto& bytes = std::get<std::vector<std::byte>>(value);
		stream << static_cast<std::uint32_t>(bytes.size());
		stream << std::span<const std::byte>(bytes.data(), bytes.size());
	}
	return out;
}

std::uint8_t fieldTypeOf(const ArchiveValue& value) noexcept
{
	if (std::holds_alternative<bool>(value))
		return kTypeBool;
	if (std::holds_alternative<std::int64_t>(value))
		return kTypeInt;
	if (std::holds_alternative<double>(value))
		return kTypeFloat;
	if (std::holds_alternative<std::string>(value))
		return kTypeString;
	return kTypeBytes;
}

bool decodeValue(std::uint8_t type, std::span<const std::byte> payload, ArchiveValue& value)
{
	ByteSpanSource source { payload, 0 };
	DataStream<Util::Endian::Big, ByteSpanSource> stream(source);
	switch (type) {
	case kTypeBool:
		if (payload.size() != 1)
			return false;
		value = stream.read<std::uint8_t>() != 0;
		return true;
	case kTypeInt: {
		if (payload.size() != sizeof(std::uint64_t))
			return false;
		value = static_cast<std::int64_t>(stream.read<std::uint64_t>());
		return true;
	}
	case kTypeFloat: {
		if (payload.size() != sizeof(std::uint64_t))
			return false;
		const std::uint64_t bits = stream.read<std::uint64_t>();
		double floating = 0.0;
		std::memcpy(&floating, &bits, sizeof(floating));
		value = floating;
		return true;
	}
	case kTypeString: {
		if (payload.size() < sizeof(std::uint32_t))
			return false;
		const std::uint32_t length = stream.read<std::uint32_t>();
		if (length != payload.size() - source.offset)
			return false;
		value = std::string(reinterpret_cast<const char*>(payload.data() + source.offset), length);
		return true;
	}
	case kTypeBytes: {
		if (payload.size() < sizeof(std::uint32_t))
			return false;
		const std::uint32_t length = stream.read<std::uint32_t>();
		if (length != payload.size() - source.offset)
			return false;
		value = std::vector<std::byte>(payload.begin() + std::ptrdiff_t(source.offset), payload.end());
		return true;
	}
	default:
		return false;
	}
}

void writeArchiveString(ArchiveStream& stream, std::string_view text)
{
	stream << static_cast<std::uint32_t>(text.size());
	for (const char character : text)
		stream << static_cast<std::uint8_t>(static_cast<unsigned char>(character));
}

bool readArchiveString(ArchiveStream& stream, Elv::Io::Device& device, std::string& out)
{
	if (remaining(device) < 4)
		return false;
	std::uint32_t length = 0;
	stream >> length;
	if (length > remaining(device) || length > kMaxPayload)
		return false;
	out.clear();
	out.reserve(length);
	for (std::uint32_t index = 0; index < length; ++index) {
		std::uint8_t byte = 0;
		stream >> byte;
		out.push_back(static_cast<char>(byte));
	}
	return true;
}

} // namespace

std::string_view archiveStatusName(ArchiveStatus status) noexcept
{
	switch (status) {
	case ArchiveStatus::Ok: return "ok";
	case ArchiveStatus::DeviceError: return "device";
	case ArchiveStatus::BadMagic: return "badmagic";
	case ArchiveStatus::UnsupportedVersion: return "version";
	case ArchiveStatus::BadTag: return "badtag";
	case ArchiveStatus::TypeMismatch: return "typemismatch";
	case ArchiveStatus::Truncated: return "truncated";
	}
	return "truncated";
}

VersionedArchiveWriter::VersionedArchiveWriter(Elv::Io::Device& device, std::string packageName,
		std::uint16_t minorVersion)
	: device_(&device)
	, packageName_(std::move(packageName))
	, minorVersion_(minorVersion)
{
}

void VersionedArchiveWriter::setDependencies(std::vector<ArchiveDependency> dependencies)
{
	dependencies_ = std::move(dependencies);
}

bool VersionedArchiveWriter::write(std::string name, std::uint32_t tag, ArchiveValue value)
{
	if (name.empty()) {
		status_ = ArchiveStatus::BadTag;
		return false;
	}
	for (const ArchiveField& field : fields_)
		if (field.name == name && field.tag == tag) {
			status_ = ArchiveStatus::BadTag;
			return false;
		}
	ArchiveField field;
	field.name = std::move(name);
	field.tag = tag;
	field.value = std::move(value);
	fields_.push_back(std::move(field));
	return true;
}

bool VersionedArchiveWriter::finish()
{
	if (device_ == nullptr || !device_->isValid()) {
		status_ = ArchiveStatus::DeviceError;
		return false;
	}
	std::vector<std::string> names;
	const auto intern = [&names](const std::string& name) {
		for (std::size_t index = 0; index < names.size(); ++index)
			if (names[index] == name)
				return static_cast<std::uint32_t>(index);
		names.push_back(name);
		return static_cast<std::uint32_t>(names.size() - 1u);
	};
	std::vector<std::uint32_t> nameIds;
	nameIds.reserve(fields_.size());
	for (const ArchiveField& field : fields_)
		nameIds.push_back(intern(field.name));

	ArchiveStream stream(*device_);
	stream << ArchiveMagic << ArchiveFormatMajor << minorVersion_ << std::uint16_t { 0 };
	writeArchiveString(stream, packageName_);
	stream << static_cast<std::uint32_t>(names.size());
	for (const std::string& name : names)
		writeArchiveString(stream, name);
	stream << static_cast<std::uint32_t>(dependencies_.size());
	for (const ArchiveDependency& dependency : dependencies_) {
		writeArchiveString(stream, dependency.name);
		stream << dependency.version;
	}
	stream << static_cast<std::uint32_t>(fields_.size());
	for (std::size_t index = 0; index < fields_.size(); ++index) {
		const ArchiveField& field = fields_[index];
		const std::vector<std::byte> payload = encodeValue(field.value);
		if (payload.size() > kMaxPayload) {
			status_ = ArchiveStatus::Truncated;
			return false;
		}
		stream << nameIds[index] << field.tag << fieldTypeOf(field.value)
			   << static_cast<std::uint32_t>(payload.size());
		for (const std::byte byte : payload)
			stream << std::to_integer<std::uint8_t>(byte);
	}
	if (!device_->flush()) {
		status_ = ArchiveStatus::DeviceError;
		return false;
	}
	status_ = ArchiveStatus::Ok;
	return true;
}

bool VersionedArchiveReader::open()
{
	packageName_.clear();
	majorVersion_ = 0;
	minorVersion_ = 0;
	dependencies_.clear();
	fields_.clear();
	if (device_ == nullptr || !device_->isValid()) {
		status_ = ArchiveStatus::DeviceError;
		return false;
	}
	if (remaining(*device_) < 14) {
		status_ = ArchiveStatus::Truncated;
		return false;
	}
	ArchiveStream stream(*device_);
	std::uint32_t magic = 0;
	std::uint16_t flags = 0;
	stream >> magic >> majorVersion_ >> minorVersion_ >> flags;
	if (magic != ArchiveMagic) {
		status_ = ArchiveStatus::BadMagic;
		return false;
	}
	if (majorVersion_ != ArchiveFormatMajor) {
		status_ = ArchiveStatus::UnsupportedVersion;
		return false;
	}
	if (!readArchiveString(stream, *device_, packageName_)) {
		status_ = ArchiveStatus::Truncated;
		return false;
	}
	if (remaining(*device_) < 4) {
		status_ = ArchiveStatus::Truncated;
		return false;
	}
	std::uint32_t nameCount = 0;
	stream >> nameCount;
	if (nameCount > kMaxCount) {
		status_ = ArchiveStatus::Truncated;
		return false;
	}
	std::vector<std::string> names(nameCount);
	for (std::string& name : names)
		if (!readArchiveString(stream, *device_, name)) {
			status_ = ArchiveStatus::Truncated;
			return false;
		}
	if (remaining(*device_) < 4) {
		status_ = ArchiveStatus::Truncated;
		return false;
	}
	std::uint32_t dependencyCount = 0;
	stream >> dependencyCount;
	if (dependencyCount > kMaxCount) {
		status_ = ArchiveStatus::Truncated;
		return false;
	}
	dependencies_.resize(dependencyCount);
	for (ArchiveDependency& dependency : dependencies_) {
		if (!readArchiveString(stream, *device_, dependency.name) || remaining(*device_) < 2) {
			status_ = ArchiveStatus::Truncated;
			return false;
		}
		stream >> dependency.version;
	}
	if (remaining(*device_) < 4) {
		status_ = ArchiveStatus::Truncated;
		return false;
	}
	std::uint32_t fieldCount = 0;
	stream >> fieldCount;
	if (fieldCount > kMaxCount) {
		status_ = ArchiveStatus::Truncated;
		return false;
	}
	for (std::uint32_t index = 0; index < fieldCount; ++index) {
		if (remaining(*device_) < 13) {
			status_ = ArchiveStatus::Truncated;
			return false;
		}
		std::uint32_t nameId = 0;
		std::uint32_t tag = 0;
		std::uint8_t type = 0;
		std::uint32_t payloadSize = 0;
		stream >> nameId >> tag >> type >> payloadSize;
		if (nameId >= names.size()) {
			status_ = ArchiveStatus::BadTag;
			return false;
		}
		if (payloadSize > kMaxPayload || payloadSize > remaining(*device_)) {
			status_ = ArchiveStatus::Truncated;
			return false;
		}
		std::vector<std::byte> payload(payloadSize);
		for (std::uint32_t byte = 0; byte < payloadSize; ++byte) {
			std::uint8_t value = 0;
			stream >> value;
			payload[byte] = static_cast<std::byte>(value);
		}
		if (type > kTypeBytes)
			continue;
		ArchiveValue value;
		if (!decodeValue(type, payload, value)) {
			status_ = ArchiveStatus::TypeMismatch;
			return false;
		}
		ArchiveField field;
		field.name = names[nameId];
		field.tag = tag;
		field.value = std::move(value);
		fields_.push_back(std::move(field));
	}
	status_ = ArchiveStatus::Ok;
	return true;
}

const ArchiveField* VersionedArchiveReader::find(std::string_view name,
std::uint32_t tag) const noexcept
{
	for (const ArchiveField& field : fields_)
		if (field.tag == tag && field.name == name)
			return &field;
	return nullptr;
}

std::optional<ArchiveValue> VersionedArchiveReader::get(std::string_view name,
std::uint32_t tag) const
{
	const ArchiveField* field = find(name, tag);
	return field == nullptr ? std::nullopt : std::optional<ArchiveValue>(field->value);
}

bool VersionedArchiveReader::readBool(std::string_view name, std::uint32_t tag,
bool fallback) const noexcept
{
	const auto value = get(name, tag);
	const auto* typed = value ? std::get_if<bool>(&*value) : nullptr;
	return typed != nullptr ? *typed : fallback;
}

std::int64_t VersionedArchiveReader::readInt(std::string_view name, std::uint32_t tag,
std::int64_t fallback) const noexcept
{
	const auto value = get(name, tag);
	const auto* typed = value ? std::get_if<std::int64_t>(&*value) : nullptr;
	return typed != nullptr ? *typed : fallback;
}

double VersionedArchiveReader::readFloat(std::string_view name, std::uint32_t tag,
double fallback) const noexcept
{
	const auto value = get(name, tag);
	const auto* typed = value ? std::get_if<double>(&*value) : nullptr;
	return typed != nullptr ? *typed : fallback;
}

std::string VersionedArchiveReader::readString(std::string_view name, std::uint32_t tag,
std::string fallback) const
{
	const auto value = get(name, tag);
	const auto* typed = value ? std::get_if<std::string>(&*value) : nullptr;
	return typed != nullptr ? *typed : fallback;
}

std::vector<std::byte> VersionedArchiveReader::readBytes(std::string_view name,
std::uint32_t tag) const
{
	const auto value = get(name, tag);
	const auto* typed = value ? std::get_if<std::vector<std::byte>>(&*value) : nullptr;
	return typed != nullptr ? *typed : std::vector<std::byte> {};
}

} // namespace Io
} // namespace Elv
