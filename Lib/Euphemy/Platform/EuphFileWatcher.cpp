#include <Euphemy/Platform/EuphFileWatcher.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <set>
#include <system_error>
#include <utility>

#if defined(__linux__)
#	define EUPH_WATCHER_INOTIFY 1
#	include <sys/inotify.h>
#	include <unistd.h>
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#	define EUPH_WATCHER_KQUEUE 1
#	include <fcntl.h>
#	include <sys/event.h>
#	include <sys/time.h>
#	include <unistd.h>
#elif defined(_WIN32)
#	define EUPH_WATCHER_WIN32 1
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	include <windows.h>
#endif

namespace Euph {
namespace Platform {

namespace {

std::string normalizePathString(const std::filesystem::path& path)
{
	std::error_code ec;
	std::filesystem::path abs = std::filesystem::absolute(path, ec);
	if (ec) {
		return path.lexically_normal().string();
	}
	return abs.lexically_normal().string();
}

std::string joinNormalized(std::string_view dir, std::string_view filename)
{
	return (std::filesystem::path(dir) / std::filesystem::path(filename)).lexically_normal().string();
}

void pushEventCoalesced(
	std::vector<FileWatchEvent>& outEvents,
	std::set<std::pair<std::uint32_t, std::string>>& modifiedSeen,
	FileWatchEvent event)
{
	if (event.action == FileWatchAction::Modified) {
		auto key = std::make_pair(event.watchId, event.fullPath);
		if (!modifiedSeen.insert(std::move(key)).second) {
			return;
		}
	}
	outEvents.push_back(std::move(event));
}

} // namespace

struct FileWatcher::Impl {
#if defined(EUPH_WATCHER_INOTIFY)
	int fd = -1;
	std::unordered_map<int, std::string> wdToDir;
	std::unordered_map<std::string, int> dirToWd;

	Impl()
	{
		fd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	}

	~Impl()
	{
		clearWatches();
		if (fd >= 0) {
			::close(fd);
			fd = -1;
		}
	}

	bool isValid() const noexcept { return fd >= 0; }

	Elv::Io::NativeHandle nativeHandle() const noexcept
	{
		return fd >= 0 ? static_cast<Elv::Io::NativeHandle>(fd) : Elv::Io::InvalidNativeHandle;
	}

	std::uint32_t addWatch(std::string_view directory)
	{
		if (fd < 0 || directory.empty()) {
			return 0;
		}
		std::error_code ec;
		if (!std::filesystem::is_directory(directory, ec) || ec) {
			return 0;
		}
		const std::string normalized = normalizePathString(std::filesystem::path(directory));
		if (auto it = dirToWd.find(normalized); it != dirToWd.end()) {
			return static_cast<std::uint32_t>(it->second);
		}
		constexpr uint32_t kMask =
			IN_CREATE | IN_CLOSE_WRITE | IN_MODIFY | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO;
		const int wd = ::inotify_add_watch(fd, normalized.c_str(), kMask);
		if (wd < 0) {
			return 0;
		}
		wdToDir.emplace(wd, normalized);
		dirToWd.emplace(normalized, wd);
		return static_cast<std::uint32_t>(wd);
	}

	bool removeWatch(std::uint32_t watchId)
	{
		if (fd < 0 || watchId == 0) {
			return false;
		}
		const int wd = static_cast<int>(watchId);
		auto it = wdToDir.find(wd);
		if (it == wdToDir.end()) {
			return false;
		}
		(void)::inotify_rm_watch(fd, wd);
		dirToWd.erase(it->second);
		wdToDir.erase(it);
		return true;
	}

	void clearWatches()
	{
		if (fd >= 0) {
			for (const auto& [wd, dir] : wdToDir) {
				(void)dir;
				(void)::inotify_rm_watch(fd, wd);
			}
		}
		wdToDir.clear();
		dirToWd.clear();
	}

	std::size_t watchCount() const noexcept { return wdToDir.size(); }

	std::size_t poll(std::vector<FileWatchEvent>& outEvents)
	{
		if (fd < 0) {
			return 0;
		}
		const std::size_t initialSize = outEvents.size();
		std::set<std::pair<std::uint32_t, std::string>> modifiedSeen;
		alignas(struct inotify_event) char buffer[16 * 1024];

		for (;;) {
			const ssize_t bytesRead = ::read(fd, buffer, sizeof(buffer));
			if (bytesRead <= 0) {
				if (bytesRead < 0 && errno == EINTR) {
					continue;
				}
				break;
			}

			std::size_t offset = 0;
			const auto limit = static_cast<std::size_t>(bytesRead);
			while (offset + sizeof(struct inotify_event) <= limit) {
				struct inotify_event ev{};
				std::memcpy(&ev, buffer + offset, sizeof(ev));
				const std::size_t step = sizeof(struct inotify_event) + ev.len;
				if (offset + step > limit) {
					break;
				}

				if (ev.len > 0) {
					auto dirIt = wdToDir.find(ev.wd);
					if (dirIt != wdToDir.end()) {
						const char* namePtr = buffer + offset + sizeof(struct inotify_event);
						const std::size_t nameLen = strnlen(namePtr, ev.len);
						const std::string filename(namePtr, nameLen);
						const std::string fullPath = joinNormalized(dirIt->second, filename);

						auto emit = [&](FileWatchAction action) {
							FileWatchEvent out;
							out.watchId = static_cast<std::uint32_t>(ev.wd);
							out.directory = dirIt->second;
							out.filename = filename;
							out.fullPath = fullPath;
							out.action = action;
							pushEventCoalesced(outEvents, modifiedSeen, std::move(out));
						};

						if ((ev.mask & IN_CREATE) != 0) emit(FileWatchAction::Created);
						if ((ev.mask & (IN_MODIFY | IN_CLOSE_WRITE)) != 0) emit(FileWatchAction::Modified);
						if ((ev.mask & IN_DELETE) != 0) emit(FileWatchAction::Removed);
						if ((ev.mask & IN_MOVED_FROM) != 0) emit(FileWatchAction::RenamedFrom);
						if ((ev.mask & IN_MOVED_TO) != 0) emit(FileWatchAction::RenamedTo);
					}
				}

				offset += step;
			}
		}

		return outEvents.size() - initialSize;
	}

#elif defined(EUPH_WATCHER_KQUEUE)
	struct EntryStamp {
		std::uint64_t size = 0;
		std::filesystem::file_time_type mtime{};
	};
	struct WatchEntry {
		std::uint32_t id = 0;
		int fd = -1;
		std::string directory;
		std::unordered_map<std::string, EntryStamp> snapshot;
		std::unordered_map<std::string, int> fileFds;
	};

	int kq = -1;
	std::uint32_t nextId = 1;
	std::unordered_map<std::uint32_t, WatchEntry> watches;

	Impl()
	{
		kq = ::kqueue();
	}

	~Impl()
	{
		clearWatches();
		if (kq >= 0) {
			::close(kq);
			kq = -1;
		}
	}

	static std::unordered_map<std::string, EntryStamp> takeSnapshot(const std::string& dir)
	{
		std::unordered_map<std::string, EntryStamp> result;
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
			if (ec) break;
			std::error_code entryEc;
			const std::string name = entry.path().filename().string();
			EntryStamp stamp;
			if (entry.is_regular_file(entryEc) && !entryEc) {
				stamp.size = entry.file_size(entryEc);
			}
			entryEc.clear();
			stamp.mtime = entry.last_write_time(entryEc);
			result.emplace(name, stamp);
		}
		return result;
	}

	bool isValid() const noexcept { return kq >= 0; }

	Elv::Io::NativeHandle nativeHandle() const noexcept
	{
		return kq >= 0 ? static_cast<Elv::Io::NativeHandle>(kq) : Elv::Io::InvalidNativeHandle;
	}

	void syncFileWatches(WatchEntry& w)
	{
		for (auto it = w.fileFds.begin(); it != w.fileFds.end();) {
			if (w.snapshot.find(it->first) == w.snapshot.end()) {
				if (it->second >= 0) ::close(it->second);
				it = w.fileFds.erase(it);
			} else {
				++it;
			}
		}
#ifdef O_EVTONLY
		const int fileOpenFlags = O_RDONLY | O_EVTONLY | O_CLOEXEC;
#else
		const int fileOpenFlags = O_RDONLY | O_CLOEXEC;
#endif
		for (const auto& [name, stamp] : w.snapshot) {
			(void)stamp;
			if (w.fileFds.find(name) != w.fileFds.end()) continue;
			const std::string fullPath = joinNormalized(w.directory, name);
			const int fileFd = ::open(fullPath.c_str(), fileOpenFlags);
			if (fileFd < 0) continue;
			struct kevent change{};
			EV_SET(&change, fileFd, EVFILT_VNODE, EV_ADD | EV_CLEAR,
				NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB | NOTE_DELETE | NOTE_RENAME, 0, nullptr);
			if (::kevent(kq, &change, 1, nullptr, 0, nullptr) < 0) {
				::close(fileFd);
				continue;
			}
			w.fileFds.emplace(name, fileFd);
		}
	}

	std::uint32_t addWatch(std::string_view directory)
	{
		if (kq < 0 || directory.empty()) return 0;
		std::error_code ec;
		if (!std::filesystem::is_directory(directory, ec) || ec) return 0;
		const std::string normalized = normalizePathString(std::filesystem::path(directory));
		for (const auto& [id, w] : watches) {
			if (w.directory == normalized) return id;
		}
#ifdef O_EVTONLY
		const int openFlags = O_RDONLY | O_DIRECTORY | O_EVTONLY | O_CLOEXEC;
#else
		const int openFlags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#endif
		const int fd = ::open(normalized.c_str(), openFlags);
		if (fd < 0) return 0;
		struct kevent change{};
		EV_SET(&change, fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE | NOTE_DELETE | NOTE_RENAME, 0, nullptr);
		if (::kevent(kq, &change, 1, nullptr, 0, nullptr) < 0) {
			::close(fd);
			return 0;
		}
		WatchEntry entry;
		entry.id = nextId++;
		entry.fd = fd;
		entry.directory = normalized;
		entry.snapshot = takeSnapshot(normalized);
		syncFileWatches(entry);
		const std::uint32_t id = entry.id;
		watches.emplace(id, std::move(entry));
		return id;
	}

	bool removeWatch(std::uint32_t watchId)
	{
		auto it = watches.find(watchId);
		if (it == watches.end()) return false;
		for (auto& [name, fileFd] : it->second.fileFds) {
			(void)name;
			if (fileFd >= 0) ::close(fileFd);
		}
		it->second.fileFds.clear();
		if (it->second.fd >= 0) ::close(it->second.fd);
		watches.erase(it);
		return true;
	}

	void clearWatches()
	{
		for (auto& [id, entry] : watches) {
			(void)id;
			for (auto& [name, fileFd] : entry.fileFds) {
				(void)name;
				if (fileFd >= 0) ::close(fileFd);
			}
			entry.fileFds.clear();
			if (entry.fd >= 0) ::close(entry.fd);
		}
		watches.clear();
	}

	std::size_t watchCount() const noexcept { return watches.size(); }

	std::size_t poll(std::vector<FileWatchEvent>& outEvents)
	{
		if (kq < 0) return 0;
		const std::size_t initialSize = outEvents.size();
		struct kevent events[32];
		struct timespec timeout{0, 0};
		const int count = ::kevent(kq, nullptr, 0, events, 32, &timeout);
		if (count <= 0) return 0;
		std::set<std::uint32_t> triggeredWatches;
		std::set<std::pair<std::uint32_t, std::string>> modifiedFiles;
		for (int i = 0; i < count; ++i) {
			const int evFd = static_cast<int>(events[i].ident);
			const auto fflags = events[i].fflags;
			for (const auto& [id, w] : watches) {
				if (w.fd == evFd) {
					triggeredWatches.insert(id);
					continue;
				}
				for (const auto& [name, fileFd] : w.fileFds) {
					if (fileFd == evFd) {
						triggeredWatches.insert(id);
						if ((fflags & (NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB)) != 0) {
							modifiedFiles.emplace(id, name);
						}
						break;
					}
				}
			}
		}
		std::set<std::pair<std::uint32_t, std::string>> modifiedSeen;
		for (const std::uint32_t id : triggeredWatches) {
			auto wIt = watches.find(id);
			if (wIt == watches.end()) continue;
			WatchEntry& w = wIt->second;
			auto nextSnap = takeSnapshot(w.directory);
			for (const auto& [name, stamp] : nextSnap) {
				auto prevIt = w.snapshot.find(name);
				if (prevIt == w.snapshot.end()) {
					pushEventCoalesced(outEvents, modifiedSeen,
						FileWatchEvent{id, w.directory, name, joinNormalized(w.directory, name), FileWatchAction::Created});
				} else if (prevIt->second.size != stamp.size || prevIt->second.mtime != stamp.mtime
					|| modifiedFiles.find({id, name}) != modifiedFiles.end()) {
					pushEventCoalesced(outEvents, modifiedSeen,
						FileWatchEvent{id, w.directory, name, joinNormalized(w.directory, name), FileWatchAction::Modified});
				}
			}
			for (const auto& [name, stamp] : w.snapshot) {
				(void)stamp;
				if (nextSnap.find(name) == nextSnap.end()) {
					pushEventCoalesced(outEvents, modifiedSeen,
						FileWatchEvent{id, w.directory, name, joinNormalized(w.directory, name), FileWatchAction::Removed});
				}
			}
			w.snapshot = std::move(nextSnap);
			syncFileWatches(w);
		}
		return outEvents.size() - initialSize;
	}

#elif defined(EUPH_WATCHER_WIN32)
	struct WatchEntry {
		std::uint32_t id = 0;
		HANDLE dirHandle = INVALID_HANDLE_VALUE;
		HANDLE eventHandle = nullptr;
		OVERLAPPED overlapped{};
		std::string directory;
		alignas(DWORD) std::array<char, 8192> buffer{};
		bool pending = false;
	};

	std::uint32_t nextId = 1;
	std::unordered_map<std::uint32_t, std::unique_ptr<WatchEntry>> watches;

	~Impl() { clearWatches(); }
	bool isValid() const noexcept { return true; }
	Elv::Io::NativeHandle nativeHandle() const noexcept { return Elv::Io::InvalidNativeHandle; }

	static bool armRead(WatchEntry& w)
	{
		w.overlapped = OVERLAPPED{};
		w.overlapped.hEvent = w.eventHandle;
		DWORD bytes = 0;
		constexpr DWORD kFilter =
			FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE;
		const BOOL ok = ::ReadDirectoryChangesW(
			w.dirHandle, w.buffer.data(), static_cast<DWORD>(w.buffer.size()),
			FALSE, kFilter, &bytes, &w.overlapped, nullptr);
		w.pending = (ok != 0);
		return w.pending;
	}

	std::uint32_t addWatch(std::string_view directory)
	{
		if (directory.empty()) return 0;
		std::error_code ec;
		if (!std::filesystem::is_directory(directory, ec) || ec) return 0;
		const std::string normalized = normalizePathString(std::filesystem::path(directory));
		for (const auto& [id, w] : watches) {
			if (w->directory == normalized) return id;
		}
		const std::wstring wide = std::filesystem::path(normalized).wstring();
		HANDLE dir = ::CreateFileW(
			wide.c_str(), FILE_LIST_DIRECTORY,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
		if (dir == INVALID_HANDLE_VALUE) return 0;
		HANDLE ev = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (ev == nullptr) {
			::CloseHandle(dir);
			return 0;
		}
		auto entry = std::make_unique<WatchEntry>();
		entry->id = nextId++;
		entry->dirHandle = dir;
		entry->eventHandle = ev;
		entry->directory = normalized;
		if (!armRead(*entry)) {
			::CloseHandle(ev);
			::CloseHandle(dir);
			return 0;
		}
		const std::uint32_t id = entry->id;
		watches.emplace(id, std::move(entry));
		return id;
	}

	bool removeWatch(std::uint32_t watchId)
	{
		auto it = watches.find(watchId);
		if (it == watches.end()) return false;
		WatchEntry& w = *it->second;
		if (w.dirHandle != INVALID_HANDLE_VALUE) {
			::CancelIo(w.dirHandle);
			::CloseHandle(w.dirHandle);
		}
		if (w.eventHandle != nullptr) ::CloseHandle(w.eventHandle);
		watches.erase(it);
		return true;
	}

	void clearWatches()
	{
		while (!watches.empty()) {
			removeWatch(watches.begin()->first);
		}
	}

	std::size_t watchCount() const noexcept { return watches.size(); }

	std::size_t poll(std::vector<FileWatchEvent>& outEvents)
	{
		const std::size_t initialSize = outEvents.size();
		std::set<std::pair<std::uint32_t, std::string>> modifiedSeen;
		for (auto& [id, ptr] : watches) {
			WatchEntry& w = *ptr;
			for (int batch = 0; batch < 16 && w.pending; ++batch) {
				DWORD bytes = 0;
				if (!::GetOverlappedResult(w.dirHandle, &w.overlapped, &bytes, FALSE)) {
					break;
				}
				std::size_t offset = 0;
				while (offset < bytes) {
					const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(w.buffer.data() + offset);
					std::wstring wname(info->FileName, info->FileNameLength / sizeof(WCHAR));
					const std::string filename = std::filesystem::path(wname).string();
					FileWatchAction action = FileWatchAction::Modified;
					switch (info->Action) {
					case FILE_ACTION_ADDED: action = FileWatchAction::Created; break;
					case FILE_ACTION_REMOVED: action = FileWatchAction::Removed; break;
					case FILE_ACTION_MODIFIED: action = FileWatchAction::Modified; break;
					case FILE_ACTION_RENAMED_OLD_NAME: action = FileWatchAction::RenamedFrom; break;
					case FILE_ACTION_RENAMED_NEW_NAME: action = FileWatchAction::RenamedTo; break;
					default: break;
					}
					pushEventCoalesced(outEvents, modifiedSeen,
						FileWatchEvent{id, w.directory, filename, joinNormalized(w.directory, filename), action});
					if (info->NextEntryOffset == 0) break;
					offset += info->NextEntryOffset;
				}
				::ResetEvent(w.eventHandle);
				(void)armRead(w);
			}
		}
		return outEvents.size() - initialSize;
	}

#else
	bool isValid() const noexcept { return false; }
	Elv::Io::NativeHandle nativeHandle() const noexcept { return Elv::Io::InvalidNativeHandle; }
	std::uint32_t addWatch(std::string_view) { return 0; }
	bool removeWatch(std::uint32_t) { return false; }
	void clearWatches() {}
	std::size_t watchCount() const noexcept { return 0; }
	std::size_t poll(std::vector<FileWatchEvent>&) { return 0; }
#endif
};

FileWatcher::FileWatcher()
	: impl_(std::make_unique<Impl>())
{
}

FileWatcher::~FileWatcher() = default;

FileWatcher::FileWatcher(FileWatcher&& other) noexcept = default;
FileWatcher& FileWatcher::operator=(FileWatcher&& other) noexcept = default;

bool FileWatcher::isValid() const noexcept
{
	return impl_ && impl_->isValid();
}

Elv::Io::NativeHandle FileWatcher::nativeHandle() const noexcept
{
	return impl_ ? impl_->nativeHandle() : Elv::Io::InvalidNativeHandle;
}

std::uint32_t FileWatcher::addWatch(std::string_view directory)
{
	return impl_ ? impl_->addWatch(directory) : 0;
}

bool FileWatcher::removeWatch(std::uint32_t watchId)
{
	return impl_ ? impl_->removeWatch(watchId) : false;
}

void FileWatcher::clearWatches()
{
	if (impl_) {
		impl_->clearWatches();
	}
}

std::size_t FileWatcher::watchCount() const noexcept
{
	return impl_ ? impl_->watchCount() : 0;
}

std::size_t FileWatcher::poll(std::vector<FileWatchEvent>& outEvents)
{
	return impl_ ? impl_->poll(outEvents) : 0;
}

// -----------------------------------------------------------------------------
// AssetHotReloader
// -----------------------------------------------------------------------------

AssetHotReloader::AssetHotReloader(std::string rootDirectory)
	: rootDirectory_(std::move(rootDirectory))
{
}

std::string AssetHotReloader::resolveNormalized(std::string_view filePath) const
{
	std::filesystem::path path(filePath);
	if (path.is_relative() && !rootDirectory_.empty()) {
		path = std::filesystem::path(rootDirectory_) / path;
	}
	return normalizePathString(path);
}

bool AssetHotReloader::watchFile(Euph::Asset::AssetId id, std::string_view filePath)
{
	if (id == 0 || filePath.empty()) {
		return false;
	}
	const std::string normalized = resolveNormalized(filePath);
	const std::filesystem::path parent = std::filesystem::path(normalized).parent_path();
	if (parent.empty() || watcher_.addWatch(parent.string()) == 0) {
		return false;
	}
	auto& ids = pathToAssets_[normalized];
	if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
		ids.push_back(id);
	}
	return true;
}

std::size_t AssetHotReloader::watchCatalog(const Euph::Asset::AssetCatalog& catalog)
{
	std::size_t added = 0;
	for (const Euph::Asset::AssetId id : catalog.assetIds()) {
		const Euph::Asset::AssetRecord* record = catalog.find(id);
		if (record == nullptr || record->path.empty()) {
			continue;
		}
		if (watchFile(id, record->path)) {
			++added;
		}
	}
	return added;
}

void AssetHotReloader::clear()
{
	pathToAssets_.clear();
	watcher_.clearWatches();
}

std::size_t AssetHotReloader::pollChangedAssets(std::vector<Euph::Asset::AssetId>& outIds)
{
	outIds.clear();
	std::vector<FileWatchEvent> events;
	watcher_.poll(events);

	for (const auto& ev : events) {
		if (ev.action != FileWatchAction::Created
			&& ev.action != FileWatchAction::Modified
			&& ev.action != FileWatchAction::RenamedTo) {
			continue;
		}
		auto it = pathToAssets_.find(ev.fullPath);
		if (it == pathToAssets_.end()) {
			continue;
		}
		for (const Euph::Asset::AssetId id : it->second) {
			outIds.push_back(id);
		}
	}

	std::sort(outIds.begin(), outIds.end());
	outIds.erase(std::unique(outIds.begin(), outIds.end()), outIds.end());
	return outIds.size();
}

} // namespace Platform
} // namespace Euph
