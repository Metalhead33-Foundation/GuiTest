#ifndef SANDBOX_THEMEHOTRELOADER_HPP
#define SANDBOX_THEMEHOTRELOADER_HPP
/**
 * @file ThemeHotReloader.hpp
 * @brief Live hot-reload adapter for theme JSON and `.lgui` layout files over
 *        @ref Euph::Platform::FileWatcher.
 */
#include <Euphemy/Platform/EuphFileWatcher.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Sandbox {

/** @brief Category of hot-reloaded UI document. */
enum class HotReloadKind : std::uint8_t {
	ThemeJson, /**< Theme definition JSON file. */
	GuiLayout  /**< Declarative `.lgui` control layout file. */
};

/** @brief One coalesced hot-reload event produced by @ref Sandbox::ThemeHotReloader::poll(). */
struct HotReloadEvent {
	/** @brief Document kind that changed on disk. */
	HotReloadKind kind = HotReloadKind::ThemeJson;
	/** @brief Normalized filesystem path that changed. */
	std::filesystem::path path;
};

/** @brief Watches theme JSON and `.lgui` layout files for live development reloads. */
class ThemeHotReloader {
public:
	/** @brief True when the underlying OS directory watcher initialized cleanly. */
	bool isValid() const noexcept { return watcher_.isValid(); }
	/** @brief Watches a theme JSON file for modifications. */
	bool watchThemeFile(const std::filesystem::path& filePath);
	/** @brief Watches a `.lgui` layout file for modifications. */
	bool watchLayoutFile(const std::filesystem::path& filePath);
	/** @brief Clears all watched files and OS directory watches. */
	void clear();
	/** @brief Number of distinct files registered for watching. */
	std::size_t watchedFileCount() const noexcept { return watchedFiles_.size(); }
	/** @brief Drains pending notifications, fires callbacks, and returns changed documents. */
	std::vector<HotReloadEvent> poll();

	/** @brief Invoked for each changed theme JSON file inside @ref poll(). */
	std::function<void(const std::filesystem::path&)> onThemeChanged;
	/** @brief Invoked for each changed `.lgui` layout file inside @ref poll(). */
	std::function<void(const std::filesystem::path&)> onLayoutChanged;

private:
	bool watchFile(HotReloadKind kind, const std::filesystem::path& filePath);
	static std::string normalizePath(const std::filesystem::path& path);

	Euph::Platform::FileWatcher watcher_;
	std::unordered_map<std::string, HotReloadKind> watchedFiles_;
};

} // namespace Sandbox

#endif // SANDBOX_THEMEHOTRELOADER_HPP
