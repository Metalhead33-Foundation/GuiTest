#include "WasmDiagnosticsBridge.hpp"
#include <sstream>

namespace Mh::Scripting::Wasm {

namespace {

Elv::Util::LogSeverity mapSeverity(WASM::DiagnosticSeverity severity) noexcept
{
	switch (severity) {
		case WASM::DiagnosticSeverity::Note:    return Elv::Util::LogSeverity::Info;
		case WASM::DiagnosticSeverity::Warning: return Elv::Util::LogSeverity::Warning;
		case WASM::DiagnosticSeverity::Error:   return Elv::Util::LogSeverity::Error;
		case WASM::DiagnosticSeverity::Fatal:   return Elv::Util::LogSeverity::Fatal;
	}
	return Elv::Util::LogSeverity::Info;
}

std::string formatLine(const WASM::Diagnostic& d)
{
	std::ostringstream out;
	out << '[' << d.id << "] " << d.message;
	if (d.location.known()) {
		out << " (fn=" << d.location.functionIndex;
		if (!d.location.functionName.empty()) {
			out << " $" << d.location.functionName;
		}
		if (d.location.instructionOffset != WASM::kNoDiagnosticIndex) {
			out << " off=" << d.location.instructionOffset;
		}
		out << ')';
	}
	if (d.continuation.present()) {
		out << " [cont=" << d.continuation.state << " gen=" << d.continuation.generation << ']';
	}
	return out.str();
}

} // namespace

LogBusDiagnosticBridge::LogBusDiagnosticBridge(Elv::Util::LogBus* logBus,
											   Elv::Util::CrashReporter* crashReporter) noexcept
	: logBus_(logBus), crashReporter_(crashReporter)
{
}

void LogBusDiagnosticBridge::setLogBus(Elv::Util::LogBus* logBus) noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	logBus_ = logBus;
}

void LogBusDiagnosticBridge::setCrashReporter(Elv::Util::CrashReporter* crashReporter) noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	crashReporter_ = crashReporter;
}

WASM::DiagnosticSink LogBusDiagnosticBridge::sinkCallback() noexcept
{
	return &LogBusDiagnosticBridge::onDiagnostic;
}

void LogBusDiagnosticBridge::attachTo(WASM::RuntimeConfig& config) noexcept
{
	config.sink = sinkCallback();
	config.sinkUserData = this;
}

void LogBusDiagnosticBridge::attachToCurrentState() noexcept
{
	WASM::setDiagnosticSink(sinkCallback(), this);
}

void LogBusDiagnosticBridge::onDiagnostic(void* userData, const WASM::Diagnostic& diagnostic) noexcept
{
	if (userData == nullptr) {
		return;
	}
	auto* self = static_cast<LogBusDiagnosticBridge*>(userData);
	try {
		const std::string line = formatLine(diagnostic);
		Elv::Util::LogBus* bus = nullptr;
		{
			std::lock_guard<std::mutex> lock(self->mutex_);
			self->lastMessage_ = line;
			++self->receivedCount_;
			bus = self->logBus_;
		}
		if (bus != nullptr) {
			const std::string category = std::string("wasm.") + WASM::diagnosticPhaseName(diagnostic.phase);
			bus->log(mapSeverity(diagnostic.severity), category, line);
		}
	} catch (...) {
		// Never unwind through a WasmJIT frame.
	}
}

bool LogBusDiagnosticBridge::registerCommands(Elv::Util::SubsystemCommands& commands,
											  std::string subsystemName)
{
	return commands.registerSubsystem(
		std::move(subsystemName),
		[](std::span<const std::string_view> args, const Elv::Util::CommandOutput& output) {
			const std::string_view verb = args.empty() ? std::string_view("diagnostics") : args[0];
			if (verb == "clear") {
				WASM::clearDiagnostics();
				if (output) output("wasm diagnostics cleared");
				return true;
			}
			if (verb == "json") {
				const std::string json = WASM::diagnosticsToJson(
					WASM::recentDiagnostics(), WASM::diagnosticsStartedAt());
				if (output) output(json);
				return true;
			}
			if (verb == "diagnostics" || verb == "status") {
				const auto records = WASM::recentDiagnostics();
				if (output) {
					if (records.empty()) {
						output("no wasm diagnostics recorded");
					} else {
						for (const WASM::Diagnostic& rec : records) {
							output(WASM::formatDiagnostic(rec));
						}
					}
				}
				return true;
			}
			if (output) output("unknown wasm command verb");
			return false;
		});
}

void LogBusDiagnosticBridge::syncCrashReporter()
{
	Elv::Util::CrashReporter* reporter = nullptr;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		reporter = crashReporter_;
	}
	if (reporter != nullptr) {
		const std::string json = WASM::diagnosticsToJson(
			WASM::recentDiagnostics(), WASM::diagnosticsStartedAt());
		reporter->setMetadata("wasm.diagnostics", json);
	}
}

std::string LogBusDiagnosticBridge::lastMessage() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return lastMessage_;
}

std::uint64_t LogBusDiagnosticBridge::receivedCount() const noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	return receivedCount_;
}

void LogBusDiagnosticBridge::registerGuestLogImports(WASM::ImportRegistrar& registrar,
													 std::string_view moduleName)
{
	WASM::registerDiagnosticImports(registrar, moduleName);
}

} // namespace Mh::Scripting::Wasm
