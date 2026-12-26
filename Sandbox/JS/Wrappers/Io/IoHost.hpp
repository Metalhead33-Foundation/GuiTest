#ifndef SANDBOX_JS_WRAPPERS_IO_HOST_HPP
#define SANDBOX_JS_WRAPPERS_IO_HOST_HPP
/**
 * @file IoHost.hpp
 * @brief Native host bridge backing the generated `IO` QuickJS module.
 */
#include <ScriptHost.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace Sandbox::JsIo {

/// @brief Validates that a script-supplied virtual path cannot traverse outside PhysFS mounts.
/// @param path Candidate virtual filesystem path.
/// @throws std::invalid_argument When @p path is empty, contains NUL, `\`, `:`, or a `..` segment.
inline void validateSandboxPath(std::string_view path)
{
	if (path.empty()) {
		throw std::invalid_argument("IO: path must not be empty");
	}
	if (path.find('\0') != std::string_view::npos) {
		throw std::invalid_argument("IO: path must not contain NUL bytes");
	}
	if (path.find('\\') != std::string_view::npos || path.find(':') != std::string_view::npos) {
		throw std::invalid_argument("IO: path must use virtual POSIX-style separators without drive or scheme prefixes");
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

/// @brief Returns the active `PhysFS::System` or throws if non-PhysFS I/O is attached.
/// @param host Active script host pointer.
/// @return Non-null pointer to the sandboxed `PhysFS::System`.
/// @throws std::runtime_error When @p host is null or its filesystem is not backed by PhysFS.
inline PhysFS::System* requirePhysFs(Sandbox::ScriptHost* host)
{
	if (host == nullptr) {
		throw std::runtime_error("IO: the filesystem is not available");
	}
	auto* physfs = dynamic_cast<PhysFS::System*>(&host->io);
	if (physfs == nullptr) {
		throw std::runtime_error("IO: only PhysFS-backed virtual filesystems are exposed to scripts");
	}
	return physfs;
}

/// @brief Returns or sets the active script host pointer for `IO`.
inline Sandbox::ScriptHost*& activeHost() noexcept
{
	static Sandbox::ScriptHost* host = nullptr;
	return host;
}

/// @brief Installs the active script host pointer for `IO`.
/// @param host Script host outliving the JS context.
inline void setHost(Sandbox::ScriptHost& host) noexcept
{
	activeHost() = &host;
}

/// @brief Translates a script file mode string into `Elv::Io::Mode`.
/// @param mode Mode spelling (`"r"`, `"w"`, `"a"`, `"rw"`, `"ra"`).
/// @return Matching `Elv::Io::Mode`.
inline Elv::Io::Mode parseMode(const std::string& mode) noexcept
{
	if (mode == "w" || mode == "write") return Elv::Io::Mode::WRITE;
	if (mode == "a" || mode == "append") return Elv::Io::Mode::APPEND;
	if (mode == "rw") return Elv::Io::Mode::READ_WRITE;
	if (mode == "ra") return Elv::Io::Mode::READ_APPEND;
	return Elv::Io::Mode::READ;
}

/// @brief Translates a script seek-origin string into `Elv::Io::SeekOrigin`.
/// @param origin Origin spelling (`"set"`, `"cur"`, `"end"`).
/// @return Matching `Elv::Io::SeekOrigin`.
inline Elv::Io::SeekOrigin parseOrigin(const std::string& origin) noexcept
{
	if (origin == "cur" || origin == "current") return Elv::Io::SeekOrigin::CUR;
	if (origin == "end") return Elv::Io::SeekOrigin::END;
	return Elv::Io::SeekOrigin::SET;
}

/// @brief Checks whether @p path exists in the mounted filesystem.
/// @param path Virtual filesystem path.
/// @return True when @p path exists.
inline bool exists(std::string path)
{
	validateSandboxPath(path);
	return requirePhysFs(activeHost())->exists(path.c_str());
}

/// @brief Checks whether @p path is a file.
/// @param path Virtual filesystem path.
/// @return True when @p path is a file.
inline bool isFile(std::string path)
{
	validateSandboxPath(path);
	return requirePhysFs(activeHost())->isFile(path.c_str());
}

/// @brief Checks whether @p path is a directory.
/// @param path Virtual filesystem path.
/// @return True when @p path is a directory.
inline bool isDirectory(std::string path)
{
	validateSandboxPath(path);
	return requirePhysFs(activeHost())->isDirectory(path.c_str());
}

/// @brief Native handle backing generated `IO.File` wrappers.
class FileHandle {
public:
	/// @brief Opens @p path using the active script host filesystem.
	/// @param path Virtual filesystem path.
	/// @param mode Access mode spelling (default `"r"`).
	/// @throws std::invalid_argument When @p path fails sandbox validation.
	/// @throws std::runtime_error When PhysFS is unavailable or opening fails.
	explicit FileHandle(std::string path, std::string mode = "r")
	{
		validateSandboxPath(path);
		PhysFS::System* physfs = requirePhysFs(activeHost());
		device_ = physfs->openShared(path.c_str(), parseMode(mode), std::pmr::get_default_resource());
		if (!device_ || !device_->isValid()) {
			throw std::runtime_error("IO.File: could not open '" + path + "'");
		}
	}

	/// @brief Reports whether the underlying device is still valid.
	/// @return True while open and valid.
	bool isValid() const noexcept { return device_ && device_->isValid(); }

	/// @brief Returns the file size in bytes.
	/// @return Byte count as `double`.
	double size() const { return static_cast<double>(requireDevice()->size()); }

	/// @brief Returns the current read/write cursor offset.
	/// @return Offset in bytes as `double`.
	double tell() const { return static_cast<double>(requireDevice()->tell()); }

	/// @brief Reports whether the cursor is at EOF.
	/// @return True at end of file.
	bool eof() const { return requireDevice()->eof(); }

	/// @brief Reads the remaining bytes from the current position as UTF-8 text.
	/// @return Read text.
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

	/// @brief Reads up to @p wanted bytes from the current position.
	/// @param wanted Maximum byte count.
	/// @return Read text.
	std::string read(std::int32_t wanted)
	{
		Elv::Io::Device* device = requireDevice();
		if (wanted <= 0) return {};
		std::string text(static_cast<std::size_t>(wanted), '\0');
		const std::size_t count = device->read(text.data(), 1, text.size());
		text.resize(count);
		return text;
	}

	/// @brief Writes UTF-8 @p text to the device.
	/// @param text String to write.
	/// @return Number of bytes written as `double`.
	double writeString(std::string text)
	{
		Elv::Io::Device* device = requireDevice();
		if (text.empty()) return 0.0;
		return static_cast<double>(device->write(text.data(), 1, text.size()));
	}

	/// @brief Seeks the device cursor.
	/// @param offset Byte offset relative to @p origin.
	/// @param origin Origin spelling (`"set"`, `"cur"`, `"end"`).
	/// @return Resulting position as `double`.
	/// @throws std::runtime_error When the device rejects the seek.
	double seek(double offset, std::string origin = "set")
	{
		Elv::Io::Device* device = requireDevice();
		if (device->seek(static_cast<long>(offset), parseOrigin(origin)) != 0) {
			throw std::runtime_error("IO.File.seek: the device rejected the offset");
		}
		return static_cast<double>(device->tell());
	}

	/// @brief Flushes buffered writes.
	/// @return True on success.
	bool flush() { return requireDevice()->flush(); }

private:
	Elv::Io::Device* requireDevice() const
	{
		if (!device_ || !device_->isValid()) {
			throw std::runtime_error("IO.File: the device is not valid");
		}
		return device_.get();
	}

	Elv::Io::sDevice device_;
};

} // namespace Sandbox::JsIo

#endif // SANDBOX_JS_WRAPPERS_IO_HOST_HPP
