#include "InputSources.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>
#include <zlib.h>

namespace AssetPacker {

namespace {

using Bytes = std::vector<std::byte>;

std::uint32_t u16le(const std::uint8_t* data)
{
	return std::uint32_t(data[0]) | (std::uint32_t(data[1]) << 8);
}

std::uint32_t u32le(const std::uint8_t* data)
{
	return std::uint32_t(data[0]) | (std::uint32_t(data[1]) << 8)
		| (std::uint32_t(data[2]) << 16) | (std::uint32_t(data[3]) << 24);
}

std::string normalise(std::string path)
{
	std::replace(path.begin(), path.end(), '\\', '/');
	while (!path.empty() && path.front() == '/')
		path.erase(path.begin());
	while (!path.empty() && (path.back() == '/' || path.back() == '.'))
		path.pop_back();
	return path;
}

bool readWholeFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out)
{
	std::ifstream file(path, std::ios::binary);
	if (!file)
		return false;
	file.seekg(0, std::ios::end);
	const std::streamoff size = file.tellg();
	if (size < 0)
		return false;
	file.seekg(0, std::ios::beg);
	out.resize(static_cast<std::size_t>(size));
	file.read(reinterpret_cast<char*>(out.data()), size);
	return file.good() || file.gcount() == size;
}

/// @brief Raw-deflate one zip entry (method 8) into @p out.
bool inflateRaw(const std::uint8_t* data, std::size_t size, std::size_t expected, Bytes& out,
		std::string& error)
{
	z_stream stream {};
	if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
		error = "zlib will not start";
		return false;
	}
	out.assign(expected, std::byte { 0 });
	stream.next_in = const_cast<Bytef*>(data);
	stream.avail_in = static_cast<uInt>(size);
	stream.next_out = reinterpret_cast<Bytef*>(out.data());
	stream.avail_out = static_cast<uInt>(out.size());
	const int result = inflate(&stream, Z_FINISH);
	const std::size_t produced = out.size() - stream.avail_out;
	inflateEnd(&stream);
	if (result != Z_STREAM_END || produced != expected) {
		error = "a zip entry does not inflate to its declared size";
		return false;
	}
	return true;
}

bool readZip(const std::filesystem::path& path, std::vector<InputFile>& output, std::string& error)
{
	std::vector<std::uint8_t> file;
	if (!readWholeFile(path, file)) {
		error = "cannot read '" + path.string() + "'";
		return false;
	}
	// End of central directory: the last signature within 65557 bytes of the tail.
	std::size_t eocd = std::string::npos;
	const std::size_t scan = std::min<std::size_t>(file.size(), 65557u + 22u);
	for (std::size_t at = file.size() >= 22u ? file.size() - 22u : 0; ; --at) {
		if (at + 22u <= file.size() && u32le(file.data() + at) == 0x06054B50u) {
			eocd = at;
			break;
		}
		if (at == 0 || file.size() - at >= scan)
			break;
	}
	if (eocd == std::string::npos) {
		error = "'" + path.string() + "' has no zip central directory";
		return false;
	}
	const std::uint32_t count = u16le(file.data() + eocd + 10);
	const std::uint32_t directoryOffset = u32le(file.data() + eocd + 16);
	std::size_t cursor = directoryOffset;
	for (std::uint32_t index = 0; index < count; ++index) {
		if (cursor + 46u > file.size() || u32le(file.data() + cursor) != 0x02014B50u) {
			error = "'" + path.string() + "' has a malformed central directory";
			return false;
		}
		const std::uint32_t method = u16le(file.data() + cursor + 10);
		const std::uint32_t compressedSize = u32le(file.data() + cursor + 20);
		const std::uint32_t uncompressedSize = u32le(file.data() + cursor + 24);
		const std::uint32_t nameLength = u16le(file.data() + cursor + 28);
		const std::uint32_t extraLength = u16le(file.data() + cursor + 30);
		const std::uint32_t commentLength = u16le(file.data() + cursor + 32);
		const std::uint32_t localOffset = u32le(file.data() + cursor + 42);
		if (compressedSize == 0xFFFFFFFFu || uncompressedSize == 0xFFFFFFFFu
				|| localOffset == 0xFFFFFFFFu) {
			error = "'" + path.string() + "' is zip64, which this packer does not read";
			return false;
		}
		std::string name(reinterpret_cast<const char*>(file.data() + cursor + 46), nameLength);
		cursor += 46u + nameLength + extraLength + commentLength;
		InputFile entry;
		entry.path = normalise(name);
		if (entry.path.empty() || name.back() == '/')
			continue; // a directory
		if (localOffset + 30u > file.size() || u32le(file.data() + localOffset) != 0x04034B50u) {
			error = "zip entry '" + name + "' has no local header";
			return false;
		}
		const std::uint32_t localName = u16le(file.data() + localOffset + 26);
		const std::uint32_t localExtra = u16le(file.data() + localOffset + 28);
		const std::size_t dataAt = localOffset + 30u + localName + localExtra;
		if (dataAt + compressedSize > file.size()) {
			error = "zip entry '" + name + "' runs past the file";
			return false;
		}
		if (method == 0) {
			entry.bytes.assign(reinterpret_cast<const std::byte*>(file.data() + dataAt),
					reinterpret_cast<const std::byte*>(file.data() + dataAt + compressedSize));
		} else if (method == 8) {
			if (!inflateRaw(file.data() + dataAt, compressedSize, uncompressedSize, entry.bytes,
						error))
				return false;
		} else {
			error = "zip entry '" + name + "' uses compression method " + std::to_string(method);
			return false;
		}
		output.push_back(std::move(entry));
	}
	return true;
}

std::uint64_t parseOctal(const std::uint8_t* field, std::size_t size)
{
	std::uint64_t value = 0;
	std::size_t index = 0;
	while (index < size && (field[index] == ' ' || field[index] == '\0'))
		++index;
	for (; index < size && field[index] >= '0' && field[index] <= '7'; ++index)
		value = value * 8u + std::uint64_t(field[index] - '0');
	return value;
}

std::string fieldText(const std::uint8_t* field, std::size_t size)
{
	std::size_t length = 0;
	while (length < size && field[length] != '\0')
		++length;
	return std::string(reinterpret_cast<const char*>(field), length);
}

/// @brief Pulls `path=` out of a PAX extended header record block.
std::string paxPath(const std::uint8_t* data, std::size_t size)
{
	std::size_t at = 0;
	while (at < size) {
		std::size_t length = 0;
		while (at + length < size && data[at + length] != ' ')
			++length;
		const std::string record(reinterpret_cast<const char*>(data + at), length);
		std::size_t recordBytes = 0;
		try {
			recordBytes = record.empty() ? 0 : std::stoull(record);
		} catch (const std::exception&) {
			break;
		}
		if (recordBytes == 0 || at + recordBytes > size)
			break;
		const std::string body(reinterpret_cast<const char*>(data + at + length + 1),
				recordBytes - length - 2);
		if (body.rfind("path=", 0) == 0)
			return body.substr(5);
		at += recordBytes;
	}
	return {};
}

bool readTar(const std::filesystem::path& path, std::vector<InputFile>& output, std::string& error)
{
	std::vector<std::uint8_t> file;
	if (!readWholeFile(path, file)) {
		error = "cannot read '" + path.string() + "'";
		return false;
	}
	std::size_t at = 0;
	std::string pendingName;
	std::string pendingPaxPath;
	while (at + 512u <= file.size()) {
		const std::uint8_t* header = file.data() + at;
		bool empty = true;
		for (std::size_t index = 0; index < 512u; ++index) {
			if (header[index] != 0) {
				empty = false;
				break;
			}
		}
		if (empty)
			break;
		const std::uint64_t size = parseOctal(header + 124, 12);
		const char type = static_cast<char>(header[156]);
		std::string name = fieldText(header + 0, 100);
		const std::string prefix = fieldText(header + 345, 155);
		if (memcmp(header + 257, "ustar", 5) == 0 && !prefix.empty())
			name = prefix + "/" + name;
		const std::size_t dataAt = at + 512u;
		const std::size_t padded = static_cast<std::size_t>((size + 511u) & ~std::uint64_t(511));
		if (dataAt + std::size_t(size) > file.size()) {
			error = "tar entry '" + name + "' runs past the file";
			return false;
		}
		if (type == 'L') {
			pendingName = std::string(reinterpret_cast<const char*>(file.data() + dataAt),
					std::size_t(size));
			pendingName = pendingName.substr(0, pendingName.find('\0'));
		} else if (type == 'x' || type == 'g') {
			pendingPaxPath = paxPath(file.data() + dataAt, std::size_t(size));
		} else if (type == '0' || type == '\0' || type == '7') {
			InputFile entry;
			entry.path = normalise(!pendingPaxPath.empty() ? pendingPaxPath
					: (!pendingName.empty() ? pendingName : name));
			entry.bytes.assign(reinterpret_cast<const std::byte*>(file.data() + dataAt),
					reinterpret_cast<const std::byte*>(file.data() + dataAt + size));
			pendingName.clear();
			pendingPaxPath.clear();
			if (!entry.path.empty())
				output.push_back(std::move(entry));
		} else {
			pendingName.clear();
			pendingPaxPath.clear();
		}
		at = dataAt + padded;
	}
	return true;
}

bool readDirectory(const std::filesystem::path& root, std::vector<InputFile>& output,
		std::string& error)
{
	namespace fs = std::filesystem;
	std::error_code code;
	for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root, code)) {
		if (code) {
			error = "cannot walk '" + root.string() + "': " + code.message();
			return false;
		}
		if (!entry.is_regular_file(code))
			continue;
		InputFile file;
		file.path = normalise(fs::relative(entry.path(), root).generic_string());
		std::vector<std::uint8_t> bytes;
		if (!readWholeFile(entry.path(), bytes)) {
			error = "cannot read '" + entry.path().string() + "'";
			return false;
		}
		file.bytes.assign(reinterpret_cast<const std::byte*>(bytes.data()),
				reinterpret_cast<const std::byte*>(bytes.data() + bytes.size()));
		output.push_back(std::move(file));
	}
	return true;
}

} // namespace

bool collectInputFiles(const std::filesystem::path& input, std::vector<InputFile>& output,
		std::string& error)
{
	namespace fs = std::filesystem;
	output.clear();
	std::error_code code;
	if (fs::is_directory(input, code)) {
		if (!readDirectory(input, output, error))
			return false;
	} else if (fs::is_regular_file(input, code)) {
		const std::string extension = input.extension().string();
		if (extension == ".zip") {
			if (!readZip(input, output, error))
				return false;
		} else if (extension == ".tar") {
			if (!readTar(input, output, error))
				return false;
		} else {
			error = "'" + input.string() + "' is neither a directory nor a .zip or .tar file";
			return false;
		}
	} else {
		error = "'" + input.string() + "' does not exist";
		return false;
	}
	std::sort(output.begin(), output.end(),
			[](const InputFile& left, const InputFile& right) { return left.path < right.path; });
	std::set<std::string> seen;
	for (const InputFile& file : output) {
		if (!seen.insert(file.path).second) {
			error = "'" + file.path + "' appears twice in the input";
			return false;
		}
	}
	return true;
}

} // namespace AssetPacker
