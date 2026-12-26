#ifndef ELVCRASHREPORT_HPP
#define ELVCRASHREPORT_HPP

/**
 * @file ElvCrashReport.hpp
 * @brief Fatal-diagnostic seam, stack-trace capture, and signal handlers.
 *
 * Captures call stacks, recent log records, active runtime settings, package
 * manifests, and backend metadata into a structured CrashContext that can be
 * formatted, written through an Elv::Io::Device, posted to LogBus, or handed
 * to an embedder callback. POSIX signal handlers emit async-signal-safe
 * diagnostics to stderr (and an optional emergency file path) before restoring
 * the default action and re-raising.
 *
 * @section elv_crashreport_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Fatal log fan-out & ring tail | `Elv::Util::LogBus`, `Elv::Util::MemoryLogSink` | a second logger or crash-only log buffer |
 * | Active cvar/settings snapshot | `Elv::Util::RuntimeSettings` | a separate diagnostic config map |
 * | Mounted package list | `Elv::Io::PackageManifest` | a duplicate package metadata struct |
 * | Report output sink | `Elv::Io::Device` | a raw `FILE*` or `std::ofstream` writer |
 *
 * `CrashReporter` only adds stack-trace capture, signal/SEH installation, and
 * structured context assembly over those existing foundation types.
 */

#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvPackageManifest.hpp>
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <Elvavena/Util/Runtime/ElvLogging.hpp>
#include <Elvavena/Util/Runtime/ElvSettings.hpp>

namespace Elv {
namespace Util {

/**
 * @struct CrashContext
 * @brief Snapshot of diagnostic state captured for a fatal error or crash.
 */
struct CrashContext {
	/** Human-readable description of the fatal condition. */
	std::string reason;
	/** OS signal or exception code (0 when triggered programmatically). */
	int signalNumber = 0;
	/** Captured stack frames ordered from innermost caller outward. */
	std::vector<std::string> stackFrames;
	/** Free-form key/value metadata (for example active graphics backend). */
	std::vector<std::pair<std::string, std::string>> metadata;
	/** Serialized dump of active RuntimeSettings declarations and values. */
	std::string settingsDump;
	/** Serialized summary of mounted PackageManifest entries. */
	std::string packagesDump;
	/** Tail slice of recent records collected from a MemoryLogSink. */
	std::vector<LogRecord> recentLogs;
};

/**
 * @brief Callback invoked by CrashReporter::reportFatal() outside its lock.
 */
using CrashCallback = std::function<void(const CrashContext&)>;

/**
 * @class CrashReporter
 * @brief Coordinates fatal-diagnostic collection, formatting, and OS handlers.
 *
 * All setters and report builders are thread-safe. Registered pointers
 * (`LogBus`, `MemoryLogSink`, `RuntimeSettings`) are non-owning and must
 * outlive their registration or be cleared before destruction.
 */
class MH_UTIL_API CrashReporter {
public:
	/**
	 * @brief Constructs a reporter with no attached sinks or callbacks.
	 */
	CrashReporter() = default;

	/**
	 * @brief Destroys the reporter (uninstalls signal handlers if this instance is active).
	 */
	~CrashReporter();

	CrashReporter(const CrashReporter&) = delete;
	CrashReporter& operator=(const CrashReporter&) = delete;
	CrashReporter(CrashReporter&&) = delete;
	CrashReporter& operator=(CrashReporter&&) = delete;

	/**
	 * @brief Attaches an optional LogBus notified on reportFatal().
	 * @param bus Non-owning LogBus pointer, or nullptr to detach.
	 */
	void setLogBus(LogBus* bus);

	/**
	 * @brief Attaches a MemoryLogSink whose trailing records are included in reports.
	 * @param sink Non-owning MemoryLogSink pointer, or nullptr to detach.
	 * @param maxRecords Maximum number of trailing records copied per report.
	 */
	void setRecentLogSink(const MemoryLogSink* sink, std::size_t maxRecords = 64);

	/**
	 * @brief Attaches an optional RuntimeSettings instance dumped into reports.
	 * @param settings Non-owning RuntimeSettings pointer, or nullptr to detach.
	 */
	void setSettings(const RuntimeSettings* settings);

	/**
	 * @brief Replaces the list of mounted package manifests included in reports.
	 * @param packages Snapshot of active package manifests.
	 */
	void setPackages(std::vector<Elv::Io::PackageManifest> packages);

	/**
	 * @brief Inserts or updates a metadata key/value entry (for example backend name).
	 * @param key Metadata field name.
	 * @param value Metadata field value.
	 */
	void setMetadata(std::string key, std::string value);

	/**
	 * @brief Removes all registered metadata entries.
	 */
	void clearMetadata();

	/**
	 * @brief Registers a callback invoked by reportFatal().
	 * @param callback Callback receiving the built CrashContext, or empty to clear.
	 */
	void setCallback(CrashCallback callback);

	/**
	 * @brief Sets an optional file path written by the async-signal-safe crash handler.
	 * @param path Destination path (empty disables emergency file output).
	 */
	void setEmergencyReportPath(std::string path);

	/**
	 * @brief Builds a CrashContext snapshot from the currently attached sources.
	 * @param reason Human-readable fatal description.
	 * @param signalNumber Optional OS signal or exception code (0 for software faults).
	 * @param skipFrames Additional innermost stack frames to omit above buildReport().
	 * @return Populated CrashContext snapshot.
	 */
	[[nodiscard]] CrashContext buildReport(
		std::string_view reason,
		int signalNumber = 0,
		std::size_t skipFrames = 0) const;

	/**
	 * @brief Formats a CrashContext into a deterministic human-readable text report.
	 * @param context Context snapshot to format.
	 * @return Formatted multi-line diagnostic string.
	 */
	[[nodiscard]] static std::string formatReport(const CrashContext& context);

	/**
	 * @brief Writes a formatted CrashContext report to an Elv::Io::Device.
	 * @param device Writable destination device.
	 * @param context Context snapshot to format and write.
	 * @return True if all bytes were written successfully.
	 */
	static bool writeReport(Elv::Io::Device& device, const CrashContext& context);

	/**
	 * @brief Builds a report, posts a Fatal record to LogBus, and invokes the callback.
	 *
	 * The callback is invoked outside the internal mutex so it may inspect the
	 * reporter safely. This method does not terminate the process.
	 *
	 * @param reason Human-readable fatal description.
	 * @param signalNumber Optional OS signal or exception code.
	 */
	void reportFatal(std::string_view reason, int signalNumber = 0);

	/**
	 * @brief Captures the current thread's call stack.
	 *
	 * Uses `<execinfo.h>` (`backtrace` / `backtrace_symbols`) on POSIX hosts
	 * and `CaptureStackBackTrace` on Windows.
	 *
	 * @param maxFrames Maximum number of frames returned (0 returns an empty list).
	 * @param skipFrames Additional innermost frames to omit above captureStackTrace().
	 * @return Captured frame strings ordered from innermost caller outward.
	 */
	[[nodiscard]] static std::vector<std::string> captureStackTrace(
		std::size_t maxFrames = 64,
		std::size_t skipFrames = 0);

	/**
	 * @brief Installs process-wide fatal signal (POSIX) or SEH (Windows) handlers.
	 *
	 * On POSIX, installs `sigaction` handlers for `SIGSEGV`, `SIGABRT`,
	 * `SIGFPE`, `SIGILL`, and `SIGBUS` that write async-signal-safe diagnostics
	 * to stderr (and the emergency report path, if set), restore the previous
	 * handler, and re-raise the signal.
	 *
	 * @param reporter Optional reporter whose emergency path is used (defaults to global()).
	 * @return True if handlers were installed successfully.
	 */
	static bool installSignalHandlers(CrashReporter* reporter = nullptr);

	/**
	 * @brief Restores any handlers previously replaced by installSignalHandlers().
	 */
	static void uninstallSignalHandlers();

	/**
	 * @brief Checks whether process-wide crash handlers are currently installed.
	 * @return True when handlers installed by this class are active.
	 */
	[[nodiscard]] static bool signalHandlersInstalled() noexcept;

	/**
	 * @brief Returns the process-wide default CrashReporter instance.
	 * @return Reference to the global singleton reporter.
	 */
	[[nodiscard]] static CrashReporter& global();

private:
	mutable std::mutex mutex_;
	LogBus* logBus_ = nullptr;
	const MemoryLogSink* recentLogSink_ = nullptr;
	std::size_t maxRecentLogRecords_ = 64;
	const RuntimeSettings* settings_ = nullptr;
	std::vector<Elv::Io::PackageManifest> packages_;
	std::vector<std::pair<std::string, std::string>> metadata_;
	CrashCallback callback_;
	std::string emergencyReportPath_;
};

} // namespace Util
} // namespace Elv

#endif // ELVCRASHREPORT_HPP
