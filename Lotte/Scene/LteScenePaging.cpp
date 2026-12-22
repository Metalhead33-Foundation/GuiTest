#include <Lotte/Scene/LteScenePaging.hpp>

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

bool SceneProxy::requestLoad(double distance)
{
	if (provider_ == nullptr || pageKey_.empty() || loadedNode_ != nullptr)
		return loadedNode_ != nullptr;
	ScenePageRequest request;
	request.node = id();
	request.pageKey = pageKey_;
	request.distance = distance;
	std::shared_ptr<SceneNode> node = provider_->load(request);
	if (!node || !addChild(node))
		return false;
	loadedNode_ = std::move(node);
	return true;
}

void SceneProxy::unload()
{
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
	// TODO: drive requestLoad/unload from an application-supplied visibility/page policy and
	// connect this seam to Asset::GpuAssetStreamer's asynchronous residency.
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

} // namespace Scene
} // namespace Lotte
