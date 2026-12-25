/**
 * @file LteJklArchive.cpp
 * @brief Clean-room GOB 2.0 archive directory parser and entry reader.
 */
#include <Jkl/LteJklArchive.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <array>
#include <cctype>

namespace Lotte {
namespace Jkl {
namespace {

using GobStream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

/// @brief Little-endian magic `"GOB "`.
constexpr std::uint32_t kGobMagic = 0x20424F47u;
/// @brief GOB 2.0 version word (`0x14`).
constexpr std::uint32_t kGobVersion = 0x14u;
/// @brief Bytes per directory entry: offset (4) + length (4) + name (128).
constexpr std::size_t kGobEntryBytes = 136u;
/// @brief Bytes of the fixed filename field in each entry.
constexpr std::size_t kGobNameBytes = 128u;

/// @brief Extracts the lowercase basename after the last `/`.
std::string basenameOf(std::string_view normalizedPath)
{
	const std::size_t slash = normalizedPath.find_last_of('/');
	if (slash == std::string_view::npos)
		return std::string(normalizedPath);
	return std::string(normalizedPath.substr(slash + 1u));
}

} // namespace

std::string GobArchive::normalizePath(std::string_view path)
{
	std::string out;
	out.reserve(path.size());
	for (const char c : path) {
		const char ch = (c == '\\') ? '/'
									: static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (out.empty() && ch == '/')
			continue;
		out.push_back(ch);
	}
	return out;
}

bool GobArchive::parseDirectory(Elv::Io::Device& device, std::uint64_t totalSize)
{
	entries_.clear();
	byPath_.clear();
	byBasename_.clear();
	valid_ = false;
	error_.clear();

	if (totalSize < 16u) {
		error_ = "GOB archive is shorter than its header";
		return false;
	}
	device.seek(0, Elv::Io::SeekOrigin::SET);
	GobStream stream(device);

	std::uint32_t magic = 0;
	std::uint32_t version = 0;
	std::uint32_t dirOffset = 0;
	stream >> magic >> version >> dirOffset;

	if (magic != kGobMagic) {
		error_ = "not a GOB archive (bad magic)";
		return false;
	}
	if (version != kGobVersion) {
		error_ = "unsupported GOB version " + std::to_string(version);
		return false;
	}
	if (std::uint64_t(dirOffset) + 4u > totalSize) {
		error_ = "GOB directory offset runs past the end of the archive";
		return false;
	}

	device.seek(static_cast<long>(dirOffset), Elv::Io::SeekOrigin::SET);
	std::uint32_t count = 0;
	stream >> count;
	const std::uint64_t dirEnd = std::uint64_t(dirOffset) + 4u + std::uint64_t(count) * kGobEntryBytes;
	if (dirEnd > totalSize) {
		error_ = "GOB directory runs past the end of the archive";
		return false;
	}

	entries_.reserve(count);
	for (std::uint32_t i = 0; i < count; ++i) {
		std::uint32_t offset = 0;
		std::uint32_t length = 0;
		std::array<char, kGobNameBytes> rawName {};
		stream >> offset >> length >> rawName;
		if (std::uint64_t(offset) + std::uint64_t(length) > totalSize) {
			error_ = "GOB entry " + std::to_string(i) + " runs past the end of the archive";
			entries_.clear();
			byPath_.clear();
			byBasename_.clear();
			return false;
		}
		std::size_t nameLen = 0;
		while (nameLen < rawName.size() && rawName[nameLen] != '\0')
			++nameLen;

		GobEntry entry;
		entry.offset = offset;
		entry.length = length;
		entry.path.reserve(nameLen);
		for (std::size_t c = 0; c < nameLen; ++c)
			entry.path.push_back(rawName[c] == '\\' ? '/' : rawName[c]);

		const std::string key = normalizePath(entry.path);
		const std::string base = basenameOf(key);
		const std::size_t idx = entries_.size();
		entries_.push_back(std::move(entry));
		byPath_[key] = idx;
		byBasename_.emplace(base, idx);
	}
	valid_ = true;
	return true;
}

bool GobArchive::parse(std::span<const std::byte> bytes)
{
	Euph::Io::ConstBufferDevice device(bytes);
	return parseDirectory(device, bytes.size());
}

const GobEntry* GobArchive::find(std::string_view path) const noexcept
{
	const std::string key = normalizePath(path);
	if (const auto it = byPath_.find(key); it != byPath_.end())
		return &entries_[it->second];
	const std::string base = basenameOf(key);
	if (const auto it = byBasename_.find(base); it != byBasename_.end())
		return &entries_[it->second];
	return nullptr;
}

std::vector<std::byte> GobArchive::readEntry(Elv::Io::Device& device, const GobEntry& entry)
{
	if (entry.length == 0u)
		return {};
	std::vector<std::byte> out(entry.length);
	device.seek(static_cast<long>(entry.offset), Elv::Io::SeekOrigin::SET);
	const std::size_t got = device.read(out.data(), 1, entry.length);
	if (got != entry.length)
		return {};
	return out;
}

} // namespace Jkl
} // namespace Lotte
