#ifndef ELVLOGGING_HPP
#define ELVLOGGING_HPP
/**
 * @file ElvLogging.hpp
 * @brief Multi-sink logging, progress reporting and subsystem command hooks.
 *
 * One `LogBus` fans a record out to any number of sinks, each with its own minimum severity and
 * optional category filter; a `ProgressReporter` posts begin/update/end/cancel records through
 * the same bus, and `SubsystemCommands` routes `subsystem.verb args` lines to registered handlers
 * so a console can drive subsystem commands without knowing them.
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Elv {
namespace Util {

/** @brief Severity of one log record, ordered from most to least verbose. */
enum class LogSeverity : std::uint8_t { Trace, Debug, Info, Warning, Error, Fatal };

/// @brief Stable lower-case name of a severity; the inverse of @ref parseLogSeverity.
[[nodiscard]] MH_UTIL_API std::string_view logSeverityName(LogSeverity severity) noexcept;
/// @brief Parses a severity name; false when unknown.
[[nodiscard]] MH_UTIL_API bool parseLogSeverity(std::string_view name, LogSeverity& severity) noexcept;

/** @brief One emitted log record; @ref sequence grows monotonically per bus. */
struct LogRecord {
	std::uint64_t sequence = 0;
	LogSeverity severity = LogSeverity::Info;
	std::string category;
	std::string message;
};

/** @brief Destination of @ref LogBus records. */
class LogSink {
public:
	virtual ~LogSink() = default;
	/// @brief Receives one record; must not throw.
	virtual void write(const LogRecord& record) = 0;
};

/** @brief Sink that keeps every record it receives. */
class MH_UTIL_API MemoryLogSink final : public LogSink {
public:
	/// @brief Stores @p record.
	void write(const LogRecord& record) override { records.push_back(record); }
	/// @brief Drops all stored records.
	void clear() noexcept { records.clear(); }
	/// @brief Number of stored records with @p severity.
	[[nodiscard]] std::size_t count(LogSeverity severity) const noexcept;
	/// @brief Number of stored records with @p category.
	[[nodiscard]] std::size_t count(std::string_view category) const noexcept;
	std::vector<LogRecord> records;
};

/** @brief Sink forwarding each record to a callback. */
class CallbackLogSink final : public LogSink {
public:
	using Callback = std::function<void(const LogRecord&)>;
	/// @brief Stores @p callback; an empty callback drops records.
	explicit CallbackLogSink(Callback callback) : callback_(std::move(callback)) {}
	/// @brief Invokes the callback when one was given.
	void write(const LogRecord& record) override
	{
		if (callback_)
			callback_(record);
	}

private:
	Callback callback_;
};

/**
 * @brief Fan-out bus with per-sink severity/category filtering.
 *
 * @ref addSink registers a sink with a minimum severity and an optional category (empty means all).
 * A global floor discards records below it before any sink sees them.
 */
class MH_UTIL_API LogBus {
public:
	/// @brief Registers a sink; registering the same sink again updates its filter.
	void addSink(LogSink& sink, LogSeverity minimum = LogSeverity::Trace,
			std::string category = {});
	/// @brief Removes a sink; false when it was not registered.
	bool removeSink(const LogSink& sink) noexcept;
	/// @brief Sets the global minimum severity (records below it are dropped).
	void setMinimum(LogSeverity minimum) noexcept { minimum_ = minimum; }
	/// @brief Global minimum severity.
	[[nodiscard]] LogSeverity minimum() const noexcept { return minimum_; }
	/// @brief Assigns a sequence number and delivers the record to every matching sink.
	void log(LogSeverity severity, std::string category, std::string message);
	/// @brief Number of records accepted so far (including filtered ones).
	[[nodiscard]] std::uint64_t recordCount() const noexcept { return nextSequence_ - 1u; }

private:
	struct Entry {
		LogSink* sink = nullptr;
		LogSeverity minimum = LogSeverity::Trace;
		std::string category;
	};
	std::vector<Entry> sinks_;
	LogSeverity minimum_ = LogSeverity::Trace;
	std::uint64_t nextSequence_ = 1;
};

/** @brief Progress snapshot of one running task. */
struct ProgressState {
	std::string title;
	std::uint32_t step = 0;
	std::uint32_t totalSteps = 0;
	std::string message;
	bool active = false;
	bool cancelled = false;
};

/** @brief Begin/update/end progress reporting through an optional @ref LogBus. */
class MH_UTIL_API ProgressReporter {
public:
	/// @brief Posts records under category `"progress"` when @p bus is non-null.
	explicit ProgressReporter(LogBus* bus = nullptr) noexcept : bus_(bus) {}
	/// @brief Starts a task with @p totalSteps steps; resets cancellation.
	void begin(std::string title, std::uint32_t totalSteps);
	/// @brief Records progress at @p step with an optional @p message.
	void update(std::uint32_t step, std::string message = {});
	/// @brief Finishes the task; returns false when it was cancelled.
	bool end(std::string message = {});
	/// @brief Requests cancellation; the next @ref end returns false.
	void requestCancel();
	[[nodiscard]] bool isActive() const noexcept { return state_.active; }
	[[nodiscard]] bool isCancelled() const noexcept { return state_.cancelled; }
	[[nodiscard]] const ProgressState& state() const noexcept { return state_; }

private:
	LogBus* bus_ = nullptr;
	ProgressState state_ {};
};

/** @brief Receives one line of command output. */
using CommandOutput = std::function<void(std::string_view)>;

/** @brief Handler for a subsystem command; arguments are the tokens after the command name. */
using SubsystemHandler =
		std::function<bool(std::span<const std::string_view> arguments, const CommandOutput& output)>;

/** @brief Routes `subsystem.verb args` lines to named subsystem handlers. */
class MH_UTIL_API SubsystemCommands {
public:
	/// @brief Registers (or replaces) a subsystem; false for an empty or dotted name.
	bool registerSubsystem(std::string name, SubsystemHandler handler);
	/// @brief Removes a subsystem; false when unknown.
	bool unregisterSubsystem(std::string_view name) noexcept;
	/// @brief Dispatches one line; the first token's prefix before the first `.` names the subsystem.
	[[nodiscard]] bool execute(std::string_view line, const CommandOutput& output = {}) const;
	/// @brief Registered subsystem names, sorted.
	[[nodiscard]] std::vector<std::string> names() const;
	/// @brief Names that start with @p prefix, sorted.
	[[nodiscard]] std::vector<std::string> complete(std::string_view prefix) const;

private:
	std::vector<std::pair<std::string, SubsystemHandler>> subsystems_;
};

/// @brief Splits a command line into tokens, honouring double quotes and backslash escapes.
[[nodiscard]] MH_UTIL_API std::vector<std::string> splitCommandLine(std::string_view line);

/// @brief Output adapter writing each line to @p bus under category `"console"`.
[[nodiscard]] MH_UTIL_API CommandOutput logOutput(LogBus& bus, LogSeverity severity);

} // namespace Util
} // namespace Elv
#endif // ELVLOGGING_HPP

