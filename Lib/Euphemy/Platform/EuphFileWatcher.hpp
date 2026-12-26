#ifndef EUPHFILEWATCHER_HPP
#define EUPHFILEWATCHER_HPP

/**
 * @file EuphFileWatcher.hpp
 * @brief Cross-platform directory watcher and asset hot-reload adapter.
 *
 * Wraps native directory change notifications (`inotify` on Linux, `kqueue` +
 * `EVFILT_VNODE` on macOS/BSD, overlapped `ReadDirectoryChangesW` on Windows)
 * behind a non-blocking handle that plugs directly into `Elv::Io::EventPoller`
 * via nativeHandle(). `AssetHotReloader` pairs a `FileWatcher` with
 * `Euph::Asset::AssetCatalog` paths so development builds can detect modified
 * assets without polling the whole filesystem.
 *
 * @section euph_filewatcher_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Poller readiness handle | `Elv::Io::NativeHandle`, `Elv::Io::InvalidNativeHandle` | a second OS handle typedef |
 * | Asset catalog lookup | `Euph::Asset::AssetCatalog`, `Euph::Asset::AssetId` | a separate asset registry |
 *
 * `FileWatcher` adds only OS directory change notifications and per-batch
 * `Modified` coalescing; `AssetHotReloader` maps changed paths back to catalog
 * IDs.
 */

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <Elvavena/Io/ElvEventPoller.hpp>
#include <Euphemy/Asset/EuphAssetRuntime.hpp>
#include <Euphemy/Asset/EuphAssetTypes.hpp>
#include <Euphemy/Config/EuphLib.hpp>

namespace Euph {
namespace Platform {

/**
 * @enum FileWatchAction
 * @brief Kind of filesystem change reported by FileWatcher.
 */
enum class FileWatchAction : std::uint8_t {
	/** A file or directory was created inside a watched directory. */
	Created = 0,
	/** An existing file was written or closed after writing. */
	Modified,
	/** A file or directory was deleted from a watched directory. */
	Removed,
	/** A file or directory was moved out of a watched directory. */
	RenamedFrom,
	/** A file or directory was moved into a watched directory. */
	RenamedTo,
};

/**
 * @struct FileWatchEvent
 * @brief One normalized filesystem change notification.
 */
struct FileWatchEvent {
	/** Watch handle returned by FileWatcher::addWatch(). */
	std::uint32_t watchId = 0;
	/** Watched directory path registered with addWatch(). */
	std::string directory;
	/** Entry filename relative to @ref directory. */
	std::string filename;
	/** Normalized combined path (`directory / filename`). */
	std::string fullPath;
	/** Kind of change detected. */
	FileWatchAction action = FileWatchAction::Modified;
};

/**
 * @class FileWatcher
 * @brief Non-blocking directory watcher backed by the host OS notification API.
 *
 * On Linux, nativeHandle() exposes the `inotify` descriptor so callers may
 * wait on it with `Euph::Platform::createEventPoller()` before calling poll().
 */
class MH_EUPH_API FileWatcher {
public:
	/**
	 * @brief Constructs a watcher and initializes the underlying OS handle.
	 */
	FileWatcher();

	/**
	 * @brief Destroys the watcher and releases all registered watches and OS handles.
	 */
	~FileWatcher();

	FileWatcher(const FileWatcher&) = delete;
	FileWatcher& operator=(const FileWatcher&) = delete;

	/**
	 * @brief Moves ownership of OS handles and active watches from @p other.
	 * @param other Source watcher left empty and invalid.
	 */
	FileWatcher(FileWatcher&& other) noexcept;

	/**
	 * @brief Move-assigns ownership of OS handles and active watches from @p other.
	 * @param other Source watcher left empty and invalid.
	 * @return Reference to this watcher.
	 */
	FileWatcher& operator=(FileWatcher&& other) noexcept;

	/**
	 * @brief Checks whether the underlying OS watcher handle is valid.
	 * @return True when watches can be registered and polled.
	 */
	[[nodiscard]] bool isValid() const noexcept;

	/**
	 * @brief Returns the readiness handle for integration with `Elv::Io::EventPoller`.
	 * @return Native handle on Linux/BSD, or `Elv::Io::InvalidNativeHandle` when unsupported/invalid.
	 */
	[[nodiscard]] Elv::Io::NativeHandle nativeHandle() const noexcept;

	/**
	 * @brief Registers @p directory for change notifications.
	 *
	 * Adding an already-watched directory returns its existing watch ID.
	 *
	 * @param directory Existing directory path to monitor (non-recursive).
	 * @return Non-zero watch ID on success, or 0 if invalid/unavailable.
	 */
	std::uint32_t addWatch(std::string_view directory);

	/**
	 * @brief Stops monitoring the directory associated with @p watchId.
	 * @param watchId Handle previously returned by addWatch().
	 * @return True if an active watch was removed.
	 */
	bool removeWatch(std::uint32_t watchId);

	/**
	 * @brief Removes all registered directory watches.
	 */
	void clearWatches();

	/**
	 * @brief Returns the number of currently active directory watches.
	 * @return Active watch count.
	 */
	[[nodiscard]] std::size_t watchCount() const noexcept;

	/**
	 * @brief Drains pending change notifications without blocking.
	 *
	 * Duplicate `Modified` events for the same `(watchId, fullPath)` within a
	 * single poll batch are coalesced.
	 *
	 * @param outEvents Vector receiving newly observed events (appended).
	 * @return Number of events appended to @p outEvents.
	 */
	std::size_t poll(std::vector<FileWatchEvent>& outEvents);

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

/**
 * @class AssetHotReloader
 * @brief Maps FileWatcher notifications back to `Euph::Asset::AssetId` values.
 *
 * Tracks normalized file paths registered individually via watchFile() or in
 * bulk from an `Euph::Asset::AssetCatalog` via watchCatalog(). Calling
 * pollChangedAssets() drains the watcher and returns sorted unique asset IDs
 * for `Created`, `Modified`, and `RenamedTo` events.
 */
class MH_EUPH_API AssetHotReloader {
public:
	/**
	 * @brief Constructs a hot reloader resolving relative asset paths against @p rootDirectory.
	 * @param rootDirectory Optional base directory prepended to relative paths.
	 */
	explicit AssetHotReloader(std::string rootDirectory = {});

	/**
	 * @brief Destroys the reloader and its owned FileWatcher.
	 */
	~AssetHotReloader() = default;

	/**
	 * @brief Registers @p id to reload when @p filePath changes on disk.
	 * @param id Asset identifier to report on change.
	 * @param filePath Absolute path or path relative to the root directory.
	 * @return True if the parent directory exists and is now watched.
	 */
	bool watchFile(Euph::Asset::AssetId id, std::string_view filePath);

	/**
	 * @brief Registers every catalog record with a non-empty `path` whose parent directory exists.
	 * @param catalog Asset catalog to inspect.
	 * @return Number of asset records successfully registered.
	 */
	std::size_t watchCatalog(const Euph::Asset::AssetCatalog& catalog);

	/**
	 * @brief Clears all tracked asset paths and directory watches.
	 */
	void clear();

	/**
	 * @brief Polls the watcher and outputs sorted unique IDs of changed assets.
	 * @param outIds Vector receiving changed asset IDs (cleared before filling).
	 * @return Number of unique asset IDs written to @p outIds.
	 */
	std::size_t pollChangedAssets(std::vector<Euph::Asset::AssetId>& outIds);

	/**
	 * @brief Returns a mutable reference to the underlying FileWatcher.
	 * @return Reference to the owned FileWatcher.
	 */
	[[nodiscard]] FileWatcher& watcher() noexcept { return watcher_; }

	/**
	 * @brief Returns a const reference to the underlying FileWatcher.
	 * @return Const reference to the owned FileWatcher.
	 */
	[[nodiscard]] const FileWatcher& watcher() const noexcept { return watcher_; }

private:
	std::string resolveNormalized(std::string_view filePath) const;

	std::string rootDirectory_;
	FileWatcher watcher_;
	std::unordered_map<std::string, std::vector<Euph::Asset::AssetId>> pathToAssets_;
};

} // namespace Platform
} // namespace Euph

#endif // EUPHFILEWATCHER_HPP
