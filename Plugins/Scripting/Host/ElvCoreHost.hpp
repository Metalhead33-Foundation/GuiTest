#ifndef MH_SCRIPTING_HOST_ELVCOREHOST_HPP
#define MH_SCRIPTING_HOST_ELVCOREHOST_HPP
/**
 * @file ElvCoreHost.hpp
 * @brief Thin header-only host facade exposing core `Elvavena` services to scripts and Wasm.
 *
 * Covers logging (`Elv::Util::LogBus`), typed runtime cvars (`Elv::Util::RuntimeSettings`),
 * read-only action input queries (`Elv::Input::InputMap`), and optional profiler markers
 * (`Elv::Util::Profiler`). Keeps worker threads, crash handlers, raw sockets, and `DynamicLib`
 * strictly native per `Plugins/Scripting/README.md`.
 */
#include <Elvavena/Input/ElvInputMapping.hpp>
#include <Elvavena/Util/Runtime/ElvLogging.hpp>
#include <Elvavena/Util/Runtime/ElvProfiler.hpp>
#include <Elvavena/Util/Runtime/ElvSettings.hpp>

#include <cstdint>
#include <string>

namespace Mh::Scripting::Host::ElvCore {

/** @brief Non-owning host pointers backing the `ElvCore` script module. */
struct Context {
	/** @brief Optional logging bus receiving script log messages. */
	Elv::Util::LogBus* logBus = nullptr;
	/** @brief Optional runtime settings registry exposing typed cvars. */
	Elv::Util::RuntimeSettings* settings = nullptr;
	/** @brief Optional input action mapper queried read-only from script. */
	Elv::Input::InputMap* inputMap = nullptr;
	/** @brief Optional CPU/frame profiler recording scoped script markers and counters. */
	Elv::Util::Profiler* profiler = nullptr;
};

/** @brief Returns a mutable reference to the active `ElvCore` host context pointer. */
inline Context*& activeHost() noexcept
{
	static Context* host = nullptr;
	return host;
}

/** @brief Installs the active `ElvCore` host context (must outlive script calls). */
inline void setHost(Context& host) noexcept
{
	activeHost() = &host;
}

/** @brief Clears the active `ElvCore` host context pointer. */
inline void clearHost() noexcept
{
	activeHost() = nullptr;
}

/** @brief Emits a trace-severity log record when a `LogBus` is attached. */
inline void logTrace(std::string category, std::string message)
{
	if (Context* c = activeHost(); c != nullptr && c->logBus != nullptr) {
		c->logBus->log(Elv::Util::LogSeverity::Trace, std::move(category), std::move(message));
	}
}

/** @brief Emits a debug-severity log record when a `LogBus` is attached. */
inline void logDebug(std::string category, std::string message)
{
	if (Context* c = activeHost(); c != nullptr && c->logBus != nullptr) {
		c->logBus->log(Elv::Util::LogSeverity::Debug, std::move(category), std::move(message));
	}
}

/** @brief Emits an info-severity log record when a `LogBus` is attached. */
inline void logInfo(std::string category, std::string message)
{
	if (Context* c = activeHost(); c != nullptr && c->logBus != nullptr) {
		c->logBus->log(Elv::Util::LogSeverity::Info, std::move(category), std::move(message));
	}
}

/** @brief Emits a warning-severity log record when a `LogBus` is attached. */
inline void logWarn(std::string category, std::string message)
{
	if (Context* c = activeHost(); c != nullptr && c->logBus != nullptr) {
		c->logBus->log(Elv::Util::LogSeverity::Warning, std::move(category), std::move(message));
	}
}

/** @brief Emits an error-severity log record when a `LogBus` is attached. */
inline void logError(std::string category, std::string message)
{
	if (Context* c = activeHost(); c != nullptr && c->logBus != nullptr) {
		c->logBus->log(Elv::Util::LogSeverity::Error, std::move(category), std::move(message));
	}
}

/** @brief Returns true when the named cvar is declared on the active `RuntimeSettings`. */
inline bool cvarExists(std::string name)
{
	const Context* c = activeHost();
	return c != nullptr && c->settings != nullptr && c->settings->has(name);
}

/** @brief Reads a cvar as string, returning empty when missing or unset. */
inline std::string cvarGetString(std::string name)
{
	const Context* c = activeHost();
	if (c == nullptr || c->settings == nullptr) return {};
	auto val = c->settings->get(name);
	return val.has_value() ? Elv::Util::settingValueToString(*val) : std::string();
}

/** @brief Updates a cvar from text; returns true when applied (`SetResult::Ok`). */
inline bool cvarSetString(std::string name, std::string value)
{
	Context* c = activeHost();
	if (c == nullptr || c->settings == nullptr) return false;
	return c->settings->setFromString(name, value) == Elv::Util::SetResult::Ok;
}

/** @brief Reads a numeric cvar as `double` (returns 0 when absent or non-numeric). */
inline double cvarGetNumber(std::string name)
{
	const Context* c = activeHost();
	if (c == nullptr || c->settings == nullptr) return 0.0;
	auto val = c->settings->get(name);
	if (!val.has_value()) return 0.0;
	if (const auto* d = std::get_if<double>(&*val)) return *d;
	if (const auto* i = std::get_if<std::int64_t>(&*val)) return static_cast<double>(*i);
	if (const auto* b = std::get_if<bool>(&*val)) return *b ? 1.0 : 0.0;
	return 0.0;
}

/** @brief Sets a float or integer cvar from a `double`; returns true when applied. */
inline bool cvarSetNumber(std::string name, double value)
{
	Context* c = activeHost();
	if (c == nullptr || c->settings == nullptr) return false;
	auto cur = c->settings->get(name);
	if (!cur.has_value()) return false;
	Elv::Util::SettingValue next = value;
	if (std::holds_alternative<std::int64_t>(*cur)) {
		next = static_cast<std::int64_t>(value);
	} else if (std::holds_alternative<bool>(*cur)) {
		next = (value != 0.0);
	}
	return c->settings->set(name, next) == Elv::Util::SetResult::Ok;
}

/** @brief Reads a boolean cvar (returns false when absent). */
inline bool cvarGetBool(std::string name)
{
	const Context* c = activeHost();
	if (c == nullptr || c->settings == nullptr) return false;
	return c->settings->getBool(name, false);
}

/** @brief Sets a boolean cvar; returns true when applied. */
inline bool cvarSetBool(std::string name, bool value)
{
	Context* c = activeHost();
	if (c == nullptr || c->settings == nullptr) return false;
	return c->settings->set(name, Elv::Util::SettingValue(value)) == Elv::Util::SetResult::Ok;
}

/** @brief Returns the current analog/button value of a named input action (0 if unknown). */
inline float inputActionValue(std::string action)
{
	const Context* c = activeHost();
	if (c == nullptr || c->inputMap == nullptr) return 0.0f;
	auto st = c->inputMap->state(action);
	return st.has_value() ? st->value : 0.0f;
}

/** @brief Returns true while the named input action is pressed. */
inline bool inputActionPressed(std::string action)
{
	const Context* c = activeHost();
	if (c == nullptr || c->inputMap == nullptr) return false;
	auto st = c->inputMap->state(action);
	return st.has_value() && st->pressed;
}

/** @brief Returns the topmost active input context name, or empty if none is pushed. */
inline std::string inputActiveContext()
{
	const Context* c = activeHost();
	if (c == nullptr || c->inputMap == nullptr || c->inputMap->contexts().empty()) {
		return {};
	}
	return c->inputMap->contexts().back();
}

/** @brief Returns true when an active `Profiler` is attached and recording. */
inline bool profilerIsEnabled()
{
	const Context* c = activeHost();
	return c != nullptr && c->profiler != nullptr && c->profiler->isEnabled();
}

/** @brief Records a completed script timing zone on the active `Profiler` when enabled. */
inline void profilerRecordZone(std::string name, std::string category, std::int64_t durationNs)
{
	Context* c = activeHost();
	if (c == nullptr || c->profiler == nullptr || !c->profiler->isEnabled()) return;
	c->profiler->recordZone(
		std::move(name),
		std::move(category),
		Elv::Util::Profiler::steadyNowNs(),
		durationNs < 0 ? 0 : durationNs,
		0u);
}

/** @brief Sets a numeric gauge/counter sample on the active `Profiler`. */
inline void profilerSetCounter(std::string name, double value, std::string unit)
{
	Context* c = activeHost();
	if (c == nullptr || c->profiler == nullptr || !c->profiler->isEnabled()) return;
	c->profiler->setCounter(std::move(name), value, std::move(unit));
}

/** @brief Adds @p delta to a named counter on the active `Profiler`. */
inline void profilerAddCounter(std::string name, double delta, std::string unit)
{
	Context* c = activeHost();
	if (c == nullptr || c->profiler == nullptr || !c->profiler->isEnabled()) return;
	c->profiler->addCounter(std::move(name), delta, std::move(unit));
}

} // namespace Mh::Scripting::Host::ElvCore

#endif // MH_SCRIPTING_HOST_ELVCOREHOST_HPP
