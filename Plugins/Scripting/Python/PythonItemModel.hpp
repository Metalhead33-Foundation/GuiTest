#ifndef MH_SCRIPTING_PYTHON_PYTHONITEMMODEL_HPP
#define MH_SCRIPTING_PYTHON_PYTHONITEMMODEL_HPP
/**
 * @file PythonItemModel.hpp
 * @brief Header-only `Lotte::Gui::AbstractItemModel` adapters backed by `Python::Delegate`.
 *
 * Bridges a Python object or `dict` option bag (via @ref Mh::Scripting::Python::Delegate)
 * to `Lotte::Gui::AbstractListModel`, `Lotte::Gui::AbstractTableModel`, and
 * `Lotte::Gui::AbstractItemModel`, following `docs/gui/DELEGATION.md` §3.
 *
 * Deliberately **header-only** so `libMhScriptingPython.so` keeps zero dependency on `Lotte`.
 */
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Scripting/Python/PythonDelegate.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Mh::Scripting::Python {

/** @brief Optional host hooks attached to a Python-backed item model. */
struct PythonModelCallbacks {
	/** @brief Called when a Python callback raises or fails conversion. */
	std::function<void(std::string_view method, std::string_view error)> onError;
};

namespace detail {

inline const char* pythonModelRoleName(Lotte::Gui::ItemRole role) noexcept
{
	switch (role) {
	case Lotte::Gui::ItemRole::Display: return "display";
	case Lotte::Gui::ItemRole::Decoration: return "decoration";
	case Lotte::Gui::ItemRole::Edit: return "edit";
	case Lotte::Gui::ItemRole::ToolTip: return "tooltip";
	case Lotte::Gui::ItemRole::CheckState: return "checkState";
	case Lotte::Gui::ItemRole::TextAlignment: return "textAlignment";
	case Lotte::Gui::ItemRole::Background: return "background";
	case Lotte::Gui::ItemRole::Foreground: return "foreground";
	case Lotte::Gui::ItemRole::SizeHint: return "sizeHint";
	default: return "user";
	}
}

inline Lotte::Gui::ItemFlags pythonFlagFromName(std::string_view name) noexcept
{
	using Lotte::Gui::ItemFlag;
	using Lotte::Gui::ItemFlags;
	if (name == "selectable") return ItemFlags(ItemFlag::Selectable);
	if (name == "editable") return ItemFlags(ItemFlag::Editable);
	if (name == "enabled") return ItemFlags(ItemFlag::Enabled);
	if (name == "checkable") return ItemFlags(ItemFlag::Checkable);
	if (name == "dragEnabled") return ItemFlags(ItemFlag::DragEnabled);
	if (name == "dropEnabled") return ItemFlags(ItemFlag::DropEnabled);
	if (name == "userCheckable") return ItemFlags(ItemFlag::UserCheckable);
	return 0;
}

inline bool readPythonColourSeq(PyObject* obj, glm::fvec4& out)
{
	if (!PyList_Check(obj) && !PyTuple_Check(obj)) {
		return false;
	}
	PyRef seq(PySequence_Fast(obj, "colour"));
	if (!seq || PySequence_Fast_GET_SIZE(seq.get()) < 4) {
		PyErr_Clear();
		return false;
	}
	PyObject** items = PySequence_Fast_ITEMS(seq.get());
	float comps[4]{};
	for (int i = 0; i < 4; ++i) {
		if (!PyLong_Check(items[i]) && !PyFloat_Check(items[i])) {
			return false;
		}
		if (PyBool_Check(items[i])) {
			return false;
		}
		const double d = PyFloat_AsDouble(items[i]);
		if (d == -1.0 && PyErr_Occurred()) {
			PyErr_Clear();
			return false;
		}
		comps[i] = static_cast<float>(d);
	}
	out = glm::fvec4(comps[0], comps[1], comps[2], comps[3]);
	return true;
}

inline Lotte::Gui::ItemData pythonValueToItemData(PyObject* obj)
{
	using Lotte::Gui::ItemData;
	if (obj == nullptr || obj == Py_None) {
		return {};
	}
	// Check bool BEFORE int because CPython bool is a subclass of int.
	if (PyBool_Check(obj)) {
		return ItemData(obj == Py_True);
	}
	if (PyUnicode_Check(obj)) {
		Py_ssize_t len = 0;
		const char* s = PyUnicode_AsUTF8AndSize(obj, &len);
		if (s == nullptr) {
			PyErr_Clear();
			return {};
		}
		return ItemData(std::string(s, static_cast<std::size_t>(len)));
	}
	if (PyLong_Check(obj) || PyFloat_Check(obj)) {
		const double d = PyFloat_AsDouble(obj);
		if (d == -1.0 && PyErr_Occurred()) {
			PyErr_Clear();
			return {};
		}
		return ItemData(d);
	}
	if (PyList_Check(obj) || PyTuple_Check(obj)) {
		glm::fvec4 colour{};
		if (readPythonColourSeq(obj, colour)) {
			return ItemData(colour);
		}
		return {};
	}
	if (PyDict_Check(obj)) {
		if (PyObject* col = PyDict_GetItemString(obj, "colour")) {
			glm::fvec4 colour{};
			if (readPythonColourSeq(col, colour)) {
				return ItemData(colour);
			}
		}
		if (PyObject* cs = PyDict_GetItemString(obj, "checkState")) {
			if ((PyLong_Check(cs) || PyFloat_Check(cs)) && !PyBool_Check(cs)) {
				const long long raw = PyLong_AsLongLong(cs);
				if (!(raw == -1 && PyErr_Occurred())) {
					const int state = std::clamp(static_cast<int>(raw), 0, 2);
					return ItemData(static_cast<Lotte::Gui::CheckState>(state));
				}
				PyErr_Clear();
			}
		}
		if (PyObject* txt = PyDict_GetItemString(obj, "text")) {
			if (PyUnicode_Check(txt)) {
				Py_ssize_t len = 0;
				const char* s = PyUnicode_AsUTF8AndSize(txt, &len);
				if (s != nullptr) {
					return ItemData(std::string(s, static_cast<std::size_t>(len)));
				}
				PyErr_Clear();
			}
		}
	}
	return {};
}

inline PyObject* itemDataToPythonValue(const Lotte::Gui::ItemData& data)
{
	if (data.isText()) {
		return PyUnicode_FromStringAndSize(data.text().data(), static_cast<Py_ssize_t>(data.text().size()));
	}
	if (data.isColour()) {
		const glm::fvec4 c = data.colour();
		PyObject* list = PyList_New(4);
		if (list == nullptr) {
			return nullptr;
		}
		for (int i = 0; i < 4; ++i) {
			PyList_SetItem(list, i, PyFloat_FromDouble(static_cast<double>(c[i])));
		}
		return list;
	}
	if (data.isNumeric()) {
		return PyFloat_FromDouble(data.number());
	}
	Py_RETURN_NONE;
}

inline Lotte::Gui::ItemFlags pythonValueToItemFlags(PyObject* obj)
{
	if (obj == nullptr || obj == Py_None) {
		return 0;
	}
	if (PyLong_Check(obj) && !PyBool_Check(obj)) {
		const unsigned long long v = PyLong_AsUnsignedLongLong(obj);
		if (v == static_cast<unsigned long long>(-1) && PyErr_Occurred()) {
			PyErr_Clear();
			return 0;
		}
		return static_cast<Lotte::Gui::ItemFlags>(static_cast<std::uint32_t>(v));
	}
	if (PyUnicode_Check(obj)) {
		Py_ssize_t len = 0;
		const char* s = PyUnicode_AsUTF8AndSize(obj, &len);
		if (s == nullptr) {
			PyErr_Clear();
			return 0;
		}
		return pythonFlagFromName(std::string_view(s, static_cast<std::size_t>(len)));
	}
	if (PyList_Check(obj) || PyTuple_Check(obj) || PySet_Check(obj) || PyFrozenSet_Check(obj)) {
		PyRef seq(PySequence_Fast(obj, "flags"));
		if (!seq) {
			PyErr_Clear();
			return 0;
		}
		Lotte::Gui::ItemFlags flags = 0;
		const Py_ssize_t n = PySequence_Fast_GET_SIZE(seq.get());
		PyObject** items = PySequence_Fast_ITEMS(seq.get());
		for (Py_ssize_t i = 0; i < n; ++i) {
			if (PyUnicode_Check(items[i])) {
				Py_ssize_t len = 0;
				const char* s = PyUnicode_AsUTF8AndSize(items[i], &len);
				if (s != nullptr) {
					flags |= pythonFlagFromName(std::string_view(s, static_cast<std::size_t>(len)));
				} else {
					PyErr_Clear();
				}
			}
		}
		return flags;
	}
	return 0;
}

} // namespace detail

/**
 * @brief Shared error-contained operation bundle backing @ref PythonListModel, @ref PythonTableModel, and @ref PythonItemModel.
 */
class PythonModelOps {
public:
	/**
	 * @brief Constructs ops rooted at Python object/dict @p target.
	 * @param target Python model receiver.
	 * @param core Optional sandbox core used for @ref AuditScope.
	 * @param callbacks Optional error sink.
	 */
	explicit PythonModelOps(PyObject* target, Core* core = nullptr, PythonModelCallbacks callbacks = {})
		: delegate_(target, core)
		, callbacks_(std::move(callbacks))
	{
	}

	/**
	 * @brief Adopts an existing @ref Delegate.
	 * @param delegate Delegate to move in.
	 * @param callbacks Optional error sink.
	 */
	explicit PythonModelOps(Delegate delegate, PythonModelCallbacks callbacks = {}) noexcept
		: delegate_(std::move(delegate))
		, callbacks_(std::move(callbacks))
	{
	}

	/** @brief Releases the strong Python reference (idempotent). */
	void release() noexcept { delegate_.release(); }

	/** @brief True while bound to a live Python object. */
	bool alive() const noexcept { return delegate_.alive(); }

	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return delegate_; }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return delegate_; }

	/** @brief Queries `rowCount()`. Clamps negative values to 0. */
	int rowCount(const Lotte::Gui::ItemIndex& parent) const noexcept
	{
		(void)parent;
		if (!alive()) {
			return 0;
		}
		try {
			PyObject* raw = nullptr;
			bool found = false;
			if (!delegate_.call("rowCount", nullptr, 0, &raw, &found) || !found) {
				return 0;
			}
			PyRef res(raw);
			if (!PyLong_Check(res.get()) && !PyFloat_Check(res.get())) {
				return 0;
			}
			if (PyBool_Check(res.get())) {
				return 0;
			}
			const long long count = PyLong_AsLongLong(res.get());
			if (count == -1 && PyErr_Occurred()) {
				PyErr_Clear();
				return 0;
			}
			return std::max(static_cast<int>(count), 0);
		} catch (const std::exception& e) {
			reportError("rowCount", e.what());
			return 0;
		}
	}

	/** @brief Queries `columnCount()`, or `columns` property, or @p fallback. */
	int columnCount(const Lotte::Gui::ItemIndex& parent, int fallback) const noexcept
	{
		(void)parent;
		if (!alive()) {
			return 0;
		}
		try {
			if (delegate_.hasMethod("columnCount")) {
				PyObject* raw = nullptr;
				bool found = false;
				if (delegate_.call("columnCount", nullptr, 0, &raw, &found) && found) {
					PyRef res(raw);
					if ((PyLong_Check(res.get()) || PyFloat_Check(res.get())) && !PyBool_Check(res.get())) {
						const long long count = PyLong_AsLongLong(res.get());
						if (!(count == -1 && PyErr_Occurred())) {
							return std::max(static_cast<int>(count), 0);
						}
						PyErr_Clear();
					}
				}
			}
			PyObject* rawCols = nullptr;
			if (delegate_.get("columns", &rawCols)) {
				PyRef cols(rawCols);
				if ((PyLong_Check(cols.get()) || PyFloat_Check(cols.get())) && !PyBool_Check(cols.get())) {
					const long long count = PyLong_AsLongLong(cols.get());
					if (!(count == -1 && PyErr_Occurred())) {
						return std::max(static_cast<int>(count), 0);
					}
					PyErr_Clear();
				}
			}
			return std::max(fallback, 0);
		} catch (const std::exception& e) {
			reportError("columnCount", e.what());
			return 0;
		}
	}

	/** @brief Queries `data(row, column, role, roleName)`. */
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role) const noexcept
	{
		if (!alive() || !index.isValid()) {
			return {};
		}
		try {
			PyRef pRow(PyLong_FromLong(index.row()));
			PyRef pCol(PyLong_FromLong(index.column()));
			PyRef pRole(PyLong_FromLong(static_cast<long>(role)));
			PyRef pRoleName(PyUnicode_FromString(detail::pythonModelRoleName(role)));
			PyObject* argv[4] = { pRow.get(), pCol.get(), pRole.get(), pRoleName.get() };
			PyObject* raw = nullptr;
			bool found = false;
			if (!delegate_.call("data", argv, 4, &raw, &found) || !found) {
				return {};
			}
			PyRef res(raw);
			return detail::pythonValueToItemData(res.get());
		} catch (const std::exception& e) {
			reportError("data", e.what());
			return {};
		}
	}

	/** @brief Calls `setData(row, column, value, role)`. */
	bool setData(const Lotte::Gui::ItemIndex& index,
				 const Lotte::Gui::ItemData& value,
				 Lotte::Gui::ItemRole role) noexcept
	{
		if (!alive() || !index.isValid()) {
			return false;
		}
		try {
			PyRef pRow(PyLong_FromLong(index.row()));
			PyRef pCol(PyLong_FromLong(index.column()));
			PyRef pVal(detail::itemDataToPythonValue(value));
			PyRef pRole(PyLong_FromLong(static_cast<long>(role)));
			if (!pVal) {
				PyErr_Clear();
				return false;
			}
			PyObject* argv[4] = { pRow.get(), pCol.get(), pVal.get(), pRole.get() };
			PyObject* raw = nullptr;
			bool found = false;
			if (!delegate_.call("setData", argv, 4, &raw, &found) || !found) {
				return false;
			}
			PyRef res(raw);
			const int truth = PyObject_IsTrue(res.get());
			if (truth < 0) {
				PyErr_Clear();
				return false;
			}
			return truth != 0;
		} catch (const std::exception& e) {
			reportError("setData", e.what());
			return false;
		}
	}

	/** @brief Queries `flags(row, column)`. Defaults to `Selectable | Enabled` when absent. */
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const noexcept
	{
		if (!alive()) {
			return 0;
		}
		try {
			PyRef pRow(PyLong_FromLong(index.row()));
			PyRef pCol(PyLong_FromLong(index.column()));
			PyObject* argv[2] = { pRow.get(), pCol.get() };
			PyObject* raw = nullptr;
			bool found = false;
			if (!delegate_.call("flags", argv, 2, &raw, &found) || !found) {
				return Lotte::Gui::ItemFlags(Lotte::Gui::ItemFlag::Selectable)
					| Lotte::Gui::ItemFlags(Lotte::Gui::ItemFlag::Enabled);
			}
			PyRef res(raw);
			return detail::pythonValueToItemFlags(res.get());
		} catch (const std::exception& e) {
			reportError("flags", e.what());
			return 0;
		}
	}

	/** @brief Queries `headerData(section, "horizontal"|"vertical", role)`. */
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role) const noexcept
	{
		if (!alive()) {
			return {};
		}
		try {
			PyRef pSec(PyLong_FromLong(section));
			PyRef pOrient(PyUnicode_FromString(
				orientation == Lotte::Gui::ItemOrientation::Horizontal ? "horizontal" : "vertical"));
			PyRef pRole(PyLong_FromLong(static_cast<long>(role)));
			PyObject* argv[3] = { pSec.get(), pOrient.get(), pRole.get() };
			PyObject* raw = nullptr;
			bool found = false;
			if (!delegate_.call("headerData", argv, 3, &raw, &found) || !found) {
				return {};
			}
			PyRef res(raw);
			if (!PyUnicode_Check(res.get())) {
				return {};
			}
			Py_ssize_t len = 0;
			const char* s = PyUnicode_AsUTF8AndSize(res.get(), &len);
			if (s == nullptr) {
				PyErr_Clear();
				return {};
			}
			return std::string(s, static_cast<std::size_t>(len));
		} catch (const std::exception& e) {
			reportError("headerData", e.what());
			return {};
		}
	}

	/** @brief Optional tree helper calling `childId(pRow, pCol, pId, row, col)`. */
	std::uint64_t childId(const Lotte::Gui::ItemIndex& parent, int row, int column) const noexcept
	{
		if (!alive()) {
			return 0u;
		}
		try {
			return delegate_.callOr<std::uint64_t>(
				"childId",
				std::uint64_t{ 0 },
				parent.row(),
				parent.column(),
				parent.internalId(),
				row,
				column);
		} catch (const std::exception& e) {
			reportError("childId", e.what());
			return 0u;
		}
	}

	/** @brief Optional tree helper calling `parent(row, col, id)` returning `(row, col)` / `[row, col]` / `{"row": ..., "column": ...}`. */
	std::optional<std::pair<int, int>> parentCoords(const Lotte::Gui::ItemIndex& child) const noexcept
	{
		if (!alive() || !child.isValid()) {
			return std::nullopt;
		}
		try {
			PyRef pRow(PyLong_FromLong(child.row()));
			PyRef pCol(PyLong_FromLong(child.column()));
			PyRef pId(PyLong_FromUnsignedLongLong(child.internalId()));
			PyObject* argv[3] = { pRow.get(), pCol.get(), pId.get() };
			PyObject* raw = nullptr;
			bool found = false;
			if (!delegate_.call("parent", argv, 3, &raw, &found) || !found) {
				return std::nullopt;
			}
			PyRef res(raw);
			if (res.get() == Py_None) {
				return std::nullopt;
			}
			if (PyList_Check(res.get()) || PyTuple_Check(res.get())) {
				PyRef seq(PySequence_Fast(res.get(), "parent"));
				if (!seq || PySequence_Fast_GET_SIZE(seq.get()) < 2) {
					PyErr_Clear();
					return std::nullopt;
				}
				PyObject** items = PySequence_Fast_ITEMS(seq.get());
				const long long r = PyLong_AsLongLong(items[0]);
				const long long c = PyLong_AsLongLong(items[1]);
				if (PyErr_Occurred()) {
					PyErr_Clear();
					return std::nullopt;
				}
				if (r >= 0 && c >= 0) {
					return std::pair<int, int>{ static_cast<int>(r), static_cast<int>(c) };
				}
				return std::nullopt;
			}
			if (PyDict_Check(res.get())) {
				PyObject* rv = PyDict_GetItemString(res.get(), "row");
				PyObject* cv = PyDict_GetItemString(res.get(), "column");
				if (rv != nullptr && cv != nullptr) {
					const long long r = PyLong_AsLongLong(rv);
					const long long c = PyLong_AsLongLong(cv);
					if (PyErr_Occurred()) {
						PyErr_Clear();
						return std::nullopt;
					}
					if (r >= 0 && c >= 0) {
						return std::pair<int, int>{ static_cast<int>(r), static_cast<int>(c) };
					}
				}
			}
			return std::nullopt;
		} catch (const std::exception& e) {
			reportError("parent", e.what());
			return std::nullopt;
		}
	}

private:
	void reportError(std::string_view method, std::string_view message) const noexcept
	{
		if (callbacks_.onError) {
			try {
				callbacks_.onError(method, message);
			} catch (...) {
			}
		}
	}

	mutable Delegate delegate_;
	PythonModelCallbacks callbacks_{};
};

/** @brief Flat one-column `Lotte::Gui::AbstractListModel` delegated to a Python object. */
class PythonListModel final : public Lotte::Gui::AbstractListModel {
public:
	explicit PythonListModel(PyObject* target, Core* core = nullptr, PythonModelCallbacks callbacks = {})
		: ops_(target, core, std::move(callbacks))
	{
	}

	explicit PythonListModel(Delegate delegate, PythonModelCallbacks callbacks = {}) noexcept
		: ops_(std::move(delegate), std::move(callbacks))
	{
	}

	int rowCount(const Lotte::Gui::ItemIndex& parent = {}) const override { return ops_.rowCount(parent); }
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.data(index, role);
	}
	bool setData(const Lotte::Gui::ItemIndex& index,
				 Lotte::Gui::ItemData value,
				 Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Edit) override
	{
		return ops_.setData(index, value, role);
	}
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const override
	{
		return ops_.flags(index);
	}
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.headerData(section, orientation, role);
	}

	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::modelReset. */
	void notifyReset() { modelReset.emit(); }
	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle. */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Releases the strong Python reference before teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Python object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	mutable PythonModelOps ops_;
};

/** @brief Flat multi-column `Lotte::Gui::AbstractTableModel` delegated to a Python object. */
class PythonTableModel final : public Lotte::Gui::AbstractTableModel {
public:
	explicit PythonTableModel(PyObject* target, int fallbackColumns = 0, Core* core = nullptr, PythonModelCallbacks callbacks = {})
		: Lotte::Gui::AbstractTableModel(fallbackColumns)
		, ops_(target, core, std::move(callbacks))
	{
	}

	explicit PythonTableModel(Delegate delegate, int fallbackColumns = 0, PythonModelCallbacks callbacks = {}) noexcept
		: Lotte::Gui::AbstractTableModel(fallbackColumns)
		, ops_(std::move(delegate), std::move(callbacks))
	{
	}

	int rowCount(const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		return parent.isValid() ? 0 : ops_.rowCount(parent);
	}
	int columnCount(const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		return parent.isValid() ? 0 : ops_.columnCount(parent, tableColumnCount());
	}
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.data(index, role);
	}
	bool setData(const Lotte::Gui::ItemIndex& index,
				 Lotte::Gui::ItemData value,
				 Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Edit) override
	{
		return ops_.setData(index, value, role);
	}
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const override
	{
		return ops_.flags(index);
	}
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.headerData(section, orientation, role);
	}

	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::modelReset. */
	void notifyReset() { modelReset.emit(); }
	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle. */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Releases the strong Python reference before teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Python object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	mutable PythonModelOps ops_;
};

/** @brief Hierarchical or custom `Lotte::Gui::AbstractItemModel` delegated to a Python object. */
class PythonItemModel final : public Lotte::Gui::AbstractItemModel {
public:
	explicit PythonItemModel(PyObject* target, int fallbackColumns = 1, Core* core = nullptr, PythonModelCallbacks callbacks = {})
		: fallbackColumns_(std::max(fallbackColumns, 0))
		, ops_(target, core, std::move(callbacks))
	{
	}

	explicit PythonItemModel(Delegate delegate, int fallbackColumns = 1, PythonModelCallbacks callbacks = {}) noexcept
		: fallbackColumns_(std::max(fallbackColumns, 0))
		, ops_(std::move(delegate), std::move(callbacks))
	{
	}

	Lotte::Gui::ItemIndex index(int row,
								int column,
								const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		if (row < 0 || column < 0 || row >= rowCount(parent) || column >= columnCount(parent)) {
			return {};
		}
		return createIndex(row, column, ops_.childId(parent, row, column));
	}

	Lotte::Gui::ItemIndex parent(const Lotte::Gui::ItemIndex& child) const override
	{
		const auto coords = ops_.parentCoords(child);
		if (!coords.has_value()) {
			return {};
		}
		return createIndex(coords->first, coords->second, 0u);
	}

	int rowCount(const Lotte::Gui::ItemIndex& parent = {}) const override { return ops_.rowCount(parent); }
	int columnCount(const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		return ops_.columnCount(parent, fallbackColumns_);
	}
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.data(index, role);
	}
	bool setData(const Lotte::Gui::ItemIndex& index,
				 Lotte::Gui::ItemData value,
				 Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Edit) override
	{
		return ops_.setData(index, value, role);
	}
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const override
	{
		return ops_.flags(index);
	}
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.headerData(section, orientation, role);
	}

	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::modelReset. */
	void notifyReset() { modelReset.emit(); }
	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle. */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Releases the strong Python reference before teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Python object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	int fallbackColumns_ = 1;
	mutable PythonModelOps ops_;
};

} // namespace Mh::Scripting::Python

#endif // MH_SCRIPTING_PYTHON_PYTHONITEMMODEL_HPP
