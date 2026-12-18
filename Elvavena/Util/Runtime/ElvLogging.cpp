#include <Elvavena/Util/Runtime/ElvLogging.hpp>
#include <algorithm>

namespace Elv {
namespace Util {

namespace {
constexpr std::string_view kProgressCategory = "progress";
constexpr std::string_view kConsoleCategory = "console";
} // namespace

std::string_view logSeverityName(LogSeverity severity) noexcept
{
	switch (severity) {
	case LogSeverity::Trace: return "trace";
	case LogSeverity::Debug: return "debug";
	case LogSeverity::Info: return "info";
	case LogSeverity::Warning: return "warning";
	case LogSeverity::Error: return "error";
	case LogSeverity::Fatal: return "fatal";
	}
	return "info";
}

bool parseLogSeverity(std::string_view name, LogSeverity& severity) noexcept
{
	for (LogSeverity candidate : { LogSeverity::Trace, LogSeverity::Debug, LogSeverity::Info,
			 LogSeverity::Warning, LogSeverity::Error, LogSeverity::Fatal }) {
		if (logSeverityName(candidate) == name) {
			severity = candidate;
			return true;
		}
	}
	return false;
}

std::size_t MemoryLogSink::count(LogSeverity severity) const noexcept
{
	return std::size_t(std::count_if(records.begin(), records.end(),
		[severity](const LogRecord& record) { return record.severity == severity; }));
}

std::size_t MemoryLogSink::count(std::string_view category) const noexcept
{
	return std::size_t(std::count_if(records.begin(), records.end(),
		[category](const LogRecord& record) { return record.category == category; }));
}

void LogBus::addSink(LogSink& sink, LogSeverity minimum, std::string category)
{
	for (Entry& entry : sinks_) {
		if (entry.sink == &sink) {
			entry.minimum = minimum;
			entry.category = std::move(category);
			return;
		}
	}
	sinks_.push_back(Entry { &sink, minimum, std::move(category) });
}

bool LogBus::removeSink(const LogSink& sink) noexcept
{
	const auto found = std::find_if(sinks_.begin(), sinks_.end(),
		[&sink](const Entry& entry) { return entry.sink == &sink; });
	if (found == sinks_.end())
		return false;
	sinks_.erase(found);
	return true;
}

void LogBus::log(LogSeverity severity, std::string category, std::string message)
{
	const std::uint64_t sequence = nextSequence_++;
	if (static_cast<std::uint8_t>(severity) < static_cast<std::uint8_t>(minimum_))
		return;
	const LogRecord record { sequence, severity, category, message };
	for (const Entry& entry : sinks_) {
		if (static_cast<std::uint8_t>(severity) < static_cast<std::uint8_t>(entry.minimum))
			continue;
		if (!entry.category.empty() && entry.category != category)
			continue;
		entry.sink->write(record);
	}
}

void ProgressReporter::begin(std::string title, std::uint32_t totalSteps)
{
	state_ = ProgressState {};
	state_.title = std::move(title);
	state_.totalSteps = totalSteps;
	state_.active = true;
	if (bus_ != nullptr)
		bus_->log(LogSeverity::Info, std::string(kProgressCategory),
			"begin " + state_.title + " " + std::to_string(totalSteps));
}

void ProgressReporter::update(std::uint32_t step, std::string message)
{
	if (!state_.active)
		return;
	state_.step = step;
	state_.message = std::move(message);
	if (bus_ != nullptr)
		bus_->log(LogSeverity::Debug, std::string(kProgressCategory),
			"update " + std::to_string(step) + "/" + std::to_string(state_.totalSteps)
				+ (state_.message.empty() ? std::string() : " " + state_.message));
}

bool ProgressReporter::end(std::string message)
{
	if (!state_.active)
		return false;
	state_.message = std::move(message);
	state_.active = false;
	if (bus_ != nullptr)
		bus_->log(state_.cancelled ? LogSeverity::Warning : LogSeverity::Info,
			std::string(kProgressCategory),
			(state_.cancelled ? "cancelled " : "done ") + state_.title
				+ (state_.message.empty() ? std::string() : " " + state_.message));
	return !state_.cancelled;
}

void ProgressReporter::requestCancel()
{
	state_.cancelled = true;
	if (state_.active && bus_ != nullptr)
		bus_->log(LogSeverity::Warning, std::string(kProgressCategory),
			"cancel " + state_.title);
}

bool SubsystemCommands::registerSubsystem(std::string name, SubsystemHandler handler)
{
	if (name.empty() || name.find('.') != std::string::npos || !handler)
		return false;
	for (auto& entry : subsystems_) {
		if (entry.first == name) {
			entry.second = std::move(handler);
			return true;
		}
	}
	subsystems_.emplace_back(std::move(name), std::move(handler));
	return true;
}

bool SubsystemCommands::unregisterSubsystem(std::string_view name) noexcept
{
	const auto found = std::find_if(subsystems_.begin(), subsystems_.end(),
		[name](const auto& entry) { return entry.first == name; });
	if (found == subsystems_.end())
		return false;
	subsystems_.erase(found);
	return true;
}

bool SubsystemCommands::execute(std::string_view line, const CommandOutput& output) const
{
	const std::vector<std::string> tokens = splitCommandLine(line);
	if (tokens.empty())
		return false;
	const std::string& command = tokens.front();
	const std::size_t dot = command.find('.');
	const std::string_view prefix = dot == std::string::npos
		? std::string_view(command) : std::string_view(command).substr(0, dot);
	const auto found = std::find_if(subsystems_.begin(), subsystems_.end(),
		[prefix](const auto& entry) { return entry.first == prefix; });
	if (found == subsystems_.end()) {
		if (output)
			output("unknown subsystem: " + std::string(prefix));
		return false;
	}
	std::vector<std::string_view> arguments;
	arguments.reserve(tokens.size());
	for (std::size_t index = 1; index < tokens.size(); ++index)
		arguments.emplace_back(tokens[index]);
	return found->second(arguments, output);
}

std::vector<std::string> SubsystemCommands::names() const
{
	std::vector<std::string> result;
	for (const auto& entry : subsystems_)
		result.push_back(entry.first);
	std::sort(result.begin(), result.end());
	return result;
}

std::vector<std::string> SubsystemCommands::complete(std::string_view prefix) const
{
	std::vector<std::string> result;
	for (const auto& entry : subsystems_)
		if (entry.first.rfind(prefix, 0) == 0)
			result.push_back(entry.first);
	std::sort(result.begin(), result.end());
	return result;
}

std::vector<std::string> splitCommandLine(std::string_view line)
{
	std::vector<std::string> tokens;
	std::string current;
	bool inQuotes = false;
	bool hasToken = false;
	for (std::size_t index = 0; index < line.size(); ++index) {
		const char character = line[index];
		if (character == '\\' && index + 1 < line.size()) {
			current.push_back(line[index + 1]);
			hasToken = true;
			++index;
			continue;
		}
		if (character == '"') {
			inQuotes = !inQuotes;
			hasToken = true;
			continue;
		}
		if (!inQuotes && (character == ' ' || character == '\t' || character == '\r'
				|| character == '\n')) {
			if (hasToken) {
				tokens.push_back(std::move(current));
				current.clear();
				hasToken = false;
			}
			continue;
		}
		current.push_back(character);
		hasToken = true;
	}
	if (hasToken)
		tokens.push_back(std::move(current));
	return tokens;
}

CommandOutput logOutput(LogBus& bus, LogSeverity severity)
{
	return [&bus, severity](std::string_view line) {
		bus.log(severity, std::string(kConsoleCategory), std::string(line));
	};
}

} // namespace Util
} // namespace Elv
