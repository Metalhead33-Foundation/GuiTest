#include <Lotte/Scene/LteScenePaging.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <algorithm>

namespace Lotte {
namespace Scene {

SceneProxy::SceneProxy() = default;

SceneProxy::SceneProxy(std::string pageKey, std::shared_ptr<ScenePageProvider> provider,
		std::string name)
	: SceneGroup(std::move(name))
	, pageKey_(std::move(pageKey))
	, provider_(std::move(provider))
{
}

bool SceneProxy::requestLoad(double distance, std::uint64_t frame)
{
	lastTouchedFrame_ = frame;
	if (provider_ == nullptr || pageKey_.empty() || loadedNode_ != nullptr)
		return loadedNode_ != nullptr;
	ScenePageRequest request;
	request.node = id();
	request.pageKey = pageKey_;
	request.distance = distance;
	std::shared_ptr<SceneNode> node;
	if (provider_->isAsync()) {
		bool stillLoading = false;
		node = provider_->pollLoad(request, stillLoading);
		if (!node) {
			loading_ = stillLoading;
			return false;
		}
		loading_ = false;
	} else {
		node = provider_->load(request);
		loading_ = false;
		if (!node)
			return false;
	}
	if (!addChild(node))
		return false;
	loadedNode_ = std::move(node);
	return true;
}

void SceneProxy::unload()
{
	if (loading_) {
		if (provider_ != nullptr) {
			ScenePageRequest request;
			request.node = id();
			request.pageKey = pageKey_;
			provider_->cancelLoad(request);
		}
		loading_ = false;
	}
	if (loadedNode_ == nullptr)
		return;
	if (provider_ != nullptr) {
		ScenePageRequest request;
		request.node = id();
		request.pageKey = pageKey_;
		provider_->unload(request);
	}
	removeChild(loadedNode_.get());
	loadedNode_.reset();
}

void SceneProxy::update(const SceneUpdateContext& context)
{
	// A resident page is "in use" for the frame its subtree updates in; the pager reads this
	// stamp for the least-recently-touched eviction order.
	if (loadedNode_ != nullptr)
		lastTouchedFrame_ = context.frame;
	SceneGroup::update(context);
}

ScenePagedNode::ScenePagedNode() = default;

ScenePagedNode::ScenePagedNode(std::string name)
	: SceneGroup(std::move(name))
{
}

void ScenePagedNode::addPage(ScenePageEntry entry)
{
	if (entry.pageKey.empty())
		return;
	pages_.push_back(std::move(entry));
}

const ScenePageEntry* ScenePagedNode::selectPage(double distance) const noexcept
{
	for (const ScenePageEntry& page : pages_) {
		if (page.maxDistance <= 0.0 || distance <= page.maxDistance)
			return &page;
	}
	return nullptr;
}

void ScenePager::add(std::shared_ptr<SceneProxy> proxy)
{
	if (proxy == nullptr)
		return;
	for (const std::shared_ptr<SceneProxy>& existing : proxies_) {
		if (existing.get() == proxy.get())
			return;
	}
	proxies_.push_back(std::move(proxy));
}

bool ScenePager::remove(const SceneProxy* proxy)
{
	const auto found = std::find_if(proxies_.begin(), proxies_.end(),
		[proxy](const std::shared_ptr<SceneProxy>& entry) { return entry.get() == proxy; });
	if (found == proxies_.end())
		return false;
	proxies_.erase(found);
	return true;
}

double ScenePager::pageDistance(const SceneProxy& proxy, const glm::dvec3& viewPosition) noexcept
{
	const Elv::Util::Aabb& bounds = proxy.worldBounds();
	if (!bounds.isEmpty()) {
		const glm::vec3 centre = bounds.centre();
		return glm::length(glm::dvec3(centre) - viewPosition);
	}
	return glm::length(glm::dvec3(proxy.worldMatrix()[3]) - viewPosition);
}

std::size_t ScenePager::residentCount() const noexcept
{
	return static_cast<std::size_t>(std::count_if(proxies_.begin(), proxies_.end(),
		[](const std::shared_ptr<SceneProxy>& proxy) {
			return proxy != nullptr && proxy->loaded();
		}));
}

std::size_t ScenePager::loadingCount() const noexcept
{
	return static_cast<std::size_t>(std::count_if(proxies_.begin(), proxies_.end(),
		[](const std::shared_ptr<SceneProxy>& proxy) {
			return proxy != nullptr && proxy->loading();
		}));
}

ScenePagerStats ScenePager::update(const glm::dvec3& viewPosition, std::uint64_t frame,
		const ScenePagePolicy& policy)
{
	struct Entry {
		SceneProxy* proxy = nullptr;
		double distance = 0.0;
		bool wanted = false;
		std::uint64_t touched = 0;
	};
	std::vector<Entry> entries;
	entries.reserve(proxies_.size());
	for (const std::shared_ptr<SceneProxy>& proxy : proxies_) {
		if (proxy == nullptr)
			continue;
		Entry entry;
		entry.proxy = proxy.get();
		entry.distance = pageDistance(*proxy, viewPosition);
		// A non-positive range disables distance eviction: every page is wanted then.
		entry.wanted = policy.maxResidentDistance <= 0.0
			|| entry.distance <= policy.maxResidentDistance;
		entry.touched = proxy->lastTouchedFrame();
		entries.push_back(entry);
	}
	ScenePagerStats stats;

	// 1. Distance eviction: a resident page outside the range is released at once, and any
	//    in-flight async load outside the range is canceled.
	for (const Entry& entry : entries) {
		if (!entry.wanted && (entry.proxy->loaded() || entry.proxy->loading())) {
			const bool wasLoaded = entry.proxy->loaded();
			const bool wasLoading = entry.proxy->loading();
			entry.proxy->unload();
			if (wasLoaded)
				++stats.unloaded;
			if (wasLoading)
				++stats.canceled;
		}
	}

	// 2. Budget eviction: trim the resident set to the page budget. The order is the policy's
	//    - farthest first, or the least recently touched - with the other key as the tie-break.
	if (policy.maxResidentPages > 0) {
		std::vector<Entry> resident;
		for (const Entry& entry : entries) {
			if (entry.proxy->loaded())
				resident.push_back(entry);
		}
		if (resident.size() > policy.maxResidentPages) {
			std::sort(resident.begin(), resident.end(),
				[&policy](const Entry& a, const Entry& b) {
					if (a.distance != b.distance && policy.farthestFirst)
						return a.distance > b.distance;
					if (a.touched != b.touched)
						return a.touched < b.touched;
					return a.distance > b.distance;
				});
			const std::size_t excess = resident.size() - policy.maxResidentPages;
			for (std::size_t index = 0; index < excess; ++index) {
				resident[index].proxy->unload();
				++stats.unloaded;
			}
		}
	}

	// 3. Loading: poll already-loading pages first, then wanted unloaded pages nearest first,
	//    while the budget lasts.
	std::vector<Entry> candidates;
	for (const Entry& entry : entries) {
		if (entry.wanted && !entry.proxy->loaded())
			candidates.push_back(entry);
	}
	std::sort(candidates.begin(), candidates.end(), [](const Entry& a, const Entry& b) {
		const bool aLoading = a.proxy->loading();
		const bool bLoading = b.proxy->loading();
		if (aLoading != bLoading)
			return aLoading;
		if (a.distance != b.distance)
			return a.distance < b.distance;
		return a.touched > b.touched;
	});
	std::size_t resident = static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(),
		[](const Entry& entry) { return entry.proxy->loaded(); }));
	std::size_t inFlight = 0;
	for (const Entry& candidate : candidates) {
		if (policy.maxResidentPages > 0 && resident + inFlight >= policy.maxResidentPages) {
			if (candidate.proxy->loading()) {
				candidate.proxy->unload();
				++stats.canceled;
			}
			continue;
		}
		if (candidate.proxy->requestLoad(candidate.distance, frame)) {
			++stats.loaded;
			++resident;
		} else if (candidate.proxy->loading()) {
			++inFlight;
		}
	}

	// 4. Stamp the wanted resident pages: the next update's least-recently-touched key.
	for (const Entry& entry : entries) {
		if (entry.proxy->loaded() && entry.wanted)
			entry.proxy->touch(frame);
	}
	stats.resident = resident;
	stats.loading = inFlight;
	return stats;
}

} // namespace Scene
} // namespace Lotte
