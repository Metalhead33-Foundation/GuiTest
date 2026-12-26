#ifndef MH_SCRIPTING_BINARY_SANDBOXIOGUARD_HPP
#define MH_SCRIPTING_BINARY_SANDBOXIOGUARD_HPP
/**
 * @file SandboxIoGuard.hpp
 * @brief Shared PhysFS-only sandboxing guard for both JavaScript and WasmJIT file I/O.
 *
 * Enforces `Plugins/Scripting/README.md` §6 Decision #8: neither QuickJS nor WasmJIT
 * may ever expose direct OS file reads or writes. Every guest-accessible filesystem
 * entry point must validate the virtual path and confirm the backing `Elv::Io::System`
 * is a `PhysFS::System`.
 */
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <cstddef>
#include <stdexcept>
#include <string_view>

namespace Mh::Scripting::Binary {

/**
 * @brief Validates that a script- or guest-supplied virtual path cannot traverse outside PhysFS mounts.
 * @param path Candidate virtual filesystem path.
 * @throws std::invalid_argument When @p path is empty, contains NUL, `\`, `:`, or a `..` segment.
 */
inline void validateSandboxPath(std::string_view path)
{
	if (path.empty()) {
		throw std::invalid_argument("IO: path must not be empty");
	}
	if (path.find('\0') != std::string_view::npos) {
		throw std::invalid_argument("IO: path must not contain NUL bytes");
	}
	if (path.find('\\') != std::string_view::npos || path.find(':') != std::string_view::npos) {
		throw std::invalid_argument(
			"IO: path must use virtual POSIX-style separators without drive or scheme prefixes");
	}
	std::size_t pos = 0;
	while (pos <= path.size()) {
		const std::size_t slash = path.find('/', pos);
		const std::string_view segment = slash == std::string_view::npos
			? path.substr(pos)
			: path.substr(pos, slash - pos);
		if (segment == "..") {
			throw std::invalid_argument("IO: path traversal ('..') is forbidden");
		}
		if (slash == std::string_view::npos) {
			break;
		}
		pos = slash + 1;
	}
}

/**
 * @brief Verifies that @p io is backed by `PhysFS::System` before exposing it to guests.
 * @param io Candidate filesystem pointer.
 * @return Non-null pointer to the sandboxed `PhysFS::System`.
 * @throws std::runtime_error When @p io is null or not a `PhysFS::System`.
 */
inline PhysFS::System* requirePhysFs(Elv::Io::System* io)
{
	if (io == nullptr) {
		throw std::runtime_error("IO: the filesystem is not available");
	}
	auto* physfs = dynamic_cast<PhysFS::System*>(io);
	if (physfs == nullptr) {
		throw std::runtime_error(
			"IO: only PhysFS-backed virtual filesystems are exposed to scripts and Wasm");
	}
	return physfs;
}

} // namespace Mh::Scripting::Binary

#endif // MH_SCRIPTING_BINARY_SANDBOXIOGUARD_HPP
