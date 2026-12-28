#ifndef MH_SCRIPTING_HOST_PHYSFSIOHOST_HPP
#define MH_SCRIPTING_HOST_PHYSFSIOHOST_HPP
/**
 * @file PhysFsIoHost.hpp
 * @brief Header-only PhysFS-sandboxed file I/O host facade for scripts and Wasm.
 *
 * Migrated from `Sandbox/JS/Wrappers/Io/IoHost.hpp` so any consumer of `MhScripting*`
 * can reuse the exact same validated `PhysFS::System` file handle and directory queries
 * without duplicating path-traversal guards.
 */
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <Scripting/Binary/SandboxIoGuard.hpp>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Mh::Scripting::Host::PhysFsIo {

/** @brief Non-owning host pointer backing the `PhysFsIo` script module. */
struct Context {
	/** @brief PhysFS-backed filesystem exposed to scripts and Wasm. */
	Elv::Io::System* fileSystem = nullptr;
};

/** @brief Returns a mutable reference to the active `PhysFsIo` host context pointer. */
inline Context*& activeHost() noexcept
{
	static Context* host = nullptr;
	return host;
}

/** @brief Installs the active `PhysFsIo` host context (must outlive script calls). */
inline void setHost(Context& host) noexcept
{
	activeHost() = &host;
}

/** @brief Clears the active `PhysFsIo` host context pointer. */
inline void clearHost() noexcept
{
	activeHost() = nullptr;
}

/** @brief Returns the active `PhysFS::System*` or throws if non-PhysFS I/O is attached. */
inline PhysFS::System* requirePhysFs()
{
	const Context* c = activeHost();
	return Binary::requirePhysFs(c != nullptr ? c->fileSystem : nullptr);
}

/** @brief Translates a script file mode string (`"r"`, `"w"`, `"a"`, `"rw"`, `"ra"`). */
inline Elv::Io::Mode parseMode(const std::string& mode) noexcept
{
	if (mode == "w" || mode == "write") return Elv::Io::Mode::WRITE;
	if (mode == "a" || mode == "append") return Elv::Io::Mode::APPEND;
	if (mode == "rw") return Elv::Io::Mode::READ_WRITE;
	if (mode == "ra") return Elv::Io::Mode::READ_APPEND;
	return Elv::Io::Mode::READ;
}

/** @brief Translates a script seek-origin string (`"set"`, `"cur"`, `"end"`). */
inline Elv::Io::SeekOrigin parseOrigin(const std::string& origin) noexcept
{
	if (origin == "cur" || origin == "current") return Elv::Io::SeekOrigin::CUR;
	if (origin == "end") return Elv::Io::SeekOrigin::END;
	return Elv::Io::SeekOrigin::SET;
}

/** @brief Checks whether @p path exists in the mounted PhysFS filesystem. */
inline bool exists(std::string path)
{
	Binary::validateSandboxPath(path);
	return requirePhysFs()->exists(path.c_str());
}

/** @brief Checks whether @p path is a file in the mounted PhysFS filesystem. */
inline bool isFile(std::string path)
{
	Binary::validateSandboxPath(path);
	return requirePhysFs()->isFile(path.c_str());
}

/** @brief Checks whether @p path is a directory in the mounted PhysFS filesystem. */
inline bool isDirectory(std::string path)
{
	Binary::validateSandboxPath(path);
	return requirePhysFs()->isDirectory(path.c_str());
}

/** @brief Sandboxed PhysFS file handle exposed to scripts and Wasm. */
class FileHandle {
public:
	/**
	 * @brief Opens @p path using the active `PhysFS::System`.
	 * @param path Virtual POSIX path validated via `Binary::validateSandboxPath()`.
	 * @param mode Access mode spelling (default `"r"`).
	 */
	explicit FileHandle(std::string path, std::string mode = "r")
	{
		Binary::validateSandboxPath(path);
		PhysFS::System* physfs = requirePhysFs();
		device_ = physfs->openShared(path.c_str(), parseMode(mode), std::pmr::get_default_resource());
		if (!device_ || !device_->isValid()) {
			throw std::runtime_error("PhysFsIo.File: could not open '" + path + "'");
		}
	}

	/** @brief Reports whether the underlying device is still valid. */
	bool isValid() const noexcept { return device_ && device_->isValid(); }
	/** @brief Returns the file size in bytes. */
	double size() const { return static_cast<double>(requireDevice()->size()); }
	/** @brief Returns the current read/write cursor offset. */
	double tell() const { return static_cast<double>(requireDevice()->tell()); }
	/** @brief Reports whether the cursor is at EOF. */
	bool eof() const { return requireDevice()->eof(); }

	/** @brief Reads the remaining bytes from the current position as UTF-8 text. */
	std::string readString()
	{
		Elv::Io::Device* device = requireDevice();
		std::string text;
		char buffer[4096];
		for (;;) {
			const std::size_t count = device->read(buffer, 1, sizeof(buffer));
			if (count == 0) break;
			text.append(buffer, count);
		}
		return text;
	}

	/** @brief Reads up to @p wanted bytes from the current position. */
	std::string read(std::int32_t wanted)
	{
		Elv::Io::Device* device = requireDevice();
		if (wanted <= 0) return {};
		std::string text(static_cast<std::size_t>(wanted), '\0');
		const std::size_t count = device->read(text.data(), 1, text.size());
		text.resize(count);
		return text;
	}

	/** @brief Writes UTF-8 @p text to the device and returns byte count written. */
	double writeString(std::string text)
	{
		Elv::Io::Device* device = requireDevice();
		if (text.empty()) return 0.0;
		return static_cast<double>(device->write(text.data(), 1, text.size()));
	}

	/** @brief Reads up to @p wanted raw bytes from the current position. */
	std::vector<std::byte> readBytes(std::int32_t wanted)
	{
		Elv::Io::Device* device = requireDevice();
		if (wanted <= 0) return {};
		std::vector<std::byte> bytes(static_cast<std::size_t>(wanted));
		const std::size_t count = device->read(bytes.data(), 1, bytes.size());
		bytes.resize(count);
		return bytes;
	}

	/** @brief Writes raw @p bytes to the device and returns byte count written. */
	double writeBytes(std::vector<std::byte> bytes)
	{
		Elv::Io::Device* device = requireDevice();
		if (bytes.empty()) return 0.0;
		return static_cast<double>(device->write(bytes.data(), 1, bytes.size()));
	}

	/** @brief Seeks the device cursor and returns the new position. */
	double seek(double offset, std::string origin = "set")
	{
		Elv::Io::Device* device = requireDevice();
		if (device->seek(static_cast<long>(offset), parseOrigin(origin)) != 0) {
			throw std::runtime_error("PhysFsIo.File.seek: the device rejected the offset");
		}
		return static_cast<double>(device->tell());
	}

	/** @brief Flushes buffered writes. */
	bool flush() { return requireDevice()->flush(); }

private:
	Elv::Io::Device* requireDevice() const
	{
		if (!device_ || !device_->isValid()) {
			throw std::runtime_error("PhysFsIo.File: the device is not valid");
		}
		return device_.get();
	}

	Elv::Io::sDevice device_;
};

} // namespace Mh::Scripting::Host::PhysFsIo

#endif // MH_SCRIPTING_HOST_PHYSFSIOHOST_HPP
