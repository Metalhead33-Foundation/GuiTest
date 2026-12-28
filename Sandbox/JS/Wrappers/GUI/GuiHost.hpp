#ifndef SANDBOX_JS_WRAPPERS_GUI_GUIHOST_HPP
#define SANDBOX_JS_WRAPPERS_GUI_GUIHOST_HPP
/**
 * @file GuiHost.hpp
 * @brief Header-only native host facades backing the generated `GUI` QuickJS module.
 *
 * Replaces all 12 hand-written `JsGui*.{hpp,cpp}` wrapper files with one descriptor-driven
 * module (`Sandbox/JS/Descriptors/GUI.json`). Complex JS-only hooks (widget registry,
 * `JS::Delegate` models/composite widgets, `Button` `texture`/`uv` extraction, and `ListBox`
 * `model` property) attach cleanly via `Mh::Scripting::Qjs::QjsClassHooks<T>`.
 */
#include <GuiScene.hpp>
#include <JS/Wrappers/GUI/GuiWidgetBridge.hpp>
#include <JS/Wrappers/System/SystemHost.hpp>
#include <Log.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteDial.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteGuiViewport.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Lotte/Text/LteMarkupColour.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <Scripting/QuickJS/JsDelegate.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Sandbox::JsGui {

// ─── Active host & shared helpers ────────────────────────────────────────────

/** @brief Returns a mutable reference to the active `GUI` script host pointer. */
inline Sandbox::ScriptHost*& activeHost() noexcept
{
	static Sandbox::ScriptHost* host = nullptr;
	return host;
}

/** @brief Installs the active script host pointer for `GUI`. */
inline void setHost(Sandbox::ScriptHost& host) noexcept
{
	activeHost() = &host;
}

/** @brief Returns the active `GuiScene` or throws when graphics is unavailable. */
inline Sandbox::GuiScene& requireScene(const char* who)
{
	Sandbox::ScriptHost* host = activeHost();
	if (host == nullptr || host->gui == nullptr) {
		throw std::runtime_error(std::string(who) + ": graphics is not available");
	}
	return *host->gui;
}

/** @brief Set of generated model `JSClassID`s used by `modelFromJsValue()`. */
inline std::set<JSClassID>& modelClassIds()
{
	static std::set<JSClassID> ids;
	return ids;
}

// ─── POD value structs declared in GUI.json ──────────────────────────────────

struct Resolution {
	double width = 0.0;
	double height = 0.0;
};

struct LabelStyleOverride {
	std::optional<std::string> face;
	std::optional<std::string> colour;
	std::optional<double> size;
	std::optional<double> weight;
	std::optional<bool> italic;
	std::optional<bool> underline;
};

struct ButtonColours {
	std::optional<std::string> idle;
	std::optional<std::string> hover;
	std::optional<std::string> active;
	std::optional<std::string> disabled;
};

struct PaneOptions {
	std::optional<std::string> text;
	std::optional<std::string> key;
	std::optional<std::string> align;
	std::optional<std::string> element;
	std::optional<std::string> role;
};

struct MenuSubItemDef {
	std::optional<std::string> text;
	std::optional<std::string> key;
	std::optional<std::string> command;
	bool separator = false;
	bool enabled = true;
};

struct MenuItemDef {
	std::optional<std::string> text;
	std::optional<std::string> key;
	std::optional<std::string> command;
	bool separator = false;
	bool enabled = true;
	std::optional<std::vector<MenuSubItemDef>> items;
};

struct MenuDef {
	std::optional<std::string> title;
	std::optional<std::string> key;
	std::optional<std::vector<MenuItemDef>> items;
};

// ─── Shared parsing helpers ──────────────────────────────────────────────────

namespace detail {

inline glm::fvec4 parseColourOr(const std::optional<std::string>& text, const glm::fvec4& fallback)
{
	if (!text.has_value()) return fallback;
	Lotte::Text::Colour colour = fallback;
	if (!Lotte::Text::parseMarkupColour(*text, colour)) return fallback;
	return colour;
}

inline bool readNumberArray4(JSContext* cx, JSValueConst array, double (&out)[4])
{
	if (!JS_IsObject(array) || Mh::Scripting::Qjs::qjsIsArray(cx, array) <= 0) return false;
	JSValue lenVal = JS_GetPropertyStr(cx, array, "length");
	std::uint32_t length = 0;
	if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
		JS_FreeValue(cx, lenVal);
		(void)JS_GetException(cx);
		return false;
	}
	JS_FreeValue(cx, lenVal);
	if (length < 4) return false;
	for (std::uint32_t i = 0; i < 4; ++i) {
		JSValue elem = JS_GetPropertyUint32(cx, array, i);
		if (JS_IsException(elem) || !JS_IsNumber(elem) || JS_ToFloat64(cx, &out[i], elem) < 0) {
			JS_FreeValue(cx, elem);
			(void)JS_GetException(cx);
			return false;
		}
		JS_FreeValue(cx, elem);
	}
	return true;
}

inline Lotte::Gui::TextureCoordDuo makeQuad(const double (&numbers)[4])
{
	Lotte::Gui::TextureCoordDuo duo;
	duo.first = glm::fvec2(float(numbers[0]), float(numbers[1]));
	duo.second = glm::fvec2(float(numbers[2]), float(numbers[3]));
	return duo;
}

inline std::array<Lotte::Gui::TextureCoordDuo, Lotte::Gui::WidgetStateCount>
readAtlasTable(JSContext* cx, JSValueConst value)
{
	std::array<Lotte::Gui::TextureCoordDuo, Lotte::Gui::WidgetStateCount> table {};
	for (auto& entry : table) {
		entry.first = glm::fvec2(0.0f, 0.0f);
		entry.second = glm::fvec2(1.0f, 1.0f);
	}
	if (!JS_IsObject(value) || Mh::Scripting::Qjs::qjsIsArray(cx, value) <= 0) return table;
	JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
	std::uint32_t length = 0;
	if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
		JS_FreeValue(cx, lenVal);
		(void)JS_GetException(cx);
		return table;
	}
	JS_FreeValue(cx, lenVal);
	double numbers[4] = { 0.0, 0.0, 1.0, 1.0 };
	if (length == 4 && readNumberArray4(cx, value, numbers)) {
		std::fill(table.begin(), table.end(), makeQuad(numbers));
		return table;
	}
	for (std::uint32_t i = 0; i < length && i < table.size(); ++i) {
		JSValue elem = JS_GetPropertyUint32(cx, value, i);
		if (JS_IsException(elem)) { (void)JS_GetException(cx); continue; }
		if (JS_IsObject(elem) && readNumberArray4(cx, elem, numbers)) table[i] = makeQuad(numbers);
		JS_FreeValue(cx, elem);
	}
	return table;
}

inline Lotte::Gui::SliderTickStyle parseTickStyle(const std::string& name)
{
	if (name == "above") return Lotte::Gui::SliderTickStyle::AboveTick;
	if (name == "below") return Lotte::Gui::SliderTickStyle::BelowTick;
	if (name == "both") return Lotte::Gui::SliderTickStyle::BothTicks;
	if (name == "none") return Lotte::Gui::SliderTickStyle::NoTickMarks;
	throw std::runtime_error("GUI.Slider: unknown tickStyle '" + name + "'");
}

inline const char* tickStyleName(Lotte::Gui::SliderTickStyle style) noexcept
{
	switch (style) {
	case Lotte::Gui::SliderTickStyle::AboveTick: return "above";
	case Lotte::Gui::SliderTickStyle::BelowTick: return "below";
	case Lotte::Gui::SliderTickStyle::BothTicks: return "both";
	case Lotte::Gui::SliderTickStyle::NoTickMarks: break;
	}
	return "none";
}

inline Lotte::Gui::TextInputMode parseInputMode(const std::string& value) noexcept
{
	if (value == "integer") return Lotte::Gui::TextInputMode::Integer;
	if (value == "decimal") return Lotte::Gui::TextInputMode::Decimal;
	if (value == "hex" || value == "hexadecimal") return Lotte::Gui::TextInputMode::Hexadecimal;
	return Lotte::Gui::TextInputMode::Text;
}

inline const char* inputModeName(Lotte::Gui::TextInputMode mode) noexcept
{
	switch (mode) {
	case Lotte::Gui::TextInputMode::Integer: return "integer";
	case Lotte::Gui::TextInputMode::Decimal: return "decimal";
	case Lotte::Gui::TextInputMode::Hexadecimal: return "hex";
	case Lotte::Gui::TextInputMode::Text: break;
	}
	return "text";
}

inline const char* overflowName(Lotte::Gui::ListOverflow policy) noexcept
{
	switch (policy) {
	case Lotte::Gui::ListOverflow::Truncate: return "truncate";
	case Lotte::Gui::ListOverflow::Expand: return "expand";
	case Lotte::Gui::ListOverflow::Scroll:
	default: return "scroll";
	}
}

} // namespace detail

// ─── 1. ButtonHandle ─────────────────────────────────────────────────────────

class ButtonHandle {
public:
	Elv::Util::Signal<> onClickSignal;

	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(std::optional<double> v) noexcept { width_ = v; }
	void setOptHeight(std::optional<double> v) noexcept { height_ = v; }
	void setOptEnabled(bool v) noexcept { enabled_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }
	void setOptElement(std::optional<std::string> v) { element_ = std::move(v); }
	void setOptTooltip(std::optional<std::string> v) { tooltip_ = std::move(v); }
	void setOptTooltipTitle(std::optional<std::string> v) { tooltipTitle_ = std::move(v); }
	void setOptTooltipIcon(std::optional<std::string> v) { tooltipIcon_ = std::move(v); }
	void setOptShowTooltipAlways(std::optional<bool> v) noexcept { showTooltipAlways_ = v; }
	void setOptColours(std::optional<ButtonColours> v) { colours_ = std::move(v); }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.Button");
		Sandbox::ButtonStyle style;
		if (colours_.has_value()) {
			style.colours[0] = detail::parseColourOr(colours_->idle, style.colours[0]);
			style.colours[1] = detail::parseColourOr(colours_->hover, style.colours[1]);
			style.colours[2] = detail::parseColourOr(colours_->active, style.colours[2]);
			style.colours[3] = detail::parseColourOr(colours_->disabled, style.colours[3]);
		}
		button_ = std::make_shared<Sandbox::ScriptButton>(Lotte::Gui::GuiTextureBinding{}, style);
		Lotte::Gui::ThemeElement elem = Lotte::Gui::ThemeElement::Button;
		if (element_.has_value()) {
			if (!Lotte::Gui::parseThemeElement(*element_, elem)) {
				throw std::runtime_error("GUI.Button: unknown theme element '" + *element_ + "'");
			}
		}
		glm::fvec2 defaultSize(128.0f, 48.0f);
		if (host->theme != nullptr) {
			const Lotte::Gui::ThemeMetrics metrics = host->theme->metrics(elem);
			if (metrics.minimumSize.x > 0.0f) defaultSize.x = metrics.minimumSize.x;
			if (metrics.minimumSize.y > 0.0f) defaultSize.y = metrics.minimumSize.y;
			button_->setThemeElement(host->theme, elem);
		}
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(static_cast<float>(x_), static_cast<float>(y_));
		rect.size = glm::fvec2(
			static_cast<float>(width_.value_or(defaultSize.x)),
			static_cast<float>(height_.value_or(defaultSize.y)));
		gui.setCanvasRect(*button_, rect);
		button_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(enabled_);
		button_->setHidden(hidden_);
		if (tooltip_.has_value()) button_->setToolTip(*tooltip_);
		if (tooltipTitle_.has_value()) button_->setToolTipTitle(*tooltipTitle_);
		if (showTooltipAlways_.has_value()) button_->setShowToolTipAlways(*showTooltipAlways_);
		if (tooltipIcon_.has_value()) {
			button_->setToolTipIcon(
				*tooltipIcon_ == "info" ? Lotte::Gui::ToolTipIcon::Info
				: *tooltipIcon_ == "warning" ? Lotte::Gui::ToolTipIcon::Warning
				: *tooltipIcon_ == "error" ? Lotte::Gui::ToolTipIcon::Error
				: Lotte::Gui::ToolTipIcon::NoIcon);
		}
		clickConn_.add(button_->activated.connect([this]() {
			onClickSignal.emit();
		}));
		if (attach_) gui.addButton(button_);
	}

	void applyTextureAndUv(const Lotte::Gui::GuiTextureBinding& binding,
						   const std::array<Lotte::Gui::TextureCoordDuo, Lotte::Gui::WidgetStateCount>* uv)
	{
		if (!button_) return;
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.Button");
		Sandbox::ButtonStyle style;
		if (colours_.has_value()) {
			style.colours[0] = detail::parseColourOr(colours_->idle, style.colours[0]);
			style.colours[1] = detail::parseColourOr(colours_->hover, style.colours[1]);
			style.colours[2] = detail::parseColourOr(colours_->active, style.colours[2]);
			style.colours[3] = detail::parseColourOr(colours_->disabled, style.colours[3]);
		}
		if (uv != nullptr) style.coordinates = *uv;
		const Sandbox::CanvasRect rect = gui.canvasRect(*button_);
		if (attach_) gui.removeWidget(button_.get());
		clickConn_.disconnectAll();
		button_ = std::make_shared<Sandbox::ScriptButton>(binding, style);
		Lotte::Gui::ThemeElement elem = Lotte::Gui::ThemeElement::Button;
		if (element_.has_value()) Lotte::Gui::parseThemeElement(*element_, elem);
		if (host != nullptr && host->theme != nullptr) button_->setThemeElement(host->theme, elem);
		gui.setCanvasRect(*button_, rect);
		button_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(enabled_);
		button_->setHidden(hidden_);
		if (tooltip_.has_value()) button_->setToolTip(*tooltip_);
		if (tooltipTitle_.has_value()) button_->setToolTipTitle(*tooltipTitle_);
		if (showTooltipAlways_.has_value()) button_->setShowToolTipAlways(*showTooltipAlways_);
		if (tooltipIcon_.has_value()) {
			button_->setToolTipIcon(
				*tooltipIcon_ == "info" ? Lotte::Gui::ToolTipIcon::Info
				: *tooltipIcon_ == "warning" ? Lotte::Gui::ToolTipIcon::Warning
				: *tooltipIcon_ == "error" ? Lotte::Gui::ToolTipIcon::Error
				: Lotte::Gui::ToolTipIcon::NoIcon);
		}
		clickConn_.add(button_->activated.connect([this]() {
			onClickSignal.emit();
		}));
		if (attach_) gui.addButton(button_);
	}

	bool isValid() const noexcept { return static_cast<bool>(button_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return button_.get(); }

	double x() const { return double(requireScene("GUI.Button").canvasRect(*button_).origin.x); }
	void setX(double v) { auto& g = requireScene("GUI.Button"); auto r = g.canvasRect(*button_); r.origin.x = float(v); g.setCanvasRect(*button_, r); }
	double y() const { return double(requireScene("GUI.Button").canvasRect(*button_).origin.y); }
	void setY(double v) { auto& g = requireScene("GUI.Button"); auto r = g.canvasRect(*button_); r.origin.y = float(v); g.setCanvasRect(*button_, r); }
	double width() const { return double(requireScene("GUI.Button").canvasRect(*button_).size.x); }
	void setWidth(double v) { auto& g = requireScene("GUI.Button"); auto r = g.canvasRect(*button_); r.size.x = float(v); g.setCanvasRect(*button_, r); }
	double height() const { return double(requireScene("GUI.Button").canvasRect(*button_).size.y); }
	void setHeight(double v) { auto& g = requireScene("GUI.Button"); auto r = g.canvasRect(*button_); r.size.y = float(v); g.setCanvasRect(*button_, r); }
	bool enabled() const { return button_->getFlag(Lotte::Gui::WidgetStateFlag::Enabled); }
	void setEnabled(bool v) { button_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(v); }
	bool hidden() const { return button_->hidden(); }
	void setHidden(bool v) { button_->setHidden(v); }
	bool hovered() const { return button_->getFlag(Lotte::Gui::WidgetStateFlag::InMouseFocus); }
	bool pressed() const { return button_->pressed(); }
	void remove() { requireScene("GUI.Button.remove").removeWidget(button_.get()); }

private:
	std::shared_ptr<Sandbox::ScriptButton> button_;
	Mh::Scripting::ConnectionBag clickConn_;
	double x_ = 0.0, y_ = 0.0;
	std::optional<double> width_, height_;
	bool enabled_ = true, hidden_ = false, attach_ = true;
	std::optional<std::string> element_, tooltip_, tooltipTitle_, tooltipIcon_;
	std::optional<bool> showTooltipAlways_;
	std::optional<ButtonColours> colours_;
};

// ─── 2. LabelHandle ──────────────────────────────────────────────────────────

class LabelHandle {
public:
	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptText(std::optional<std::string> v) { literal_ = std::move(v); }
	void setOptKey(std::optional<std::string> v) { key_ = std::move(v); }
	void setOptElement(std::optional<std::string> v) { element_ = std::move(v); }
	void setOptRole(std::optional<std::string> v) { role_ = std::move(v); }
	void setOptStyle(std::optional<LabelStyleOverride> v) { style_ = std::move(v); }
	void setOptAlign(std::string v) { align_ = std::move(v); }
	void setOptScale(double v) noexcept { scale_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.Label");
		std::string caption;
		if (key_.has_value() && host->localization != nullptr) {
			caption = std::string(host->localization->text(*key_));
		} else if (literal_.has_value()) {
			caption = *literal_;
		} else if (key_.has_value()) {
			caption = *key_;
		}

		Lotte::Text::TextAttributes attrs;
		if (host->theme != nullptr) {
			attrs = host->theme->textStyle(Lotte::Gui::ThemeTextRole::Label, 0u);
			if (element_.has_value()) {
				Lotte::Gui::ThemeElement elem = Lotte::Gui::ThemeElement::Count;
				if (Lotte::Gui::parseThemeElement(*element_, elem)) {
					if (const auto s = host->theme->elementTextStyle(elem, 0u)) attrs = *s;
				}
			} else if (role_.has_value()) {
				Lotte::Gui::ThemeTextRole role = Lotte::Gui::ThemeTextRole::Count;
				if (Lotte::Gui::parseThemeTextRole(*role_, role)) {
					attrs = host->theme->textStyle(role, 0u);
				}
			}
		}
		if (style_.has_value()) {
			if (style_->face.has_value()) attrs.familyName = *style_->face;
			if (style_->size.has_value()) attrs.size = static_cast<float>(*style_->size);
			if (style_->weight.has_value()) {
				attrs.weight = static_cast<Lotte::Text::FontWeight>(static_cast<unsigned>(*style_->weight));
			}
			if (style_->italic.has_value()) attrs.italic = *style_->italic;
			if (style_->underline.has_value()) attrs.underline = *style_->underline;
			attrs.colour = detail::parseColourOr(style_->colour, attrs.colour);
		}

		Sandbox::LabelAlign align = Sandbox::LabelAlign::Centre;
		if (align_ == "left") align = Sandbox::LabelAlign::Left;
		else if (align_ == "right") align = Sandbox::LabelAlign::Right;
		else if (align_ != "centre" && align_ != "center") {
			throw std::runtime_error("GUI.Label: unknown align '" + align_ + "'");
		}

		label_ = std::make_shared<Sandbox::ScriptLabel>(std::move(caption), attrs);
		label_->setAlign(align);
		label_->setScale(static_cast<float>(scale_));
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(static_cast<float>(x_), static_cast<float>(y_));
		rect.size = glm::fvec2(static_cast<float>(width_), static_cast<float>(height_));
		gui.setCanvasRect(*label_, rect);
		label_->setHidden(hidden_);
		gui.addLabel(label_);
	}

	bool isValid() const noexcept { return static_cast<bool>(label_); }
	std::string text() const { return label_->text(); }
	void setText(std::string v) { keyValue_.clear(); label_->setText(std::move(v)); }
	std::string key() const { return keyValue_; }
	void setKey(std::string v)
	{
		keyValue_ = std::move(v);
		const Sandbox::ScriptHost* host = activeHost();
		label_->setText(host != nullptr && host->localization != nullptr
			? std::string(host->localization->text(keyValue_)) : keyValue_);
	}
	bool hidden() const { return label_->hidden(); }
	void setHidden(bool v) { label_->setHidden(v); }
	void box(double x, double y, double w, double h)
	{
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x), float(y));
		rect.size = glm::fvec2(float(w), float(h));
		requireScene("GUI.Label.box").setCanvasRect(*label_, rect);
	}
	void setRole(std::string name)
	{
		Sandbox::ScriptHost* host = activeHost();
		if (host == nullptr || host->gui == nullptr) throw std::runtime_error("GUI.Label.setRole: graphics is not available");
		Lotte::Gui::ThemeTextRole role = Lotte::Gui::ThemeTextRole::Count;
		if (!Lotte::Gui::parseThemeTextRole(name, role)) throw std::runtime_error("GUI.Label.setRole: unknown role '" + name + "'");
		if (host->theme != nullptr) label_->setAttributes(host->theme->textStyle(role, 0u));
	}
	void remove() { requireScene("GUI.Label.remove").removeLabel(label_.get()); }

private:
	std::shared_ptr<Sandbox::ScriptLabel> label_;
	std::string keyValue_;
	double x_ = 0.0, y_ = 0.0, width_ = 240.0, height_ = 32.0, scale_ = 1.0;
	std::optional<std::string> literal_, key_, element_, role_;
	std::optional<LabelStyleOverride> style_;
	std::string align_ = "centre";
	bool hidden_ = false;
};

// ─── 3. SliderHandle ─────────────────────────────────────────────────────────

class SliderHandle {
public:
	Elv::Util::Signal<float> onChangeSignal;

	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptOrientation(std::string v) { orientation_ = std::move(v); }
	void setOptLook(std::string v) { look_ = std::move(v); }
	void setOptFill(std::string v) { fill_ = std::move(v); }
	void setOptMin(float v) noexcept { min_ = v; }
	void setOptMax(float v) noexcept { max_ = v; }
	void setOptStep(float v) noexcept { step_ = v; }
	void setOptValue(float v) noexcept { value_ = v; }
	void setOptValues(std::optional<std::vector<float>> v) { if (v.has_value()) values_ = std::move(*v); }
	void setOptTickFrequency(float v) noexcept { tickFreq_ = v; }
	void setOptTickStyle(std::string v) { tickStyle_ = std::move(v); }
	void setOptEnabled(bool v) noexcept { enabled_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.Slider");
		Lotte::Gui::SliderOrientation orient = Lotte::Gui::SliderOrientation::Horizontal;
		if (orientation_ == "vertical") orient = Lotte::Gui::SliderOrientation::Vertical;
		else if (orientation_ != "horizontal") throw std::runtime_error("GUI.Slider: unknown orientation '" + orientation_ + "'");
		slider_ = std::make_shared<Lotte::Gui::Slider>(orient);
		if (host->theme != nullptr) slider_->setTheme(host->theme);
		if (look_ == "plain") {
			slider_->setThemeElements(orient == Lotte::Gui::SliderOrientation::Vertical
				? Lotte::Gui::ThemeElement::SliderTrackVerticalPlain : Lotte::Gui::ThemeElement::SliderTrackPlain,
				Lotte::Gui::ThemeElement::SliderThumb);
		} else if (look_ == "wedge") {
			if (orient == Lotte::Gui::SliderOrientation::Vertical) {
				slider_->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackVertical, Lotte::Gui::ThemeElement::SliderThumb);
			} else {
				slider_->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackWedge, Lotte::Gui::ThemeElement::SliderThumb);
				slider_->setThumbBand(0.72f);
			}
		} else if (look_ != "gold") {
			throw std::runtime_error("GUI.Slider: unknown look '" + look_ + "'");
		} else if (orient == Lotte::Gui::SliderOrientation::Vertical) {
			slider_->setThemeElements(Lotte::Gui::ThemeElement::SliderTrackVertical, Lotte::Gui::ThemeElement::SliderThumb);
		}
		if (orient == Lotte::Gui::SliderOrientation::Vertical) slider_->setFillVisible(false);
		if (fill_ == "wedge") slider_->setFillVisible(orient != Lotte::Gui::SliderOrientation::Vertical);
		else if (fill_ != "none") throw std::runtime_error("GUI.Slider: unknown fill '" + fill_ + "'");
		slider_->setRange(min_, max_, step_);
		if (values_.size() >= 2) slider_->setStops(values_);
		slider_->setValue(value_);
		slider_->setTickFrequency(tickFreq_);
		slider_->setTickStyle(detail::parseTickStyle(tickStyle_));
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x_), float(y_));
		rect.size = glm::fvec2(float(width_), float(height_));
		gui.setCanvasRect(*slider_, rect);
		slider_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(enabled_);
		slider_->setHidden(hidden_);
		changeConn_.add(slider_->valueChanged.connect([this](float v) { onChangeSignal.emit(v); }));
		if (attach_) gui.addSlider(slider_);
	}

	bool isValid() const noexcept { return static_cast<bool>(slider_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return slider_.get(); }

	float value() const { return slider_->value(); }
	void setValue(float v) { slider_->setValue(v); }
	float min() const { return slider_->minimum(); }
	float max() const { return slider_->maximum(); }
	std::vector<float> values() const
	{
		const auto& range = slider_->rangeValue();
		std::vector<float> out;
		out.reserve(range.stopCount());
		for (std::size_t i = 0; i < range.stopCount(); ++i) out.push_back(range.stopValue(i));
		return out;
	}
	void setValues(std::vector<float> v) { slider_->setStops(v); }
	bool discrete() const { return slider_->discrete(); }
	double stopCount() const { return double(slider_->stopCount()); }
	float tickFrequency() const { return slider_->tickFrequency(); }
	void setTickFrequency(float v) { slider_->setTickFrequency(v); }
	std::string tickStyle() const { return detail::tickStyleName(slider_->tickStyle()); }
	void setTickStyle(std::string v) { slider_->setTickStyle(detail::parseTickStyle(v)); }
	std::string fill() const { return slider_->fillVisible() ? "wedge" : "none"; }
	void setFill(std::string v)
	{
		if (v == "none") slider_->setFillVisible(false);
		else if (v == "wedge") slider_->setFillVisible(true);
		else throw std::runtime_error("GUI.Slider: unknown fill '" + v + "'");
	}
	bool enabled() const { return slider_->getFlag(Lotte::Gui::WidgetStateFlag::Enabled); }
	void setEnabled(bool v) { slider_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(v); }
	bool hidden() const { return slider_->hidden(); }
	void setHidden(bool v) { slider_->setHidden(v); }
	void remove() { requireScene("GUI.Slider.remove").removeWidget(slider_.get()); }

private:
	std::shared_ptr<Lotte::Gui::Slider> slider_;
	Mh::Scripting::ConnectionBag changeConn_;
	double x_ = 0.0, y_ = 0.0, width_ = 240.0, height_ = 32.0;
	std::string orientation_ = "horizontal", look_ = "gold", fill_ = "none", tickStyle_ = "none";
	float min_ = 0.0f, max_ = 1.0f, step_ = 0.0f, value_ = 0.0f, tickFreq_ = 0.0f;
	std::vector<float> values_;
	bool enabled_ = true, hidden_ = false, attach_ = true;
};

// ─── 4. DialHandle ───────────────────────────────────────────────────────────

class DialHandle {
public:
	Elv::Util::Signal<float> onChangeSignal;

	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptMin(float v) noexcept { min_ = v; }
	void setOptMax(float v) noexcept { max_ = v; }
	void setOptStep(float v) noexcept { step_ = v; }
	void setOptValue(float v) noexcept { value_ = v; }
	void setOptValues(std::optional<std::vector<float>> v) { if (v.has_value()) values_ = std::move(*v); }
	void setOptTicks(std::optional<std::int32_t> v) noexcept { ticks_ = v; }
	void setOptStartAngle(std::optional<double> v) noexcept { startAngle_ = v; }
	void setOptEndAngle(std::optional<double> v) noexcept { endAngle_ = v; }
	void setOptEnabled(bool v) noexcept { enabled_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.Dial");
		dial_ = std::make_shared<Lotte::Gui::Dial>();
		if (host->theme != nullptr) dial_->setTheme(host->theme);
		Lotte::Gui::DialStyle style = dial_->dialStyle();
		constexpr double kPi = 3.14159265358979323846;
		if (startAngle_.has_value()) style.startAngle = static_cast<float>(*startAngle_ * kPi / 180.0);
		if (endAngle_.has_value()) style.endAngle = static_cast<float>(*endAngle_ * kPi / 180.0);
		if (ticks_.has_value()) style.tickCount = std::max(0, *ticks_);
		dial_->setDialStyle(style);
		dial_->setRange(min_, max_, step_);
		if (values_.size() >= 2) dial_->setStops(values_);
		dial_->setValue(value_);
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x_), float(y_));
		rect.size = glm::fvec2(float(width_), float(height_));
		gui.setCanvasRect(*dial_, rect);
		dial_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(enabled_);
		dial_->setHidden(hidden_);
		changeConn_.add(dial_->valueChanged.connect([this](float v) { onChangeSignal.emit(v); }));
		if (attach_) gui.addWidget(dial_);
	}

	bool isValid() const noexcept { return static_cast<bool>(dial_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return dial_.get(); }

	float value() const { return dial_->value(); }
	void setValue(float v) { dial_->setValue(v); }
	float min() const { return dial_->minimum(); }
	float max() const { return dial_->maximum(); }
	std::vector<float> values() const
	{
		const auto& range = dial_->rangeValue();
		std::vector<float> out;
		out.reserve(range.stopCount());
		for (std::size_t i = 0; i < range.stopCount(); ++i) out.push_back(range.stopValue(i));
		return out;
	}
	void setValues(std::vector<float> v) { dial_->setStops(v); }
	bool discrete() const { return dial_->discrete(); }
	double stopCount() const { return double(dial_->stopCount()); }
	std::int32_t ticks() const { return dial_->dialStyle().tickCount; }
	void setTicks(std::int32_t v)
	{
		auto s = dial_->dialStyle();
		s.tickCount = std::max(0, v);
		dial_->setDialStyle(s);
	}
	bool enabled() const { return dial_->getFlag(Lotte::Gui::WidgetStateFlag::Enabled); }
	void setEnabled(bool v) { dial_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(v); }
	bool hidden() const { return dial_->hidden(); }
	void setHidden(bool v) { dial_->setHidden(v); }
	void remove() { requireScene("GUI.Dial.remove").removeWidget(dial_.get()); }

private:
	std::shared_ptr<Lotte::Gui::Dial> dial_;
	Mh::Scripting::ConnectionBag changeConn_;
	double x_ = 0.0, y_ = 0.0, width_ = 120.0, height_ = 120.0;
	float min_ = 0.0f, max_ = 1.0f, step_ = 0.0f, value_ = 0.0f;
	std::vector<float> values_;
	std::optional<std::int32_t> ticks_;
	std::optional<double> startAngle_, endAngle_;
	bool enabled_ = true, hidden_ = false, attach_ = true;
};

// ─── 5. LayoutHandle ─────────────────────────────────────────────────────────

class LayoutHandle {
public:
	void setOptWidth(std::optional<double> v) noexcept { width_ = v; }
	void setOptHeight(std::optional<double> v) noexcept { height_ = v; }
	void setOptUiScale(std::optional<double> v) noexcept { uiScale_ = v; }
	void setOptMinScale(std::optional<double> v) noexcept { minScale_ = v; }
	void setOptMaxScale(std::optional<double> v) noexcept { maxScale_ = v; }
	void setOptMode(std::optional<std::string> v) { mode_ = std::move(v); }

	void finalizeInit()
	{
		Sandbox::GuiScene& gui = requireScene("GUI.Layout");
		Lotte::Gui::ViewportSettings settings;
		if (width_.has_value()) settings.canvas.x = float(*width_);
		if (height_.has_value()) settings.canvas.y = float(*height_);
		if (uiScale_.has_value()) settings.uiScale = float(*uiScale_);
		if (minScale_.has_value()) settings.minimumScale = float(*minScale_);
		if (maxScale_.has_value()) settings.maximumScale = float(*maxScale_);
		if (mode_.has_value()) {
			Lotte::Gui::ScaleMode parsed = Lotte::Gui::ScaleMode::Fit;
			if (!Lotte::Gui::parseScaleMode(*mode_, parsed)) {
				throw std::runtime_error("GUI.Layout: unknown mode '" + *mode_ + "'");
			}
			settings.mode = parsed;
		}
		const auto current = gui.viewport();
		viewport_ = std::make_shared<Lotte::Gui::GuiViewport>(
			settings, current ? current->resolution() : glm::fvec2(1.0f));
		gui.setViewport(viewport_);
	}

	bool isValid() const noexcept { return static_cast<bool>(viewport_); }
	double width() const { return double(viewport_->canvasSize().x); }
	double height() const { return double(viewport_->canvasSize().y); }
	double uiScale() const { return double(viewport_->settings().uiScale); }
	void setUiScale(double v)
	{
		auto s = viewport_->settings();
		s.uiScale = float(v);
		viewport_->setSettings(s);
		requireScene("GUI.Layout").applyViewport();
	}
	double scale() const { return double(viewport_->scale()); }
	double aspect() const { return double(viewport_->aspect()); }
	double visibleWidth() const { return double(viewport_->visibleSize().x); }
	double visibleHeight() const { return double(viewport_->visibleSize().y); }
	std::string mode() const
	{
		const char* n = Lotte::Gui::scaleModeName(viewport_->settings().mode);
		return n != nullptr ? n : "fit";
	}
	Resolution resolution() const
	{
		const glm::fvec2 sz = viewport_->resolution();
		return Resolution { double(sz.x), double(sz.y) };
	}
	double x(double f) const { return f * double(viewport_->canvasSize().x); }
	double y(double f) const { return f * double(viewport_->canvasSize().y); }
	double w(double f) const { return f * double(viewport_->canvasSize().x); }
	double h(double f) const { return f * double(viewport_->canvasSize().y); }

private:
	std::shared_ptr<Lotte::Gui::GuiViewport> viewport_;
	std::optional<double> width_, height_, uiScale_, minScale_, maxScale_;
	std::optional<std::string> mode_;
};

// ─── 6. TextInputHandle ──────────────────────────────────────────────────────

class TextInputHandle {
public:
	Elv::Util::Signal<std::string> onChangeSignal;

	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptMultiline(bool v) noexcept { multiline_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptPlaceholder(std::string v) { placeholder_ = std::move(v); }
	void setOptText(std::string v) { text_ = std::move(v); }
	void setOptFocused(bool v) noexcept { focused_ = v; }
	void setOptInputMode(std::string v) { inputMode_ = std::move(v); }
	void setOptAttach(bool v) noexcept { attach_ = v; }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.TextInput");
		input_ = std::make_shared<Lotte::Gui::TextInput>(multiline_);
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x_), float(y_));
		rect.size = glm::fvec2(float(width_), float(height_));
		gui.setCanvasRect(*input_, rect);
		input_->setHidden(hidden_);
		input_->setPlaceholder(placeholder_);
		input_->setText(text_);
		input_->setFocus(focused_);
		input_->setInputMode(detail::parseInputMode(inputMode_));
		input_->setPainter(gui.textPainter());
		input_->setClipboard([host]() { return host->clipboardText; },
							 [host](std::string_view t) { host->clipboardText = std::string(t); });
		if (host->theme != nullptr) input_->setTheme(host->theme);
		changeConn_.add(input_->textChanged.connect([this](Lotte::Gui::TextInput*, const std::string& t) {
			onChangeSignal.emit(t);
		}));
		if (attach_) gui.addWidget(input_);
	}

	bool isValid() const noexcept { return static_cast<bool>(input_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return input_.get(); }

	std::string text() const { return input_->text(); }
	void setText(std::string v) { input_->setText(std::move(v)); }
	std::string placeholder() const { return input_->placeholder(); }
	void setPlaceholder(std::string v) { input_->setPlaceholder(std::move(v)); }
	std::string inputMode() const { return detail::inputModeName(input_->inputMode()); }
	void setInputMode(std::string v) { input_->setInputMode(detail::parseInputMode(v)); }
	bool focused() const { return input_->hasFocus(); }
	bool hidden() const { return input_->hidden(); }
	void setHidden(bool v) { input_->setHidden(v); }
	void remove() { requireScene("GUI.TextInput.remove").removeWidget(input_.get()); }

private:
	std::shared_ptr<Lotte::Gui::TextInput> input_;
	Mh::Scripting::ConnectionBag changeConn_;
	double x_ = 0.0, y_ = 0.0, width_ = 220.0, height_ = 28.0;
	bool multiline_ = false, hidden_ = false, focused_ = false, attach_ = true;
	std::string placeholder_, text_, inputMode_ = "text";
};

// ─── 7. CheckBoxHandle ───────────────────────────────────────────────────────

class CheckBoxHandle {
public:
	Elv::Util::Signal<bool> onChangeSignal;

	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptText(std::string v) { text_ = std::move(v); }
	void setOptChecked(bool v) noexcept { checked_ = v; }
	void setOptEnabled(bool v) noexcept { enabled_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.CheckBox");
		box_ = std::make_shared<Lotte::Gui::CheckBox>();
		if (host->theme != nullptr) box_->setTheme(host->theme, Lotte::Gui::ThemeElement::CheckBox);
		box_->setCaptionPainter(gui.textPainter());
		box_->setCaptionText(text_);
		box_->setChecked(checked_);
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x_), float(y_));
		rect.size = glm::fvec2(float(width_), float(height_));
		gui.setCanvasRect(*box_, rect);
		box_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(enabled_);
		box_->setHidden(hidden_);
		changeConn_.add(box_->toggled.connect([this](Lotte::Gui::AbstractButton*, bool c) {
			onChangeSignal.emit(c);
		}));
		if (attach_) gui.addWidget(box_);
	}

	bool isValid() const noexcept { return static_cast<bool>(box_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return box_.get(); }

	bool checked() const { return box_->isChecked(); }
	void setChecked(bool v) { box_->setChecked(v); }
	std::string text() const { return box_->captionText(); }
	void setText(std::string v) { box_->setCaptionText(std::move(v)); }
	bool enabled() const { return box_->getFlag(Lotte::Gui::WidgetStateFlag::Enabled); }
	void setEnabled(bool v) { box_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(v); }
	bool hidden() const { return box_->hidden(); }
	void setHidden(bool v) { box_->setHidden(v); }
	void remove() { requireScene("GUI.CheckBox.remove").removeWidget(box_.get()); }

private:
	std::shared_ptr<Lotte::Gui::CheckBox> box_;
	Mh::Scripting::ConnectionBag changeConn_;
	double x_ = 0.0, y_ = 0.0, width_ = 220.0, height_ = 32.0;
	std::string text_;
	bool checked_ = false, enabled_ = true, hidden_ = false, attach_ = true;
};

// ─── 8. ComboBoxHandle ───────────────────────────────────────────────────────

class ComboBoxHandle {
public:
	Elv::Util::Signal<std::int32_t> onChangeSignal;

	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(std::optional<double> v) noexcept { height_ = v; }
	void setOptItems(std::optional<std::vector<std::string>> v) { if (v.has_value()) items_ = std::move(*v); }
	void setOptSelected(std::int32_t v) noexcept { selected_ = v; }
	void setOptEnabled(bool v) noexcept { enabled_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.ComboBox");
		combo_ = std::make_shared<Lotte::Gui::ComboBox>(std::move(items_), selected_);
		combo_->setTextPainter(gui.textPainter());
		combo_->setPopupHost(&gui.popups());
		if (host->theme != nullptr) combo_->setTheme(host->theme);
		const Lotte::Gui::ComboBoxStyle& style = combo_->comboBoxStyle();
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x_), float(y_));
		rect.size = glm::fvec2(float(width_), float(height_.value_or(style.headerHeight)));
		gui.setCanvasRect(*combo_, rect);
		combo_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(enabled_);
		combo_->setHidden(hidden_);
		changeConn_.add(combo_->currentChanged.connect([this](Lotte::Gui::ComboBox*, int idx) {
			onChangeSignal.emit(static_cast<std::int32_t>(idx));
		}));
		if (attach_) gui.addWidget(combo_);
	}

	bool isValid() const noexcept { return static_cast<bool>(combo_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return combo_.get(); }

	std::int32_t index() const { return combo_->currentIndex(); }
	void setIndex(std::int32_t v) { combo_->setCurrentIndex(v); }
	std::string text() const { return combo_->currentText(); }
	std::vector<std::string> items() const { return combo_->items(); }
	bool open() const { return combo_->isOpen(); }
	bool enabled() const { return combo_->getFlag(Lotte::Gui::WidgetStateFlag::Enabled); }
	void setEnabled(bool v) { combo_->setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(v); }
	bool hidden() const { return combo_->hidden(); }
	void setHidden(bool v) { combo_->setHidden(v); }
	void remove() { requireScene("GUI.ComboBox.remove").removeWidget(combo_.get()); }

private:
	std::shared_ptr<Lotte::Gui::ComboBox> combo_;
	Mh::Scripting::ConnectionBag changeConn_;
	double x_ = 0.0, y_ = 0.0, width_ = 220.0;
	std::optional<double> height_;
	std::vector<std::string> items_;
	std::int32_t selected_ = -1;
	bool enabled_ = true, hidden_ = false, attach_ = true;
};

// ─── 9. MenuBarHandle ────────────────────────────────────────────────────────

class MenuBarHandle {
public:
	Elv::Util::Signal<std::string> onCommandSignal;

	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptTitleWidth(double v) noexcept { titleWidth_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }
	void setOptFullWidth(bool v) noexcept { fullWidth_ = v; }
	void setOptMenus(std::optional<std::vector<MenuDef>> v) { if (v.has_value()) menus_ = std::move(*v); }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.MenuBar");
		bar_ = std::make_shared<Lotte::Gui::MenuBar>();
		Lotte::Gui::MenuBarStyle style;
		style.titleWidth = float(titleWidth_);
		style.barHeight = float(height_);
		bar_->setMenuBarStyle(style);
		bar_->setTextPainter(gui.textPainter());
		bar_->setPopupHost(&gui.popups());
		if (host->theme != nullptr) bar_->setTheme(host->theme);

		for (const auto& md : menus_) {
			const std::string fallback = md.key.value_or(std::string());
			const std::string title = md.title.value_or(fallback);
			if (md.items.has_value()) {
				auto built = buildMenuItems(*md.items);
				bar_->addMenu(title, built);
			}
		}

		if (fullWidth_) {
			Lotte::Gui::HudPlacement hud;
			hud.anchor = Lotte::Gui::ViewportAnchor::TopStretch;
			hud.size = glm::fvec2(0.0f, float(height_));
			hud.scaleWithViewport = true;
			hud.respectSafeArea = false;
			gui.setHudPlacement(*bar_, hud);
		} else {
			Sandbox::CanvasRect rect;
			rect.origin = glm::fvec2(float(x_), float(y_));
			rect.size = glm::fvec2(float(width_), float(height_));
			gui.setCanvasRect(*bar_, rect);
		}
		bar_->setHidden(hidden_);
		if (attach_) gui.addWidget(bar_);
	}

	bool isValid() const noexcept { return static_cast<bool>(bar_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return bar_.get(); }

	bool open() const { return bar_->openIndex() >= 0; }
	std::int32_t index() const { return bar_->openIndex(); }
	std::int32_t menuCount() const { return static_cast<std::int32_t>(bar_->menuCount()); }
	bool hidden() const { return bar_->hidden(); }
	void setHidden(bool v) { if (v) bar_->closeMenu(); bar_->setHidden(v); }
	void openMenu(std::int32_t idx) { bar_->openMenu(idx); }
	void closeMenu() { bar_->closeMenu(); }
	void remove() { bar_->closeMenu(); requireScene("GUI.MenuBar.remove").removeWidget(bar_.get()); }

private:
	std::shared_ptr<Lotte::Gui::Menu> buildSubMenu(const std::vector<MenuSubItemDef>& defs)
	{
		auto menu = std::make_shared<Lotte::Gui::Menu>();
		auto commands = std::make_shared<std::vector<std::string>>();
		std::vector<Lotte::Gui::MenuItem> items;
		items.reserve(defs.size());
		commands->reserve(defs.size());
		for (const auto& d : defs) {
			if (d.separator) {
				items.push_back(Lotte::Gui::MenuItem::makeSeparator());
				commands->emplace_back();
				continue;
			}
			Lotte::Gui::MenuItem item;
			item.text = d.text.value_or(d.key.value_or(std::string()));
			item.enabled = d.enabled;
			items.push_back(std::move(item));
			commands->push_back(d.command.value_or(std::string()));
		}
		menu->setItems(std::move(items));
		menuConns_.add(menu->triggered.connect([this, commands](Lotte::Gui::Menu*, int idx) {
			if (idx >= 0 && std::size_t(idx) < commands->size()) {
				onCommandSignal.emit((*commands)[std::size_t(idx)]);
			}
		}));
		return menu;
	}

	std::shared_ptr<Lotte::Gui::Menu> buildMenuItems(const std::vector<MenuItemDef>& defs)
	{
		auto menu = std::make_shared<Lotte::Gui::Menu>();
		auto commands = std::make_shared<std::vector<std::string>>();
		std::vector<Lotte::Gui::MenuItem> items;
		items.reserve(defs.size());
		commands->reserve(defs.size());
		for (const auto& d : defs) {
			if (d.separator) {
				items.push_back(Lotte::Gui::MenuItem::makeSeparator());
				commands->emplace_back();
				continue;
			}
			Lotte::Gui::MenuItem item;
			item.text = d.text.value_or(d.key.value_or(std::string()));
			item.enabled = d.enabled;
			if (d.items.has_value()) item.submenu = buildSubMenu(*d.items);
			items.push_back(std::move(item));
			commands->push_back(d.command.value_or(std::string()));
		}
		menu->setItems(std::move(items));
		menuConns_.add(menu->triggered.connect([this, commands](Lotte::Gui::Menu*, int idx) {
			if (idx >= 0 && std::size_t(idx) < commands->size()) {
				onCommandSignal.emit((*commands)[std::size_t(idx)]);
			}
		}));
		return menu;
	}

	std::shared_ptr<Lotte::Gui::MenuBar> bar_;
	Mh::Scripting::ConnectionBag menuConns_;
	double x_ = 0.0, y_ = 0.0, width_ = 800.0, height_ = 30.0, titleWidth_ = 0.0;
	bool hidden_ = false, attach_ = true, fullWidth_ = false;
	std::vector<MenuDef> menus_;
};

// ─── 10. SplitterHandle ──────────────────────────────────────────────────────

class SplitterHandle {
public:
	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptOrientation(std::string v) { orientation_ = std::move(v); }
	void setOptThickness(std::optional<double> v) noexcept { thickness_ = v; }
	void setOptMinSize(std::optional<double> v) noexcept { minSize_ = v; }
	void setOptMinExtra(std::optional<double> v) noexcept { minExtra_ = v; }
	void setOptRatio(std::optional<double> v) noexcept { ratio_ = v; }
	void setOptPosition(std::optional<double> v) noexcept { position_ = v; }
	void setOptTabStop(bool v) noexcept { tabStop_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }
	void setOptFirst(std::optional<PaneOptions> v) { first_ = std::move(v); }
	void setOptSecond(std::optional<PaneOptions> v) { second_ = std::move(v); }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.Splitter");
		splitter_ = std::make_shared<Lotte::Gui::Splitter>();
		Lotte::Gui::SplitterStyle style;
		if (thickness_.has_value()) style.dividerThickness = float(*thickness_);
		if (minSize_.has_value()) style.minSize = float(*minSize_);
		if (minExtra_.has_value()) style.minExtra = float(*minExtra_);
		splitter_->setSplitterStyle(style);
		splitter_->setOrientation(orientation_ == "horizontal"
			? Lotte::Gui::SplitOrientation::Horizontal : Lotte::Gui::SplitOrientation::Vertical);
		splitter_->setTabStop(tabStop_);
		if (host->theme != nullptr) splitter_->setTheme(host->theme);
		std::shared_ptr<Lotte::Gui::Label> p1, p2;
		if (first_.has_value()) p1 = makePane(*first_, gui, host);
		if (second_.has_value()) p2 = makePane(*second_, gui, host);
		splitter_->setPanes(p1, p2);
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x_), float(y_));
		rect.size = glm::fvec2(float(width_), float(height_));
		gui.setCanvasRect(*splitter_, rect);
		splitter_->setHidden(hidden_);
		if (attach_) gui.addWidget(splitter_);
		if (ratio_.has_value()) splitter_->setSplitRatio(float(*ratio_));
		else if (position_.has_value()) splitter_->setSplitPosition(float(*position_));
	}

	bool isValid() const noexcept { return static_cast<bool>(splitter_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return splitter_.get(); }

	double ratio() const { return double(splitter_->splitRatio()); }
	void setRatio(double v) { splitter_->setSplitRatio(float(v)); }
	double position() const { return double(splitter_->splitPosition()); }
	void setPosition(double v) { splitter_->setSplitPosition(float(v)); }
	bool hidden() const { return splitter_->hidden(); }
	void setHidden(bool v) { splitter_->setHidden(v); }
	void remove() { requireScene("GUI.Splitter.remove").removeWidget(splitter_.get()); }

private:
	static std::shared_ptr<Lotte::Gui::Label> makePane(
		const PaneOptions& def, Sandbox::GuiScene& gui, Sandbox::ScriptHost* host)
	{
		auto label = std::make_shared<Lotte::Gui::Label>();
		label->setContent(Lotte::Gui::LabelContent::Text);
		label->setText(def.text.value_or(def.key.value_or(std::string())));
		const std::string align = def.align.value_or("centre");
		label->setAlign(align == "left" ? Lotte::Gui::LabelAlign::Left
			: align == "right" ? Lotte::Gui::LabelAlign::Right
			: Lotte::Gui::LabelAlign::Centre);
		label->setPainter(gui.textPainter());
		label->setTextMeasurer(gui.textMeasurer());
		if (host->theme != nullptr) {
			const auto enabled = static_cast<Lotte::Gui::WidgetState>(Lotte::Gui::WidgetStateFlag::Enabled);
			label->setAttributes(host->theme->textStyle(Lotte::Gui::ThemeTextRole::Label, enabled));
		}
		return label;
	}

	std::shared_ptr<Lotte::Gui::Splitter> splitter_;
	double x_ = 0.0, y_ = 0.0, width_ = 400.0, height_ = 200.0;
	std::string orientation_ = "vertical";
	std::optional<double> thickness_, minSize_, minExtra_, ratio_, position_;
	bool tabStop_ = true, hidden_ = false, attach_ = true;
	std::optional<PaneOptions> first_, second_;
};

// ─── 11. Models (`ItemModel`, `ListModel`, `TableModel`) & `ListBox` ─────────

namespace models {

using Lotte::Gui::AbstractItemModel;
using Lotte::Gui::AbstractListModel;
using Lotte::Gui::AbstractTableModel;
using Lotte::Gui::ItemData;
using Lotte::Gui::ItemFlag;
using Lotte::Gui::ItemFlags;
using Lotte::Gui::ItemIndex;
using Lotte::Gui::ItemOrientation;
using Lotte::Gui::ItemRole;

inline bool readColour(JSContext* cx, JSValueConst array, glm::fvec4& out)
{
	double values[4] = { 0.0, 0.0, 0.0, 0.0 };
	if (!detail::readNumberArray4(cx, array, values)) return false;
	out = glm::fvec4(float(values[0]), float(values[1]), float(values[2]), float(values[3]));
	return true;
}

inline ItemData itemDataFromValue(JSContext* cx, JSValueConst value)
{
	if (JS_IsString(value)) return ItemData(valueToUtf8(cx, value));
	if (JS_IsNumber(value)) {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, value) >= 0) return ItemData(d);
		(void)JS_GetException(cx);
		return {};
	}
	if (JS_IsBool(value)) return ItemData(JS_ToBool(cx, value) != 0);
	if (!JS_IsObject(value)) return {};
	glm::fvec4 colour;
	if (readColour(cx, value, colour)) return ItemData(colour);
	JSValue field = JS_GetPropertyStr(cx, value, "colour");
	if (!JS_IsException(field) && JS_IsObject(field) && readColour(cx, field, colour)) {
		JS_FreeValue(cx, field);
		return ItemData(colour);
	}
	if (JS_IsException(field)) (void)JS_GetException(cx);
	JS_FreeValue(cx, field);
	field = JS_GetPropertyStr(cx, value, "checkState");
	if (!JS_IsException(field) && JS_IsNumber(field)) {
		std::int32_t state = 0;
		if (JS_ToInt32(cx, &state, field) >= 0) {
			JS_FreeValue(cx, field);
			return ItemData(static_cast<Lotte::Gui::CheckState>(state));
		}
		(void)JS_GetException(cx);
	} else if (JS_IsException(field)) (void)JS_GetException(cx);
	JS_FreeValue(cx, field);
	field = JS_GetPropertyStr(cx, value, "text");
	if (!JS_IsException(field) && JS_IsString(field)) {
		std::string text = valueToUtf8(cx, field);
		JS_FreeValue(cx, field);
		return ItemData(std::move(text));
	}
	if (JS_IsException(field)) (void)JS_GetException(cx);
	JS_FreeValue(cx, field);
	return {};
}

inline JSValue itemDataToValue(JSContext* cx, const ItemData& data)
{
	if (data.isText()) return JS_NewStringLen(cx, data.text().data(), data.text().size());
	if (data.isColour()) {
		const glm::fvec4 c = data.colour();
		JSValue arr = JS_NewArray(cx);
		for (std::uint32_t i = 0; i < 4; ++i) JS_SetPropertyUint32(cx, arr, i, JS_NewFloat64(cx, double(c[int(i)])));
		return arr;
	}
	if (data.isNumeric()) return JS_NewFloat64(cx, data.number());
	return JS_UNDEFINED;
}

inline const char* roleName(ItemRole role)
{
	switch (role) {
	case ItemRole::Display: return "display";
	case ItemRole::Decoration: return "decoration";
	case ItemRole::Edit: return "edit";
	case ItemRole::ToolTip: return "tooltip";
	case ItemRole::CheckState: return "checkState";
	case ItemRole::TextAlignment: return "textAlignment";
	case ItemRole::Background: return "background";
	case ItemRole::Foreground: return "foreground";
	case ItemRole::SizeHint: return "sizeHint";
	default: return "user";
	}
}

inline ItemFlags flagsFromValue(JSContext* cx, JSValueConst value)
{
	const auto one = [](const std::string& name) -> ItemFlags {
		if (name == "selectable") return ItemFlags(ItemFlag::Selectable);
		if (name == "editable") return ItemFlags(ItemFlag::Editable);
		if (name == "enabled") return ItemFlags(ItemFlag::Enabled);
		if (name == "checkable") return ItemFlags(ItemFlag::Checkable);
		if (name == "dragEnabled") return ItemFlags(ItemFlag::DragEnabled);
		if (name == "dropEnabled") return ItemFlags(ItemFlag::DropEnabled);
		if (name == "userCheckable") return ItemFlags(ItemFlag::UserCheckable);
		return 0;
	};
	if (JS_IsNumber(value)) {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, value) >= 0) return ItemFlags(d);
		(void)JS_GetException(cx);
		return 0;
	}
	if (JS_IsString(value)) return one(valueToUtf8(cx, value));
	if (!JS_IsObject(value) || Mh::Scripting::Qjs::qjsIsArray(cx, value) <= 0) return 0;
	JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
	std::uint32_t length = 0;
	if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
		(void)JS_GetException(cx);
		JS_FreeValue(cx, lenVal);
		return 0;
	}
	JS_FreeValue(cx, lenVal);
	ItemFlags flags = 0;
	for (std::uint32_t i = 0; i < length; ++i) {
		JSValue elem = JS_GetPropertyUint32(cx, value, i);
		if (JS_IsException(elem)) { (void)JS_GetException(cx); continue; }
		if (JS_IsString(elem)) flags |= one(valueToUtf8(cx, elem));
		JS_FreeValue(cx, elem);
	}
	return flags;
}

class JsModelOps {
public:
	JsModelOps(JSContext* cx, JSValueConst implObj) : impl(cx, implObj) {}
	void release() noexcept { impl.release(); }

	int rows() const
	{
		if (!impl.alive()) return 0;
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[1] = { JS_NULL };
			JSValue res = JS_UNDEFINED;
			if (!impl.call("rowCount", 1, argv, &res)) return 0;
			int count = 0;
			if (JS_IsNumber(res)) {
				double d = 0.0;
				if (JS_ToFloat64(cx, &d, res) >= 0) count = std::max(int(d), 0);
				else (void)JS_GetException(cx);
			}
			JS_FreeValue(cx, res);
			return count;
		} catch (const std::exception& e) {
			Sandbox::log("GUI model: rowCount failed: %s", e.what());
			return 0;
		}
	}

	ItemData data(const ItemIndex& index, ItemRole role) const
	{
		if (!impl.alive()) return {};
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[4] = {
				JS_NewInt32(cx, index.row()), JS_NewInt32(cx, index.column()),
				JS_NewInt32(cx, int(role)), JS_NewString(cx, roleName(role))
			};
			JSValue res = JS_UNDEFINED;
			const bool ok = impl.call("data", 4, argv, &res);
			for (auto v : argv) JS_FreeValue(cx, v);
			if (!ok) return {};
			ItemData out = itemDataFromValue(cx, res);
			JS_FreeValue(cx, res);
			return out;
		} catch (const std::exception& e) {
			Sandbox::log("GUI model: data failed: %s", e.what());
			return {};
		}
	}

	bool setData(const ItemIndex& index, const ItemData& value, ItemRole role)
	{
		if (!impl.alive()) return false;
		try {
			JSContext* cx = impl.context();
			JSValue jv = itemDataToValue(cx, value);
			if (JS_IsException(jv)) { (void)JS_GetException(cx); return false; }
			JSValueConst argv[4] = {
				JS_NewInt32(cx, index.row()), JS_NewInt32(cx, index.column()), jv, JS_NewInt32(cx, int(role))
			};
			JSValue res = JS_UNDEFINED;
			const bool called = impl.call("setData", 4, argv, &res);
			for (auto v : argv) JS_FreeValue(cx, v);
			if (!called) return false;
			const bool ok = JS_ToBool(cx, res) > 0;
			JS_FreeValue(cx, res);
			return ok;
		} catch (const std::exception& e) {
			Sandbox::log("GUI model: setData failed: %s", e.what());
			return false;
		}
	}

	ItemFlags flags(const ItemIndex& index) const
	{
		if (!impl.alive()) return 0;
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[2] = { JS_NewInt32(cx, index.row()), JS_NewInt32(cx, index.column()) };
			JSValue res = JS_UNDEFINED;
			const bool called = impl.call("flags", 2, argv, &res);
			for (auto v : argv) JS_FreeValue(cx, v);
			if (!called) return ItemFlags(ItemFlag::Selectable) | ItemFlags(ItemFlag::Enabled);
			ItemFlags out = flagsFromValue(cx, res);
			JS_FreeValue(cx, res);
			return out;
		} catch (const std::exception& e) {
			Sandbox::log("GUI model: flags failed: %s", e.what());
			return 0;
		}
	}

	std::string headerData(int section, ItemOrientation orient, ItemRole role) const
	{
		if (!impl.alive()) return {};
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[3] = {
				JS_NewInt32(cx, section),
				JS_NewString(cx, orient == ItemOrientation::Horizontal ? "horizontal" : "vertical"),
				JS_NewInt32(cx, int(role))
			};
			JSValue res = JS_UNDEFINED;
			const bool called = impl.call("headerData", 3, argv, &res);
			for (auto v : argv) JS_FreeValue(cx, v);
			if (!called) return {};
			std::string out = JS_IsString(res) ? impl.stringOf(res) : std::string();
			JS_FreeValue(cx, res);
			return out;
		} catch (const std::exception& e) {
			Sandbox::log("GUI model: headerData failed: %s", e.what());
			return {};
		}
	}

private:
	mutable JS::Delegate impl;
};

struct ModelControl {
	virtual ~ModelControl() = default;
	virtual void resetNow() = 0;
	virtual void changedNow(int top, int left, int bottom, int right, const std::vector<ItemRole>& roles) = 0;
	virtual void releaseDelegate() noexcept = 0;
};

class JsListModel final : public AbstractListModel, public ModelControl {
public:
	JsListModel(JSContext* cx, JSValueConst impl) : ops(cx, impl) {}
	int rowCount(const ItemIndex&) const override { return ops.rows(); }
	ItemData data(const ItemIndex& idx, ItemRole r) const override { return ops.data(idx, r); }
	bool setData(const ItemIndex& idx, ItemData v, ItemRole r) override { return ops.setData(idx, v, r); }
	ItemFlags flags(const ItemIndex& idx) const override { return ops.flags(idx); }
	std::string headerData(int s, ItemOrientation o, ItemRole r) const override { return ops.headerData(s, o, r); }
	void resetNow() override { modelReset.emit(); }
	void changedNow(int t, int l, int b, int r, const std::vector<ItemRole>& roles) override { dataChanged.emit(createIndex(t, l), createIndex(b, r), roles); }
	void releaseDelegate() noexcept override { ops.release(); }
private:
	mutable JsModelOps ops;
};

class JsTableModel final : public AbstractTableModel, public ModelControl {
public:
	JsTableModel(JSContext* cx, JSValueConst impl, int cols) : AbstractTableModel(cols), ops(cx, impl) {}
	int rowCount(const ItemIndex& p) const override { return p.isValid() ? 0 : ops.rows(); }
	ItemData data(const ItemIndex& idx, ItemRole r) const override { return ops.data(idx, r); }
	bool setData(const ItemIndex& idx, ItemData v, ItemRole r) override { return ops.setData(idx, v, r); }
	ItemFlags flags(const ItemIndex& idx) const override { return ops.flags(idx); }
	std::string headerData(int s, ItemOrientation o, ItemRole r) const override { return ops.headerData(s, o, r); }
	void resetNow() override { modelReset.emit(); }
	void changedNow(int t, int l, int b, int r, const std::vector<ItemRole>& roles) override { dataChanged.emit(createIndex(t, l), createIndex(b, r), roles); }
	void releaseDelegate() noexcept override { ops.release(); }
private:
	mutable JsModelOps ops;
};

class JsItemModel final : public AbstractItemModel, public ModelControl {
public:
	JsItemModel(JSContext* cx, JSValueConst impl, int cols) : ops(cx, impl), cols_(std::max(cols, 0)) {}
	ItemIndex index(int r, int c, const ItemIndex& p) const override { return (p.isValid() || r < 0 || c < 0 || c >= cols_) ? ItemIndex{} : createIndex(r, c); }
	ItemIndex parent(const ItemIndex&) const override { return {}; }
	int rowCount(const ItemIndex& p) const override { return p.isValid() ? 0 : ops.rows(); }
	int columnCount(const ItemIndex& p) const override { return p.isValid() ? 0 : cols_; }
	ItemData data(const ItemIndex& idx, ItemRole r) const override { return ops.data(idx, r); }
	bool setData(const ItemIndex& idx, ItemData v, ItemRole r) override { return ops.setData(idx, v, r); }
	ItemFlags flags(const ItemIndex& idx) const override { return ops.flags(idx); }
	std::string headerData(int s, ItemOrientation o, ItemRole r) const override { return ops.headerData(s, o, r); }
	void resetNow() override { modelReset.emit(); }
	void changedNow(int t, int l, int b, int r, const std::vector<ItemRole>& roles) override { dataChanged.emit(createIndex(t, l), createIndex(b, r), roles); }
	void releaseDelegate() noexcept override { ops.release(); }
private:
	mutable JsModelOps ops;
	int cols_ = 1;
};

} // namespace models

struct ModelHandleBase {
	std::shared_ptr<Lotte::Gui::AbstractItemModel> model;
	std::shared_ptr<models::ModelControl> control;
	std::int32_t columns = 1;

	void setOptColumns(std::int32_t c) noexcept { columns = std::max(c, 0); }
	bool isValid() const noexcept { return static_cast<bool>(model); }
	void reset()
	{
		if (control) control->resetNow();
	}
	void dataChanged(std::int32_t top, std::int32_t left, std::int32_t bottom, std::int32_t right,
					 std::optional<std::vector<std::int32_t>> roles = std::nullopt)
	{
		if (!control) return;
		std::vector<Lotte::Gui::ItemRole> typedRoles;
		if (roles.has_value()) {
			typedRoles.reserve(roles->size());
			for (std::int32_t r : *roles) typedRoles.push_back(static_cast<Lotte::Gui::ItemRole>(r));
		}
		control->changedNow(top, left, bottom, right, typedRoles);
	}
};

class ItemModelHandle : public ModelHandleBase {};
class ListModelHandle : public ModelHandleBase {};
class TableModelHandle : public ModelHandleBase {};

inline std::shared_ptr<Lotte::Gui::AbstractItemModel> modelFromJsValue(JSValueConst val)
{
	if (!JS_IsObject(val)) return nullptr;
	const JSClassID cid = JS_GetClassID(val);
	if (!modelClassIds().contains(cid)) return nullptr;
	using BaseHolder = Mh::Scripting::Qjs::NativeHolder<ItemModelHandle, Mh::Scripting::Qjs::NativeOwnership::Unique>;
	// Safe because ItemModelHandle/ListModelHandle/TableModelHandle share identical layout with ModelHandleBase.
	auto* raw = static_cast<BaseHolder*>(JS_GetOpaque(val, cid));
	if (raw == nullptr || raw->isDisposed()) return nullptr;
	return raw->raw()->model;
}

class ListBoxHandle {
public:
	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }
	void setOptOverflow(std::string v) { overflow_ = std::move(v); }
	void setOptSelected(std::optional<std::int32_t> v) noexcept { selected_ = v; }

	void finalizeInit()
	{
		Sandbox::ScriptHost* host = activeHost();
		Sandbox::GuiScene& gui = requireScene("GUI.ListBox");
		listBox_ = std::make_shared<Lotte::Gui::ListBox>();
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x_), float(y_));
		rect.size = glm::fvec2(float(width_), float(height_));
		gui.setCanvasRect(*listBox_, rect);
		listBox_->setHidden(hidden_);
		setOverflow(overflow_);
		if (host->theme != nullptr) listBox_->setTheme(host->theme);
		if (selected_.has_value()) listBox_->setCurrentIndex(*selected_, false);
		if (attach_) gui.addWidget(listBox_);
	}

	void setModel(std::shared_ptr<Lotte::Gui::AbstractItemModel> m)
	{
		if (listBox_) listBox_->setModel(std::move(m));
	}

	bool isValid() const noexcept { return static_cast<bool>(listBox_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return listBox_.get(); }
	std::int32_t index() const { return listBox_->currentIndex(); }
	bool hidden() const { return listBox_->hidden(); }
	void setHidden(bool v) { listBox_->setHidden(v); }
	std::string overflow() const { return detail::overflowName(listBox_->overflowPolicy()); }
	void setOverflow(std::string policy)
	{
		listBox_->setOverflowPolicy(
			policy == "truncate" ? Lotte::Gui::ListOverflow::Truncate
			: policy == "expand" ? Lotte::Gui::ListOverflow::Expand
			: Lotte::Gui::ListOverflow::Scroll);
	}
	void remove() { requireScene("GUI.ListBox.remove").removeWidget(listBox_.get()); }

private:
	std::shared_ptr<Lotte::Gui::ListBox> listBox_;
	double x_ = 0.0, y_ = 0.0, width_ = 220.0, height_ = 160.0;
	bool hidden_ = false, attach_ = true;
	std::string overflow_ = "scroll";
	std::optional<std::int32_t> selected_;
};

// ─── 12. CompositeWidgetHandle (`GUI.Widget`) ────────────────────────────────

class JsCompositeWidget final : public Lotte::Gui::Widget {
public:
	JsCompositeWidget(JSContext* cx, JSValueConst options) : impl_(cx, options)
	{
		setFlag(true, Lotte::Gui::WidgetStateFlag::Enabled);
		refreshChildren(cx);
	}
	void releaseDelegate() noexcept { impl_.release(); }

	void refreshChildren(JSContext* cx)
	{
		for (Lotte::Gui::Widget* prev : childWidgets_) {
			if (prev != nullptr && prev->parent() == this) prev->setParent(nullptr);
		}
		childWidgets_.clear();
		if (!impl_.alive()) return;
		JSValue value = JS_UNDEFINED;
		if (!impl_.get("children", &value) || !JS_IsObject(value)
			|| Mh::Scripting::Qjs::qjsIsArray(cx, value) <= 0) {
			JS_FreeValue(cx, value);
			return;
		}
		JSValue lenVal = JS_GetPropertyStr(cx, value, "length");
		std::uint32_t len = 0;
		if (!JS_IsException(lenVal) && JS_ToUint32(cx, &len, lenVal) >= 0) {
			for (std::uint32_t i = 0; i < len; ++i) {
				JSValue elem = JS_GetPropertyUint32(cx, value, i);
				if (JS_IsException(elem)) { (void)JS_GetException(cx); continue; }
				if (Lotte::Gui::Widget* w = widgetFromJsValue(cx, elem)) {
					w->setParent(this);
					childWidgets_.push_back(w);
				}
				JS_FreeValue(cx, elem);
			}
		} else (void)JS_GetException(cx);
		JS_FreeValue(cx, lenVal);
		JS_FreeValue(cx, value);
	}

	void setChildren(JSContext* cx, JSValueConst value)
	{
		if (!impl_.alive()) return;
		impl_.set("children", JS_DupValue(cx, value));
		refreshChildren(cx);
		if (auto* host = activeHost(); host != nullptr && host->gui != nullptr) {
			host->gui->refreshWidgetServices(*this);
		}
	}

	JSValue childrenValue(JSContext*)
	{
		JSValue val = JS_UNDEFINED;
		if (!impl_.alive() || !impl_.get("children", &val)) { JS_FreeValue(impl_.context(), val); return JS_UNDEFINED; }
		return val;
	}

	bool removeChild(JSContext* cx, JSValueConst child)
	{
		if (!impl_.alive() || !JS_IsObject(child)) return false;
		JSValue current = JS_UNDEFINED;
		if (!impl_.get("children", &current) || !JS_IsObject(current)
			|| Mh::Scripting::Qjs::qjsIsArray(cx, current) <= 0) {
			JS_FreeValue(cx, current);
			return false;
		}
		JSValue lenVal = JS_GetPropertyStr(cx, current, "length");
		std::uint32_t len = 0;
		if (JS_IsException(lenVal) || JS_ToUint32(cx, &len, lenVal) < 0) {
			(void)JS_GetException(cx);
			JS_FreeValue(cx, lenVal);
			JS_FreeValue(cx, current);
			return false;
		}
		JS_FreeValue(cx, lenVal);
		JSValue kept = JS_NewArray(cx);
		std::uint32_t k = 0;
		bool removed = false;
		void* target = JS_VALUE_GET_PTR(child);
		for (std::uint32_t i = 0; i < len; ++i) {
			JSValue elem = JS_GetPropertyUint32(cx, current, i);
			if (JS_IsException(elem)) { (void)JS_GetException(cx); continue; }
			if (JS_IsObject(elem) && JS_VALUE_GET_PTR(elem) == target) {
				removed = true;
				JS_FreeValue(cx, elem);
				continue;
			}
			JS_SetPropertyUint32(cx, kept, k++, elem);
		}
		JS_FreeValue(cx, current);
		if (removed) setChildren(cx, kept);
		JS_FreeValue(cx, kept);
		return removed;
	}

	void setClickHandler(JSContext* cx, JSValueConst val) { if (impl_.alive()) impl_.set("onClick", JS_DupValue(cx, val)); }
	JSValue clickHandler(JSContext* cx)
	{
		JSValue val = JS_UNDEFINED;
		if (!impl_.alive() || !impl_.get("onClick", &val)) { JS_FreeValue(cx, val); return JS_UNDEFINED; }
		return val;
	}

	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state, std::uint8_t clicks) override
	{
		const glm::fvec2 pos = topLeft() + offset;
		for (auto it = childWidgets_.rbegin(); it != childWidgets_.rend(); ++it) {
			Lotte::Gui::Widget* child = *it;
			if (child == nullptr || child->hidden() || !child->contains(pos)) continue;
			child->onClick(pos - child->topLeft(), button, state, clicks);
			return true;
		}
		if (!impl_.alive()) return false;
		try {
			JSContext* cx = impl_.context();
			JSValueConst argv[5] = {
				JS_NewFloat64(cx, double(offset.x)), JS_NewFloat64(cx, double(offset.y)),
				JS_NewFloat64(cx, double(button)), JS_NewFloat64(cx, double(state)), JS_NewFloat64(cx, double(clicks))
			};
			JSValue res = JS_UNDEFINED;
			const bool called = impl_.call("onClick", 5, argv, &res);
			for (auto v : argv) JS_FreeValue(cx, v);
			if (!called) return false;
			const bool ok = JS_ToBool(cx, res) > 0;
			JS_FreeValue(cx, res);
			return ok;
		} catch (const std::exception& e) {
			Sandbox::log("GUI.Widget: onClick failed: %s", e.what());
			return false;
		}
	}

	void render(Lotte::Gui::GuiRenderer&) override {}
	Lotte::Gui::Widget* focusTargetAt(const glm::fvec2& offset) override
	{
		const glm::fvec2 pos = topLeft() + offset;
		for (auto it = childWidgets_.rbegin(); it != childWidgets_.rend(); ++it) {
			Lotte::Gui::Widget* child = *it;
			if (child == nullptr || child->hidden() || !child->contains(pos)) continue;
			if (auto* t = child->focusTargetAt(pos - child->topLeft())) return t;
		}
		return selectable() ? this : nullptr;
	}
	void timedUpdate(float) override {}
	void iterateOverChildren(const ChildIterator& it) override
	{
		for (auto* c : childWidgets_) if (c != nullptr) it(*c);
	}
	void iterateOverChildren(const ConstChildIterator& it) const override
	{
		for (const auto* c : childWidgets_) if (c != nullptr) it(*c);
	}

private:
	JS::Delegate impl_;
	std::vector<Lotte::Gui::Widget*> childWidgets_;
};

class CompositeWidgetHandle {
public:
	void setOptX(double v) noexcept { x_ = v; }
	void setOptY(double v) noexcept { y_ = v; }
	void setOptWidth(double v) noexcept { width_ = v; }
	void setOptHeight(double v) noexcept { height_ = v; }
	void setOptHidden(bool v) noexcept { hidden_ = v; }
	void setOptTabStop(bool v) noexcept { tabStop_ = v; }
	void setOptAttach(bool v) noexcept { attach_ = v; }

	void attachComposite(std::shared_ptr<JsCompositeWidget> w)
	{
		Sandbox::GuiScene& gui = requireScene("GUI.Widget");
		widget_ = std::move(w);
		Sandbox::CanvasRect rect;
		rect.origin = glm::fvec2(float(x_), float(y_));
		rect.size = glm::fvec2(float(width_), float(height_));
		gui.setCanvasRect(*widget_, rect);
		widget_->setHidden(hidden_);
		widget_->setTabStop(tabStop_);
		if (attach_) gui.addWidget(widget_);
	}

	bool isValid() const noexcept { return static_cast<bool>(widget_); }
	Lotte::Gui::Widget* widgetPtr() const noexcept { return widget_.get(); }
	JsCompositeWidget* composite() const noexcept { return widget_.get(); }
	bool hidden() const { return widget_->hidden(); }
	void setHidden(bool v) { widget_->setHidden(v); }
	void remove() { requireScene("GUI.Widget.remove").removeWidget(widget_.get()); }

private:
	std::shared_ptr<JsCompositeWidget> widget_;
	double x_ = 0.0, y_ = 0.0, width_ = 0.0, height_ = 0.0;
	bool hidden_ = false, tabStop_ = false, attach_ = true;
};

// ─── Module constants (`ItemRole`, `ItemFlag`) ───────────────────────────────

inline void exportConstants(JSContext* cx, JSValueConst moduleObj)
{
	JSValue roles = JS_NewObjectProto(cx, JS_NULL);
	JS_DefinePropertyValueStr(cx, roles, "Display", JS_NewInt32(cx, 0), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "Decoration", JS_NewInt32(cx, 1), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "Edit", JS_NewInt32(cx, 2), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "ToolTip", JS_NewInt32(cx, 3), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "CheckState", JS_NewInt32(cx, 4), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "TextAlignment", JS_NewInt32(cx, 5), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "Background", JS_NewInt32(cx, 6), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "Foreground", JS_NewInt32(cx, 7), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "SizeHint", JS_NewInt32(cx, 8), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, roles, "User", JS_NewInt32(cx, 256), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, moduleObj, "ItemRole", roles, JS_PROP_ENUMERABLE);

	JSValue flags = JS_NewObjectProto(cx, JS_NULL);
	JS_DefinePropertyValueStr(cx, flags, "NoFlags", JS_NewInt32(cx, 0), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, flags, "Selectable", JS_NewInt32(cx, 1), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, flags, "Editable", JS_NewInt32(cx, 2), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, flags, "Enabled", JS_NewInt32(cx, 4), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, flags, "Checkable", JS_NewInt32(cx, 8), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, flags, "DragEnabled", JS_NewInt32(cx, 16), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, flags, "DropEnabled", JS_NewInt32(cx, 32), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, flags, "UserCheckable", JS_NewInt32(cx, 64), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, moduleObj, "ItemFlag", flags, JS_PROP_ENUMERABLE);
}

// ─── Reusable widget-registry hook helper ────────────────────────────────────

template <typename HandleT>
struct WidgetClassHook {
	static void onRegistered(JSContext*, JSClassID classId)
	{
		registerWidgetClass(classId, [](JSContext*, JSValueConst val) -> Lotte::Gui::Widget* {
			using Holder = Mh::Scripting::Qjs::NativeHolder<HandleT, Mh::Scripting::Qjs::NativeOwnership::Unique>;
			auto* h = static_cast<Holder*>(JS_GetOpaque(val, JS_GetClassID(val)));
			if (h == nullptr || h->isDisposed()) return nullptr;
			return h->raw()->widgetPtr();
		});
	}
};

} // namespace Sandbox::JsGui

// ─── QjsClassHooks specializations ───────────────────────────────────────────

namespace Mh::Scripting::Qjs {

template <>
struct QjsClassHooks<Sandbox::JsGui::ButtonHandle> {
	static void onRegistered(JSContext* cx, JSClassID classId)
	{
		Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::ButtonHandle>::onRegistered(cx, classId);
	}
	template <typename Holder>
	static void onCreated(JSContext* cx, JSValueConst, Holder& holder, int argc, JSValueConst* argv)
	{
		if (argc < 1 || !JS_IsObject(argv[0])) return;
		Lotte::Gui::GuiTextureBinding binding{};
		JSValue texVal = JS_GetPropertyStr(cx, argv[0], "texture");
		if (!JS_IsException(texVal) && JS_IsObject(texVal)) {
			if (auto tex = Sandbox::JsSystem::textureFromJsValue(cx, texVal)) binding = tex->binding();
		} else if (JS_IsException(texVal)) (void)JS_GetException(cx);
		JS_FreeValue(cx, texVal);
		std::array<Lotte::Gui::TextureCoordDuo, Lotte::Gui::WidgetStateCount> uv{};
		bool hasUv = false;
		JSValue uvVal = JS_GetPropertyStr(cx, argv[0], "uv");
		if (!JS_IsException(uvVal) && !JS_IsUndefined(uvVal)) {
			uv = Sandbox::JsGui::detail::readAtlasTable(cx, uvVal);
			hasUv = true;
		} else if (JS_IsException(uvVal)) (void)JS_GetException(cx);
		JS_FreeValue(cx, uvVal);
		if (binding.texture != 0 || hasUv) {
			holder.raw()->applyTextureAndUv(binding, hasUv ? &uv : nullptr);
		}
	}
};

template <> struct QjsClassHooks<Sandbox::JsGui::SliderHandle> : Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::SliderHandle> {};
template <> struct QjsClassHooks<Sandbox::JsGui::DialHandle> : Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::DialHandle> {};
template <> struct QjsClassHooks<Sandbox::JsGui::TextInputHandle> : Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::TextInputHandle> {};
template <> struct QjsClassHooks<Sandbox::JsGui::CheckBoxHandle> : Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::CheckBoxHandle> {};
template <> struct QjsClassHooks<Sandbox::JsGui::ComboBoxHandle> : Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::ComboBoxHandle> {};
template <> struct QjsClassHooks<Sandbox::JsGui::MenuBarHandle> : Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::MenuBarHandle> {};
template <> struct QjsClassHooks<Sandbox::JsGui::SplitterHandle> : Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::SplitterHandle> {};

template <>
struct QjsClassHooks<Sandbox::JsGui::ItemModelHandle> {
	static void onRegistered(JSContext*, JSClassID cid) { Sandbox::JsGui::modelClassIds().insert(cid); }
	template <typename Holder>
	static void onCreated(JSContext* cx, JSValueConst, Holder& holder, int argc, JSValueConst* argv)
	{
		if (argc < 1 || !JS_IsObject(argv[0])) throw std::runtime_error("GUI.ItemModel: expected options object");
		auto concrete = std::make_shared<Sandbox::JsGui::models::JsItemModel>(cx, argv[0], holder.raw()->columns);
		holder.raw()->model = concrete;
		holder.raw()->control = concrete;
		holder.connections().add(Mh::Scripting::AnyScopedConnection([concrete]() { concrete->releaseDelegate(); }));
	}
};

template <>
struct QjsClassHooks<Sandbox::JsGui::ListModelHandle> {
	static void onRegistered(JSContext*, JSClassID cid) { Sandbox::JsGui::modelClassIds().insert(cid); }
	template <typename Holder>
	static void onCreated(JSContext* cx, JSValueConst, Holder& holder, int argc, JSValueConst* argv)
	{
		if (argc < 1 || !JS_IsObject(argv[0])) throw std::runtime_error("GUI.ListModel: expected options object");
		auto concrete = std::make_shared<Sandbox::JsGui::models::JsListModel>(cx, argv[0]);
		holder.raw()->model = concrete;
		holder.raw()->control = concrete;
		holder.connections().add(Mh::Scripting::AnyScopedConnection([concrete]() { concrete->releaseDelegate(); }));
	}
};

template <>
struct QjsClassHooks<Sandbox::JsGui::TableModelHandle> {
	static void onRegistered(JSContext*, JSClassID cid) { Sandbox::JsGui::modelClassIds().insert(cid); }
	template <typename Holder>
	static void onCreated(JSContext* cx, JSValueConst, Holder& holder, int argc, JSValueConst* argv)
	{
		if (argc < 1 || !JS_IsObject(argv[0])) throw std::runtime_error("GUI.TableModel: expected options object");
		auto concrete = std::make_shared<Sandbox::JsGui::models::JsTableModel>(cx, argv[0], holder.raw()->columns);
		holder.raw()->model = concrete;
		holder.raw()->control = concrete;
		holder.connections().add(Mh::Scripting::AnyScopedConnection([concrete]() { concrete->releaseDelegate(); }));
	}
};

template <>
struct QjsClassHooks<Sandbox::JsGui::ListBoxHandle> {
	static void onRegistered(JSContext* cx, JSClassID cid)
	{
		Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::ListBoxHandle>::onRegistered(cx, cid);
	}
	template <typename Holder>
	static void onCreated(JSContext* cx, JSValueConst, Holder& holder, int argc, JSValueConst* argv)
	{
		if (argc < 1 || !JS_IsObject(argv[0])) return;
		JSValue modelVal = JS_GetPropertyStr(cx, argv[0], "model");
		if (!JS_IsException(modelVal) && JS_IsObject(modelVal)) {
			if (auto m = Sandbox::JsGui::modelFromJsValue(modelVal)) holder.raw()->setModel(m);
		} else if (JS_IsException(modelVal)) (void)JS_GetException(cx);
		JS_FreeValue(cx, modelVal);
	}
};

template <>
struct QjsClassHooks<Sandbox::JsGui::CompositeWidgetHandle> {
	static inline JSClassID gWidgetCid = 0;
	static void onRegistered(JSContext* cx, JSClassID cid)
	{
		gWidgetCid = cid;
		Sandbox::JsGui::WidgetClassHook<Sandbox::JsGui::CompositeWidgetHandle>::onRegistered(cx, cid);
	}
	static void onPrototypeCreated(JSContext* cx, JSValueConst proto, JSClassID)
	{
		using Holder = NativeHolder<Sandbox::JsGui::CompositeWidgetHandle, NativeOwnership::Unique>;
		static const JSCFunctionListEntry kExtra[] = {
			JS_CGETSET_DEF("children",
				[](JSContext* c, JSValueConst self) -> JSValue {
					try { return requireHolder<Holder>(c, gWidgetCid, self)->raw()->composite()->childrenValue(c); }
					catch (...) { return translateCurrentException(c); }
				},
				[](JSContext* c, JSValueConst self, JSValueConst v) -> JSValue {
					try { requireHolder<Holder>(c, gWidgetCid, self)->raw()->composite()->setChildren(c, v); return JS_UNDEFINED; }
					catch (...) { return translateCurrentException(c); }
				}),
			JS_CGETSET_DEF("onClick",
				[](JSContext* c, JSValueConst self) -> JSValue {
					try { return requireHolder<Holder>(c, gWidgetCid, self)->raw()->composite()->clickHandler(c); }
					catch (...) { return translateCurrentException(c); }
				},
				[](JSContext* c, JSValueConst self, JSValueConst v) -> JSValue {
					try { requireHolder<Holder>(c, gWidgetCid, self)->raw()->composite()->setClickHandler(c, v); return JS_UNDEFINED; }
					catch (...) { return translateCurrentException(c); }
				}),
			JS_CFUNC_DEF("removeChild", 1,
				[](JSContext* c, JSValueConst self, int argc, JSValueConst* argv) -> JSValue {
					try {
						bool removed = false;
						if (argc >= 1 && JS_IsObject(argv[0])) {
							removed = requireHolder<Holder>(c, gWidgetCid, self)->raw()->composite()->removeChild(c, argv[0]);
						}
						return JS_NewBool(c, removed);
					} catch (...) { return translateCurrentException(c); }
				}),
		};
		JS_SetPropertyFunctionList(cx, proto, kExtra, static_cast<int>(sizeof(kExtra) / sizeof(kExtra[0])));
	}
	template <typename Holder>
	static void onCreated(JSContext* cx, JSValueConst, Holder& holder, int argc, JSValueConst* argv)
	{
		JSValue owned = JS_UNDEFINED;
		JSValueConst opts = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : (owned = JS_NewObjectProto(cx, JS_NULL));
		auto composite = std::make_shared<Sandbox::JsGui::JsCompositeWidget>(cx, opts);
		if (!JS_IsUndefined(owned)) JS_FreeValue(cx, owned);
		holder.raw()->attachComposite(composite);
		holder.connections().add(Mh::Scripting::AnyScopedConnection([composite]() { composite->releaseDelegate(); }));
	}
};

} // namespace Mh::Scripting::Qjs

#endif // SANDBOX_JS_WRAPPERS_GUI_GUIHOST_HPP
