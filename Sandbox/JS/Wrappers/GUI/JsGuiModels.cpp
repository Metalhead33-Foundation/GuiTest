#include "JsGuiModels.hpp"
#include <ScriptHost.hpp>
#include <GuiScene.hpp>
#include <Log.hpp>
#include <Scripting/QuickJS/JsDelegate.hpp>
#include <Scripting/QuickJS/JsUtil.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Scripting/QuickJS/Compat/JsCompat.hpp>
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

/// @brief The host every wrapper in this translation unit talks to.
Sandbox::ScriptHost* gHost = nullptr;

/// @brief Reads the first four numbers of an array.
bool readColour(JSContext* cx, JS::HandleObject array, glm::fvec4& out)
{
	bool isArray = false;
	if (!JS::IsArrayObject(cx, array, &isArray) || !isArray) return false;
	uint32_t length = 0;
	if (!JS::GetArrayLength(cx, array, &length) || length < 4) return false;
	double values[4] = { 0.0, 0.0, 0.0, 0.0 };
	for (uint32_t index = 0; index < 4; ++index) {
		JS::RootedValue element(cx);
		if (!JS_GetElement(cx, array, index, &element) || !element.isNumber()) return false;
		values[index] = element.toNumber();
	}
	out = glm::fvec4(float(values[0]), float(values[1]), float(values[2]), float(values[3]));
	return true;
}

/// @brief Converts the value a script returned from `data()` into @ref ItemData.
ItemData itemDataFromValue(JSContext* cx, JS::HandleValue value)
{
	if (value.isString()) {
		return ItemData(JsToNativeString(cx, value.toString()));
	}
	if (value.isNumber()) {
		return ItemData(value.toNumber());
	}
	if (value.isBoolean()) {
		return ItemData(value.toBoolean());
	}
	if (!value.isObject()) {
		return {};
	}
	JS::RootedObject object(cx, &value.toObject());
	glm::fvec4 colour;
	if (readColour(cx, object, colour)) {
		return ItemData(colour);
	}
	JS::RootedValue field(cx);
	if (JS_GetProperty(cx, object, "colour", &field) && field.isObject()) {
		JS::RootedObject colourArray(cx, &field.toObject());
		if (readColour(cx, colourArray, colour)) {
			return ItemData(colour);
		}
	}
	if (JS_GetProperty(cx, object, "checkState", &field) && field.isNumber()) {
		return ItemData(static_cast<Lotte::Gui::CheckState>(int(field.toNumber())));
	}
	if (JS_GetProperty(cx, object, "text", &field) && field.isString()) {
		return ItemData(JsToNativeString(cx, field.toString()));
	}
	return {};
}

/// @brief Converts @ref ItemData into the small value a `setData` callback receives.
void itemDataToValue(JSContext* cx, const ItemData& data, JS::MutableHandleValue value)
{
	if (data.isText()) {
		value.setString(JS_NewStringCopyN(cx, data.text().data(), data.text().size()));
		return;
	}
	if (data.isColour()) {
		const glm::fvec4 colour = data.colour();
		JS::RootedObject array(cx, JS::NewArrayObject(cx, 4));
		for (uint32_t index = 0; index < 4; ++index) {
			JS::RootedValue element(cx, JS::NumberValue(colour[int(index)]));
			JS_SetElement(cx, array, index, element);
		}
		value.setObject(*array);
		return;
	}
	if (data.isNumeric()) {
		value.setNumber(data.number());
		return;
	}
	value.setUndefined();
}

/// @brief The human-readable role name a script compares against.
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

/// @brief Converts a script's flag answer into a bitmask.
ItemFlags flagsFromValue(JSContext* cx, JS::HandleValue value)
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
	if (value.isNumber()) {
		return ItemFlags(value.toNumber());
	}
	if (value.isString()) {
		return one(JsToNativeString(cx, value.toString()));
	}
	if (!value.isObject()) {
		return 0;
	}
	JS::RootedObject object(cx, &value.toObject());
	bool isArray = false;
	if (!JS::IsArrayObject(cx, object, &isArray) || !isArray) {
		return 0;
	}
	uint32_t length = 0;
	JS::GetArrayLength(cx, object, &length);
	ItemFlags flags = 0;
	for (uint32_t index = 0; index < length; ++index) {
		JS::RootedValue element(cx);
		JS_GetElement(cx, object, index, &element);
		if (element.isString()) {
			flags |= one(JsToNativeString(cx, element.toString()));
		}
	}
	return flags;
}

/// @brief The virtuals every script-implemented model forwards to its options object.
class JsModelOps
{
public:
	JsModelOps(JSContext* cx, JS::HandleObject implementation) : impl(cx, implementation) {}

	/** @brief `rowCount(parent)`; a flat model always asks for the root. */
	int rows() const
	{
		try {
			JS::RootedValue result(context());
			JS::RootedValueArray<1> args(context());
			args[0].setNull();
			if (!impl.call("rowCount", args, &result)) return 0;
			return result.isNumber() ? std::max(int(result.toNumber()), 0) : 0;
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: rowCount failed: %s", error.what());
			return 0;
		}
	}

	/** @brief `data(row, column, role, roleName)`. */
	ItemData data(const ItemIndex& index, ItemRole role) const
	{
		try {
			JSContext* cx = context();
			JS::RootedValue result(cx);
			JS::RootedString name(cx, JS_NewStringCopyZ(cx, roleName(role)));
			JS::Value argv[4] = {
				JS::NumberValue(index.row()),
				JS::NumberValue(index.column()),
				JS::NumberValue(double(int(role))),
				JS::StringValue(name)
			};
			if (!impl.call("data", JS::HandleValueArray::fromMarkedLocation(4, argv), &result)) {
				return {};
			}
			return itemDataFromValue(cx, result);
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: data failed: %s", error.what());
			return {};
		}
	}

	/** @brief `setData(row, column, value, role)`; absent means "read only". */
	bool setData(const ItemIndex& index, const ItemData& value, ItemRole role)
	{
		try {
			JSContext* cx = context();
			JS::RootedValue jsValue(cx);
			itemDataToValue(cx, value, &jsValue);
			JS::RootedValue result(cx);
			JS::Value argv[4] = {
				JS::NumberValue(index.row()),
				JS::NumberValue(index.column()),
				jsValue,
				JS::NumberValue(double(int(role)))
			};
			if (!impl.call("setData", JS::HandleValueArray::fromMarkedLocation(4, argv), &result)) {
				return false;
			}
			return result.toBoolean();
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: setData failed: %s", error.what());
			return false;
		}
	}

	/** @brief `flags(row, column)`; absent means selectable and enabled. */
	ItemFlags flags(const ItemIndex& index) const
	{
		try {
			JSContext* cx = context();
			JS::RootedValue result(cx);
			JS::Value argv[2] = {
				JS::NumberValue(index.row()),
				JS::NumberValue(index.column())
			};
			if (!impl.call("flags", JS::HandleValueArray::fromMarkedLocation(2, argv), &result)) {
				return ItemFlags(ItemFlag::Selectable) | ItemFlags(ItemFlag::Enabled);
			}
			return flagsFromValue(cx, result);
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: flags failed: %s", error.what());
			return 0;
		}
	}

	/** @brief `headerData(section, orientation, role)`. */
	std::string headerData(int section, ItemOrientation orientation, ItemRole role) const
	{
		try {
			JSContext* cx = context();
			JS::RootedValue result(cx);
			JS::RootedString kind(cx, JS_NewStringCopyZ(cx,
				orientation == ItemOrientation::Horizontal ? "horizontal" : "vertical"));
			JS::Value argv[3] = {
				JS::NumberValue(section),
				JS::StringValue(kind),
				JS::NumberValue(double(int(role)))
			};
			if (!impl.call("headerData", JS::HandleValueArray::fromMarkedLocation(3, argv), &result)) {
				return {};
			}
			return result.isString() ? impl.stringOf(result) : std::string();
		} catch (const std::exception& error) {
			Sandbox::log("GUI model: headerData failed: %s", error.what());
			return {};
		}
	}

private:
	JSContext* context() const noexcept { return impl.context(); }

	/** @brief The rooted options object. */
	mutable Delegate impl;
};

/// @brief The interface the wrappers use to emit a model's change signals.
class ModelControl
{
public:
	virtual ~ModelControl() = default;
	virtual void resetNow() = 0;
	virtual void changedNow(int topRow, int leftColumn, int bottomRow, int rightColumn,
							const std::vector<ItemRole>& roles) = 0;
};


/// @brief `GUI.ListModel`: an @ref AbstractListModel implemented by a script.
class JsListModel final : public AbstractListModel, public ModelControl
{
public:
	JsListModel(JSContext* cx, JS::HandleObject implementation) : ops(cx, implementation) {}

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

private:
	mutable JsModelOps ops;
};

/// @brief `GUI.TableModel`: an @ref AbstractTableModel implemented by a script.
class JsTableModel final : public AbstractTableModel, public ModelControl
{
public:
	JsTableModel(JSContext* cx, JS::HandleObject implementation, int columns)
		: AbstractTableModel(columns), ops(cx, implementation) {}

	int rowCount(const ItemIndex& parent) const override
	{
		return parent.isValid() ? 0 : ops.rows();
	}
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

private:
	mutable JsModelOps ops;
};

/// @brief `GUI.ItemModel`: a flat multi-column model implemented by a script.
class JsItemModel final : public AbstractItemModel, public ModelControl
{
public:
	JsItemModel(JSContext* cx, JS::HandleObject implementation, int columns)
		: ops(cx, implementation), columnTotal(std::max(columns, 0)) {}

	ItemIndex index(int row, int column, const ItemIndex& parent) const override
	{
		if (parent.isValid() || row < 0 || column < 0 || column >= columnTotal) return {};
		return createIndex(row, column);
	}
	ItemIndex parent(const ItemIndex&) const override { return {}; }
	int rowCount(const ItemIndex& parent) const override
	{
		return parent.isValid() ? 0 : ops.rows();
	}
	int columnCount(const ItemIndex& parent) const override
	{
		return parent.isValid() ? 0 : columnTotal;
	}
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

private:
	mutable JsModelOps ops;
	int columnTotal = 1;
};

/// @brief What a model wrapper stores in reserved slot zero.
struct ModelHandle {
	std::shared_ptr<AbstractItemModel> model;
	std::shared_ptr<ModelControl> control;
};


/// @brief The three model classes share one constructor body.
enum class ModelKind { Item, List, Table };

/// @brief `GUI.ItemModel`, `GUI.ListModel` and `GUI.TableModel` constructors.
bool constructModel(JSContext* cx, JS::CallArgs& args, ModelKind kind, ClassCreator& creator)
{
	if (args.length() < 1 || !args.get(0).isObject()) {
		throw std::runtime_error("GUI model: expected an options object");
	}
	JS::RootedObject options(cx, &args.get(0).toObject());
	JS::RootedValue columnsValue(cx);
	int columns = 1;
	if (JS_GetProperty(cx, options, "columns", &columnsValue) && columnsValue.isNumber()) {
		columns = std::max(int(columnsValue.toNumber()), 0);
	}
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
	JS::RootedObject object(cx,
		JS_NewObjectWithGivenProto(cx, &creator.protoClass, *creator.prototype));
	setNativePointer(object, new ModelHandle { model, control });
	// The marker is how `GUI.ListBox` tells a model wrapper from any other object; the
	// shared_ptr itself stays in reserved slot zero, where the finalizer owns it.
	JS::RootedValue isItemModel(cx, JS::BooleanValue(true));
	JS_DefineProperty(cx, object, "__isItemModel", isItemModel,
		JSPROP_READONLY | JSPROP_PERMANENT);
	args.rval().setObject(*object);
	return true;
}

/// @brief The model behind `this`, never null.
ModelHandle* modelFromThis(JS::CallArgs& args)
{
	ModelHandle* handle = getNativePointer<ModelHandle>(args.thisv().toObjectOrNull());
	if (handle == nullptr || !handle->model || !handle->control) {
		throw std::runtime_error("GUI model: the model is not valid");
	}
	return handle;
}

/// @brief `model.items` are not exposed; `reset()` emits `modelReset`.
bool js_model_reset(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)cx;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		modelFromThis(args)->control->resetNow();
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

/// @brief `model.dataChanged(topRow, leftColumn, bottomRow, rightColumn, roles?)`.
bool js_model_data_changed(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (args.length() < 4) {
			throw std::runtime_error("GUI model: dataChanged needs four indexes");
		}
		int values[4] = { 0, 0, 0, 0 };
		for (unsigned index = 0; index < 4; ++index) {
			if (!args.get(index).isNumber()) {
				throw std::runtime_error("GUI model: dataChanged expects numbers");
			}
			values[index] = int(args.get(index).toNumber());
		}
		std::vector<ItemRole> roles;
		if (args.length() >= 5 && args.get(4).isObject()) {
			JS::RootedObject list(cx, &args.get(4).toObject());
			bool isArray = false;
			if (JS::IsArrayObject(cx, list, &isArray) && isArray) {
				uint32_t length = 0;
				JS::GetArrayLength(cx, list, &length);
				for (uint32_t index = 0; index < length; ++index) {
					JS::RootedValue element(cx);
					JS_GetElement(cx, list, index, &element);
					if (element.isNumber()) {
						roles.push_back(static_cast<ItemRole>(int(element.toNumber())));
					}
				}
			}
		}
		modelFromThis(args)->control->changedNow(values[0], values[1], values[2], values[3], roles);
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

/// @brief Finalizer of a model wrapper: drops the shared model.
void js_model_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<ModelHandle>(gcx, obj);
}

} // namespace


namespace {

/// @brief The model class creators.
ClassCreator ItemModelClass;
ClassCreator ListModelClass;
ClassCreator TableModelClass;
/// @brief The list-box class creator.
ClassCreator ListBoxClass;

/// @brief Reads a numeric property, falling back when it is missing or not a number.
double numberProperty(JSContext* cx, JS::HandleObject object, const char* name, double fallback)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || !value.isNumber()) {
		return fallback;
	}
	return value.toNumber();
}

/// @brief Reads a boolean property, falling back when it is missing.
bool boolProperty(JSContext* cx, JS::HandleObject object, const char* name, bool fallback)
{
	JS::RootedValue value(cx);
	if (!JS_GetProperty(cx, object, name, &value) || value.isUndefined()) {
		return fallback;
	}
	return value.toBoolean();
}

/// @brief `new GUI.ItemModel(options)`.
bool js_item_model_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		return constructModel(cx, args, ModelKind::Item, ItemModelClass);
	}, cx, argc, vp);
}

/// @brief `new GUI.ListModel(options)`.
bool js_list_model_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		return constructModel(cx, args, ModelKind::List, ListModelClass);
	}, cx, argc, vp);
}

/// @brief `new GUI.TableModel(options)`.
bool js_table_model_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		return constructModel(cx, args, ModelKind::Table, TableModelClass);
	}, cx, argc, vp);
}


/// @brief The list box behind `this`, never null.
std::shared_ptr<Lotte::Gui::ListBox> listBoxFromThis(JS::CallArgs& args)
{
	auto holder = getNativePointer<std::shared_ptr<Lotte::Gui::ListBox>>(
		args.thisv().toObjectOrNull());
	if (!holder || !*holder) {
		throw std::runtime_error("GUI.ListBox: the widget is not valid");
	}
	return *holder;
}

/// @brief `new GUI.ListBox(options)`.
bool js_gui_list_box_constructor(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Sandbox::ScriptHost* host = gHost;
		if (host == nullptr || host->gui == nullptr) {
			throw std::runtime_error("GUI.ListBox: graphics is not available");
		}
		JS::RootedObject options(cx, JS_NewPlainObject(cx));
		if (argc >= 1 && args.get(0).isObject()) {
			options = &args.get(0).toObject();
		}
		auto listBox = std::make_shared<Lotte::Gui::ListBox>();
		JS::RootedValue modelValue(cx);
		JS::RootedValue marker(cx);
		if (JS_GetProperty(cx, options, "model", &modelValue) && modelValue.isObject()) {
			JS::RootedObject modelObject(cx, &modelValue.toObject());
			// `__itemModel` is the marker every model wrapper defines; without it this
			// slot would be some other wrapper's native pointer.
			if (JS_GetProperty(cx, modelObject, "__isItemModel", &marker) &&
				marker.isBoolean() && marker.toBoolean()) {
				ModelHandle* handle = getNativePointer<ModelHandle>(modelObject);
				if (handle != nullptr && handle->model) {
					listBox->setModel(handle->model);
				}
			}
		}
		Sandbox::CanvasRect rect;
		rect.origin.x = static_cast<float>(numberProperty(cx, options, "x", 0.0));
		rect.origin.y = static_cast<float>(numberProperty(cx, options, "y", 0.0));
		rect.size.x = static_cast<float>(numberProperty(cx, options, "width", 220.0));
		rect.size.y = static_cast<float>(numberProperty(cx, options, "height", 160.0));
		host->gui->setCanvasRect(*listBox, rect);
		listBox->setHidden(boolProperty(cx, options, "hidden", false));
		JS::RootedValue overflowValue(cx);
		if (JS_GetProperty(cx, options, "overflow", &overflowValue)
			&& overflowValue.isString()) {
			const std::string policy = JsToNativeString(cx, overflowValue.toString());
			if (policy == "truncate") {
				listBox->setOverflowPolicy(Lotte::Gui::ListOverflow::Truncate);
			} else if (policy == "expand") {
				listBox->setOverflowPolicy(Lotte::Gui::ListOverflow::Expand);
			} else {
				listBox->setOverflowPolicy(Lotte::Gui::ListOverflow::Scroll);
			}
		}
		if (host->theme != nullptr) {
			listBox->setTheme(host->theme);
		}
		JS::RootedValue selected(cx);
		if (JS_GetProperty(cx, options, "selected", &selected) && selected.isNumber()) {
			listBox->setCurrentIndex(int(selected.toNumber()), false);
		}

		JS::RootedObject object(cx,
			JS_NewObjectWithGivenProto(cx, &ListBoxClass.protoClass, *ListBoxClass.prototype));
		setNativePointer(object, new std::shared_ptr<Lotte::Gui::ListBox>(listBox));
		JS_SetReservedSlot(object, 1,
			JS::PrivateValue(static_cast<Lotte::Gui::Widget*>(listBox.get())));
		JS::RootedValue isWidget(cx, JS::BooleanValue(true));
		JS_DefineProperty(cx, object, "__isWidget", isWidget,
			JSPROP_READONLY | JSPROP_PERMANENT);
		if (boolProperty(cx, options, "attach", true)) {
			host->gui->addWidget(listBox);
		}
		args.rval().setObject(*object);
		return true;
	}, cx, argc, vp);
}

/// @brief Finalizer of `GUI.ListBox`: drops the shared widget.
void js_gui_list_box_finalizer(JS::GCContext* gcx, JSObject* obj)
{
	finalizeNative<std::shared_ptr<Lotte::Gui::ListBox>>(gcx, obj);
}

/// @brief `box.index`.
bool js_gui_list_box_get_index(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)cx;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		args.rval().setNumber(listBoxFromThis(args)->currentIndex());
		return true;
	}, cx, argc, vp);
}

/// @brief `box.hidden`.
bool js_gui_list_box_get_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)cx;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		args.rval().setBoolean(listBoxFromThis(args)->hidden());
		return true;
	}, cx, argc, vp);
}

/// @brief `box.hidden = value`.
bool js_gui_list_box_set_hidden(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)cx;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		listBoxFromThis(args)->setHidden(args.get(0).toBoolean());
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief The script name of an overflow policy.
const char* overflowName(Lotte::Gui::ListOverflow policy) noexcept
{
	switch (policy) {
		case Lotte::Gui::ListOverflow::Truncate: return "truncate";
		case Lotte::Gui::ListOverflow::Expand: return "expand";
		case Lotte::Gui::ListOverflow::Scroll:
		default: return "scroll";
	}
}

/// @brief `box.overflow`.
bool js_gui_list_box_get_overflow(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const char* name = overflowName(listBoxFromThis(args)->overflowPolicy());
		args.rval().setString(JS_NewStringCopyZ(cx, name));
		return true;
	}, cx, argc, vp);
}

/// @brief `box.overflow = 'scroll' | 'truncate' | 'expand'`.
bool js_gui_list_box_set_overflow(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		const std::string policy = args.get(0).isString()
			? JsToNativeString(cx, args.get(0).toString()) : std::string("scroll");
		listBoxFromThis(args)->setOverflowPolicy(
			policy == "truncate" ? Lotte::Gui::ListOverflow::Truncate
			: policy == "expand" ? Lotte::Gui::ListOverflow::Expand
			: Lotte::Gui::ListOverflow::Scroll);
		args.rval().set(args.get(0));
		return true;
	}, cx, argc, vp);
}

/// @brief `box.remove()`.
bool js_gui_list_box_remove(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		(void)cx;
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		if (gHost != nullptr && gHost->gui != nullptr) {
			gHost->gui->removeWidget(listBoxFromThis(args).get());
		}
		args.rval().setUndefined();
		return true;
	}, cx, argc, vp);
}

} // namespace


void RegisterGuiModelClasses(JSContext* cx, const JS::HandleObject& global,
							 Sandbox::ScriptHost& host)
{
	gHost = &host;
	const auto setup = [cx, &global](ClassCreator& creator, const char* name,
									 JSNative constructor) {
		std::memset(&creator.protoClass, 0, sizeof(JSClass));
		std::memset(&creator.ops, 0, sizeof(JSClassOps));
		creator.name = name;
		creator.nargs = 1;
		creator.constructor = constructor;
		creator.ops.construct = constructor;
		creator.ops.finalize = js_model_finalizer;
		creator.protoClass.cOps = &creator.ops;
		creator.protoClass.name = name;
		creator.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(1);
		creator.prototype = std::make_unique<JS::RootedObject>(cx,
			JS_NewObject(cx, &creator.protoClass));
		creator.ps.push_back(JS_PS_END);
		creator.static_ps.push_back(JS_PS_END);
		creator.fs.push_back(JS_FN("reset", js_model_reset, 0, 0));
		creator.fs.push_back(JS_FN("dataChanged", js_model_data_changed, 5, 0));
		creator.fs.push_back(JS_FS_END);
		creator.static_fs.push_back(JS_FS_END);
		creator.registerToJS(cx, global, *creator.prototype);
	};
	setup(ItemModelClass, "ItemModel", js_item_model_constructor);
	setup(ListModelClass, "ListModel", js_list_model_constructor);
	setup(TableModelClass, "TableModel", js_table_model_constructor);

	// The enums are data, not classes: a script compares `role === GUI.ItemRole.Display`.
	JS::RootedObject roles(cx, JS_NewPlainObject(cx));
	#define MH_ROLE(name, value) JS_DefineProperty(cx, roles, name, value, \
		JSPROP_READONLY | JSPROP_ENUMERATE)
	MH_ROLE("Display", 0);
	MH_ROLE("Decoration", 1);
	MH_ROLE("Edit", 2);
	MH_ROLE("ToolTip", 3);
	MH_ROLE("CheckState", 4);
	MH_ROLE("TextAlignment", 5);
	MH_ROLE("Background", 6);
	MH_ROLE("Foreground", 7);
	MH_ROLE("SizeHint", 8);
	MH_ROLE("User", 256);
	#undef MH_ROLE
	JS_DefineProperty(cx, global, "ItemRole", roles, JSPROP_READONLY | JSPROP_ENUMERATE);

	JS::RootedObject flags(cx, JS_NewPlainObject(cx));
	#define MH_FLAG(name, value) JS_DefineProperty(cx, flags, name, value, \
		JSPROP_READONLY | JSPROP_ENUMERATE)
	MH_FLAG("NoFlags", 0);
	MH_FLAG("Selectable", 1);
	MH_FLAG("Editable", 2);
	MH_FLAG("Enabled", 4);
	MH_FLAG("Checkable", 8);
	MH_FLAG("DragEnabled", 16);
	MH_FLAG("DropEnabled", 32);
	MH_FLAG("UserCheckable", 64);
	#undef MH_FLAG
	JS_DefineProperty(cx, global, "ItemFlag", flags, JSPROP_READONLY | JSPROP_ENUMERATE);
}

void RegisterGuiListBoxClass(JSContext* cx, const JS::HandleObject& global,
							 Sandbox::ScriptHost& host)
{
	gHost = &host;
	std::memset(&ListBoxClass.protoClass, 0, sizeof(JSClass));
	std::memset(&ListBoxClass.ops, 0, sizeof(JSClassOps));
	ListBoxClass.name = "ListBox";
	ListBoxClass.nargs = 1;
	ListBoxClass.constructor = js_gui_list_box_constructor;
	ListBoxClass.ops.construct = js_gui_list_box_constructor;
	ListBoxClass.ops.finalize = js_gui_list_box_finalizer;
	ListBoxClass.protoClass.cOps = &ListBoxClass.ops;
	ListBoxClass.protoClass.name = "ListBox";
	ListBoxClass.protoClass.flags = JSCLASS_HAS_RESERVED_SLOTS(2);
	ListBoxClass.prototype = std::make_unique<JS::RootedObject>(cx,
		JS_NewObject(cx, &ListBoxClass.protoClass));
	ListBoxClass.ps.push_back(JS_PSG("index", js_gui_list_box_get_index, JSPROP_ENUMERATE));
	ListBoxClass.ps.push_back(JS_PSGS("hidden", js_gui_list_box_get_hidden,
		js_gui_list_box_set_hidden, JSPROP_ENUMERATE));
	ListBoxClass.ps.push_back(JS_PSGS("overflow", js_gui_list_box_get_overflow,
		js_gui_list_box_set_overflow, JSPROP_ENUMERATE));
	ListBoxClass.ps.push_back(JS_PS_END);
	ListBoxClass.static_ps.push_back(JS_PS_END);
	ListBoxClass.fs.push_back(JS_FN("remove", js_gui_list_box_remove, 0, 0));
	ListBoxClass.fs.push_back(JS_FS_END);
	ListBoxClass.static_fs.push_back(JS_FS_END);
	ListBoxClass.registerToJS(cx, global, *ListBoxClass.prototype);
}

} // namespace JS

