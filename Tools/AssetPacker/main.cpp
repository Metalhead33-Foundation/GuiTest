/**
 * @file main.cpp
 * @brief `AssetPacker`: a directory, `.zip` or `.tar` into one `.epak` archive.
 *
 * The packer half of [`docs/ASSET_STREAMING.md`](../../docs/ASSET_STREAMING.md) §4. It reads
 * whatever a modder already has, builds the `ElvVersionedArchive` manifest (package name,
 * version, dependencies) and writes the container through
 * `Euph::Io::PackageArchiveWriter`. `--verify` re-opens the result and checks every file's
 * `fnv1a64`.
 */
#include "InputSources.hpp"
#include <Euphemy/Io/EuphFile.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphPackageArchive.hpp>
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <Elvavena/Util/Serialization/ElvChecksum.hpp>
#include <zstd.h>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Euph::Io::PackageArchiveReader;
using Euph::Io::PackageArchiveStatus;
using Euph::Io::PackageArchiveWriter;

void usage()
{
	std::cout << "AssetPacker <input> <output.epak> [options]\n"
			  << "  input      a directory (walked recursively), a .zip or a .tar\n"
			  << "  --name <package>     package name in the manifest (default: the input's stem)\n"
			  << "  --version <n>        package version (default 1)\n"
			  << "  --depend <name>=<n>  a declared dependency, repeatable\n"
			  << "  --level <n>          Zstd level (default: the maximum, " << ZSTD_maxCLevel()
			  << ")\n"
			  << "  --chunk-size <bytes> uncompressed bytes per chunk (default 65536)\n"
			  << "  --mtime <seconds>    modTime stored per entry (default 0, deterministic)\n"
			  << "  --verify             re-open the archive and check every file hash\n";
}

/// @brief Splits `name=value` at the first `=`; false when there is none.
bool splitPair(const std::string& text, std::string& name, std::int64_t& value)
{
	const std::size_t equals = text.find('=');
	if (equals == std::string::npos || equals == 0 || equals + 1 >= text.size())
		return false;
	name = text.substr(0, equals);
	try {
		value = std::stoll(text.substr(equals + 1));
	} catch (const std::exception&) {
		return false;
	}
	return true;
}

} // namespace

int main(int argc, char** argv)
{
	std::vector<std::string> positional;
	std::string packageName;
	std::vector<Elv::Io::ArchiveDependency> dependencies;
	int level = ZSTD_maxCLevel();
	std::int32_t chunkSize = static_cast<std::int32_t>(Euph::Io::PackageArchiveChunkSize);
	std::int64_t modTime = 0;
	std::int64_t version = 1;
	bool verify = false;
	std::string error;
	for (int index = 1; index < argc; ++index) {
		const std::string argument = argv[index];
		auto next = [&](std::string& out) {
			if (index + 1 >= argc)
				return false;
			out = argv[++index];
			return true;
		};
		std::string value;
		if (argument == "--name" && next(value)) {
			packageName = value;
		} else if (argument == "--version" && next(value)) {
			version = std::stoll(value);
		} else if (argument == "--depend" && next(value)) {
			std::string name;
			std::int64_t required = 1;
			if (!splitPair(value, name, required)) {
				error = "--depend expects <name>=<version>, got '" + value + "'";
				break;
			}
			dependencies.push_back(Elv::Io::ArchiveDependency { name,
					static_cast<std::uint16_t>(required) });
		} else if (argument == "--level" && next(value)) {
			level = std::stoi(value);
		} else if (argument == "--chunk-size" && next(value)) {
			chunkSize = std::stoi(value);
		} else if (argument == "--mtime" && next(value)) {
			modTime = std::stoll(value);
		} else if (argument == "--verify") {
			verify = true;
		} else if (argument == "--help" || argument == "-h") {
			usage();
			return 0;
		} else if (!argument.empty() && argument[0] == '-') {
			error = "unknown option '" + argument + "'";
			break;
		} else {
			positional.push_back(argument);
		}
	}
	if (!error.empty() || positional.size() != 2) {
		if (!error.empty())
			std::cerr << "AssetPacker: " << error << "\n";
		usage();
		return error.empty() ? 0 : 1;
	}
	const fs::path input = positional[0];
	const fs::path output = positional[1];
	if (packageName.empty())
		packageName = input.has_extension() ? input.stem().string() : input.filename().string();
	std::vector<AssetPacker::InputFile> files;
	if (!AssetPacker::collectInputFiles(input, files, error)) {
		std::cerr << "AssetPacker: " << error << "\n";
		return 1;
	}
	if (files.empty()) {
		std::cerr << "AssetPacker: '" << input.string() << "' holds no files\n";
		return 1;
	}
	std::vector<std::byte> manifest;
	{
		Euph::Io::MemoryDevice buffer(Elv::Io::Mode::WRITE);
		Elv::Io::VersionedArchiveWriter writer(buffer, packageName,
				static_cast<std::uint16_t>(version));
		writer.setDependencies(dependencies);
		writer.write("fileCount", 0x46494C45u, static_cast<std::int64_t>(files.size()));
		if (!writer.finish()) {
			std::cerr << "AssetPacker: the manifest does not build\n";
			return 1;
		}
		buffer.yield(manifest);
	}
	{
		Euph::Io::File device(output.string().c_str(), Elv::Io::Mode::WRITE);
		if (!device.isValid()) {
			std::cerr << "AssetPacker: cannot write '" << output.string() << "'\n";
			return 1;
		}
		PackageArchiveWriter writer(device, static_cast<std::uint32_t>(chunkSize), level);
		if (writer.status() != PackageArchiveStatus::Ok) {
			std::cerr << "AssetPacker: chunk size " << chunkSize
					  << " is not a power of two in 4096..1048576\n";
			return 1;
		}
		if (!writer.setManifest(manifest)) {
			std::cerr << "AssetPacker: the manifest is too large\n";
			return 1;
		}
		for (const AssetPacker::InputFile& file : files) {
			if (!writer.addFile(file.path, file.bytes, modTime)) {
				std::cerr << "AssetPacker: '" << file.path << "' cannot be packed ("
						  << Euph::Io::packageArchiveStatusName(writer.status()) << ")\n";
				return 1;
			}
		}
		std::string message;
		if (!writer.finish(&message)) {
			std::cerr << "AssetPacker: the archive does not finish: " << message << "\n";
			return 1;
		}
		std::error_code code;
		const std::uintmax_t written = fs::file_size(output, code);
		std::cout << "wrote " << output.string() << " (" << packageName << " " << version << ", "
				  << writer.fileCount() << " file(s), " << writer.chunkCount() << " chunk(s), "
				  << writer.uncompressedBytes() << " -> " << written << " bytes, level " << level
				  << ", chunk " << chunkSize << ")\n";
	}
	if (verify) {
		Euph::Io::File device(output.string().c_str(), Elv::Io::Mode::READ);
		Euph::Io::PackageArchiveDeviceSource source(device);
		const PackageArchiveReader::OpenResult opened = PackageArchiveReader::open(source);
		if (!opened.ok()) {
			std::cerr << "AssetPacker: the archive does not open: " << opened.message << "\n";
			return 1;
		}
		for (const Euph::Io::PackageArchiveEntry& entry : opened.archive->entries()) {
			std::vector<std::byte> bytes;
			if (opened.archive->readEntry(entry.path, bytes) != PackageArchiveStatus::Ok
					|| Elv::Util::fnv1a64(bytes) != entry.uncompressedHash) {
				std::cerr << "AssetPacker: '" << entry.path << "' does not verify\n";
				return 1;
			}
		}
		std::cout << "verified " << opened.archive->entryCount() << " file(s)\n";
	}
	return 0;
}
