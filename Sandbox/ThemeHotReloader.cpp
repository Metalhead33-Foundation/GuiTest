#include "ThemeHotReloader.hpp"
#include <unordered_set>

namespace Sandbox {

std::string ThemeHotReloader::normalizePath(const std::filesystem::path& path)
{
	std::error_code ec;
	const std::filesystem::path canonical = std::filesystem::weakly_canonical(path, ec);
	if (!ec) {
		return canonical.lexically_normal().string();
	}
	return path.lexically_normal().string();
}

bool ThemeHotReloader::watchFile(HotReloadKind kind, const std::filesystem::path& filePath)
{
	if (!watcher_.isValid() || filePath.empty()) {
		return false;
	}
	const std::filesystem::path parent = filePath.parent_path().empty()
		? std::filesystem::path(".") : filePath.parent_path();
	std::error_code ec;
	if (!std::filesystem::exists(parent, ec) || !std::filesystem::is_directory(parent, ec)) {
		return false;
	}
	if (watcher_.addWatch(parent.string()) == 0) {
		return false;
	}
	watchedFiles_[normalizePath(filePath)] = kind;
	return true;
}

bool ThemeHotReloader::watchThemeFile(const std::filesystem::path& filePath)
{
	return watchFile(HotReloadKind::ThemeJson, filePath);
}

bool ThemeHotReloader::watchLayoutFile(const std::filesystem::path& filePath)
{
	return watchFile(HotReloadKind::GuiLayout, filePath);
}

void ThemeHotReloader::clear()
{
	watchedFiles_.clear();
	watcher_.clearWatches();
}

std::vector<HotReloadEvent> ThemeHotReloader::poll()
{
	std::vector<HotReloadEvent> out;
	if (!watcher_.isValid() || watchedFiles_.empty()) {
		return out;
	}
	std::vector<Euph::Platform::FileWatchEvent> raw;
	watcher_.poll(raw);
	if (raw.empty()) {
		return out;
	}
	std::unordered_set<std::string> emitted;
	for (const Euph::Platform::FileWatchEvent& ev : raw) {
		if (ev.action != Euph::Platform::FileWatchAction::Created
			&& ev.action != Euph::Platform::FileWatchAction::Modified
			&& ev.action != Euph::Platform::FileWatchAction::RenamedTo) {
			continue;
		}
		const std::string key = normalizePath(std::filesystem::path(ev.fullPath));
		const auto found = watchedFiles_.find(key);
		if (found == watchedFiles_.end()) {
			continue;
		}
		if (!emitted.insert(key).second) {
			continue;
		}
		out.push_back(HotReloadEvent{ found->second, std::filesystem::path(key) });
	}
	for (const HotReloadEvent& event : out) {
		if (event.kind == HotReloadKind::ThemeJson && onThemeChanged) {
			onThemeChanged(event.path);
		} else if (event.kind == HotReloadKind::GuiLayout && onLayoutChanged) {
			onLayoutChanged(event.path);
		}
	}
	return out;
}

} // namespace Sandbox
