#include <Elvavena/Input/ElvInputMapping.hpp>
#include <charconv>
#include <cstdlib>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace Elv {
namespace Input {

std::string_view inputDeviceName(InputDevice device) noexcept
{
	switch (device) {
	case InputDevice::Key: return "key";
	case InputDevice::MouseButton: return "mousebutton";
	case InputDevice::MouseWheel: return "mousewheel";
	case InputDevice::GamepadButton: return "gamepadbutton";
	case InputDevice::GamepadAxis: return "gamepadaxis";
	}
	return "key";
}

bool parseInputDevice(std::string_view name, InputDevice& device) noexcept
{
	for (const InputDevice candidate : { InputDevice::Key, InputDevice::MouseButton,
 InputDevice::MouseWheel, InputDevice::GamepadButton, InputDevice::GamepadAxis }) {
		if (inputDeviceName(candidate) == name) {
			device = candidate;
			return true;
		}
	}
	return false;
}

std::string_view inputActionKindName(InputActionKind kind) noexcept
{
	switch (kind) {
	case InputActionKind::Button: return "button";
	case InputActionKind::Axis: return "axis";
	}
	return "button";
}

bool parseInputActionKind(std::string_view name, InputActionKind& kind) noexcept
{
	if (name == "button") {
		kind = InputActionKind::Button;
		return true;
	}
	if (name == "axis") {
		kind = InputActionKind::Axis;
		return true;
	}
	return false;
}

void InputMap::setThresholds(float holdSeconds, float doubleTapSeconds) noexcept
{
	holdSeconds_ = std::max(holdSeconds, 0.0f);
	doubleTapSeconds_ = std::max(doubleTapSeconds, 0.0f);
}

const InputMap::ActionDef* InputMap::findAction(std::string_view name) const noexcept
{
	for (const ActionDef& action : actions_)
		if (action.name == name)
			return &action;
	return nullptr;
}

InputMap::ActionDef* InputMap::findActionMutable(std::string_view name) noexcept
{
	for (ActionDef& action : actions_)
		if (action.name == name)
			return &action;
	return nullptr;
}

bool InputMap::hasAction(std::string_view name) const noexcept { return findAction(name) != nullptr; }

bool InputMap::defineAction(std::string name, InputActionKind kind)
{
	if (name.empty() || findAction(name) != nullptr)
		return false;
	actions_.push_back(ActionDef { std::move(name), kind });
	states_.emplace_back(actions_.back().name, State {});
	return true;
}

bool InputMap::bind(std::string context, std::string action, InputBinding binding)
{
	if (context.empty() || findAction(action) == nullptr || binding.scale == 0.0f)
		return false;
	for (const BindingEntry& entry : bindings_)
		if (entry.context == context && entry.action == action && entry.binding == binding)
			return false;
	bindings_.push_back(BindingEntry { std::move(context), std::move(action), binding, 0.0f });
	return true;
}

bool InputMap::unbind(std::string_view context, std::string_view action, InputBinding binding)
{
	const auto found = std::find_if(bindings_.begin(), bindings_.end(),
		[&](const BindingEntry& entry) {
			return entry.context == context && entry.action == action && entry.binding == binding;
		});
	if (found == bindings_.end())
		return false;
	bindings_.erase(found);
	return true;
}

void InputMap::pushContext(std::string context) { contexts_.push_back(std::move(context)); }

void InputMap::popContext() noexcept
{
	if (!contexts_.empty())
		contexts_.pop_back();
}

bool InputMap::contextActive(std::string_view context) const noexcept
{
	return std::find(contexts_.begin(), contexts_.end(), context) != contexts_.end();
}

void InputMap::clearTransient()
{
	for (auto& pair : states_) {
		State& state = pair.second;
		state.justPressed = false;
		state.justReleased = false;
		state.holdTriggered = false;
		state.doubleTap = false;
	}
}

void InputMap::recompute()
{
	for (const ActionDef& action : actions_) {
		State* state = nullptr;
		for (auto& pair : states_)
			if (pair.first == action.name) {
				state = &pair.second;
				break;
			}
		if (state == nullptr)
			continue;
		bool anyHeld = false;
		float sum = 0.0f;
		for (const BindingEntry& entry : bindings_) {
			if (entry.action != action.name || !contextActive(entry.context))
				continue;
			if (action.kind == InputActionKind::Button) {
				if (entry.raw >= 0.5f)
					anyHeld = true;
			} else {
				sum += entry.binding.scale * entry.raw;
			}
		}
		bool pressed = false;
		if (action.kind == InputActionKind::Button) {
			pressed = anyHeld;
			state->value = pressed ? 1.0f : 0.0f;
		} else {
			state->value = sum;
			pressed = std::abs(sum) > 1e-4f;
		}
		const bool wasPressed = state->pressed;
		state->pressed = pressed;
		state->justPressed = pressed && !wasPressed;
		state->justReleased = !pressed && wasPressed;
		if (state->justPressed) {
			if (doubleTapSeconds_ > 0.0f && state->tapPending
				&& state->sinceTap <= doubleTapSeconds_) {
				state->doubleTap = true;
				state->tapPending = false;
			} else {
				state->tapPending = true;
			}
			state->sinceTap = 0.0f;
			state->heldSeconds = 0.0f;
			state->holdEmitted = false;
		}
		if (state->justReleased) {
			state->heldSeconds = 0.0f;
			state->holdEmitted = false;
		}
	}
}

std::vector<InputActionValue> InputMap::apply(const InputEvent& event)
{
	clearTransient();
	for (BindingEntry& entry : bindings_) {
		if (!contextActive(entry.context) || entry.binding.device != event.device
			|| entry.binding.code != event.code)
			continue;
		if (event.device == InputDevice::MouseWheel || event.device == InputDevice::GamepadAxis)
			entry.raw = event.value;
		else
			entry.raw = event.value >= 0.5f ? 1.0f : 0.0f;
	}
	recompute();
	for (BindingEntry& entry : bindings_)
		if (entry.binding.device == InputDevice::MouseWheel)
			entry.raw = 0.0f;
	return snapshot();
}

std::vector<InputActionValue> InputMap::tick(float deltaSeconds)
{
	clearTransient();
	const float delta = std::max(deltaSeconds, 0.0f);
	for (auto& pair : states_) {
		State& state = pair.second;
		if (doubleTapSeconds_ > 0.0f && state.tapPending) {
			state.sinceTap += delta;
			if (state.sinceTap > doubleTapSeconds_)
				state.tapPending = false;
		}
		if (state.pressed && holdSeconds_ > 0.0f) {
			state.heldSeconds += delta;
			if (!state.holdEmitted && state.heldSeconds >= holdSeconds_) {
				state.holdTriggered = true;
				state.holdEmitted = true;
			}
		}
	}
	return snapshot();
}

InputActionValue InputMap::snapshotOf(const ActionDef& action) const
{
	InputActionValue value;
	value.action = action.name;
	value.kind = action.kind;
	for (const auto& pair : states_)
		if (pair.first == action.name) {
			value.value = pair.second.value;
			value.pressed = pair.second.pressed;
			value.justPressed = pair.second.justPressed;
			value.justReleased = pair.second.justReleased;
			value.holdTriggered = pair.second.holdTriggered;
			value.doubleTap = pair.second.doubleTap;
			break;
		}
	return value;
}

std::vector<InputActionValue> InputMap::snapshot() const
{
	std::vector<InputActionValue> result;
	result.reserve(actions_.size());
	for (const ActionDef& action : actions_)
		result.push_back(snapshotOf(action));
	return result;
}

std::optional<InputActionValue> InputMap::state(std::string_view action) const
{
	const ActionDef* definition = findAction(action);
	if (definition == nullptr)
		return std::nullopt;
	return snapshotOf(*definition);
}

std::vector<std::string> InputMap::conflicts() const
{
	std::map<std::string, std::set<std::string>> groups;
	for (const BindingEntry& entry : bindings_) {
		const std::string key = entry.context + " " + std::string(inputDeviceName(entry.binding.device))
			+ ":" + std::to_string(entry.binding.code);
		groups[key].insert(entry.action);
	}
	std::vector<std::string> lines;
	for (const auto& pair : groups) {
		if (pair.second.size() < 2)
			continue;
		std::string line = pair.first + " -> ";
		bool first = true;
		for (const std::string& action : pair.second) {
			if (!first)
				line += ",";
			line += action;
			first = false;
		}
		lines.push_back(std::move(line));
	}
	return lines;
}

std::string InputMap::serialize() const
{
	std::vector<const BindingEntry*> sorted;
	for (const BindingEntry& entry : bindings_)
		sorted.push_back(&entry);
	std::sort(sorted.begin(), sorted.end(), [](const BindingEntry* left, const BindingEntry* right) {
		if (left->context != right->context)
			return left->context < right->context;
		if (left->action != right->action)
			return left->action < right->action;
		if (left->binding.device != right->binding.device)
			return left->binding.device < right->binding.device;
		if (left->binding.code != right->binding.code)
			return left->binding.code < right->binding.code;
		return left->binding.scale < right->binding.scale;
	});
	std::string text;
	char scaleBuffer[64] { 0 };
	for (const BindingEntry* entry : sorted) {
		std::snprintf(scaleBuffer, sizeof(scaleBuffer), "%g", entry->binding.scale);
		text += entry->context + " " + entry->action + " "
			+ std::string(inputDeviceName(entry->binding.device)) + " "
			+ std::to_string(entry->binding.code) + " " + scaleBuffer + "\n";
	}
	return text;
}

bool InputMap::deserialize(std::string_view text)
{
	std::vector<BindingEntry> parsed;
	std::size_t position = 0;
	while (position <= text.size()) {
		const std::size_t newline = text.find('\n', position);
		std::string line(newline == std::string_view::npos ? text.substr(position)
: text.substr(position, newline - position));
		position = newline == std::string_view::npos ? text.size() + 1 : newline + 1;
		while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
			line.pop_back();
		std::size_t start = 0;
		while (start < line.size() && (line[start] == ' ' || line[start] == '\t'))
			++start;
		line.erase(0, start);
		if (line.empty() || line[0] == '#' || (line.size() > 1 && line[0] == '/' && line[1] == '/'))
			continue;
		std::istringstream stream(line);
		std::string context;
		std::string action;
		std::string deviceText;
		std::string codeText;
		std::string scaleText;
		std::string extra;
		if (!(stream >> context >> action >> deviceText >> codeText >> scaleText)
			|| (stream >> extra) || context.empty() || findAction(action) == nullptr)
			return false;
		InputDevice device = InputDevice::Key;
		if (!parseInputDevice(deviceText, device))
			return false;
		unsigned code = 0;
		const auto codeResult = std::from_chars(codeText.data(), codeText.data() + codeText.size(),
			code);
		if (codeResult.ec != std::errc() || codeResult.ptr != codeText.data() + codeText.size()
			|| code > 0xFFFFu)
			return false;
		char* scaleEnd = nullptr;
		const float scale = std::strtof(scaleText.c_str(), &scaleEnd);
		if (scaleEnd != scaleText.c_str() + scaleText.size() || !std::isfinite(scale)
			|| scale == 0.0f)
			return false;
		BindingEntry entry;
		entry.context = context;
		entry.action = action;
		entry.binding.device = device;
		entry.binding.code = static_cast<std::uint16_t>(code);
		entry.binding.scale = scale;
		entry.raw = 0.0f;
		for (const BindingEntry& existing : parsed)
			if (existing.context == entry.context && existing.action == entry.action
				&& existing.binding == entry.binding)
				return false;
		parsed.push_back(std::move(entry));
	}
	bindings_ = std::move(parsed);
	clearTransient();
	recompute();
	return true;
}

} // namespace Input
} // namespace Elv
