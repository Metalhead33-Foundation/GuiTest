#include <Lotte/Gui/Core/LteGuiLayoutFormat.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteGroupBox.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LteProgressBar.hpp>
#include <Lotte/Gui/Controls/LteScrollArea.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
#include <Lotte/Gui/Controls/LteTabber.hpp>
#include <Lotte/Gui/Controls/LteTextArea.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Controls/LteWindowFrame.hpp>
#include <array>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace Lotte {
namespace Gui {

namespace {

constexpr std::array<char, 4> kLguiMagic { 'L', 'G', 'U', 'I' };
constexpr std::uint16_t kLguiMajor = 1;
constexpr std::uint32_t kMaxControlsPerNode = 16384u;
constexpr std::uint32_t kMaxPropertiesPerNode = 1024u;
constexpr std::size_t kMaxControlDepth = 64u;

using LguiStream = Elv::Io::DataStream<Elv::Util::Endian::Big>;

std::string normalizeKind(std::string_view text)
{
	std::string out;
	out.reserve(text.size());
	for (char ch : text) {
		if (ch == '_' || ch == '-' || ch == ' ') {
			continue;
		}
		out.push_back(Elv::Util::asciiLowerChar(ch));
	}
	return out;
}

std::string escapeString(std::string_view input)
{
	std::string out;
	out.reserve(input.size() + 2);
	out.push_back('"');
	for (char ch : input) {
		switch (ch) {
		case '\\': out.append("\\\\"); break;
		case '"':  out.append("\\\""); break;
		case '\n': out.append("\\n"); break;
		case '\r': out.append("\\r"); break;
		case '\t': out.append("\\t"); break;
		default:   out.push_back(ch); break;
		}
	}
	out.push_back('"');
	return out;
}

bool parseBool(std::string_view value, bool fallback) noexcept
{
	const std::string lower = normalizeKind(value);
	if (lower == "true" || lower == "1" || lower == "yes" || lower == "on") {
		return true;
	}
	if (lower == "false" || lower == "0" || lower == "no" || lower == "off") {
		return false;
	}
	return fallback;
}

float parseFloat(std::string_view value, float fallback) noexcept
{
	const std::string copy(value);
	char* end = nullptr;
	const float parsed = std::strtof(copy.c_str(), &end);
	return (end != copy.c_str()) ? parsed : fallback;
}

void writeControlBinary(LguiStream& stream, const GuiControlSpec& spec, std::size_t depth)
{
	if (depth > kMaxControlDepth) {
		throw std::runtime_error("GuiLayout: maximum nesting depth exceeded while writing");
	}
	const std::uint8_t kindByte = static_cast<std::uint8_t>(spec.kind);
	const std::uint8_t flags = static_cast<std::uint8_t>(
		(spec.visible ? 1u : 0u) | (spec.enabled ? 2u : 0u) | (spec.tabStop ? 4u : 0u));
	stream << spec.id << kindByte << spec.customType
		   << spec.position.x << spec.position.y
		   << spec.size.x << spec.size.y
		   << spec.text << spec.tooltip << spec.styleClass
		   << spec.tabIndex << spec.zIndex << flags;
	const std::uint32_t propCount = static_cast<std::uint32_t>(spec.properties.size());
	stream << propCount;
	for (const auto& [k, v] : spec.properties) {
		stream << k << v;
	}
	const std::uint32_t childCount = static_cast<std::uint32_t>(spec.children.size());
	stream << childCount;
	for (const GuiControlSpec& child : spec.children) {
		writeControlBinary(stream, child, depth + 1);
	}
}

GuiControlSpec readControlBinary(LguiStream& stream, std::size_t depth)
{
	if (depth > kMaxControlDepth) {
		throw std::runtime_error("GuiLayout: maximum nesting depth exceeded");
	}
	GuiControlSpec spec;
	std::uint8_t kindByte = 0;
	std::uint8_t flags = 0;
	stream >> spec.id >> kindByte >> spec.customType
		   >> spec.position.x >> spec.position.y
		   >> spec.size.x >> spec.size.y
		   >> spec.text >> spec.tooltip >> spec.styleClass
		   >> spec.tabIndex >> spec.zIndex >> flags;
	if (kindByte > static_cast<std::uint8_t>(GuiControlKind::Custom)) {
		throw std::runtime_error("GuiLayout: unknown control kind in binary payload");
	}
	spec.kind = static_cast<GuiControlKind>(kindByte);
	spec.visible = (flags & 1u) != 0u;
	spec.enabled = (flags & 2u) != 0u;
	spec.tabStop = (flags & 4u) != 0u;

	std::uint32_t propCount = 0;
	stream >> propCount;
	if (propCount > kMaxPropertiesPerNode) {
		throw std::runtime_error("GuiLayout: property count exceeds limit");
	}
	spec.properties.reserve(propCount);
	for (std::uint32_t i = 0; i < propCount; ++i) {
		std::string key;
		std::string value;
		stream >> key >> value;
		spec.properties.emplace_back(std::move(key), std::move(value));
	}
	std::uint32_t childCount = 0;
	stream >> childCount;
	if (childCount > kMaxControlsPerNode) {
		throw std::runtime_error("GuiLayout: child count exceeds limit");
	}
	spec.children.reserve(childCount);
	for (std::uint32_t i = 0; i < childCount; ++i) {
		spec.children.push_back(readControlBinary(stream, depth + 1));
	}
	return spec;
}

void writeControlText(std::ostringstream& out, const GuiControlSpec& spec, int indent)
{
	const std::string pad(static_cast<std::size_t>(indent) * 2u, ' ');
	const std::string innerPad(static_cast<std::size_t>(indent + 1) * 2u, ' ');
	out << pad << guiControlKindName(spec.kind) << ' ' << escapeString(spec.id) << " {\n";
	if (spec.kind == GuiControlKind::Custom && !spec.customType.empty()) {
		out << innerPad << "custom_type " << escapeString(spec.customType) << '\n';
	}
	out << innerPad << "pos " << spec.position.x << ' ' << spec.position.y << '\n';
	out << innerPad << "size " << spec.size.x << ' ' << spec.size.y << '\n';
	if (!spec.text.empty()) {
		out << innerPad << "text " << escapeString(spec.text) << '\n';
	}
	if (!spec.tooltip.empty()) {
		out << innerPad << "tooltip " << escapeString(spec.tooltip) << '\n';
	}
	if (!spec.styleClass.empty()) {
		out << innerPad << "style " << escapeString(spec.styleClass) << '\n';
	}
	if (spec.tabIndex != 0) {
		out << innerPad << "tab_index " << spec.tabIndex << '\n';
	}
	if (spec.zIndex != 0) {
		out << innerPad << "z_index " << spec.zIndex << '\n';
	}
	if (!spec.visible) {
		out << innerPad << "visible false\n";
	}
	if (!spec.enabled) {
		out << innerPad << "enabled false\n";
	}
	if (!spec.tabStop) {
		out << innerPad << "tab_stop false\n";
	}
	for (const auto& [k, v] : spec.properties) {
		out << innerPad << "prop " << k << ' ' << escapeString(v) << '\n';
	}
	for (const GuiControlSpec& child : spec.children) {
		writeControlText(out, child, indent + 1);
	}
	out << pad << "}\n";
}

class TextParser {
public:
	explicit TextParser(std::string_view input) : input_(input) {}

	GuiLayoutParseResult parse()
	{
		GuiLayoutParseResult result;
		skipWhitespaceAndComments();
		if (!expectToken("layout", result)) {
			return result;
		}
		if (!readString(result.document.name, result)) {
			return result;
		}
		if (!readFloat(result.document.canvasSize.x, result)
			|| !readFloat(result.document.canvasSize.y, result)) {
			return result;
		}
		if (!expectChar('{', result)) {
			return result;
		}
		while (true) {
			skipWhitespaceAndComments();
			if (eof()) {
				error(result, "unexpected end of input; expected '}'");
				return result;
			}
			if (peek() == '}') {
				advance();
				break;
			}
			GuiControlSpec spec;
			if (!parseControl(spec, result, 0)) {
				return result;
			}
			result.document.roots.push_back(std::move(spec));
		}
		result.ok = result.problems.empty();
		return result;
	}

private:
	bool eof() const noexcept { return pos_ >= input_.size(); }
	char peek() const noexcept { return eof() ? '\0' : input_[pos_]; }
	char advance() noexcept
	{
		const char ch = input_[pos_++];
		if (ch == '\n') {
			++line_;
		}
		return ch;
	}

	void error(GuiLayoutParseResult& result, const std::string& message) const
	{
		result.problems.push_back("line " + std::to_string(line_) + ": " + message);
	}

	void skipWhitespaceAndComments() noexcept
	{
		while (!eof()) {
			const char ch = peek();
			if (std::isspace(static_cast<unsigned char>(ch))) {
				advance();
			} else if (ch == '#') {
				while (!eof() && peek() != '\n') {
					advance();
				}
			} else if (ch == '/' && pos_ + 1 < input_.size() && input_[pos_ + 1] == '/') {
				while (!eof() && peek() != '\n') {
					advance();
				}
			} else {
				break;
			}
		}
	}

	bool expectChar(char expected, GuiLayoutParseResult& result)
	{
		skipWhitespaceAndComments();
		if (eof() || peek() != expected) {
			error(result, std::string("expected '") + expected + "'");
			return false;
		}
		advance();
		return true;
	}

	bool readToken(std::string& out, GuiLayoutParseResult& result)
	{
		skipWhitespaceAndComments();
		const std::size_t start = pos_;
		while (!eof()) {
			const char ch = peek();
			if (std::isspace(static_cast<unsigned char>(ch)) || ch == '{' || ch == '}' || ch == '"') {
				break;
			}
			advance();
		}
		if (pos_ == start) {
			error(result, "expected identifier");
			return false;
		}
		out.assign(input_.substr(start, pos_ - start));
		return true;
	}

	bool expectToken(std::string_view expected, GuiLayoutParseResult& result)
	{
		std::string word;
		if (!readToken(word, result)) {
			return false;
		}
		if (word != expected) {
			error(result, "expected '" + std::string(expected) + "', got '" + word + "'");
			return false;
		}
		return true;
	}

	bool readString(std::string& out, GuiLayoutParseResult& result)
	{
		skipWhitespaceAndComments();
		if (eof() || peek() != '"') {
			error(result, "expected quoted string");
			return false;
		}
		advance();
		out.clear();
		while (!eof()) {
			const char ch = advance();
			if (ch == '"') {
				return true;
			}
			if (ch == '\\') {
				if (eof()) {
					error(result, "unterminated escape sequence");
					return false;
				}
				const char esc = advance();
				switch (esc) {
				case '\\': out.push_back('\\'); break;
				case '"':  out.push_back('"'); break;
				case 'n':  out.push_back('\n'); break;
				case 'r':  out.push_back('\r'); break;
				case 't':  out.push_back('\t'); break;
				default:   out.push_back(esc); break;
				}
			} else {
				out.push_back(ch);
			}
		}
		error(result, "unterminated string literal");
		return false;
	}

	bool readFloat(float& out, GuiLayoutParseResult& result)
	{
		std::string token;
		if (!readToken(token, result)) {
			return false;
		}
		char* end = nullptr;
		out = std::strtof(token.c_str(), &end);
		if (end == token.c_str() || *end != '\0') {
			error(result, "expected number, got '" + token + "'");
			return false;
		}
		return true;
	}

	bool readInt(std::int32_t& out, GuiLayoutParseResult& result)
	{
		std::string token;
		if (!readToken(token, result)) {
			return false;
		}
		char* end = nullptr;
		const long value = std::strtol(token.c_str(), &end, 10);
		if (end == token.c_str() || *end != '\0') {
			error(result, "expected integer, got '" + token + "'");
			return false;
		}
		out = static_cast<std::int32_t>(value);
		return true;
	}

	bool readBool(bool& out, GuiLayoutParseResult& result)
	{
		std::string token;
		if (!readToken(token, result)) {
			return false;
		}
		const std::string lower = normalizeKind(token);
		if (lower == "true" || lower == "1") {
			out = true;
			return true;
		}
		if (lower == "false" || lower == "0") {
			out = false;
			return true;
		}
		error(result, "expected boolean, got '" + token + "'");
		return false;
	}

	bool parseControl(GuiControlSpec& spec, GuiLayoutParseResult& result, std::size_t depth)
	{
		if (depth > kMaxControlDepth) {
			error(result, "maximum control nesting depth exceeded");
			return false;
		}
		std::string kindWord;
		if (!readToken(kindWord, result)) {
			return false;
		}
		if (!parseGuiControlKind(kindWord, spec.kind)) {
			error(result, "unknown control kind '" + kindWord + "'");
			return false;
		}
		if (!readString(spec.id, result)) {
			return false;
		}
		if (!expectChar('{', result)) {
			return false;
		}
		while (true) {
			skipWhitespaceAndComments();
			if (eof()) {
				error(result, "unterminated control block '" + spec.id + "'");
				return false;
			}
			if (peek() == '}') {
				advance();
				return true;
			}
			std::string directive;
			if (!readToken(directive, result)) {
				return false;
			}
			if (directive == "custom_type") {
				if (!readString(spec.customType, result)) return false;
			} else if (directive == "pos") {
				if (!readFloat(spec.position.x, result) || !readFloat(spec.position.y, result)) return false;
			} else if (directive == "size") {
				if (!readFloat(spec.size.x, result) || !readFloat(spec.size.y, result)) return false;
			} else if (directive == "text") {
				if (!readString(spec.text, result)) return false;
			} else if (directive == "tooltip") {
				if (!readString(spec.tooltip, result)) return false;
			} else if (directive == "style") {
				if (!readString(spec.styleClass, result)) return false;
			} else if (directive == "tab_index") {
				if (!readInt(spec.tabIndex, result)) return false;
			} else if (directive == "z_index") {
				if (!readInt(spec.zIndex, result)) return false;
			} else if (directive == "visible") {
				if (!readBool(spec.visible, result)) return false;
			} else if (directive == "enabled") {
				if (!readBool(spec.enabled, result)) return false;
			} else if (directive == "tab_stop") {
				if (!readBool(spec.tabStop, result)) return false;
			} else if (directive == "prop") {
				std::string key;
				std::string value;
				if (!readToken(key, result) || !readString(value, result)) return false;
				spec.properties.emplace_back(std::move(key), std::move(value));
			} else {
				GuiControlKind childKind = GuiControlKind::Panel;
				if (!parseGuiControlKind(directive, childKind)) {
					error(result, "unknown directive or child control '" + directive + "'");
					return false;
				}
				GuiControlSpec child;
				child.kind = childKind;
				if (!readString(child.id, result) || !expectChar('{', result)) {
					return false;
				}
				if (!parseControlBody(child, result, depth + 1)) {
					return false;
				}
				spec.children.push_back(std::move(child));
			}
		}
	}

	bool parseControlBody(GuiControlSpec& spec, GuiLayoutParseResult& result, std::size_t depth)
	{
		if (depth > kMaxControlDepth) {
			error(result, "maximum control nesting depth exceeded");
			return false;
		}
		while (true) {
			skipWhitespaceAndComments();
			if (eof()) {
				error(result, "unterminated control block '" + spec.id + "'");
				return false;
			}
			if (peek() == '}') {
				advance();
				return true;
			}
			std::string directive;
			if (!readToken(directive, result)) {
				return false;
			}
			if (directive == "custom_type") {
				if (!readString(spec.customType, result)) return false;
			} else if (directive == "pos") {
				if (!readFloat(spec.position.x, result) || !readFloat(spec.position.y, result)) return false;
			} else if (directive == "size") {
				if (!readFloat(spec.size.x, result) || !readFloat(spec.size.y, result)) return false;
			} else if (directive == "text") {
				if (!readString(spec.text, result)) return false;
			} else if (directive == "tooltip") {
				if (!readString(spec.tooltip, result)) return false;
			} else if (directive == "style") {
				if (!readString(spec.styleClass, result)) return false;
			} else if (directive == "tab_index") {
				if (!readInt(spec.tabIndex, result)) return false;
			} else if (directive == "z_index") {
				if (!readInt(spec.zIndex, result)) return false;
			} else if (directive == "visible") {
				if (!readBool(spec.visible, result)) return false;
			} else if (directive == "enabled") {
				if (!readBool(spec.enabled, result)) return false;
			} else if (directive == "tab_stop") {
				if (!readBool(spec.tabStop, result)) return false;
			} else if (directive == "prop") {
				std::string key;
				std::string value;
				if (!readToken(key, result) || !readString(value, result)) return false;
				spec.properties.emplace_back(std::move(key), std::move(value));
			} else {
				GuiControlKind childKind = GuiControlKind::Panel;
				if (!parseGuiControlKind(directive, childKind)) {
					error(result, "unknown directive or child control '" + directive + "'");
					return false;
				}
				GuiControlSpec child;
				child.kind = childKind;
				if (!readString(child.id, result) || !expectChar('{', result)) {
					return false;
				}
				if (!parseControlBody(child, result, depth + 1)) {
					return false;
				}
				spec.children.push_back(std::move(child));
			}
		}
	}

	std::string_view input_;
	std::size_t pos_ = 0;
	std::size_t line_ = 1;
};

std::shared_ptr<Widget> instantiateControl(const GuiControlSpec& spec,
										   const GuiControlFactory& customFactory,
										   InstantiatedGuiLayout& out)
{
	std::shared_ptr<Widget> widget;
	if (customFactory && spec.kind == GuiControlKind::Custom) {
		widget = customFactory(spec);
	}
	if (!widget) {
		switch (spec.kind) {
		case GuiControlKind::Label:
		{
			auto label = std::make_shared<Label>();
			label->setText(spec.text);
			widget = std::move(label);
			break;
		}
		case GuiControlKind::Button:
		{
			auto button = std::make_shared<Button>();
			button->setCaptionText(spec.text);
			widget = std::move(button);
			break;
		}
		case GuiControlKind::CheckBox:
		{
			auto box = std::make_shared<CheckBox>();
			box->setCaptionText(spec.text);
			if (const auto prop = spec.property("checked"); !prop.empty()) {
				box->setChecked(parseBool(prop, false));
			}
			widget = std::move(box);
			break;
		}
		case GuiControlKind::Slider:
		{
			auto slider = std::make_shared<Slider>();
			const float minVal = parseFloat(spec.property("min"), 0.0f);
			const float maxVal = parseFloat(spec.property("max"), 1.0f);
			slider->setRange(minVal, maxVal);
			if (const auto val = spec.property("value"); !val.empty()) {
				slider->setValue(parseFloat(val, minVal));
			}
			widget = std::move(slider);
			break;
		}
		case GuiControlKind::TextInput:
		{
			const bool multiline = parseBool(spec.property("multiline"), false);
			auto input = std::make_shared<TextInput>(multiline);
			input->setText(spec.text);
			if (const auto ro = spec.property("readOnly"); !ro.empty()) {
				input->setReadOnly(parseBool(ro, false));
			}
			widget = std::move(input);
			break;
		}
		case GuiControlKind::TextArea:
		{
			auto area = std::make_shared<TextArea>();
			area->setText(spec.text);
			if (const auto ww = spec.property("wordWrap"); !ww.empty()) {
				area->setWordWrap(parseBool(ww, true));
			}
			if (const auto ro = spec.property("readOnly"); !ro.empty()) {
				area->setReadOnly(parseBool(ro, false));
			}
			widget = std::move(area);
			break;
		}
		case GuiControlKind::ProgressBar:
		{
			auto bar = std::make_shared<ProgressBar>();
			const float minVal = parseFloat(spec.property("min"), 0.0f);
			const float maxVal = parseFloat(spec.property("max"), 100.0f);
			bar->setRange(minVal, maxVal);
			if (const auto val = spec.property("value"); !val.empty()) {
				bar->setValue(parseFloat(val, minVal));
			}
			widget = std::move(bar);
			break;
		}
		case GuiControlKind::ComboBox:
			widget = std::make_shared<ComboBox>();
			break;
		case GuiControlKind::ListBox:
			widget = std::make_shared<ListBox>();
			break;
		case GuiControlKind::GroupBox:
		{
			auto group = std::make_shared<GroupBox>();
			group->setTitle(spec.text);
			widget = std::move(group);
			break;
		}
		case GuiControlKind::ScrollArea:
		{
			auto area = std::make_shared<ScrollArea>();
			const float cw = parseFloat(spec.property("contentWidth"), spec.size.x);
			const float ch = parseFloat(spec.property("contentHeight"), spec.size.y);
			area->setContentSize(glm::fvec2(cw, ch));
			widget = std::move(area);
			break;
		}
		case GuiControlKind::Tabber:
			widget = std::make_shared<Tabber>();
			break;
		case GuiControlKind::WindowFrame:
		{
			auto frame = std::make_shared<WindowFrame>(spec.text);
			frame->setZOrderHost(out.root.get());
			if (const auto mv = spec.property("movable"); !mv.empty()) {
				frame->setMovable(parseBool(mv, true));
			}
			if (const auto rz = spec.property("resizable"); !rz.empty()) {
				frame->setResizable(parseBool(rz, true));
			}
			if (const auto cl = spec.property("closable"); !cl.empty()) {
				frame->setClosable(parseBool(cl, true));
			}
			if (const auto col = spec.property("collapsed"); !col.empty()) {
				frame->setCollapsed(parseBool(col, false));
			}
			widget = std::move(frame);
			break;
		}
		case GuiControlKind::Panel:
		{
			auto panel = std::make_shared<GroupBox>();
			panel->setTitle(spec.text);
			widget = std::move(panel);
			break;
		}
		case GuiControlKind::RadioButton:
		{
			auto radio = std::make_shared<CheckBox>();
			radio->setCaptionText(spec.text);
			widget = std::move(radio);
			break;
		}
		case GuiControlKind::Custom:
			out.warnings.push_back("custom control '" + spec.id + "' ('" + spec.customType
								   + "') has no factory");
			return nullptr;
		}
	}

	widget->setPosition(spec.position, spec.position + spec.size);
	widget->setHidden(!spec.visible);
	widget->setFlag(spec.enabled, WidgetStateFlag::Enabled);
	widget->setTabIndex(spec.tabIndex);
	widget->setZIndex(spec.zIndex);
	widget->setTabStop(spec.tabStop);
	if (!spec.tooltip.empty()) {
		widget->setToolTip(spec.tooltip);
	}
	if (!spec.styleClass.empty()) {
		widget->setStyleClass(spec.styleClass);
	}
	if (!spec.id.empty()) {
		out.byId.emplace(spec.id, widget);
	}

	if (auto* frame = dynamic_cast<WindowFrame*>(widget.get())) {
		if (!spec.children.empty()) {
			if (auto child = instantiateControl(spec.children.front(), customFactory, out)) {
				frame->setContent(std::move(child));
			}
			if (spec.children.size() > 1) {
				out.warnings.push_back("WindowFrame '" + spec.id
									   + "' accepts one content child; extra children ignored");
			}
		}
	} else if (auto* scroll = dynamic_cast<ScrollArea*>(widget.get())) {
		for (const GuiControlSpec& childSpec : spec.children) {
			if (auto child = instantiateControl(childSpec, customFactory, out)) {
				scroll->addChild(std::move(child), childSpec.position, childSpec.size);
			}
		}
	} else if (auto* group = dynamic_cast<GroupBox*>(widget.get())) {
		for (const GuiControlSpec& childSpec : spec.children) {
			if (auto child = instantiateControl(childSpec, customFactory, out)) {
				group->addChild(std::move(child));
			}
		}
	} else if (!spec.children.empty()) {
		for (const GuiControlSpec& childSpec : spec.children) {
			if (auto child = instantiateControl(childSpec, customFactory, out)) {
				out.root->addChild(std::move(child));
			}
		}
		out.warnings.push_back("control '" + spec.id
							   + "' is not a container; children attached to root");
	}
	return widget;
}

} // namespace

const char* guiControlKindName(GuiControlKind kind) noexcept
{
	switch (kind) {
	case GuiControlKind::Panel:       return "panel";
	case GuiControlKind::Label:       return "label";
	case GuiControlKind::Button:      return "button";
	case GuiControlKind::CheckBox:    return "check_box";
	case GuiControlKind::RadioButton: return "radio_button";
	case GuiControlKind::Slider:      return "slider";
	case GuiControlKind::TextInput:   return "text_input";
	case GuiControlKind::TextArea:    return "text_area";
	case GuiControlKind::ProgressBar: return "progress_bar";
	case GuiControlKind::ComboBox:    return "combo_box";
	case GuiControlKind::ListBox:     return "list_box";
	case GuiControlKind::GroupBox:    return "group_box";
	case GuiControlKind::ScrollArea:  return "scroll_area";
	case GuiControlKind::Tabber:      return "tabber";
	case GuiControlKind::WindowFrame: return "window_frame";
	case GuiControlKind::Custom:      return "custom";
	}
	return "panel";
}

bool parseGuiControlKind(std::string_view text, GuiControlKind& out) noexcept
{
	const std::string key = normalizeKind(text);
	if (key == "panel")       { out = GuiControlKind::Panel; return true; }
	if (key == "label")       { out = GuiControlKind::Label; return true; }
	if (key == "button")      { out = GuiControlKind::Button; return true; }
	if (key == "checkbox")    { out = GuiControlKind::CheckBox; return true; }
	if (key == "radiobutton") { out = GuiControlKind::RadioButton; return true; }
	if (key == "slider")      { out = GuiControlKind::Slider; return true; }
	if (key == "textinput")   { out = GuiControlKind::TextInput; return true; }
	if (key == "textarea")    { out = GuiControlKind::TextArea; return true; }
	if (key == "progressbar") { out = GuiControlKind::ProgressBar; return true; }
	if (key == "combobox")    { out = GuiControlKind::ComboBox; return true; }
	if (key == "listbox")     { out = GuiControlKind::ListBox; return true; }
	if (key == "groupbox")    { out = GuiControlKind::GroupBox; return true; }
	if (key == "scrollarea")  { out = GuiControlKind::ScrollArea; return true; }
	if (key == "tabber")      { out = GuiControlKind::Tabber; return true; }
	if (key == "windowframe") { out = GuiControlKind::WindowFrame; return true; }
	if (key == "custom")      { out = GuiControlKind::Custom; return true; }
	return false;
}

std::string_view GuiControlSpec::property(std::string_view key) const noexcept
{
	for (const auto& [k, v] : properties) {
		if (k == key) {
			return v;
		}
	}
	return {};
}

void writeGuiLayoutBinary(Elv::Io::Device& device, const GuiLayoutDocument& document)
{
	if (!device.isValid()) {
		throw std::runtime_error("GuiLayout: cannot write to an invalid device");
	}
	LguiStream stream(device);
	stream << kLguiMagic << document.formatMajor << document.formatMinor
		   << document.name << document.canvasSize.x << document.canvasSize.y;
	const std::uint32_t rootCount = static_cast<std::uint32_t>(document.roots.size());
	stream << rootCount;
	for (const GuiControlSpec& root : document.roots) {
		writeControlBinary(stream, root, 0);
	}
}

GuiLayoutDocument readGuiLayoutBinary(Elv::Io::Device& device)
{
	if (!device.isValid()) {
		throw std::runtime_error("GuiLayout: cannot read from an invalid device");
	}
	LguiStream stream(device);
	std::array<char, 4> magic {};
	GuiLayoutDocument document;
	stream >> magic >> document.formatMajor >> document.formatMinor;
	if (magic != kLguiMagic) {
		throw std::runtime_error("GuiLayout: invalid LGUI magic");
	}
	if (document.formatMajor != kLguiMajor) {
		throw std::runtime_error("GuiLayout: unsupported LGUI major version");
	}
	stream >> document.name >> document.canvasSize.x >> document.canvasSize.y;
	std::uint32_t rootCount = 0;
	stream >> rootCount;
	if (rootCount > kMaxControlsPerNode) {
		throw std::runtime_error("GuiLayout: root count exceeds limit");
	}
	document.roots.reserve(rootCount);
	for (std::uint32_t i = 0; i < rootCount; ++i) {
		document.roots.push_back(readControlBinary(stream, 0));
	}
	return document;
}

std::string writeGuiLayoutText(const GuiLayoutDocument& document)
{
	std::ostringstream out;
	out << "layout " << escapeString(document.name) << ' '
		<< document.canvasSize.x << ' ' << document.canvasSize.y << " {\n";
	for (const GuiControlSpec& root : document.roots) {
		writeControlText(out, root, 1);
	}
	out << "}\n";
	return out.str();
}

GuiLayoutParseResult parseGuiLayoutText(std::string_view text)
{
	TextParser parser(text);
	return parser.parse();
}

InstantiatedGuiLayout instantiateGuiLayout(const GuiLayoutDocument& document,
										   const GuiControlFactory& customFactory)
{
	InstantiatedGuiLayout result;
	result.root = std::make_shared<RootNode>();
	result.root->setPosition(glm::fvec2(0.0f), document.canvasSize);
	for (const GuiControlSpec& spec : document.roots) {
		if (auto widget = instantiateControl(spec, customFactory, result)) {
			result.root->addChild(std::move(widget));
		}
	}
	return result;
}

} // namespace Gui
} // namespace Lotte
