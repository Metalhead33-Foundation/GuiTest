#include "WasmRuntimeHostConfig.hpp"
#include <algorithm>

namespace Mh::Scripting::Wasm {

RuntimeHostConfig*& RuntimeHostConfig::activeTraceOwner() noexcept
{
	static RuntimeHostConfig* owner = nullptr;
	return owner;
}

RuntimeHostConfig::~RuntimeHostConfig()
{
	uninstallProfilerTraceHook();
}

WASM::RuntimeConfig RuntimeHostConfig::loadFromConfiguration(const Euph::Conf::Configuration& config,
															 std::string_view sectionName)
{
	return WASM::RuntimeConfig::fromConfiguration(config, sectionName);
}

void RuntimeHostConfig::applyReservedMemoryPolicy(WASM::Store& store) noexcept
{
	store.setMemoryAllocationPolicy(WASM::MemoryAllocationPolicy::Reserved);
}

void RuntimeHostConfig::installProfilerTraceHook(Elv::Util::Profiler* profiler) noexcept
{
	profiler_ = profiler;
	activeTraceOwner() = this;
	WASM::setTraceCallback(&RuntimeHostConfig::traceTrampoline);
}

void RuntimeHostConfig::uninstallProfilerTraceHook() noexcept
{
	if (activeTraceOwner() == this) {
		WASM::setTraceCallback(nullptr);
		activeTraceOwner() = nullptr;
	}
	profiler_ = nullptr;
}

void RuntimeHostConfig::traceTrampoline(std::uint32_t immediate)
{
	RuntimeHostConfig* owner = activeTraceOwner();
	if (owner == nullptr) {
		return;
	}
	owner->traceCount_.fetch_add(1u, std::memory_order_relaxed);
	owner->lastImmediate_.store(immediate, std::memory_order_relaxed);
	if (owner->profiler_ != nullptr && owner->profiler_->isEnabled()) {
		owner->profiler_->setCounter("wasm.trace", static_cast<double>(immediate), "imm");
	}
}

bool RuntimeHostConfig::watchModulePath(const std::filesystem::path& path,
										std::function<void(const std::filesystem::path&)> onChanged)
{
	if (!watcher_.isValid() || !onChanged) {
		return false;
	}
	const std::filesystem::path normalized = path.lexically_normal();
	const std::filesystem::path dir = normalized.has_parent_path()
		? normalized.parent_path()
		: std::filesystem::path(".");
	const std::string dirStr = dir.generic_string();
	if (watchedDirs_.find(dirStr) == watchedDirs_.end()) {
		const std::uint32_t watchId = watcher_.addWatch(dirStr);
		if (watchId == 0) {
			return false;
		}
		watchedDirs_.emplace(dirStr, watchId);
	}
	watchedFiles_.insert_or_assign(normalized.generic_string(), std::move(onChanged));
	return true;
}

std::size_t RuntimeHostConfig::pollReloads()
{
	if (!watcher_.isValid()) {
		return 0;
	}
	std::vector<Euph::Platform::FileWatchEvent> events;
	watcher_.poll(events);
	std::size_t fired = 0;
	for (const auto& ev : events) {
		if (ev.action != Euph::Platform::FileWatchAction::Modified
			&& ev.action != Euph::Platform::FileWatchAction::Created
			&& ev.action != Euph::Platform::FileWatchAction::RenamedTo) {
			continue;
		}
		const std::string key = std::filesystem::path(ev.fullPath).lexically_normal().generic_string();
		auto it = watchedFiles_.find(key);
		if (it != watchedFiles_.end()) {
			it->second(std::filesystem::path(key));
			++fired;
		}
	}
	return fired;
}

} // namespace Mh::Scripting::Wasm
