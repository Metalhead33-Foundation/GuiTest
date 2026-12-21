#ifndef LTESCENEPAGING_HPP
#define LTESCENEPAGING_HPP
/**
 * @file LteScenePaging.hpp
 * @brief Scene paging seam: provider contract, page proxy and distance-keyed page table.
 *
 * @section lte_scene_paging_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | scene subtree ownership | `SceneNode`/`SceneGroup` (`LteSceneNode.hpp`) | a second page tree |
 * | residency backend (future) | `Asset::GpuAssetStreamer` | a second loader or thread pool |
 * | node identity | `SceneNodeId` (`LteSceneTypes.hpp`) | a page handle type |
 *
 * Loading is synchronous provider plumbing. TODO: connect `SceneProxy`/`ScenePagedNode` to
 * asynchronous residency/eviction through `Asset::GpuAssetStreamer` and an application policy.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Request passed to a @ref ScenePageProvider. */
struct ScenePageRequest {
	SceneNodeId node = InvalidSceneNodeId;
	std::string pageKey;
	double distance = 0.0;
};

/** @brief Loader/eviction contract for scene pages; an app may implement it over streaming. */
class MH_LOTTE_API ScenePageProvider {
public:
	virtual ~ScenePageProvider() = default;
	/** @brief Loads @p request.pageKey, returning a node subtree or null when unavailable. */
	virtual std::shared_ptr<SceneNode> load(const ScenePageRequest& request) = 0;
	/** @brief Releases a page previously returned by @ref load. */
	virtual void unload(const ScenePageRequest& request) { (void)request; }
};

/**
 * @brief A page slot that can load/unload one subtree through a @ref ScenePageProvider.
 *
 * Loading is synchronous in this seam. TODO: integrate asynchronous residency and eviction
 * with `Asset::GpuAssetStreamer`/`Euphemy` and keep page residency state on the proxy.
 */
class MH_LOTTE_API SceneProxy : public SceneGroup {
public:
	SceneProxy();
	explicit SceneProxy(std::string pageKey,
			std::shared_ptr<ScenePageProvider> provider = {}, std::string name = {});
	~SceneProxy() override = default;

	[[nodiscard]] const std::string& pageKey() const noexcept { return pageKey_; }
	void setPageKey(std::string pageKey) { pageKey_ = std::move(pageKey); }
	void setPageProvider(std::shared_ptr<ScenePageProvider> provider) noexcept
	{
		provider_ = std::move(provider);
	}
	[[nodiscard]] const std::shared_ptr<ScenePageProvider>& pageProvider() const noexcept
	{
		return provider_;
	}
	[[nodiscard]] bool loaded() const noexcept { return loadedNode_ != nullptr; }
	/** @brief Requests @ref pageKey from the provider; returns true when a page was attached. */
	bool requestLoad(double distance = 0.0);
	/** @brief Detaches and unloads the current page. */
	void unload();
	void update(const SceneUpdateContext& context) override;

private:
	std::string pageKey_;
	std::shared_ptr<ScenePageProvider> provider_;
	std::shared_ptr<SceneNode> loadedNode_;
};

/** @brief One distance-keyed page slot for @ref ScenePagedNode. */
struct ScenePageEntry {
	std::string pageKey;      ///< Provider key.
	double maxDistance = 0.0; ///< Largest view distance using this page.
};

/**
 * @brief Distance-indexed page table; the streaming/residency half is deliberately TODO.
 *
 * `selectPage` is the pure selection rule a future pager can use; it does not create nodes or
 * touch `GpuAssetStreamer`.
 */
class MH_LOTTE_API ScenePagedNode : public SceneGroup {
public:
	ScenePagedNode();
	explicit ScenePagedNode(std::string name);
	~ScenePagedNode() override = default;

	void addPage(ScenePageEntry entry);
	[[nodiscard]] const std::vector<ScenePageEntry>& pages() const noexcept { return pages_; }
	/** @brief First page whose maxDistance covers @p distance, or null. */
	[[nodiscard]] const ScenePageEntry* selectPage(double distance) const noexcept;

private:
	std::vector<ScenePageEntry> pages_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEPAGING_HPP
