#include <Lotte/Scene/LteSceneStreaming.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Scene {

namespace {

bool isCpuResident(Euph::Asset::ResidencyState state) noexcept
{
	return state == Euph::Asset::ResidencyState::Resident
		|| state == Euph::Asset::ResidencyState::Evictable;
}

bool isCpuInFlight(Euph::Asset::ResidencyState state) noexcept
{
	return state == Euph::Asset::ResidencyState::Requested
		|| state == Euph::Asset::ResidencyState::WaitingDependencies
		|| state == Euph::Asset::ResidencyState::LoadingIO
		|| state == Euph::Asset::ResidencyState::Decoding
		|| state == Euph::Asset::ResidencyState::WaitingCommit
		|| state == Euph::Asset::ResidencyState::Committing;
}

bool isGpuResident(Lotte::Asset::GpuResidencyState state) noexcept
{
	return state == Lotte::Asset::GpuResidencyState::Resident
		|| state == Lotte::Asset::GpuResidencyState::Evictable;
}

void collectCpuAssets(const PageAssetBinding& binding,
		std::vector<Euph::Asset::AssetId>& out)
{
	const auto pushUnique = [&out](Euph::Asset::AssetId id) {
		if (id == 0)
			return;
		if (std::find(out.begin(), out.end(), id) == out.end())
			out.push_back(id);
	};
	pushUnique(binding.cpuAssetId);
	for (Euph::Asset::AssetId id : binding.gpuBufferAssets)
		pushUnique(id);
	for (Euph::Asset::AssetId id : binding.gpuTextureAssets)
		pushUnique(id);
}

} // namespace

StreamingScenePageProvider::StreamingScenePageProvider(
		Euph::Asset::ResourceRegistry& registry,
		Euph::Asset::StreamingScheduler& scheduler,
		Lotte::Asset::GpuAssetStreamer* gpuStreamer,
		PageNodeBuilder builder,
		Euph::Asset::ResidencyManager* residency)
	: registry_(registry)
	, scheduler_(scheduler)
	, gpuStreamer_(gpuStreamer)
	, residency_(residency)
	, builder_(std::move(builder))
{
}

void StreamingScenePageProvider::registerPage(PageAssetBinding binding)
{
	if (binding.pageKey.empty())
		return;
	std::string key = binding.pageKey;
	bindings_[std::move(key)] = std::move(binding);
}

bool StreamingScenePageProvider::unregisterPage(std::string_view pageKey)
{
	const std::string key(pageKey);
	const auto it = bindings_.find(key);
	if (it == bindings_.end())
		return false;
	bindings_.erase(it);
	return true;
}

Euph::Asset::StreamPriority StreamingScenePageProvider::priorityFromDistance(
		double distance) noexcept
{
	const double clamped = std::max(distance, 0.0);
	const int score = static_cast<int>(std::clamp(10000.0 - clamped, 0.0, 10000.0));
	return Euph::Asset::StreamPriority { score };
}

void StreamingScenePageProvider::releasePageResources(PageState& state,
		bool cancelInFlight, bool markEvictable)
{
	if (gpuStreamer_ != nullptr) {
		if (cancelInFlight) {
			for (Euph::Asset::AssetId id : state.gpuQueued)
				(void)gpuStreamer_->cancelUpload(id);
		}
		for (Euph::Asset::AssetId id : state.gpuRetained) {
			(void)gpuStreamer_->release(id);
			if (markEvictable && gpuStreamer_->strongRefs(id) == 0u)
				(void)gpuStreamer_->makeEvictable(id);
		}
	}
	if (cancelInFlight) {
		for (Euph::Asset::AssetId id : state.cpuRequested) {
			const auto cpuState = registry_.state(id);
			if (isCpuInFlight(cpuState))
				(void)scheduler_.cancel(id);
		}
	}
	for (Euph::Asset::AssetId id : state.cpuRetained) {
		(void)registry_.release(id);
		if (markEvictable && residency_ != nullptr)
			(void)residency_->makeEvictable(id);
	}
	state.cpuRequested.clear();
	state.cpuRetained.clear();
	state.gpuQueued.clear();
	state.gpuRetained.clear();
}

std::shared_ptr<SceneNode> StreamingScenePageProvider::load(const ScenePageRequest& request)
{
	bool stillLoading = false;
	return pollLoad(request, stillLoading);
}

std::shared_ptr<SceneNode> StreamingScenePageProvider::pollLoad(
		const ScenePageRequest& request, bool& stillLoading)
{
	stillLoading = false;
	const auto bindingIt = bindings_.find(request.pageKey);
	if (bindingIt == bindings_.end())
		return nullptr;
	const PageAssetBinding& binding = bindingIt->second;
	const Euph::Asset::StreamPriority priority = priorityFromDistance(request.distance);

	PageState& state = pending_[request.pageKey];
	std::vector<Euph::Asset::AssetId> cpuAssets;
	collectCpuAssets(binding, cpuAssets);

	bool anyCpuPending = false;
	for (Euph::Asset::AssetId id : cpuAssets) {
		const Euph::Asset::ResidencyState cpuState = registry_.state(id);
		if (cpuState == Euph::Asset::ResidencyState::Failed) {
			releasePageResources(state, true, true);
			pending_.erase(request.pageKey);
			return nullptr;
		}
		if (isCpuResident(cpuState)) {
			if (state.cpuRetained.insert(id).second)
				(void)registry_.retain(id);
			continue;
		}
		anyCpuPending = true;
		if (!isCpuInFlight(cpuState)) {
			if (state.cpuRequested.insert(id).second) {
				if (!scheduler_.request(id, priority)) {
					releasePageResources(state, true, true);
					pending_.erase(request.pageKey);
					return nullptr;
				}
			}
		} else {
			state.cpuRequested.insert(id);
		}
	}

	if (anyCpuPending) {
		stillLoading = true;
		return nullptr;
	}

	bool anyGpuPending = false;
	if (gpuStreamer_ != nullptr) {
		const auto checkGpuAsset = [&](Euph::Asset::AssetId id, bool isTexture) -> bool {
			if (id == 0)
				return true;
			const auto gpuState = gpuStreamer_->state(id);
			if (gpuState == Lotte::Asset::GpuResidencyState::Failed)
				return false;
			if (isGpuResident(gpuState)) {
				if (state.gpuRetained.insert(id).second)
					(void)gpuStreamer_->retain(id);
				return true;
			}
			anyGpuPending = true;
			if (gpuState == Lotte::Asset::GpuResidencyState::Missing) {
				const bool queued = isTexture
					? gpuStreamer_->requestTexture(id, binding.textureOptions, priority)
					: gpuStreamer_->requestBuffer(id, binding.bufferOptions, priority);
				if (!queued)
					return false;
				state.gpuQueued.insert(id);
			} else if (gpuState == Lotte::Asset::GpuResidencyState::QueuedUpload) {
				gpuStreamer_->setPriority(id, priority);
				state.gpuQueued.insert(id);
			}
			return true;
		};

		for (Euph::Asset::AssetId id : binding.gpuBufferAssets) {
			if (!checkGpuAsset(id, false)) {
				releasePageResources(state, true, true);
				pending_.erase(request.pageKey);
				return nullptr;
			}
		}
		for (Euph::Asset::AssetId id : binding.gpuTextureAssets) {
			if (!checkGpuAsset(id, true)) {
				releasePageResources(state, true, true);
				pending_.erase(request.pageKey);
				return nullptr;
			}
		}
	}

	if (anyGpuPending) {
		stillLoading = true;
		return nullptr;
	}

	std::shared_ptr<SceneNode> node;
	if (builder_)
		node = builder_(request, binding, registry_, gpuStreamer_);
	if (!node) {
		releasePageResources(state, false, true);
		pending_.erase(request.pageKey);
		return nullptr;
	}
	state.gpuQueued.clear();
	active_[request.pageKey] = std::move(state);
	pending_.erase(request.pageKey);
	stillLoading = false;
	return node;
}

void StreamingScenePageProvider::cancelLoad(const ScenePageRequest& request)
{
	const auto it = pending_.find(request.pageKey);
	if (it == pending_.end())
		return;
	releasePageResources(it->second, true, true);
	pending_.erase(it);
}

void StreamingScenePageProvider::unload(const ScenePageRequest& request)
{
	const auto pendingIt = pending_.find(request.pageKey);
	if (pendingIt != pending_.end()) {
		releasePageResources(pendingIt->second, true, true);
		pending_.erase(pendingIt);
	}
	const auto activeIt = active_.find(request.pageKey);
	if (activeIt != active_.end()) {
		releasePageResources(activeIt->second, false, true);
		active_.erase(activeIt);
	}
}

} // namespace Scene
} // namespace Lotte
