#include <Lotte/Gui/Core/LteInputPrompts.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>

namespace Lotte {
namespace Gui {

std::string InputPromptRegistry::normalizeKey(std::string_view action)
{
	return Elv::Util::asciiLower(action);
}

void InputPromptRegistry::setActiveDevice(InputDeviceKind device)
{
	if (activeDevice_ == device) {
		return;
	}
	activeDevice_ = device;
	deviceChanged.emit(activeDevice_);
}

void InputPromptRegistry::bindAction(std::string action, InputDeviceKind device,
				     InputPromptGlyph glyph)
{
	if (action.empty()) {
		return;
	}
	const std::size_t index = static_cast<std::size_t>(device);
	if (index >= InputDeviceKindCount) {
		return;
	}
	bindings_[normalizeKey(action)][index] = std::move(glyph);
}

void InputPromptRegistry::bindActionText(std::string action, InputDeviceKind device,
					 std::string text)
{
	InputPromptGlyph glyph;
	glyph.text = std::move(text);
	bindAction(std::move(action), device, std::move(glyph));
}

bool InputPromptRegistry::unbindAction(std::string_view action)
{
	return bindings_.erase(normalizeKey(action)) > 0;
}

void InputPromptRegistry::clear()
{
	bindings_.clear();
}

std::optional<InputPromptGlyph> InputPromptRegistry::resolveFor(std::string_view action,
								InputDeviceKind device) const
{
	const auto found = bindings_.find(normalizeKey(action));
	if (found == bindings_.end()) {
		return std::nullopt;
	}
	const std::size_t index = static_cast<std::size_t>(device);
	if (index < InputDeviceKindCount && found->second[index].has_value()) {
		return found->second[index];
	}
	if (device == InputDeviceKind::GamepadXbox
		|| device == InputDeviceKind::GamepadPlayStation
		|| device == InputDeviceKind::GamepadNintendo) {
		return found->second[static_cast<std::size_t>(InputDeviceKind::GamepadGeneric)];
	}
	return std::nullopt;
}

std::optional<InputPromptGlyph> InputPromptRegistry::resolve(std::string_view action) const
{
	return resolveFor(action, activeDevice_);
}

std::string InputPromptRegistry::expandText(std::string_view input) const
{
	std::string out;
	out.reserve(input.size());
	std::size_t pos = 0;
	while (pos < input.size()) {
		const std::size_t open = input.find('[', pos);
		if (open == std::string_view::npos) {
			out.append(input.substr(pos));
			break;
		}
		out.append(input.substr(pos, open - pos));
		const std::size_t close = input.find(']', open + 1);
		if (close == std::string_view::npos) {
			out.append(input.substr(open));
			break;
		}
		const std::string_view token = input.substr(open + 1, close - open - 1);
		bool matched = false;
		if (token.size() > 7) {
			const std::string prefix = Elv::Util::asciiLower(token.substr(0, 6));
			if (prefix == "action" && (token[6] == ':' || token[6] == '=')) {
				const std::string_view actionName = token.substr(7);
				if (const std::optional<InputPromptGlyph> glyph = resolve(actionName)) {
					out.append(glyph->text);
					matched = true;
				}
			}
		}
		if (!matched) {
			out.append(input.substr(open, close - open + 1));
		}
		pos = close + 1;
	}
	return out;
}

Text::MmlParser::ActionResolver InputPromptRegistry::makeMmlActionResolver() const
{
	return [this](std::string_view actionName) -> std::optional<std::string> {
		if (const std::optional<InputPromptGlyph> glyph = resolve(actionName)) {
			return glyph->text;
		}
		return std::nullopt;
	};
}

} // namespace Gui
} // namespace Lotte
