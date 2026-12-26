#include "JsGuiModels.hpp"
#include "GuiWidgetBridge.hpp"
#include <GuiScene.hpp>
#include <Log.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <ScriptHost.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <Scripting/QuickJS/JsDelegate.hpp>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace JS {

namespace {

using Lotte::Gui::AbstractItemModel;
using Lotte::Gui::AbstractListModel;
using Lotte::Gui::AbstractTableModel;
using Lotte::Gui::ItemData;
using Lotte::Gui::ItemFlag;
using Lotte::Gui::ItemFlags;
using Lotte::Gui::ItemIndex;
using Lotte::Gui::ItemOrientation;
using Lotte::Gui::ItemRole;

Sandbox::ScriptHost* gHost = nullptr;
JSClassID gItemModelClassId = 0;
JSClassID gListModelClassId = 0;
JSClassID gTableModelClassId = 0;
JSClassID gListBoxClassId = 0;

bool readColour(JSContext* cx, JSValueConst array, glm::fvec4& out)
{
	if (!JS_IsObject(array) || Mh::Scripting::Qjs::qjsIsArray(cx, array) <= 0) {
		return false;
	}
	JSValue lenVal = JS_GetPropertyStr(cx, array, "length");
	std::uint32_t length = 0;
	if (JS_IsException(lenVal) || JS_ToUint32(cx, &length, lenVal) < 0) {
		(void)JS_GetException(cx);
		JS_FreeValue(cx, lenVal);
		return false;
	}
	JS_FreeValue(cx, lenVal);
	if (length < 4) {
		return false;
	}
	double values[4] = { 0.0, 0.0, 0.0, 0.0 };
	for (std::uint32_t i = 0; i < 4; ++i) {
		JSValue elem = JS_GetPropertyUint32(cx, array, i);
		if (JS_IsException(elem) || !JS_IsNumber(elem) || JS_ToFloat64(cx, &values[i], elem) < 0) {
			(void)JS_GetException(cx);
			JS_FreeValue(cx, elem);
			return false;
		}
		JS_FreeValue(cx, elem);
	}
	out = glm::fvec4(float(values[0]), float(values[1]), float(values[2]), float(values[3]));
	return true;
}

ItemData itemDataFromValue(JSContext* cx, JSValueConst value)
{
	if (JS_IsString(value)) {
		return ItemData(Sandbox::JsGui::valueToUtf8(cx, value));
	}
	if (JS_IsNumber(value)) {
		double d = 0.0;
		if (JS_ToFloat64(cx, &d, value) >= 0) {
			return ItemData(d);
		}
		(void)JS_GetException(cx);
		return {};
	}
	if (JS_IsBool(value)) {
		return ItemData(JS_ToBool(cx, value) != 0);
	}
	if (!JS_IsObject(value)) {
		return {};
	}
	glm::fvec4 colour;
	if (readColour(cx, value, colour)) {
		return ItemData(colour);
	}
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
	} else if (JS_IsException(field)) {
		(void)JS_GetException(cx);
	}
	JS_FreeValue(cx, field);

	field = JS_GetPropertyStr(cx, value, "text");
	if (!JS_IsException(field) && JS_IsString(field)) {
		std::string text = Sandbox::JsGui::valueToUtf8(cx, field);
		JS_FreeValue(cx, field);
		return ItemData(std::move(text));
	}
	if (JS_IsException(field)) (void)JS_GetException(cx);
	JS_FreeValue(cx, field);
	return {};
}

JSValue itemDataToValue(JSContext* cx, const ItemData& data)
{
	if (data.isText()) {
		const std::string& t = data.text();
		return JS_NewStringLen(cx, t.data(), t.size());
	}
	if (data.isColour()) {
		const glm::fvec4 colour = data.colour();
		JSValue arr = JS_NewArray(cx);
		if (JS_IsException(arr)) return JS_EXCEPTION;
		for (std::uint32_t i = 0; i < 4; ++i) {
			JS_SetPropertyUint32(cx, arr, i, JS_NewFloat64(cx, double(colour[int(i)])));
		}
		return arr;
	}
	if (data.isNumeric()) {
		return JS_NewFloat64(cx, data.number());
	}
	return JS_UNDEFINED;
}

const char* roleName(ItemRole role)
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

ItemFlags flagsFromValue(JSContext* cx, JSValueConst value)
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
		if (JS_ToFloat64(cx, &d, value) >= 0) {
			return ItemFlags(d);
		}
		(void)JS_GetException(cx);
		return 0;
	}
	if (JS_IsString(value)) {
		return one(Sandbox::JsGui::valueToUtf8(cx, value));
	}
	if (!JS_IsObject(value) || Mh::Scripting::Qjs::qjsIsArray(cx, value) <= 0) {
		return 0;
	}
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
		if (JS_IsException(elem)) {
			(void)JS_GetException(cx);
			continue;
		}
		if (JS_IsString(elem)) {
			flags |= one(Sandbox::JsGui::valueToUtf8(cx, elem));
		}
		JS_FreeValue(cx, elem);
	}
	return flags;
}

class JsModelOps
{
public:
	JsModelOps(JSContext* cx, JSValueConst implementation) : impl(cx, implementation) {}

	void release() noexcept { impl.release(); }

	int rows() const
	{
		if (!impl.alive()) return 0;
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[1] = { JS_NULL };
			JSValue result = JS_UNDEFINED;
			if (!impl.call("rowCount", 1, argv, &result)) return 0;
			int count = 0;
			if (JS_IsNumber(result)) {
				double d = 0.0;
				if (JS_ToFloat64(cx, &d, result) >= 0) {
					count = std::max(int(d), 0);
				} else {
					(void)JS_GetException(cx);
				}
			}
			JS_FreeValue(cx, result);
			return count;
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: rowCount failed: %s", error.what());
			return 0;
		}
	}

	ItemData data(const ItemIndex& index, ItemRole role) const
	{
		if (!impl.alive()) return {};
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[4] = {
				JS_NewInt32(cx, index.row()),
				JS_NewInt32(cx, index.column()),
				JS_NewInt32(cx, int(role)),
				JS_NewString(cx, roleName(role))
			};
			JSValue result = JS_UNDEFINED;
			const bool called = impl.call("data", 4, argv, &result);
			for (JSValueConst v : argv) JS_FreeValue(cx, v);
			if (!called) return {};
			ItemData out = itemDataFromValue(cx, result);
			JS_FreeValue(cx, result);
			return out;
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: data failed: %s", error.what());
			return {};
		}
	}

	bool setData(const ItemIndex& index, const ItemData& value, ItemRole role)
	{
		if (!impl.alive()) return false;
		try {
			JSContext* cx = impl.context();
			JSValue jsValue = itemDataToValue(cx, value);
			if (JS_IsException(jsValue)) {
				(void)JS_GetException(cx);
				return false;
			}
			JSValueConst argv[4] = {
				JS_NewInt32(cx, index.row()),
				JS_NewInt32(cx, index.column()),
				jsValue,
				JS_NewInt32(cx, int(role))
			};
			JSValue result = JS_UNDEFINED;
			const bool called = impl.call("setData", 4, argv, &result);
			for (JSValueConst v : argv) JS_FreeValue(cx, v);
			if (!called) return false;
			const bool ok = JS_ToBool(cx, result) > 0;
			JS_FreeValue(cx, result);
			return ok;
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: setData failed: %s", error.what());
			return false;
		}
	}

	ItemFlags flags(const ItemIndex& index) const
	{
		if (!impl.alive()) return 0;
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[2] = {
				JS_NewInt32(cx, index.row()),
				JS_NewInt32(cx, index.column())
			};
			JSValue result = JS_UNDEFINED;
			const bool called = impl.call("flags", 2, argv, &result);
			for (JSValueConst v : argv) JS_FreeValue(cx, v);
			if (!called) {
				return ItemFlags(ItemFlag::Selectable) | ItemFlags(ItemFlag::Enabled);
			}
			const ItemFlags out = flagsFromValue(cx, result);
			JS_FreeValue(cx, result);
			return out;
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: flags failed: %s", error.what());
			return 0;
		}
	}

	std::string headerData(int section, ItemOrientation orientation, ItemRole role) const
	{
		if (!impl.alive()) return {};
		try {
			JSContext* cx = impl.context();
			JSValueConst argv[3] = {
				JS_NewInt32(cx, section),
				JS_NewString(cx, orientation == ItemOrientation::Horizontal ? "horizontal" : "vertical"),
				JS_NewInt32(cx, int(role))
			};
			JSValue result = JS_UNDEFINED;
			const bool called = impl.call("headerData", 3, argv, &result);
			for (JSValueConst v : argv) JS_FreeValue(cx, v);
			if (!called) return {};
			std::string out = JS_IsString(result) ? impl.stringOf(result) : std::string();
			JS_FreeValue(cx, result);
			return out;
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: headerData failed: %s", error.what());
			return {};
		}
	}

private:
	mutable Delegate impl;
};

class ModelControl
{
public:
	virtual ~ModelControl() = default;
	virtual void resetNow() = 0;
	virtual void changedNow(int topRow, int leftColumn, int bottomRow, int rightColumn,
							const std::vector<ItemRole>& roles) = 0;
	virtual void releaseDelegate() noexcept = 0;
};

class JsListModel final : public AbstractListModel, public ModelControl
{
public:
	JsListModel(JSContext* cx, JSValueConst implementation) : ops(cx, implementation) {}
	int rowCount(const ItemIndex&) const override { return ops.rows(); }
	ItemData data(const ItemIndex& index, ItemRole role) const override { return ops.data(index, role); }
	bool setData(const ItemIndex& index, ItemData value, ItemRole role) override
	{
		return ops.setData(index, value, role);
	}
	ItemFlags flags(const ItemIndex& index) const override { return ops.flags(index); }
	std::string headerData(int section, ItemOrientation orientation, ItemRole role) const override
	{
		return ops.headerData(section, orientation, role);
	}
	void resetNow() override { modelReset.emit(); }
	void changedNow(int topRow, int leftColumn, int bottomRow, int rightColumn,
					const std::vector<ItemRole>& roles) override
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}
	void releaseDelegate() noexcept override { ops.release(); }

private:
	mutable JsModelOps ops;
};

class JsTableModel final : public AbstractTableModel, public ModelControl
{
public:
	JsTableModel(JSContext* cx, JSValueConst implementation, int columns)
		: AbstractTableModel(columns), ops(cx, implementation) {}
	int rowCount(const ItemIndex& parent) const override { return parent.isValid() ? 0 : ops.rows(); }
	ItemData data(const ItemIndex& index, ItemRole role) const override { return ops.data(index, role); }
	bool setData(const ItemIndex& index, ItemData value, ItemRole role) override
	{
		return ops.setData(index, value, role);
	}
	ItemFlags flags(const ItemIndex& index) const override { return ops.flags(index); }
	std::string headerData(int section, ItemOrientation orientation, ItemRole role) const override
	{
		return ops.headerData(section, orientation, role);
	}
	void resetNow() override { modelReset.emit(); }
	void changedNow(int topRow, int leftColumn, int bottomRow, int rightColumn,
					const std::vector<ItemRole>& roles) override
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}
	void releaseDelegate() noexcept override { ops.release(); }

private:
	mutable JsModelOps ops;
};

class JsItemModel final : public AbstractItemModel, public ModelControl
{
public:
	JsItemModel(JSContext* cx, JSValueConst implementation, int columns)
		: ops(cx, implementation), columnTotal(std::max(columns, 0)) {}
	ItemIndex index(int row, int column, const ItemIndex& parent) const override
	{
		if (parent.isValid() || row < 0 || column < 0 || column >= columnTotal) return {};
		return createIndex(row, column);
	}
	ItemIndex parent(const ItemIndex&) const override { return {}; }
	int rowCount(const ItemIndex& parent) const override { return parent.isValid() ? 0 : ops.rows(); }
	int columnCount(const ItemIndex& parent) const override { return parent.isValid() ? 0 : columnTotal; }
	ItemData data(const ItemIndex& index, ItemRole role) const override { return ops.data(index, role); }
	bool setData(const ItemIndex& index, ItemData value, ItemRole role) override
	{
		return ops.setData(index, value, role);
	}
	ItemFlags flags(const ItemIndex& index) const override { return ops.flags(index); }
	std::string headerData(int section, ItemOrientation orientation, ItemRole role) const override
	{
		return ops.headerData(section, orientation, role);
	}
	void resetNow() override { modelReset.emit(); }
	void changedNow(int topRow, int leftColumn, int bottomRow, int rightColumn,
					const std::vector<ItemRole>& roles) override
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}
	void releaseDelegate() noexcept override { ops.release(); }

private:
	mutable JsModelOps ops;
	int columnTotal = 1;
};

struct ModelHandle {
	std::shared_ptr<AbstractItemModel> model;
	std::shared_ptr<ModelControl> control;
};

using ModelHolder = Mh::Scripting::Qjs::NativeHolder<
	ModelHandle, Mh::Scripting::Qjs::NativeOwnership::Unique>;

using ListBoxHolder = Mh::Scripting::Qjs::NativeHolder<
	Lotte::Gui::ListBox, Mh::Scripting::Qjs::NativeOwnership::Shared>;

enum class ModelKind { Item, List, Table };

JSClassID modelClassIdFor(ModelKind kind) noexcept
{
	switch (kind) {
		case ModelKind::Item: return gItemModelClassId;
		case ModelKind::Table: return gTableModelClassId;
		case ModelKind::List:
		default: return gListModelClassId;
	}
}

ModelHandle* modelFromThis(JSContext* cx, JSValueConst thisVal)
{
	const JSClassID cid = JS_GetClassID(thisVal);
	if (cid != gItemModelClassId && cid != gListModelClassId && cid != gTableModelClassId) {
		throw std::invalid_argument("Invalid model receiver object");
	}
	auto* holder = Mh::Scripting::Qjs::requireHolder<ModelHolder>(cx, cid, thisVal);
	ModelHandle* handle = holder->raw();
	if (handle == nullptr || !handle->model || !handle->control) {
		throw std::runtime_error("GUI model: the model is not valid");
	}
	return handle;
}

std::shared_ptr<AbstractItemModel> modelFromJsValue(JSValueConst val)
{
	if (!JS_IsObject(val)) {
		return nullptr;
	}
	const JSClassID cid = JS_GetClassID(val);
	if (cid != gItemModelClassId && cid != gListModelClassId && cid != gTableModelClassId) {
		return nullptr;
	}
	auto* holder = static_cast<ModelHolder*>(JS_GetOpaque(val, cid));
	if (holder == nullptr || holder->isDisposed()) {
		return nullptr;
	}
	return holder->raw()->model;
}

JSValue constructModel(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv, ModelKind kind)
{
	try {
		if (argc < 1 || !JS_IsObject(argv[0])) {
			throw std::runtime_error("GUI model: expected an options object");
		}
		const JSValueConst options = argv[0];
		const int columns = std::max(int(Sandbox::JsGui::optNumber(cx, options, "columns", 1.0)), 0);
		std::shared_ptr<AbstractItemModel> model;
		std::shared_ptr<ModelControl> control;
		switch (kind) {
			case ModelKind::Item: {
				auto concrete = std::make_shared<JsItemModel>(cx, options, columns);
				model = concrete;
				control = concrete;
				break;
			}
			case ModelKind::Table: {
				auto concrete = std::make_shared<JsTableModel>(cx, options, columns);
				model = concrete;
				control = concrete;
				break;
			}
			case ModelKind::List:
			default: {
				auto concrete = std::make_shared<JsListModel>(cx, options);
				model = concrete;
				control = concrete;
				break;
			}
		}
		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, modelClassIdFor(kind));
		if (JS_IsException(obj)) {
			control->releaseDelegate();
			return JS_EXCEPTION;
		}
		auto handle = std::make_unique<ModelHandle>(ModelHandle{ model, control });
		auto* holder = new ModelHolder(cx, std::move(handle));
		holder->connections().add(Mh::Scripting::AnyScopedConnection(
			[control]() { control->releaseDelegate(); }));
		JS_SetOpaque(obj, holder);
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_item_model_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	return constructModel(cx, newTarget, argc, argv, ModelKind::Item);
}

JSValue js_list_model_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	return constructModel(cx, newTarget, argc, argv, ModelKind::List);
}

JSValue js_table_model_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	return constructModel(cx, newTarget, argc, argv, ModelKind::Table);
}

JSValue js_model_get_valid(JSContext* cx, JSValueConst thisVal)
{
	const JSClassID cid = JS_GetClassID(thisVal);
	if (cid != gItemModelClassId && cid != gListModelClassId && cid != gTableModelClassId) {
		return JS_ThrowTypeError(cx, "Invalid model receiver object");
	}
	return Mh::Scripting::Qjs::qjsValidGetter<ModelHolder>(cx, cid, thisVal);
}

JSValue js_model_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	const JSClassID cid = JS_GetClassID(thisVal);
	if (cid != gItemModelClassId && cid != gListModelClassId && cid != gTableModelClassId) {
		return JS_ThrowTypeError(cx, "Invalid model receiver object");
	}
	return Mh::Scripting::Qjs::qjsDisposeMethod<ModelHolder>(cx, cid, thisVal);
}

JSValue js_model_reset(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		modelFromThis(cx, thisVal)->control->resetNow();
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_model_data_changed(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 4) {
			throw std::runtime_error("GUI model: dataChanged needs four indexes");
		}
		int values[4] = { 0, 0, 0, 0 };
		for (int i = 0; i < 4; ++i) {
			if (!JS_IsNumber(argv[i])) {
				throw std::runtime_error("GUI model: dataChanged expects numbers");
			}
			double d = 0.0;
			if (JS_ToFloat64(cx, &d, argv[i]) < 0) return JS_EXCEPTION;
			values[i] = int(d);
		}
		std::vector<ItemRole> roles;
		if (argc >= 5 && JS_IsObject(argv[4]) && Mh::Scripting::Qjs::qjsIsArray(cx, argv[4]) > 0) {
			JSValue lenVal = JS_GetPropertyStr(cx, argv[4], "length");
			std::uint32_t length = 0;
			if (!JS_IsException(lenVal) && JS_ToUint32(cx, &length, lenVal) >= 0) {
				for (std::uint32_t i = 0; i < length; ++i) {
					JSValue elem = JS_GetPropertyUint32(cx, argv[4], i);
					if (!JS_IsException(elem) && JS_IsNumber(elem)) {
						std::int32_t r = 0;
						if (JS_ToInt32(cx, &r, elem) >= 0) {
							roles.push_back(static_cast<ItemRole>(r));
						} else {
							(void)JS_GetException(cx);
						}
					} else if (JS_IsException(elem)) {
						(void)JS_GetException(cx);
					}
					JS_FreeValue(cx, elem);
				}
			} else {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, lenVal);
		}
		modelFromThis(cx, thisVal)->control->changedNow(values[0], values[1], values[2], values[3], roles);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

Lotte::Gui::ListBox* listBoxFromThis(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::requireHolder<ListBoxHolder>(cx, gListBoxClassId, thisVal)->raw();
}

const char* overflowName(Lotte::Gui::ListOverflow policy) noexcept
{
	switch (policy) {
		case Lotte::Gui::ListOverflow::Truncate: return "truncate";
		case Lotte::Gui::ListOverflow::Expand: return "expand";
		case Lotte::Gui::ListOverflow::Scroll:
		default: return "scroll";
	}
}

JSValue js_list_box_constructor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.ListBox: graphics is not available");
		}
		const JSValueConst options = (argc >= 1 && JS_IsObject(argv[0])) ? argv[0] : JS_UNDEFINED;

		auto listBox = std::make_shared<Lotte::Gui::ListBox>();
		if (JS_IsObject(options)) {
			JSValue modelVal = JS_GetPropertyStr(cx, options, "model");
			if (!JS_IsException(modelVal) && JS_IsObject(modelVal)) {
				if (auto model = modelFromJsValue(modelVal)) {
					listBox->setModel(model);
				}
			} else if (JS_IsException(modelVal)) {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, modelVal);
		}
		const Sandbox::CanvasRect rect =
			Sandbox::JsGui::optCanvasRect(cx, options, glm::fvec2(220.0f, 160.0f));
		host->gui->setCanvasRect(*listBox, rect);
		listBox->setHidden(Sandbox::JsGui::optBool(cx, options, "hidden", false));
		if (const auto policy = Sandbox::JsGui::optOptionalString(cx, options, "overflow");
			policy.has_value()) {
			if (*policy == "truncate") {
				listBox->setOverflowPolicy(Lotte::Gui::ListOverflow::Truncate);
			} else if (*policy == "expand") {
				listBox->setOverflowPolicy(Lotte::Gui::ListOverflow::Expand);
			} else {
				listBox->setOverflowPolicy(Lotte::Gui::ListOverflow::Scroll);
			}
		}
		if (host->theme != nullptr) {
			listBox->setTheme(host->theme);
		}
		if (JS_IsObject(options)) {
			JSValue selected = JS_GetPropertyStr(cx, options, "selected");
			if (!JS_IsException(selected) && JS_IsNumber(selected)) {
				double d = 0.0;
				if (JS_ToFloat64(cx, &d, selected) >= 0) {
					listBox->setCurrentIndex(int(d), false);
				} else {
					(void)JS_GetException(cx);
				}
			} else if (JS_IsException(selected)) {
				(void)JS_GetException(cx);
			}
			JS_FreeValue(cx, selected);
		}

		JSValue obj = Sandbox::JsGui::newInstanceForTarget(cx, newTarget, gListBoxClassId);
		if (JS_IsException(obj)) {
			return JS_EXCEPTION;
		}
		JS_SetOpaque(obj, new ListBoxHolder(cx, listBox));
		if (Sandbox::JsGui::optBool(cx, options, "attach", true)) {
			host->gui->addWidget(listBox);
		}
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_list_box_get_valid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<ListBoxHolder>(cx, gListBoxClassId, thisVal);
}

JSValue js_list_box_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<ListBoxHolder>(cx, gListBoxClassId, thisVal);
}

JSValue js_list_box_get_index(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewInt32(cx, listBoxFromThis(cx, thisVal)->currentIndex());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_list_box_get_hidden(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewBool(cx, listBoxFromThis(cx, thisVal)->hidden());
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_list_box_set_hidden(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const int b = JS_ToBool(cx, val);
		if (b < 0) return JS_EXCEPTION;
		listBoxFromThis(cx, thisVal)->setHidden(b != 0);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_list_box_get_overflow(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewString(cx, overflowName(listBoxFromThis(cx, thisVal)->overflowPolicy()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_list_box_set_overflow(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		const std::string policy = JS_IsString(val)
			? Sandbox::JsGui::valueToUtf8(cx, val) : std::string("scroll");
		listBoxFromThis(cx, thisVal)->setOverflowPolicy(
			policy == "truncate" ? Lotte::Gui::ListOverflow::Truncate
			: policy == "expand" ? Lotte::Gui::ListOverflow::Expand
			: Lotte::Gui::ListOverflow::Scroll);
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_list_box_remove(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		if (gHost != nullptr && gHost->gui != nullptr) {
			gHost->gui->removeWidget(listBoxFromThis(cx, thisVal));
		}
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

} // namespace

void RegisterGuiModelClasses(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kModelProto[] = {
		JS_CGETSET_DEF("valid", js_model_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_model_dispose),
		JS_CFUNC_DEF("reset", 0, js_model_reset),
		JS_CFUNC_DEF("dataChanged", 5, js_model_data_changed),
	};
	const int kModelProtoCount = static_cast<int>(sizeof(kModelProto) / sizeof(kModelProto[0]));
	Sandbox::JsGui::registerDirectClass<ModelHolder>(
		cx, moduleObj, gItemModelClassId, "ItemModel", js_item_model_constructor, 1,
		kModelProto, kModelProtoCount);
	Sandbox::JsGui::registerDirectClass<ModelHolder>(
		cx, moduleObj, gListModelClassId, "ListModel", js_list_model_constructor, 1,
		kModelProto, kModelProtoCount);
	Sandbox::JsGui::registerDirectClass<ModelHolder>(
		cx, moduleObj, gTableModelClassId, "TableModel", js_table_model_constructor, 1,
		kModelProto, kModelProtoCount);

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

void RegisterGuiListBoxClass(JSContext* cx, JSValueConst moduleObj, Sandbox::ScriptHost& host)
{
	gHost = &host;
	static const JSCFunctionListEntry kProto[] = {
		JS_CGETSET_DEF("valid", js_list_box_get_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_list_box_dispose),
		JS_CGETSET_DEF("index", js_list_box_get_index, nullptr),
		JS_CGETSET_DEF("hidden", js_list_box_get_hidden, js_list_box_set_hidden),
		JS_CGETSET_DEF("overflow", js_list_box_get_overflow, js_list_box_set_overflow),
		JS_CFUNC_DEF("remove", 0, js_list_box_remove),
	};
	Sandbox::JsGui::registerDirectClass<ListBoxHolder>(
		cx, moduleObj, gListBoxClassId, "ListBox", js_list_box_constructor, 1,
		kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])), true);
}

} // namespace JS
