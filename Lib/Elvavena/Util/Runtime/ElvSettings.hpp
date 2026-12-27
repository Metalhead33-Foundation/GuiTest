#ifndef ELVSETTINGS_HPP
#define ELVSETTINGS_HPP
/**
 * @file ElvSettings.hpp
 * @brief Runtime settings registry and console: typed cvars with flags, layered sources and
 *        save-back, plus named command registration.
 *
 * A setting is declared once with a default value, flags and help text; `set` accepts typed
 * values, `Latch` settings hold a pending value until `applyLatched()`, `Cheat` settings are
 * refused while cheats are disabled and `ReadOnly` settings never change. `saveArchive()` writes
 * only `Archive` settings in sorted order; `loadArchive` and `applyCommandLine` feed overrides
 * through the same `set` path. `Console` executes `set`/`get`/`list`/`help` and any registered
 * command on a line tokenised by `Elv::Util::splitCommandLine`.
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Elv {
namespace Util {

/** @brief One behaviour flag of a runtime setting. */
enum class SettingFlag : std::uint32_t {
	Archive = 1u << 0,    ///< Written by @ref RuntimeSettings::saveArchive.
	Latch = 1u << 1,      ///< Takes effect only on @ref RuntimeSettings::applyLatched.
	Cheat = 1u << 2,      ///< Refused while cheats are disabled.
	ReadOnly = 1u << 3,   ///< Never changes after @ref RuntimeSettings::declare.
	Init = 1u << 4,       ///< Read once at start-up.
	UserInfo = 1u << 5,   ///< Safe to expose to clients.
	ServerInfo = 1u << 6, ///< Server-authored value echoed to clients.
	SystemInfo = 1u << 7, ///< Engine-internal.
	NoRestart = 1u << 8   ///< Does not require a restart to apply.
};

/** @brief Bit mask of @ref SettingFlag values. */
using SettingFlags = std::uint32_t;

/// @brief Converts one flag to a mask bit.
constexpr SettingFlags settingFlag(SettingFlag flag) noexcept
{
	return static_cast<SettingFlags>(flag);
}

/// @brief Tests a mask for @p flag.
constexpr bool hasSettingFlag(SettingFlags flags, SettingFlag flag) noexcept
{
	return (flags & settingFlag(flag)) != 0u;
}

/// @brief Stable lower-case name of one flag; the inverse of @ref parseSettingFlag.
[[nodiscard]] MH_UTIL_API std::string_view settingFlagName(SettingFlag flag) noexcept;
/// @brief Parses one flag name; false when unknown.
[[nodiscard]] MH_UTIL_API bool parseSettingFlag(std::string_view name, SettingFlag& flag) noexcept;
/// @brief Names of the flags set in @p flags, in declaration order.
[[nodiscard]] MH_UTIL_API std::vector<std::string_view> settingFlagNames(SettingFlags flags);
/// @brief Parses a `|`, `,` or whitespace separated list of flag names.
[[nodiscard]] MH_UTIL_API bool parseSettingFlags(std::string_view text, SettingFlags& flags) noexcept;

/** @brief The four setting value types. */
enum class SettingType : std::uint8_t { Bool, Int, Float, String };

/// @brief Stable lower-case name of a type.
[[nodiscard]] MH_UTIL_API std::string_view settingTypeName(SettingType type) noexcept;
/// @brief A typed setting value: `bool`, `int64_t`, `double` or `std::string`.
using SettingValue = std::variant<bool, std::int64_t, double, std::string>;

/// @brief Type tag of @p value.
[[nodiscard]] MH_UTIL_API SettingType settingTypeOf(const SettingValue& value) noexcept;
/// @brief Formats @p value (`true`/`false`, decimal, `%.9g` float, raw string).
[[nodiscard]] MH_UTIL_API std::string settingValueToString(const SettingValue& value);
/// @brief Parses @p text as @p type; false when it does not fit.
[[nodiscard]] MH_UTIL_API std::optional<SettingValue> parseSettingValue(SettingType type,
		std::string_view text);

/** @brief Outcome of a setting change. */
enum class SetResult : std::uint8_t {
	Ok,            ///< Value applied.
	Unknown,       ///< No such setting.
	ReadOnly,      ///< The setting is ReadOnly.
	CheatBlocked,  ///< Cheat flag and cheats are disabled.
	TypeMismatch,  ///< Value type does not match the declaration.
	LatchedPending,///< Latch flag: stored, waiting for applyLatched.
	InvalidValue   ///< Text could not be parsed as the declared type.
};

/// @brief Stable name of a @ref SetResult.
[[nodiscard]] MH_UTIL_API std::string_view setResultName(SetResult result) noexcept;

/** @brief Public description of one declared setting. */
struct SettingInfo {
	std::string name;
	SettingType type = SettingType::Bool;
	SettingFlags flags = 0;
	std::string help;
};

/** @brief Typed runtime settings registry with flags, layering and archive save-back. */
class MH_UTIL_API RuntimeSettings {
public:
	/// @brief Declares a setting; false for an empty/invalid name or duplicate.
	bool declare(std::string name, SettingValue defaultValue, SettingFlags flags = 0,
			std::string help = {});
	/// @brief Whether @p name is declared.
	[[nodiscard]] bool has(std::string_view name) const noexcept;
	/// @brief Declarations whose name starts with @p prefix, sorted by name.
	[[nodiscard]] std::vector<SettingInfo> declarations(std::string_view prefix = {}) const;
	/// @brief Current value of @p name.
	[[nodiscard]] std::optional<SettingValue> get(std::string_view name) const;
	/// @brief Typed read with fallback when missing or of another type.
	[[nodiscard]] bool getBool(std::string_view name, bool fallback = false) const noexcept;
	/// @brief Typed read with fallback when missing or of another type.
	[[nodiscard]] std::int64_t getInt(std::string_view name, std::int64_t fallback = 0) const noexcept;
	/// @brief Typed read with fallback when missing or of another type.
	[[nodiscard]] double getFloat(std::string_view name, double fallback = 0.0) const noexcept;
	/// @brief Typed read with fallback when missing or of another type.
	[[nodiscard]] std::string getString(std::string_view name, std::string fallback = {}) const;
	/// @brief Applies a typed change, honouring ReadOnly, Cheat and Latch flags.
	SetResult set(std::string_view name, const SettingValue& value);
	/// @brief Parses @p text as the declared type and applies it.
	SetResult setFromString(std::string_view name, std::string_view text);
	/// @brief Restores the default value; false when unknown or ReadOnly.
	bool reset(std::string_view name);
	/// @brief Enables or disables `Cheat` settings.
	void setCheatsEnabled(bool enabled) noexcept { cheatsEnabled_ = enabled; }
	[[nodiscard]] bool cheatsEnabled() const noexcept { return cheatsEnabled_; }
	/// @brief Applies every pending latched value; returns how many were applied.
	std::size_t applyLatched();
	/// @brief Sorted `name "value"` lines for Archive-flagged settings.
	[[nodiscard]] std::string saveArchive() const;
	/// @brief Loads `name value` lines; false on a malformed line (valid lines still applied).
	bool loadArchive(std::string_view text, std::size_t* applied = nullptr);
	/// @brief Applies `--name=value` / `-name=value` arguments; returns the applied count.
	std::size_t applyCommandLine(std::span<const std::string_view> arguments);
	/// @brief Sorted declared names starting with @p prefix.
	[[nodiscard]] std::vector<std::string> complete(std::string_view prefix = {}) const;

private:
	struct Entry {
		SettingInfo info;
		SettingValue value;
		SettingValue defaultValue;
		std::optional<SettingValue> pending;
	};
	[[nodiscard]] Entry* find(std::string_view name) noexcept;
	[[nodiscard]] const Entry* find(std::string_view name) const noexcept;
	std::vector<Entry> entries_;
	bool cheatsEnabled_ = false;
};

/** @brief Registered console command: `(arguments after the name, output) -> handled`. */
using ConsoleCommandHandler = std::function<bool(std::span<const std::string_view> arguments,
		const std::function<void(std::string_view)>& output)>;

/** @brief Line console over a @ref RuntimeSettings registry and registered commands. */
class MH_UTIL_API Console {
public:
	using Output = std::function<void(std::string_view)>;
	/// @brief Creates a console; @p settings may be null (built-in `set`/`get`/`list` then fail).
	explicit Console(RuntimeSettings* settings = nullptr) noexcept : settings_(settings) {}
	/// @brief Registers (or replaces) a command; false for an empty name.
	bool registerCommand(std::string name, std::string usage, ConsoleCommandHandler handler);
	/// @brief Removes a command; false when unknown.
	bool unregisterCommand(std::string_view name) noexcept;
	/**
	 * @brief Executes one line.
	 * @param line Command line; blank lines and `#`/`//` comments succeed without output.
	 * @param output Receives response lines (may be empty).
	 * @return False for an unknown command or when a handler returned false.
	 */
	[[nodiscard]] bool execute(std::string_view line, const Output& output = {}) const;
	/// @brief Sorted command names.
	[[nodiscard]] std::vector<std::string> commands() const;
	/// @brief Sorted command names starting with @p prefix.
	[[nodiscard]] std::vector<std::string> complete(std::string_view prefix) const;

private:
	struct Command {
		std::string name;
		std::string usage;
		ConsoleCommandHandler handler;
	};
	RuntimeSettings* settings_ = nullptr;
	std::vector<Command> commands_;
};

} // namespace Util
} // namespace Elv
#endif // ELVSETTINGS_HPP

