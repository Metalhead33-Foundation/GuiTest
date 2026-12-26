#ifndef MH_SCRIPTING_WASM_RUNTIMEHOSTCONFIG_HPP
#define MH_SCRIPTING_WASM_RUNTIMEHOSTCONFIG_HPP
/**
 * @file WasmRuntimeHostConfig.hpp
 * @brief Seam 8: `[WasmJit]` configuration loading, reserved memory policy, profiler traces,
 *        and `FileWatcher`-based development hot-reload.
 */
#include <Elvavena/Util/Runtime/ElvProfiler.hpp>
#include <Euphemy/Config/EuphConfiguration.hpp>
#include <Euphemy/Platform/EuphFileWatcher.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmMemory.hpp>
#include <WasmBase/WasmRuntime.hpp>
#include <WasmBase/WasmStore.hpp>
#include <WasmBase/WasmTracing.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Mh::Scripting::Wasm {

/**
 * @brief Connects WasmJIT runtime configuration, memory policy, trace profiling, and hot-reload
 *        to `Euphemy` and `Elvavena` services.
 */
class MH_SCRIPTING_API RuntimeHostConfig {
public:
	/** @brief Constructs an unattached host configuration helper. */
	RuntimeHostConfig() = default;
	/** @brief Uninstalls the process trace hook if this instance owns it. */
	~RuntimeHostConfig();

	RuntimeHostConfig(const RuntimeHostConfig&) = delete;
	RuntimeHostConfig& operator=(const RuntimeHostConfig&) = delete;

	/**
	 * @brief Loads a `WASM::RuntimeConfig` from `[sectionName]` in @p config.
	 * @param config Parsed configuration document (not modified).
	 * @param sectionName INI section name (default `"WasmJit"`).
	 * @return Populated `WASM::RuntimeConfig`.
	 */
	static WASM::RuntimeConfig loadFromConfiguration(const Euph::Conf::Configuration& config,
													 std::string_view sectionName = "WasmJit");

	/**
	 * @brief Applies `WASM::MemoryAllocationPolicy::Reserved` to @p store.
	 * @param store Store whose newly created bounded memories should reserve address space up front.
	 */
	static void applyReservedMemoryPolicy(WASM::Store& store) noexcept;

	/**
	 * @brief Routes `WASM::setTraceCallback` immediates into @p profiler as `"wasm.trace"` counters.
	 * @param profiler Non-owning profiler pointer (may be null to count events locally only).
	 */
	void installProfilerTraceHook(Elv::Util::Profiler* profiler) noexcept;

	/** @brief Removes this instance's trace hook if it is currently active. */
	void uninstallProfilerTraceHook() noexcept;

	/** @brief Number of trace immediates observed since installing the hook. */
	std::uint64_t traceCount() const noexcept { return traceCount_.load(std::memory_order_relaxed); }
	/** @brief Most recently observed trace immediate value. */
	std::uint32_t lastTraceImmediate() const noexcept { return lastImmediate_.load(std::memory_order_relaxed); }

	/**
	 * @brief Watches @p path's parent directory via `Euph::Platform::FileWatcher` for module/script reloads.
	 * @param path File path to monitor for modifications.
	 * @param onChanged Callback invoked by @ref pollReloads() when @p path changes.
	 * @return True if the OS watch was successfully installed.
	 */
	bool watchModulePath(const std::filesystem::path& path,
						 std::function<void(const std::filesystem::path&)> onChanged);

	/**
	 * @brief Polls pending filesystem events and invokes matching reload callbacks.
	 * @return Number of matching reload callbacks executed.
	 */
	std::size_t pollReloads();

	/** @brief Exposes the underlying `FileWatcher` for event-loop poller integration. */
	Euph::Platform::FileWatcher& fileWatcher() noexcept { return watcher_; }

private:
	static void traceTrampoline(std::uint32_t immediate);
	static RuntimeHostConfig*& activeTraceOwner() noexcept;

	Elv::Util::Profiler* profiler_ = nullptr;
	std::atomic<std::uint64_t> traceCount_{ 0 };
	std::atomic<std::uint32_t> lastImmediate_{ 0 };
	Euph::Platform::FileWatcher watcher_;
	std::unordered_map<std::string, std::function<void(const std::filesystem::path&)>> watchedFiles_;
	std::unordered_map<std::string, std::uint32_t> watchedDirs_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_RUNTIMEHOSTCONFIG_HPP
