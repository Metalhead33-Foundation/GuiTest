#ifndef SANDBOX_JS_WRAPPERS_IO_HOST_HPP
#define SANDBOX_JS_WRAPPERS_IO_HOST_HPP
/**
 * @file IoHost.hpp
 * @brief Thin Sandbox adapter forwarding `IO` to `Mh::Scripting::Host::PhysFsIo`.
 */
#include <ScriptHost.hpp>
#include <Scripting/Host/PhysFsIoHost.hpp>
#include <string>
#include <string_view>

namespace Sandbox::JsIo {

/// @brief Validates that a script-supplied virtual path cannot traverse outside PhysFS mounts.
inline void validateSandboxPath(std::string_view path)
{
	Mh::Scripting::Binary::validateSandboxPath(path);
}

/// @brief Returns the active `PhysFS::System` or throws if non-PhysFS I/O is attached.
inline PhysFS::System* requirePhysFs(Sandbox::ScriptHost* host)
{
	return Mh::Scripting::Binary::requirePhysFs(host != nullptr ? &host->io : nullptr);
}

/// @brief Installs the active script host pointer for `IO` and shared `PhysFsIo`.
inline void setHost(Sandbox::ScriptHost& host) noexcept
{
	static Mh::Scripting::Host::PhysFsIo::Context context;
	context.fileSystem = &host.io;
	Mh::Scripting::Host::PhysFsIo::setHost(context);
}

/// @brief Checks whether @p path exists in the mounted PhysFS filesystem.
inline bool exists(std::string path) { return Mh::Scripting::Host::PhysFsIo::exists(std::move(path)); }
/// @brief Checks whether @p path is a file in the mounted PhysFS filesystem.
inline bool isFile(std::string path) { return Mh::Scripting::Host::PhysFsIo::isFile(std::move(path)); }
/// @brief Checks whether @p path is a directory in the mounted PhysFS filesystem.
inline bool isDirectory(std::string path) { return Mh::Scripting::Host::PhysFsIo::isDirectory(std::move(path)); }

/// @brief Shared PhysFS-sandboxed file handle reused from `Plugins/Scripting/Host/PhysFsIoHost.hpp`.
using FileHandle = Mh::Scripting::Host::PhysFsIo::FileHandle;

} // namespace Sandbox::JsIo

#endif // SANDBOX_JS_WRAPPERS_IO_HOST_HPP
