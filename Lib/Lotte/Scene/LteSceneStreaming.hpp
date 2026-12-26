#ifndef LTESCENESTREAMING_HPP
#define LTESCENESTREAMING_HPP
/**
 * @file LteSceneStreaming.hpp
 * @brief Asynchronous `ScenePageProvider` wired to Euphemy's `StreamingScheduler` and Lotte's
 *        `GpuAssetStreamer`.
 *
 * `ScenePager` (`Scene/LteScenePaging.hpp`) owns the distance/budget/LRU residency policy; this
 * adapter bridges its `pollLoad` / `cancelLoad` / `unload` hooks onto the two existing streamers:
 *
 * 1. Requests all declared CPU assets via `Euph::Asset::StreamingScheduler::request` with a
 *    priority derived inversely from `ScenePageRequest::distance`.
 * 2. Retains CPU strong references once each asset becomes resident and queues GPU buffer/texture
 *    uploads on `Lotte::Asset::GpuAssetStreamer`.
 * 3. Returns `stillLoading = true` while any CPU or GPU asset is still pending/recorded.
 * 4. Once every required asset is resident, retains GPU strong references and calls the caller's
 *    `PageNodeBuilder` to construct the attached `SceneNode` subtree.
 * 5. On `cancelLoad` / `unload`, cancels queued work, releases strong references, and marks
 *    resources evictable so budgets can reclaim them.
 *
 * @section lte_scene_streaming_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | distance/budget/LRU policy | `ScenePager`, `SceneProxy` (`Scene/LteScenePaging.hpp`) | a second pager |
 * | CPU streaming and residency | `Euph::Asset::StreamingScheduler`, `ResourceRegistry`, `ResidencyManager` | a second load queue |
 * | GPU upload scheduling | `Lotte::Asset::GpuAssetStreamer` (`Asset/LteGpuAssetStreamer.hpp`) | a second upload bridge |
 */
#include <Lotte/Asset/LteGpuAssetStreamer.hpp>
#include <Lotte/Scene/LteScenePaging.hpp>
#include <Euphemy/Asset/EuphAssetRuntime.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Asset binding describing the CPU and GPU resources owned by one scene page. */
struct PageAssetBinding {
	/// @brief Provider key matching `SceneProxy::pageKey()`.
	std::string pageKey;
	/// @brief Optional CPU-only payload asset (for example a parsed page manifest or mesh blob).
	Euph::Asset::AssetId cpuAssetId = 0;
	/// @brief Asset ids streamed into GPU buffers via `GpuAssetStreamer::requestBuffer`.
	std::vector<Euph::Asset::AssetId> gpuBufferAssets;
	/// @brief Asset ids streamed into GPU textures via `GpuAssetStreamer::requestTexture`.
	std::vector<Euph::Asset::AssetId> gpuTextureAssets;
	/// @brief Buffer upload options applied to @ref gpuBufferAssets.
	Lotte::Asset::BufferUploadOptions bufferOptions {};
	/// @brief Texture upload options applied to @ref gpuTextureAssets.
	Lotte::Asset::TextureUploadOptions textureOptions {};
};

/** @brief Builds the `SceneNode` subtree once all CPU and GPU assets of a page are resident. */
using PageNodeBuilder = std::function<std::shared_ptr<SceneNode>(
		const ScenePageRequest& request,
		const PageAssetBinding& binding,
		const Euph::Asset::ResourceRegistry& registry,
		const Lotte::Asset::GpuAssetStreamer* gpuStreamer)>;

/**
 * @brief Asynchronous `ScenePageProvider` backed by `StreamingScheduler` and `GpuAssetStreamer`.
 *
 * The caller continues to pump `StreamingScheduler::pollCompletions()`, record/commit
 * `GpuAssetStreamer` batches, and call `ScenePager::update()` each frame.
 */
class MH_LOTTE_API StreamingScenePageProvider final : public ScenePageProvider {
public:
	/**
	 * @brief Creates the provider.
	 * @param registry CPU asset registry (must outlive the provider).
	 * @param scheduler CPU streaming scheduler (must outlive the provider).
	 * @param gpuStreamer Optional GPU asset streamer (must outlive the provider when non-null).
	 * @param builder Callback invoked once all required CPU and GPU assets are resident.
	 * @param residency Optional CPU residency manager used to mark assets evictable on unload.
	 */
	StreamingScenePageProvider(Euph::Asset::ResourceRegistry& registry,
			Euph::Asset::StreamingScheduler& scheduler,
			Lotte::Asset::GpuAssetStreamer* gpuStreamer,
			PageNodeBuilder builder,
			Euph::Asset::ResidencyManager* residency = nullptr);

	/** @brief Registers or replaces the asset binding for @p binding.pageKey. */
	void registerPage(PageAssetBinding binding);
	/** @brief Removes the binding for @p pageKey; returns false if unknown. */
	bool unregisterPage(std::string_view pageKey);

	[[nodiscard]] bool isAsync() const noexcept override { return true; }
	std::shared_ptr<SceneNode> load(const ScenePageRequest& request) override;
	std::shared_ptr<SceneNode> pollLoad(const ScenePageRequest& request,
			bool& stillLoading) override;
	void cancelLoad(const ScenePageRequest& request) override;
	void unload(const ScenePageRequest& request) override;

	/** @brief Number of pages currently waiting for CPU or GPU streaming. */
	[[nodiscard]] std::size_t pendingPageCount() const noexcept { return pending_.size(); }
	/** @brief Number of pages currently built and retaining strong references. */
	[[nodiscard]] std::size_t activePageCount() const noexcept { return active_.size(); }

private:
	struct PageState {
		std::unordered_set<Euph::Asset::AssetId> cpuRequested;
		std::unordered_set<Euph::Asset::AssetId> cpuRetained;
		std::unordered_set<Euph::Asset::AssetId> gpuQueued;
		std::unordered_set<Euph::Asset::AssetId> gpuRetained;
	};

	static Euph::Asset::StreamPriority priorityFromDistance(double distance) noexcept;
	void releasePageResources(PageState& state, bool cancelInFlight, bool markEvictable);

	Euph::Asset::ResourceRegistry& registry_;
	Euph::Asset::StreamingScheduler& scheduler_;
	Lotte::Asset::GpuAssetStreamer* gpuStreamer_ = nullptr;
	Euph::Asset::ResidencyManager* residency_ = nullptr;
	PageNodeBuilder builder_;
	std::unordered_map<std::string, PageAssetBinding> bindings_;
	std::unordered_map<std::string, PageState> pending_;
	std::unordered_map<std::string, PageState> active_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENESTREAMING_HPP
