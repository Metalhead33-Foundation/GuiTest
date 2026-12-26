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
 * | residency budget/eviction order | `ScenePagePolicy`, `ScenePager` (this file) | a second streaming policy |
 * | distance metric | `Elv::Util::Aabb::centre` + `glm::length` | a second distance rule |
 * | node identity | `SceneNodeId` (`LteSceneTypes.hpp`) | a page handle type |
 *
 * Loading is still a synchronous `ScenePageProvider::load` call; what the pager adds is the
 * *residency* half: each proxy carries its state (`ScenePageResidency`) and last-touched frame,
 * and `ScenePager::update` decides what stays resident - a distance range, a resident-page
 * budget, and an eviction order (farthest first or least recently touched). The provider
 * boundary is where `Asset::GpuAssetStreamer` goes when an application wants asynchronous
 * uploads; the policy and the residency table do not change then.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <glm/glm.hpp>
#include <cstdint>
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
	/** @brief Returns true when loads advance incrementally via @ref pollLoad. */
	[[nodiscard]] virtual bool isAsync() const noexcept { return false; }
	/** @brief Loads @p request.pageKey, returning a node subtree or null when unavailable. */
	virtual std::shared_ptr<SceneNode> load(const ScenePageRequest& request) = 0;
	/**
	 * @brief Polls or starts an asynchronous page load.
	 * @param request Page request.
	 * @param stillLoading Set true when the page is still pending and should be polled again.
	 * @return The built subtree once ready, or `nullptr` while pending or on failure.
	 */
	virtual std::shared_ptr<SceneNode> pollLoad(const ScenePageRequest& request,
			bool& stillLoading)
	{
		stillLoading = false;
		return load(request);
	}
	/** @brief Cancels an in-flight asynchronous load previously started by @ref pollLoad. */
	virtual void cancelLoad(const ScenePageRequest& request) { (void)request; }
	/** @brief Releases a page previously returned by @ref load or @ref pollLoad. */
	virtual void unload(const ScenePageRequest& request) { (void)request; }
};

/** @brief Whether a page slot currently holds its subtree or is loading asynchronously. */
enum class ScenePageResidency : std::uint8_t {
	Unloaded = 0, ///< No subtree attached (`SceneProxy::loaded()` false).
	Resident = 1, ///< The provider's subtree is attached as the proxy's child.
	Loading = 2   ///< An asynchronous load is in flight through @ref ScenePageProvider::pollLoad.
};

/**
 * @brief A page slot that can load/unload one subtree through a @ref ScenePageProvider.
 *
 * Loading is synchronous in this seam; the slot carries its residency state
 * (@ref residency) and the frame it was last wanted (@ref lastTouchedFrame), which is what
 * @ref ScenePager's budget/LRU eviction orders by.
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
	/** @brief True while an asynchronous load is in flight. */
	[[nodiscard]] bool loading() const noexcept { return loading_; }
	/** @brief The slot's residency state: `Resident`, `Loading`, or `Unloaded`. */
	[[nodiscard]] ScenePageResidency residency() const noexcept
	{
		if (loadedNode_ != nullptr)
			return ScenePageResidency::Resident;
		return loading_ ? ScenePageResidency::Loading : ScenePageResidency::Unloaded;
	}
	/** @brief The frame the slot was last requested or touched (0 before the first). */
	[[nodiscard]] std::uint64_t lastTouchedFrame() const noexcept { return lastTouchedFrame_; }
	/** @brief Marks the slot as used this frame (what the least-recently-touched order reads). */
	void touch(std::uint64_t frame) noexcept { lastTouchedFrame_ = frame; }
	/**
	 * @brief Requests @ref pageKey from the provider; returns true when a page was attached.
	 * @param distance View distance the pager measured for the slot (passed to the provider).
	 * @param frame Frame stamp recorded as @ref lastTouchedFrame; the pager passes the frame
	 *        it is updating for.
	 */
	bool requestLoad(double distance = 0.0, std::uint64_t frame = 0);
	/** @brief Detaches and unloads the current page, or cancels an in-flight async load. */
	void unload();
	void update(const SceneUpdateContext& context) override;

private:
	std::string pageKey_;
	std::shared_ptr<ScenePageProvider> provider_;
	std::shared_ptr<SceneNode> loadedNode_;
	std::uint64_t lastTouchedFrame_ = 0;
	bool loading_ = false;
};

/** @brief One distance-keyed page slot for @ref ScenePagedNode. */
struct ScenePageEntry {
	std::string pageKey;      ///< Provider key.
	double maxDistance = 0.0; ///< Largest view distance using this page.
};

/**
 * @brief Distance-indexed page table: which page key a view distance selects.
 *
 * `selectPage` is the pure selection rule; @ref ScenePager drives the residency of the
 * `SceneProxy` slots that hold the pages.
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

/**
 * @brief Residency policy for @ref ScenePager, with a budget, a distance range and an eviction order.
 *
 * `maxResidentPages == 0` and `maxResidentDistance <= 0` are "no limit" on their axis, so a
 * policy with both defaults leaves the distance and budget rules off.
 */
struct ScenePagePolicy {
	/// @brief Resident-page budget; `0` is unlimited.
	std::size_t maxResidentPages = 8;
	/// @brief Pages farther than this from the view are unwanted and evicted; `<= 0` disables.
	double maxResidentDistance = 0.0;
	/// @brief Evict the farthest resident page first (true) or the least recently touched (false).
	bool farthestFirst = true;
};

/** @brief What one @ref ScenePager::update changed. */
struct ScenePagerStats {
	std::size_t loaded = 0;   ///< Pages attached from their provider this update.
	std::size_t unloaded = 0; ///< Resident pages released this update.
	std::size_t resident = 0; ///< Resident pages after the update.
	std::size_t loading = 0;  ///< Pages still loading asynchronously after the update.
	std::size_t canceled = 0; ///< In-flight async loads canceled this update.
};

/**
 * @brief Distance-keyed residency manager for `SceneProxy` pages.
 *
 * One @ref update walks the registered slots: a page inside the distance range is *wanted*;
 * unwanted resident pages are unloaded, the resident set is trimmed to the page budget (farthest
 * first, or least recently touched), and wanted non-resident pages are loaded nearest first
 * while the budget lasts. The wanted resident pages are then stamped with the frame, which is
 * what makes the least-recently-touched option work across updates. Nothing here touches a GPU:
 * the slots' provider is the only place a streamer plugs in.
 */
class MH_LOTTE_API ScenePager {
public:
	/** @brief Adds a slot; ignores null and duplicates. */
	void add(std::shared_ptr<SceneProxy> proxy);
	/** @brief Removes a slot (it is not unloaded); returns false when it was not registered. */
	bool remove(const SceneProxy* proxy);
	void clear() noexcept { proxies_.clear(); }
	[[nodiscard]] std::size_t size() const noexcept { return proxies_.size(); }
	[[nodiscard]] const std::vector<std::shared_ptr<SceneProxy>>& proxies() const noexcept
	{
		return proxies_;
	}
	/**
	 * @brief Distance from @p viewPosition to @p proxy.
	 * @return The distance to the proxy's world-bounds centre, or to its world translation when
	 *         it has no bounds yet.
	 */
	[[nodiscard]] static double pageDistance(const SceneProxy& proxy,
			const glm::dvec3& viewPosition) noexcept;
	/** @brief Runs one residency pass; returns what it loaded and unloaded. */
	ScenePagerStats update(const glm::dvec3& viewPosition, std::uint64_t frame,
			const ScenePagePolicy& policy = {});
	/** @brief Number of registered slots that are currently resident. */
	[[nodiscard]] std::size_t residentCount() const noexcept;
	/** @brief Number of registered slots with an in-flight async load. */
	[[nodiscard]] std::size_t loadingCount() const noexcept;

private:
	std::vector<std::shared_ptr<SceneProxy>> proxies_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEPAGING_HPP
