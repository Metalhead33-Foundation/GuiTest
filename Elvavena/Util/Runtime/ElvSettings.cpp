#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <Elvavena/Util/Runtime/ElvLogging.hpp>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace Elv {
namespace Util {

namespace {

constexpr SettingFlag kAllFlags[] = { SettingFlag::Archive, SettingFlag::Latch,
	SettingFlag::Cheat, SettingFlag::ReadOnly, SettingFlag::Init, SettingFlag::UserInfo,
	SettingFlag::ServerInfo, SettingFlag::SystemInfo, SettingFlag::NoRestart };

std::string trimCopy(std::string_view text)
{
	std::size_t begin = 0;
	std::size_t end = text.size();
	while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0)
		++begin;
	while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0)
		--end;
	return std::string(text.substr(begin, end - begin));
}

std::string lowerCopy(std::string_view text)
{
	std::string result(text);
	for (char& character : result)
		character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
	return result;
}

bool validName(std::string_view name)
{
	if (name.empty())
		return false;
	for (const char character : name) {
		const unsigned char value = static_cast<unsigned char>(character);
		if (std::isalnum(value) == 0 && character != '_' && character != '-' && character != '.')
			return false;
	}
	return true;
}

std::string escapeQuoted(std::string_view text)
{
	std::string result;
	for (const char character : text) {
		if (character == '\\' || character == '"')
			result.push_back('\\');
		if (character == '\n') {
			result += "\\n";
			continue;
		}
		result.push_back(character);
	}
	return result;
}

bool unescapeQuoted(std::string_view text, std::string& out)
{
	out.clear();
	for (std::size_t index = 0; index < text.size(); ++index) {
		const char character = text[index];
		if (character != '\\') {
			out.push_back(character);
			continue;
		}
		if (index + 1 >= text.size())
			return false;
		const char next = text[++index];
		out.push_back(next == 'n' ? '\n' : next);
	}
	return true;
}

} // namespace

std::string_view settingFlagName(SettingFlag flag) noexcept
{
	switch (flag) {
	case SettingFlag::Archive: return "archive";
	case SettingFlag::Latch: return "latch";
	case SettingFlag::Cheat: return "cheat";
	case SettingFlag::ReadOnly: return "readonly";
	case SettingFlag::Init: return "init";
	case SettingFlag::UserInfo: return "userinfo";
	case SettingFlag::ServerInfo: return "serverinfo";
	case SettingFlag::SystemInfo: return "systeminfo";
	case SettingFlag::NoRestart: return "norestart";
	}
	return "archive";
}

bool parseSettingFlag(std::string_view name, SettingFlag& flag) noexcept
{
	for (const SettingFlag candidate : kAllFlags) {
		if (settingFlagName(candidate) == name) {
			flag = candidate;
			return true;
		}
	}
	return false;
}

std::vector<std::string_view> settingFlagNames(SettingFlags flags)
{
	std::vector<std::string_view> names;
	for (const SettingFlag flag : kAllFlags)
		if (hasSettingFlag(flags, flag))
			names.push_back(settingFlagName(flag));
	return names;
}

bool parseSettingFlags(std::string_view text, SettingFlags& flags) noexcept
{
	flags = 0;
	std::size_t index = 0;
	while (index < text.size()) {
		while (index < text.size()
				&& (std::isspace(static_cast<unsigned char>(text[index])) != 0
					|| text[index] == '|' || text[index] == ','))
			++index;
		const std::size_t start = index;
		while (index < text.size()
				&& std::isspace(static_cast<unsigned char>(text[index])) == 0
				&& text[index] != '|' && text[index] != ',')
			++index;
		if (index > start) {
			SettingFlag flag = SettingFlag::Archive;
			if (!parseSettingFlag(lowerCopy(text.substr(start, index - start)), flag))
				return false;
			flags |= settingFlag(flag);
		}
	}
	return true;
}

std::string_view settingTypeName(SettingType type) noexcept
{
	switch (type) {
	case SettingType::Bool: return "bool";
	case SettingType::Int: return "int";
	case SettingType::Float: return "float";
	case SettingType::String: return "string";
	}
	return "string";
}

SettingType settingTypeOf(const SettingValue& value) noexcept
{
	if (std::holds_alternative<bool>(value))
		return SettingType::Bool;
	if (std::holds_alternative<std::int64_t>(value))
		return SettingType::Int;
	if (std::holds_alternative<double>(value))
		return SettingType::Float;
	return SettingType::String;
}

std::string settingValueToString(const SettingValue& value)
{
	if (const auto* boolean = std::get_if<bool>(&value))
		return *boolean ? "true" : "false";
	if (const auto* integer = std::get_if<std::int64_t>(&value))
		return std::to_string(*integer);
	if (const auto* floating = std::get_if<double>(&value)) {
		char buffer[64] { 0 };
		std::snprintf(buffer, sizeof(buffer), "%.9g", *floating);
		return buffer;
	}
	return std::get<std::string>(value);
}

std::optional<SettingValue> parseSettingValue(SettingType type, std::string_view text)
{
	const std::string trimmed = trimCopy(text);
	switch (type) {
	case SettingType::Bool: {
		const std::string lowered = lowerCopy(trimmed);
		if (lowered == "true" || lowered == "1" || lowered == "yes" || lowered == "on")
			return SettingValue { true };
		if (lowered == "false" || lowered == "0" || lowered == "no" || lowered == "off")
			return SettingValue { false };
		return std::nullopt;
	}
	case SettingType::Int: {
		std::int64_t value = 0;
		const auto result = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), value);
		if (result.ec != std::errc() || result.ptr != trimmed.data() + trimmed.size())
			return std::nullopt;
		return SettingValue { value };
	}
	case SettingType::Float: {
		double value = 0.0;
		const auto result = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), value);
		if (result.ec != std::errc() || result.ptr != trimmed.data() + trimmed.size()
			|| !std::isfinite(value))
			return std::nullopt;
		return SettingValue { value };
	}
	case SettingType::String:
		return SettingValue { std::string(text) };
	}
	return std::nullopt;
}

std::string_view setResultName(SetResult result) noexcept
{
	switch (result) {
	case SetResult::Ok: return "ok";
	case SetResult::Unknown: return "unknown";
	case SetResult::ReadOnly: return "readonly";
	case SetResult::CheatBlocked: return "cheat";
	case SetResult::TypeMismatch: return "typemismatch";
	case SetResult::LatchedPending: return "latched";
	case SetResult::InvalidValue: return "invalid";
	}
	return "invalid";
}

RuntimeSettings::Entry* RuntimeSettings::find(std::string_view name) noexcept
{
	for (Entry& entry : entries_)
		if (entry.info.name == name)
			return &entry;
	return nullptr;
}

const RuntimeSettings::Entry* RuntimeSettings::find(std::string_view name) const noexcept
{
	for (const Entry& entry : entries_)
		if (entry.info.name == name)
			return &entry;
	return nullptr;
}

bool RuntimeSettings::declare(std::string name, SettingValue defaultValue, SettingFlags flags,
std::string help)
{
	if (!validName(name) || find(name) != nullptr)
		return false;
	Entry entry;
	entry.info.name = std::move(name);
	entry.info.type = settingTypeOf(defaultValue);
	entry.info.flags = flags;
	entry.info.help = std::move(help);
	entry.value = defaultValue;
	entry.defaultValue = std::move(defaultValue);
	entries_.push_back(std::move(entry));
	return true;
}

bool RuntimeSettings::has(std::string_view name) const noexcept { return find(name) != nullptr; }

std::vector<SettingInfo> RuntimeSettings::declarations(std::string_view prefix) const
{
	std::vector<SettingInfo> result;
	for (const Entry& entry : entries_)
		if (entry.info.name.rfind(prefix, 0) == 0)
			result.push_back(entry.info);
	std::sort(result.begin(), result.end(),
		[](const SettingInfo& left, const SettingInfo& right) { return left.name < right.name; });
	return result;
}

std::optional<SettingValue> RuntimeSettings::get(std::string_view name) const
{
	const Entry* entry = find(name);
	return entry == nullptr ? std::nullopt : std::optional<SettingValue>(entry->value);
}

bool RuntimeSettings::getBool(std::string_view name, bool fallback) const noexcept
{
	const Entry* entry = find(name);
	const auto* value = entry == nullptr ? nullptr : std::get_if<bool>(&entry->value);
	return value != nullptr ? *value : fallback;
}

std::int64_t RuntimeSettings::getInt(std::string_view name, std::int64_t fallback) const noexcept
{
	const Entry* entry = find(name);
	const auto* value = entry == nullptr ? nullptr : std::get_if<std::int64_t>(&entry->value);
	return value != nullptr ? *value : fallback;
}

double RuntimeSettings::getFloat(std::string_view name, double fallback) const noexcept
{
	const Entry* entry = find(name);
	const auto* value = entry == nullptr ? nullptr : std::get_if<double>(&entry->value);
	return value != nullptr ? *value : fallback;
}

std::string RuntimeSettings::getString(std::string_view name, std::string fallback) const
{
	const Entry* entry = find(name);
	const auto* value = entry == nullptr ? nullptr : std::get_if<std::string>(&entry->value);
	return value != nullptr ? *value : fallback;
}

SetResult RuntimeSettings::set(std::string_view name, const SettingValue& value)
{
	Entry* entry = find(name);
	if (entry == nullptr)
		return SetResult::Unknown;
	if (hasSettingFlag(entry->info.flags, SettingFlag::ReadOnly))
		return SetResult::ReadOnly;
	if (hasSettingFlag(entry->info.flags, SettingFlag::Cheat) && !cheatsEnabled_)
		return SetResult::CheatBlocked;
	if (settingTypeOf(value) != entry->info.type)
		return SetResult::TypeMismatch;
	if (hasSettingFlag(entry->info.flags, SettingFlag::Latch)) {
		entry->pending = value;
		return SetResult::LatchedPending;
	}
	entry->value = value;
	return SetResult::Ok;
}

SetResult RuntimeSettings::setFromString(std::string_view name, std::string_view text)
{
	const Entry* entry = find(name);
	if (entry == nullptr)
		return SetResult::Unknown;
	const std::optional<SettingValue> value = parseSettingValue(entry->info.type, text);
	if (!value)
		return SetResult::InvalidValue;
	return set(name, *value);
}

bool RuntimeSettings::reset(std::string_view name)
{
	Entry* entry = find(name);
	if (entry == nullptr || hasSettingFlag(entry->info.flags, SettingFlag::ReadOnly))
		return false;
	entry->value = entry->defaultValue;
	entry->pending.reset();
	return true;
}

std::size_t RuntimeSettings::applyLatched()
{
	std::size_t applied = 0;
	for (Entry& entry : entries_) {
		if (!entry.pending)
			continue;
		entry.value = *entry.pending;
		entry.pending.reset();
		++applied;
	}
	return applied;
}

std::string RuntimeSettings::saveArchive() const
{
	std::vector<const Entry*> archived;
	for (const Entry& entry : entries_)
		if (hasSettingFlag(entry.info.flags, SettingFlag::Archive))
			archived.push_back(&entry);
	std::sort(archived.begin(), archived.end(),
		[](const Entry* left, const Entry* right) { return left->info.name < right->info.name; });
	std::string text;
	for (const Entry* entry : archived)
		text += entry->info.name + " \"" + escapeQuoted(settingValueToString(entry->value)) + "\"\n";
	return text;
}

bool RuntimeSettings::loadArchive(std::string_view text, std::size_t* applied)
{
	std::size_t count = 0;
	std::size_t position = 0;
	bool ok = true;
	while (position <= text.size()) {
		const std::size_t newline = text.find('\n', position);
		const std::string_view raw = newline == std::string_view::npos
			? text.substr(position) : text.substr(position, newline - position);
		position = newline == std::string_view::npos ? text.size() + 1 : newline + 1;
		const std::string line = trimCopy(raw);
		if (line.empty() || line[0] == '#'
			|| (line.size() > 1 && line[0] == '/' && line[1] == '/'))
			continue;
		const std::size_t separator = line.find_first_of(" \t");
		if (separator == std::string::npos) {
			ok = false;
			continue;
		}
		const std::string name = line.substr(0, separator);
		const std::string valueText = trimCopy(std::string_view(line).substr(separator + 1));
		std::string value;
		if (!valueText.empty() && valueText.front() == '"') {
			if (valueText.size() < 2 || valueText.back() != '"'
				|| !unescapeQuoted(std::string_view(valueText).substr(1, valueText.size() - 2),
					value)) {
				ok = false;
				continue;
			}
		} else {
			value = valueText;
		}
		const SetResult result = setFromString(name, value);
		if (result == SetResult::Ok || result == SetResult::LatchedPending)
			++count;
	}
	if (applied != nullptr)
		*applied = count;
	return ok;
}

std::size_t RuntimeSettings::applyCommandLine(std::span<const std::string_view> arguments)
{
	std::size_t applied = 0;
	for (std::string_view argument : arguments) {
		if (argument.size() < 2 || (argument.front() != '-' && argument.front() != '+'))
			continue;
		argument.remove_prefix(1);
		if (!argument.empty() && argument.front() == '-')
			argument.remove_prefix(1);
		const std::size_t equals = argument.find('=');
		if (equals == std::string_view::npos || equals == 0)
			continue;
		const SetResult result = setFromString(argument.substr(0, equals),
argument.substr(equals + 1));
		if (result == SetResult::Ok || result == SetResult::LatchedPending)
			++applied;
	}
	return applied;
}

std::vector<std::string> RuntimeSettings::complete(std::string_view prefix) const
{
	std::vector<std::string> names;
	for (const Entry& entry : entries_)
		if (entry.info.name.rfind(prefix, 0) == 0)
			names.push_back(entry.info.name);
	std::sort(names.begin(), names.end());
	return names;
}

bool Console::registerCommand(std::string name, std::string usage, ConsoleCommandHandler handler)
{
	if (name.empty() || !handler)
		return false;
	for (Command& command : commands_) {
		if (command.name == name) {
			command.usage = std::move(usage);
			command.handler = std::move(handler);
			return true;
		}
	}
	commands_.push_back(Command { std::move(name), std::move(usage), std::move(handler) });
	return true;
}

bool Console::unregisterCommand(std::string_view name) noexcept
{
	const auto found = std::find_if(commands_.begin(), commands_.end(),
		[name](const Command& command) { return command.name == name; });
	if (found == commands_.end())
		return false;
	commands_.erase(found);
	return true;
}

bool Console::execute(std::string_view line, const Output& output) const
{
	const std::string trimmed = trimCopy(line);
	if (trimmed.empty() || trimmed[0] == '#'
		|| (trimmed.size() > 1 && trimmed[0] == '/' && trimmed[1] == '/'))
		return true;
	const std::vector<std::string> tokens = splitCommandLine(trimmed);
	if (tokens.empty())
		return true;
	std::vector<std::string_view> arguments;
	for (std::size_t index = 1; index < tokens.size(); ++index)
		arguments.emplace_back(tokens[index]);
	const auto reply = [&output](const std::string& text) {
		if (output)
			output(text);
	};
	const std::string& name = tokens.front();
	if (name == "set" || name == "get" || name == "list") {
		if (settings_ == nullptr) {
			reply("no settings registry");
			return false;
		}
		if (name == "set") {
			if (arguments.empty()) {
				reply("usage: set <name> <value>");
				return false;
			}
			std::string value;
			for (std::size_t index = 1; index < arguments.size(); ++index) {
				if (index > 1)
					value.push_back(' ');
				value += std::string(arguments[index]);
			}
			const SetResult result = settings_->setFromString(arguments[0], value);
			if (result == SetResult::Ok || result == SetResult::LatchedPending) {
				reply(std::string(arguments[0]) + " = "
+ (result == SetResult::LatchedPending ? std::string("(latched) ") : std::string())
					+ settingValueToString(*settings_->get(arguments[0])));
				return true;
			}
			reply(std::string(setResultName(result)) + ": " + std::string(arguments[0]));
			return false;
		}
		if (name == "get") {
			if (arguments.empty()) {
				reply("usage: get <name>");
				return false;
			}
			const std::optional<SettingValue> value = settings_->get(arguments[0]);
			if (!value) {
				reply("unknown setting: " + std::string(arguments[0]));
				return false;
			}
			reply(std::string(arguments[0]) + " = " + settingValueToString(*value));
			return true;
		}
		const std::string_view prefix = arguments.empty() ? std::string_view() : arguments[0];
		for (const SettingInfo& info : settings_->declarations(prefix))
			reply(info.name + " = " + settingValueToString(*settings_->get(info.name)));
		return true;
	}
	if (name == "help") {
		if (arguments.empty()) {
			for (const Command& command : commands_)
				reply(command.name + " - " + command.usage);
			if (settings_ != nullptr)
				for (const SettingInfo& info : settings_->declarations())
					reply(info.name + " (" + std::string(settingTypeName(info.type)) + ")");
			return true;
		}
		const std::string target(arguments[0]);
		for (const Command& command : commands_)
			if (command.name == target) {
				reply(command.name + " - " + command.usage);
				return true;
			}
		if (settings_ != nullptr)
			for (const SettingInfo& info : settings_->declarations(target))
				if (info.name == target) {
					reply(info.name + " (" + std::string(settingTypeName(info.type)) + "): "
+ info.help);
					return true;
				}
		reply("unknown: " + target);
		return false;
	}
	const auto found = std::find_if(commands_.begin(), commands_.end(),
		[&name](const Command& command) { return command.name == name; });
	if (found == commands_.end()) {
		reply("unknown command: " + name);
		return false;
	}
	return found->handler(arguments, output);
}

std::vector<std::string> Console::commands() const
{
	std::vector<std::string> names;
	for (const Command& command : commands_)
		names.push_back(command.name);
	std::sort(names.begin(), names.end());
	return names;
}

std::vector<std::string> Console::complete(std::string_view prefix) const
{
	std::vector<std::string> names;
	for (const Command& command : commands_)
		if (command.name.rfind(prefix, 0) == 0)
			names.push_back(command.name);
	std::sort(names.begin(), names.end());
	return names;
}

} // namespace Util
} // namespace Elv
