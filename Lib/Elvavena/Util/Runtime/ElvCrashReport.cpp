#include <Elvavena/Util/Runtime/ElvCrashReport.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#if defined(_WIN32)
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	include <windows.h>
#elif defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#	define ELV_CRASH_HAS_POSIX_SIGNALS 1
#	include <execinfo.h>
#	include <fcntl.h>
#	include <unistd.h>
#endif

namespace Elv {
namespace Util {

namespace {

std::mutex& handlerMutex()
{
	static std::mutex m;
	return m;
}

std::atomic<bool> gHandlersInstalled{false};
CrashReporter* gActiveReporter = nullptr;

#if defined(ELV_CRASH_HAS_POSIX_SIGNALS)

constexpr int kCrashSignals[] = {SIGSEGV, SIGABRT, SIGFPE, SIGILL, SIGBUS};
constexpr std::size_t kCrashSignalCount = sizeof(kCrashSignals) / sizeof(kCrashSignals[0]);
constexpr std::size_t kEmergencyPathCap = 1024;

struct sigaction gPrevActions[kCrashSignalCount] = {};
char gEmergencyPath[kEmergencyPathCap] = {};
std::atomic<bool> gHasEmergencyPath{false};

void writeAllSafe(int fd, const char* data, std::size_t len) noexcept
{
	std::size_t offset = 0;
	while (offset < len) {
		const ssize_t n = ::write(fd, data + offset, len - offset);
		if (n <= 0) {
			break;
		}
		offset += static_cast<std::size_t>(n);
	}
}

void writeCStringSafe(int fd, const char* text) noexcept
{
	std::size_t len = 0;
	while (text[len] != '\0') {
		++len;
	}
	writeAllSafe(fd, text, len);
}

void writeIntSafe(int fd, int value) noexcept
{
	char buf[16];
	std::size_t pos = sizeof(buf);
	unsigned int mag = 0;
	if (value < 0) {
		mag = static_cast<unsigned int>(-(static_cast<long>(value)));
	} else {
		mag = static_cast<unsigned int>(value);
	}
	do {
		buf[--pos] = static_cast<char>('0' + (mag % 10u));
		mag /= 10u;
	} while (mag != 0u && pos > 1);
	if (value < 0) {
		buf[--pos] = '-';
	}
	writeAllSafe(fd, buf + pos, sizeof(buf) - pos);
}

void emitEmergencyCrashToFd(int fd, int sig, void* const* frames, int frameCount) noexcept
{
	writeCStringSafe(fd, "FATAL SIGNAL ");
	writeIntSafe(fd, sig);
	writeCStringSafe(fd, "\n");
	if (frameCount > 0) {
		::backtrace_symbols_fd(frames, frameCount, fd);
	}
}

void posixCrashSignalHandler(int sig) noexcept
{
	void* frames[64] = {};
	const int frameCount = ::backtrace(frames, 64);

	emitEmergencyCrashToFd(STDERR_FILENO, sig, frames, frameCount);

	if (gHasEmergencyPath.load(std::memory_order_acquire)) {
		const int fd = ::open(gEmergencyPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			emitEmergencyCrashToFd(fd, sig, frames, frameCount);
			::close(fd);
		}
	}

	// Restore previous handler (or default) and re-raise so the OS records the crash.
	for (std::size_t i = 0; i < kCrashSignalCount; ++i) {
		if (kCrashSignals[i] == sig) {
			if (gPrevActions[i].sa_handler == SIG_IGN || gPrevActions[i].sa_handler == posixCrashSignalHandler) {
				::signal(sig, SIG_DFL);
			} else {
				::sigaction(sig, &gPrevActions[i], nullptr);
			}
			break;
		}
	}
	::raise(sig);
}

void updateEmergencyPathLocked(const std::string& path)
{
	gHasEmergencyPath.store(false, std::memory_order_release);
	if (path.empty() || path.size() >= kEmergencyPathCap) {
		gEmergencyPath[0] = '\0';
		return;
	}
	std::memcpy(gEmergencyPath, path.c_str(), path.size() + 1);
	gHasEmergencyPath.store(true, std::memory_order_release);
}

#elif defined(_WIN32)

LPTOP_LEVEL_EXCEPTION_FILTER gPrevExceptionFilter = nullptr;

LONG WINAPI win32CrashExceptionFilter(EXCEPTION_POINTERS* info)
{
	const int code = info && info->ExceptionRecord
		? static_cast<int>(info->ExceptionRecord->ExceptionCode)
		: 0;
	if (gActiveReporter != nullptr) {
		gActiveReporter->reportFatal("Unhandled Win32 exception", code);
	}
	if (gPrevExceptionFilter != nullptr) {
		return gPrevExceptionFilter(info);
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

#endif // platform

} // namespace

CrashReporter::~CrashReporter()
{
	std::lock_guard<std::mutex> lock(handlerMutex());
	if (gActiveReporter == this && gHandlersInstalled.load(std::memory_order_acquire)) {
#if defined(ELV_CRASH_HAS_POSIX_SIGNALS)
		for (std::size_t i = 0; i < kCrashSignalCount; ++i) {
			::sigaction(kCrashSignals[i], &gPrevActions[i], nullptr);
		}
		updateEmergencyPathLocked({});
#elif defined(_WIN32)
		::SetUnhandledExceptionFilter(gPrevExceptionFilter);
		gPrevExceptionFilter = nullptr;
#endif
		gActiveReporter = nullptr;
		gHandlersInstalled.store(false, std::memory_order_release);
	} else if (gActiveReporter == this) {
		gActiveReporter = nullptr;
	}
}

void CrashReporter::setLogBus(LogBus* bus)
{
	std::lock_guard<std::mutex> lock(mutex_);
	logBus_ = bus;
}

void CrashReporter::setRecentLogSink(const MemoryLogSink* sink, std::size_t maxRecords)
{
	std::lock_guard<std::mutex> lock(mutex_);
	recentLogSink_ = sink;
	maxRecentLogRecords_ = maxRecords;
}

void CrashReporter::setSettings(const RuntimeSettings* settings)
{
	std::lock_guard<std::mutex> lock(mutex_);
	settings_ = settings;
}

void CrashReporter::setPackages(std::vector<Elv::Io::PackageManifest> packages)
{
	std::lock_guard<std::mutex> lock(mutex_);
	packages_ = std::move(packages);
}

void CrashReporter::setMetadata(std::string key, std::string value)
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (auto& entry : metadata_) {
		if (entry.first == key) {
			entry.second = std::move(value);
			return;
		}
	}
	metadata_.emplace_back(std::move(key), std::move(value));
}

void CrashReporter::clearMetadata()
{
	std::lock_guard<std::mutex> lock(mutex_);
	metadata_.clear();
}

void CrashReporter::setCallback(CrashCallback callback)
{
	std::lock_guard<std::mutex> lock(mutex_);
	callback_ = std::move(callback);
}

void CrashReporter::setEmergencyReportPath(std::string path)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		emergencyReportPath_ = path;
	}
#if defined(ELV_CRASH_HAS_POSIX_SIGNALS)
	std::lock_guard<std::mutex> hlock(handlerMutex());
	if (gActiveReporter == this) {
		updateEmergencyPathLocked(path);
	}
#else
	(void)path;
#endif
}

CrashContext CrashReporter::buildReport(
	std::string_view reason,
	int signalNumber,
	std::size_t skipFrames) const
{
	CrashContext ctx;
	ctx.reason = std::string(reason);
	ctx.signalNumber = signalNumber;
	ctx.stackFrames = captureStackTrace(64, skipFrames + 1);

	std::lock_guard<std::mutex> lock(mutex_);
	ctx.metadata = metadata_;
	std::sort(ctx.metadata.begin(), ctx.metadata.end(),
		[](const auto& a, const auto& b) { return a.first < b.first; });

	if (settings_ != nullptr) {
		std::ostringstream oss;
		for (const auto& info : settings_->declarations()) {
			const auto val = settings_->get(info.name);
			oss << info.name << " = " << (val ? settingValueToString(*val) : std::string("<unset>")) << '\n';
		}
		ctx.settingsDump = oss.str();
	}

	if (!packages_.empty()) {
		std::ostringstream oss;
		for (const auto& pkg : packages_) {
			oss << pkg.name << ' ' << pkg.version.toString() << '\n';
		}
		ctx.packagesDump = oss.str();
	}

	if (recentLogSink_ != nullptr && maxRecentLogRecords_ > 0) {
		const auto& records = recentLogSink_->records;
		const std::size_t start = records.size() > maxRecentLogRecords_
			? records.size() - maxRecentLogRecords_
			: 0;
		ctx.recentLogs.assign(records.begin() + static_cast<std::ptrdiff_t>(start), records.end());
	}

	return ctx;
}

std::string CrashReporter::formatReport(const CrashContext& context)
{
	std::ostringstream oss;
	oss << "=== Crash Report ===\n";
	oss << "Reason: " << context.reason << '\n';
	if (context.signalNumber != 0) {
		oss << "Signal: " << context.signalNumber << '\n';
	}

	if (!context.metadata.empty()) {
		oss << "\n[Metadata]\n";
		for (const auto& [key, value] : context.metadata) {
			oss << key << ": " << value << '\n';
		}
	}

	if (!context.stackFrames.empty()) {
		oss << "\n[Stack Trace]\n";
		for (std::size_t i = 0; i < context.stackFrames.size(); ++i) {
			oss << '#' << i << ' ' << context.stackFrames[i] << '\n';
		}
	}

	if (!context.settingsDump.empty()) {
		oss << "\n[Runtime Settings]\n" << context.settingsDump;
	}

	if (!context.packagesDump.empty()) {
		oss << "\n[Packages]\n" << context.packagesDump;
	}

	if (!context.recentLogs.empty()) {
		oss << "\n[Recent Logs]\n";
		for (const auto& rec : context.recentLogs) {
			oss << '[' << rec.sequence << "] [" << logSeverityName(rec.severity) << ']';
			if (!rec.category.empty()) {
				oss << " [" << rec.category << ']';
			}
			oss << ' ' << rec.message << '\n';
		}
	}

	return oss.str();
}

bool CrashReporter::writeReport(Elv::Io::Device& device, const CrashContext& context)
{
	const std::string formatted = formatReport(context);
	if (formatted.empty()) {
		return true;
	}
	return device.write(formatted.data(), 1u, formatted.size()) == formatted.size();
}

void CrashReporter::reportFatal(std::string_view reason, int signalNumber)
{
	CrashContext context = buildReport(reason, signalNumber, 1);

	LogBus* bus = nullptr;
	CrashCallback callback;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		bus = logBus_;
		callback = callback_;
	}

	if (bus != nullptr) {
		bus->log(LogSeverity::Fatal, "crash", context.reason);
	}

	if (callback) {
		callback(context);
	}
}

std::vector<std::string> CrashReporter::captureStackTrace(
	std::size_t maxFrames,
	std::size_t skipFrames)
{
	std::vector<std::string> result;
	if (maxFrames == 0) {
		return result;
	}

	constexpr std::size_t kHardLimit = 256;
	const std::size_t clampedMax = std::min(maxFrames, kHardLimit);
	const std::size_t totalSkip = skipFrames + 1;
	const std::size_t requested = std::min(clampedMax + totalSkip, kHardLimit + 16);

#if defined(ELV_CRASH_HAS_POSIX_SIGNALS)
	std::vector<void*> frames(requested, nullptr);
	const int captured = ::backtrace(frames.data(), static_cast<int>(frames.size()));
	if (captured <= 0) {
		return result;
	}

	const std::size_t count = static_cast<std::size_t>(captured);
	if (totalSkip >= count) {
		return result;
	}

	char** symbols = ::backtrace_symbols(frames.data(), captured);
	if (symbols == nullptr) {
		return result;
	}

	const std::size_t emitCount = std::min(count - totalSkip, clampedMax);
	result.reserve(emitCount);
	for (std::size_t i = 0; i < emitCount; ++i) {
		result.emplace_back(symbols[totalSkip + i]);
	}
	std::free(symbols);
#elif defined(_WIN32)
	std::vector<void*> frames(requested, nullptr);
	const USHORT captured = ::CaptureStackBackTrace(
		static_cast<DWORD>(totalSkip),
		static_cast<DWORD>(clampedMax),
		frames.data(),
		nullptr);
	result.reserve(captured);
	for (USHORT i = 0; i < captured; ++i) {
		char buf[32];
		std::snprintf(buf, sizeof(buf), "0x%p", frames[i]);
		result.emplace_back(buf);
	}
#else
	(void)requested;
	(void)clampedMax;
	(void)totalSkip;
#endif

	return result;
}

bool CrashReporter::installSignalHandlers(CrashReporter* reporter)
{
	CrashReporter* target = (reporter != nullptr) ? reporter : &global();
	std::string emergencyPath;
	{
		std::lock_guard<std::mutex> lock(target->mutex_);
		emergencyPath = target->emergencyReportPath_;
	}

	std::lock_guard<std::mutex> hlock(handlerMutex());
	gActiveReporter = target;

#if defined(ELV_CRASH_HAS_POSIX_SIGNALS)
	updateEmergencyPathLocked(emergencyPath);

	if (gHandlersInstalled.load(std::memory_order_acquire)) {
		return true;
	}

	struct sigaction sa = {};
	sa.sa_handler = posixCrashSignalHandler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;

	bool ok = true;
	std::size_t installedCount = 0;
	for (std::size_t i = 0; i < kCrashSignalCount; ++i) {
		if (::sigaction(kCrashSignals[i], &sa, &gPrevActions[i]) != 0) {
			ok = false;
			break;
		}
		++installedCount;
	}

	if (!ok) {
		for (std::size_t i = 0; i < installedCount; ++i) {
			::sigaction(kCrashSignals[i], &gPrevActions[i], nullptr);
		}
		updateEmergencyPathLocked({});
		gActiveReporter = nullptr;
		return false;
	}

	gHandlersInstalled.store(true, std::memory_order_release);
	return true;
#elif defined(_WIN32)
	(void)emergencyPath;
	if (!gHandlersInstalled.load(std::memory_order_acquire)) {
		gPrevExceptionFilter = ::SetUnhandledExceptionFilter(win32CrashExceptionFilter);
		gHandlersInstalled.store(true, std::memory_order_release);
	}
	return true;
#else
	(void)emergencyPath;
	return false;
#endif
}

void CrashReporter::uninstallSignalHandlers()
{
	std::lock_guard<std::mutex> hlock(handlerMutex());
	if (!gHandlersInstalled.load(std::memory_order_acquire)) {
		gActiveReporter = nullptr;
		return;
	}

#if defined(ELV_CRASH_HAS_POSIX_SIGNALS)
	for (std::size_t i = 0; i < kCrashSignalCount; ++i) {
		::sigaction(kCrashSignals[i], &gPrevActions[i], nullptr);
	}
	updateEmergencyPathLocked({});
#elif defined(_WIN32)
	::SetUnhandledExceptionFilter(gPrevExceptionFilter);
	gPrevExceptionFilter = nullptr;
#endif

	gActiveReporter = nullptr;
	gHandlersInstalled.store(false, std::memory_order_release);
}

bool CrashReporter::signalHandlersInstalled() noexcept
{
	return gHandlersInstalled.load(std::memory_order_acquire);
}

CrashReporter& CrashReporter::global()
{
	static CrashReporter instance;
	return instance;
}

} // namespace Util
} // namespace Elv
