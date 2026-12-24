#ifndef ASSETPACKER_INPUTSOURCES_HPP
#define ASSETPACKER_INPUTSOURCES_HPP
/**
 * @file InputSources.hpp
 * @brief Reading the packer's inputs: a directory tree, a `.zip` or a `.tar`.
 *
 * `Tools/AssetPacker` converts what modders already have. A directory is walked recursively; a
 * zip is read through its central directory (stored and deflate entries, zip64 refused with a
 * sentence); a tar through its 512-byte headers, including GNU long names and PAX `path=`
 * records. Everything comes back as a flat list of (normalised path, bytes) sorted by path, so
 * the pack itself is deterministic.
 */
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace AssetPacker {

/// @brief One input file: its archive path and its bytes.
struct InputFile {
	std::string path;              ///< Normalised (`a/b/c.png`), `/` separators.
	std::vector<std::byte> bytes;  ///< The file's contents.
};

/**
 * @brief Reads every file of @p input, sorted by path.
 * @param input A directory, a `.zip` or a `.tar` file.
 * @param output Receives the files; cleared first.
 * @param error Receives a one-sentence reason on failure.
 * @return False when the input cannot be read or holds a duplicate path.
 */
[[nodiscard]] bool collectInputFiles(const std::filesystem::path& input,
		std::vector<InputFile>& output, std::string& error);

} // namespace AssetPacker
#endif // ASSETPACKER_INPUTSOURCES_HPP
