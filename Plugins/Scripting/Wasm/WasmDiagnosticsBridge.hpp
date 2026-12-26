#ifndef MH_SCRIPTING_WASM_DIAGNOSTICSBRIDGE_HPP
#define MH_SCRIPTING_WASM_DIAGNOSTICSBRIDGE_HPP
/**
 * @file WasmDiagnosticsBridge.hpp
 * @brief Seam 7: bridges `WASM::DiagnosticSink` and guest log imports to `LogBus` and `CrashReporter`.
 */
#include <Elvavena/Util/Runtime/ElvCrashReport.hpp>
#include <Elvavena/Util/Runtime/ElvLogging.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmDiagnostics.hpp>
#include <WasmBase/WasmImport.hpp>
#include <WasmBase/WasmRuntime.hpp>

#include <mutex>
#include <string>
#include <string_view>

namespace Mh::Scripting::Wasm {

/**
 * @brief Bridges WasmJIT structured diagnostics to `Elv::Util::LogBus`, console commands,
 *        and `Elv::Util::CrashReporter`.
 *
 * The sink callback is strictly `noexcept` and never throws across a generated frame.
 */
class MH_SCRIPTING_API LogBusDiagnosticBridge {
public:
	/**
	 * @brief Creates a bridge targeting optional @p logBus and @p crashReporter.
	 * @param logBus Non-owning log bus receiving emitted diagnostics (may be null).
	 * @param crashReporter Non-owning crash reporter updated by @ref syncCrashReporter() (may be null).
	 */
	explicit LogBusDiagnosticBridge(Elv::Util::LogBus* logBus = nullptr,
									Elv::Util::CrashReporter* crashReporter = nullptr) noexcept;

	/** @brief Replaces the target log bus pointer (non-owning). */
	void setLogBus(Elv::Util::LogBus* logBus) noexcept;
	/** @brief Replaces the target crash reporter pointer (non-owning). */
	void setCrashReporter(Elv::Util::CrashReporter* crashReporter) noexcept;

	/** @brief Returns the `noexcept` sink function pointer compatible with WasmJIT. */
	static WASM::DiagnosticSink sinkCallback() noexcept;
	/** @brief Returns the opaque user-data pointer for this bridge instance. */
	void* userData() noexcept { return this; }

	/** @brief Installs this bridge onto a `WASM::RuntimeConfig`. */
	void attachTo(WASM::RuntimeConfig& config) noexcept;
	/** @brief Installs this bridge onto the calling thread's current Wasm execution state. */
	void attachToCurrentState() noexcept;

	/**
	 * @brief Registers console commands (`<subsystem>.diagnostics`, `.json`, `.clear`).
	 * @param commands Command router to register into.
	 * @param subsystemName Subsystem prefix (default `"wasm"`).
	 * @return True if registration succeeded.
	 */
	bool registerCommands(Elv::Util::SubsystemCommands& commands,
						  std::string subsystemName = "wasm");

	/** @brief Copies the current `WASM::diagnosticsToJson()` snapshot into the crash reporter metadata. */
	void syncCrashReporter();

	/** @brief Returns the most recent formatted diagnostic message delivered to this bridge. */
	std::string lastMessage() const;
	/** @brief Returns the total number of diagnostics forwarded to this bridge. */
	std::uint64_t receivedCount() const noexcept;

	/**
	 * @brief Registers guest log imports (`info`, `warn`, `error`, `panic`, `log`, `log_str`, `log_as`).
	 * @param registrar Import registrar receiving the functions.
	 * @param moduleName Target module namespace (default `"env"`).
	 */
	static void registerGuestLogImports(WASM::ImportRegistrar& registrar,
										std::string_view moduleName = "env");

private:
	static void onDiagnostic(void* userData, const WASM::Diagnostic& diagnostic) noexcept;

	Elv::Util::LogBus* logBus_ = nullptr;
	Elv::Util::CrashReporter* crashReporter_ = nullptr;
	mutable std::mutex mutex_;
	std::string lastMessage_;
	std::uint64_t receivedCount_ = 0;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_DIAGNOSTICSBRIDGE_HPP
