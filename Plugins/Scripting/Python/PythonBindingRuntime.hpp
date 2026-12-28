#ifndef MH_SCRIPTING_PYTHON_PYTHONBINDINGRUNTIME_HPP
#define MH_SCRIPTING_PYTHON_PYTHONBINDINGRUNTIME_HPP
/**
 * @file PythonBindingRuntime.hpp
 * @brief CPython C API codec and native-holder helpers for generated `mh.scripting/1` wrappers.
 */
#include <Scripting/Python/PythonCompat.hpp>
#include <Scripting/Python/PythonCore.hpp>
#include <Scripting/QuickJS/JsBindingCommon.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Mh::Scripting::Python {

/** @brief Small RAII owner for a `PyObject*` reference. */
class PyRef {
public:
	PyRef() = default;
	explicit PyRef(PyObject* obj) noexcept : obj_(obj) {}
	~PyRef() { Py_XDECREF(obj_); }
	PyRef(const PyRef&) = delete;
	PyRef& operator=(const PyRef&) = delete;
	PyRef(PyRef&& other) noexcept : obj_(other.obj_) { other.obj_ = nullptr; }
	PyRef& operator=(PyRef&& other) noexcept
	{
		if (this != &other) {
			Py_XDECREF(obj_);
			obj_ = other.obj_;
			other.obj_ = nullptr;
		}
		return *this;
	}
	PyObject* get() const noexcept { return obj_; }
	PyObject* release() noexcept
	{
		PyObject* tmp = obj_;
		obj_ = nullptr;
		return tmp;
	}
	explicit operator bool() const noexcept { return obj_ != nullptr; }

private:
	PyObject* obj_ = nullptr;
};

/** @brief Translates the active C++ exception into a Python exception indicator. */
inline void translateCurrentPythonException() noexcept
{
	try {
		throw;
	} catch (const std::invalid_argument& e) {
		PyErr_SetString(PyExc_TypeError, e.what());
	} catch (const std::out_of_range& e) {
		PyErr_SetString(PyExc_ValueError, e.what());
	} catch (const std::exception& e) {
		PyErr_SetString(PyExc_RuntimeError, e.what());
	} catch (...) {
		PyErr_SetString(PyExc_RuntimeError, "Unknown C++ exception");
	}
}

/** @brief Runs @p fn returning `PyObject*`, converting C++ exceptions cleanly. */
template <typename Fn>
inline PyObject* pythonBoundaryCall(Fn&& fn) noexcept
{
	try {
		return fn();
	} catch (...) {
		translateCurrentPythonException();
		return nullptr;
	}
}

/** @brief Runs @p fn returning `int` (`0`/`-1` for setters), converting C++ exceptions cleanly. */
template <typename Fn>
inline int pythonBoundarySetter(Fn&& fn) noexcept
{
	try {
		return fn();
	} catch (...) {
		translateCurrentPythonException();
		return -1;
	}
}

/** @brief Ownership mode for a C++ object wrapped by @ref PythonNativeHolder. */
enum class PythonNativeOwnership {
	Unique,
	Shared,
	Borrowed
};

/** @brief Typed wrapper holder storing a `Unique`, `Shared`, or `Borrowed` C++ instance. */
template <typename T, PythonNativeOwnership Ownership = PythonNativeOwnership::Shared>
class PythonNativeHolder final : public PythonHolderBase {
public:
	using ValueType = T;
	static constexpr PythonNativeOwnership ownership = Ownership;

	PythonNativeHolder(void* core, std::unique_ptr<T> ptr)
		requires (Ownership == PythonNativeOwnership::Unique)
		: unique_(std::move(ptr))
	{
		registerHolder(core, this);
	}

	PythonNativeHolder(void* core, std::shared_ptr<T> ptr)
		requires (Ownership == PythonNativeOwnership::Shared)
		: shared_(std::move(ptr))
	{
		registerHolder(core, this);
	}

	PythonNativeHolder(void* core, T* ptr)
		requires (Ownership == PythonNativeOwnership::Borrowed)
		: borrowed_(ptr)
	{
		registerHolder(core, this);
	}

	~PythonNativeHolder() override
	{
		connections_.disconnectAll();
		unregisterHolder(this);
	}

	PythonNativeHolder(const PythonNativeHolder&) = delete;
	PythonNativeHolder& operator=(const PythonNativeHolder&) = delete;

	T* raw() const noexcept
	{
		if constexpr (Ownership == PythonNativeOwnership::Unique) {
			return unique_.get();
		} else if constexpr (Ownership == PythonNativeOwnership::Shared) {
			return shared_.get();
		} else {
			return borrowed_;
		}
	}

	bool isDisposed() const noexcept override { return raw() == nullptr; }

	void dispose() noexcept override
	{
		ConnectionBag localConnections = std::move(connections_);
		std::unique_ptr<T> localUnique;
		std::shared_ptr<T> localShared;
		if constexpr (Ownership == PythonNativeOwnership::Unique) {
			localUnique = std::move(unique_);
		} else if constexpr (Ownership == PythonNativeOwnership::Shared) {
			localShared = std::move(shared_);
		} else {
			borrowed_ = nullptr;
		}
		localConnections.disconnectAll();
	}

private:
	std::unique_ptr<T> unique_{};
	std::shared_ptr<T> shared_{};
	T* borrowed_ = nullptr;
};

/** @brief CPython object layout wrapping a heap-allocated @ref PythonNativeHolder. */
template <typename Holder>
struct PythonObjectWrapper {
	PyObject_HEAD
	Holder* holder;
};

/** @brief `tp_dealloc` releasing and deleting the wrapped @ref PythonNativeHolder. */
template <typename Holder>
inline void pythonHolderDealloc(PyObject* self) noexcept
{
	auto* wrapper = reinterpret_cast<PythonObjectWrapper<Holder>*>(self);
	if (wrapper->holder != nullptr) {
		Holder* h = wrapper->holder;
		wrapper->holder = nullptr;
		PythonHolderBase::unregisterHolder(h);
		h->dispose();
		delete h;
	}
	Py_TYPE(self)->tp_free(self);
}

/** @brief Validates and returns a live holder pointer from @p self. */
template <typename Holder>
inline Holder* requirePythonHolder(PyObject* self)
{
	auto* wrapper = reinterpret_cast<PythonObjectWrapper<Holder>*>(self);
	if (wrapper == nullptr || wrapper->holder == nullptr) {
		throw std::invalid_argument("Invalid native receiver object");
	}
	if (wrapper->holder->isDisposed()) {
		throw std::invalid_argument("Native object has been disposed");
	}
	return wrapper->holder;
}

/** @brief Idempotent `dispose()` method helper. */
template <typename Holder>
inline PyObject* pythonDisposeMethod(PyObject* self, PyObject*) noexcept
{
	auto* wrapper = reinterpret_cast<PythonObjectWrapper<Holder>*>(self);
	if (wrapper != nullptr && wrapper->holder != nullptr) {
		wrapper->holder->dispose();
	}
	Py_RETURN_NONE;
}

/** @brief Read-only `valid` property getter helper. */
template <typename Holder>
inline PyObject* pythonValidGetter(PyObject* self, void*) noexcept
{
	auto* wrapper = reinterpret_cast<PythonObjectWrapper<Holder>*>(self);
	if (wrapper == nullptr || wrapper->holder == nullptr || wrapper->holder->isDisposed()) {
		Py_RETURN_FALSE;
	}
	if constexpr (requires(const typename Holder::ValueType& o) {
		{ o.isValid() } -> std::convertible_to<bool>;
	}) {
		return PyBool_FromLong(wrapper->holder->raw()->isValid() ? 1 : 0);
	} else {
		Py_RETURN_TRUE;
	}
}

// ─── Typed CPython value codec ───────────────────────────────────────────────

/** @brief Primary template for CPython `PyObject*` marshalling. */
template <typename T>
struct PythonValueCodec;

/** @brief Codec specialization for `bool`. */
template <>
struct PythonValueCodec<bool> {
	static PyObject* toPy(bool value) { return PyBool_FromLong(value ? 1 : 0); }
	static bool fromPy(PyObject* obj)
	{
		const int t = PyObject_IsTrue(obj);
		if (t < 0) throw std::invalid_argument("Expected a boolean value");
		return t != 0;
	}
};

/** @brief Codec specialization for integral types (excluding `bool`). */
template <std::integral T>
	requires (!std::same_as<T, bool>)
struct PythonValueCodec<T> {
	static PyObject* toPy(T value)
	{
		if constexpr (std::is_signed_v<T>) {
			return PyLong_FromLongLong(static_cast<long long>(value));
		} else {
			return PyLong_FromUnsignedLongLong(static_cast<unsigned long long>(value));
		}
	}
	static T fromPy(PyObject* obj)
	{
		if constexpr (std::is_signed_v<T>) {
			const long long v = PyLong_AsLongLong(obj);
			if (v == -1 && PyErr_Occurred()) {
				PyErr_Clear();
				throw std::invalid_argument("Expected a signed integer");
			}
			return static_cast<T>(v);
		} else {
			const unsigned long long v = PyLong_AsUnsignedLongLong(obj);
			if (v == static_cast<unsigned long long>(-1) && PyErr_Occurred()) {
				PyErr_Clear();
				throw std::invalid_argument("Expected an unsigned integer");
			}
			return static_cast<T>(v);
		}
	}
};

/** @brief Codec specialization for floating-point types. */
template <std::floating_point T>
struct PythonValueCodec<T> {
	static PyObject* toPy(T value) { return PyFloat_FromDouble(static_cast<double>(value)); }
	static T fromPy(PyObject* obj)
	{
		const double v = PyFloat_AsDouble(obj);
		if (v == -1.0 && PyErr_Occurred()) {
			PyErr_Clear();
			throw std::invalid_argument("Expected a number");
		}
		return static_cast<T>(v);
	}
};

/** @brief Codec specialization for `std::string`. */
template <>
struct PythonValueCodec<std::string> {
	static PyObject* toPy(const std::string& value)
	{
		return PyUnicode_FromStringAndSize(value.data(), static_cast<Py_ssize_t>(value.size()));
	}
	static std::string fromPy(PyObject* obj)
	{
		if (!PyUnicode_Check(obj)) {
			throw std::invalid_argument("Expected a str");
		}
		Py_ssize_t len = 0;
		const char* s = PyUnicode_AsUTF8AndSize(obj, &len);
		if (s == nullptr) {
			PyErr_Clear();
			throw std::invalid_argument("Invalid UTF-8 string");
		}
		return std::string(s, static_cast<std::size_t>(len));
	}
};

/** @brief Codec specialization for `std::string_view`. */
template <>
struct PythonValueCodec<std::string_view> {
	static PyObject* toPy(std::string_view value)
	{
		return PyUnicode_FromStringAndSize(value.data(), static_cast<Py_ssize_t>(value.size()));
	}
	static std::string fromPy(PyObject* obj) { return PythonValueCodec<std::string>::fromPy(obj); }
};

/** @brief Codec specialization for raw byte buffers (`bytes`). */
template <>
struct PythonValueCodec<std::vector<std::byte>> {
	static PyObject* toPy(const std::vector<std::byte>& value)
	{
		return PyBytes_FromStringAndSize(
			reinterpret_cast<const char*>(value.data()),
			static_cast<Py_ssize_t>(value.size()));
	}
	static std::vector<std::byte> fromPy(PyObject* obj)
	{
		if (!PyBytes_Check(obj)) {
			throw std::invalid_argument("Expected bytes");
		}
		char* buf = nullptr;
		Py_ssize_t len = 0;
		if (PyBytes_AsStringAndSize(obj, &buf, &len) < 0) {
			PyErr_Clear();
			throw std::invalid_argument("Failed to read bytes");
		}
		const auto* ptr = reinterpret_cast<const std::byte*>(buf);
		return std::vector<std::byte>(ptr, ptr + len);
	}
};

/** @brief Codec specialization for `std::optional<T>`. */
template <typename T>
struct PythonValueCodec<std::optional<T>> {
	static PyObject* toPy(const std::optional<T>& value)
	{
		if (!value.has_value()) {
			Py_RETURN_NONE;
		}
		return PythonValueCodec<std::decay_t<T>>::toPy(*value);
	}
	static std::optional<T> fromPy(PyObject* obj)
	{
		if (obj == Py_None) {
			return std::nullopt;
		}
		return PythonValueCodec<std::decay_t<T>>::fromPy(obj);
	}
};

/** @brief Codec specialization for opt-in enum types via @ref EnumTraits. */
template <typename E>
	requires (std::is_enum_v<E> && EnumTraits<E>::enabled)
struct PythonValueCodec<E> {
	static PyObject* toPy(E value)
	{
		const std::string_view name = EnumTraits<E>::descriptor().toString(value);
		return PyUnicode_FromStringAndSize(name.data(), static_cast<Py_ssize_t>(name.size()));
	}
	static E fromPy(PyObject* obj)
	{
		const auto& desc = EnumTraits<E>::descriptor();
		if (PyUnicode_Check(obj)) {
			return desc.fromString(PythonValueCodec<std::string>::fromPy(obj));
		}
		if (PyLong_Check(obj)) {
			return desc.fromInteger(static_cast<std::int64_t>(PyLong_AsLongLong(obj)));
		}
		throw std::invalid_argument(std::string("Expected str or int for ") + desc.typeName);
	}
};

/** @brief Codec specialization for opt-in bitflag types via @ref FlagsTraits. */
template <typename E>
	requires ((std::is_enum_v<E> || std::is_unsigned_v<E>) && FlagsTraits<E>::enabled)
struct PythonValueCodec<E> {
	static PyObject* toPy(E value)
	{
		return PyLong_FromUnsignedLongLong(FlagsTraits<E>::descriptor().toMask(value));
	}
	static E fromPy(PyObject* obj)
	{
		return FlagsTraits<E>::descriptor().fromMask(PythonValueCodec<std::uint64_t>::fromPy(obj));
	}
};

namespace detail {

template <typename Vec, std::size_t N>
inline PyObject* toPyVec(const Vec& v)
{
	PyObject* list = PyList_New(static_cast<Py_ssize_t>(N));
	for (std::size_t i = 0; i < N; ++i) {
		PyList_SetItem(list, static_cast<Py_ssize_t>(i),
					   PyFloat_FromDouble(static_cast<double>(v[static_cast<typename Vec::length_type>(i)])));
	}
	return list;
}

template <typename Vec, std::size_t N>
inline Vec fromPyVec(PyObject* obj)
{
	PyRef seq(PySequence_Fast(obj, "Expected a sequence of numbers"));
	if (!seq || PySequence_Fast_GET_SIZE(seq.get()) < static_cast<Py_ssize_t>(N)) {
		PyErr_Clear();
		throw std::invalid_argument("Expected a sequence of numeric components");
	}
	Vec out{};
	PyObject** items = PySequence_Fast_ITEMS(seq.get());
	for (std::size_t i = 0; i < N; ++i) {
		out[static_cast<typename Vec::length_type>(i)] = static_cast<typename Vec::value_type>(
			PythonValueCodec<double>::fromPy(items[i]));
	}
	return out;
}

} // namespace detail

/** @brief Codec specialization for `glm::vec2`. */
template <> struct PythonValueCodec<glm::vec2> {
	static PyObject* toPy(const glm::vec2& v) { return detail::toPyVec<glm::vec2, 2>(v); }
	static glm::vec2 fromPy(PyObject* obj) { return detail::fromPyVec<glm::vec2, 2>(obj); }
};

/** @brief Codec specialization for `glm::vec3`. */
template <> struct PythonValueCodec<glm::vec3> {
	static PyObject* toPy(const glm::vec3& v) { return detail::toPyVec<glm::vec3, 3>(v); }
	static glm::vec3 fromPy(PyObject* obj) { return detail::fromPyVec<glm::vec3, 3>(obj); }
};

/** @brief Codec specialization for `glm::vec4`. */
template <> struct PythonValueCodec<glm::vec4> {
	static PyObject* toPy(const glm::vec4& v) { return detail::toPyVec<glm::vec4, 4>(v); }
	static glm::vec4 fromPy(PyObject* obj) { return detail::fromPyVec<glm::vec4, 4>(obj); }
};

/** @brief Codec specialization for `glm::ivec2`. */
template <> struct PythonValueCodec<glm::ivec2> {
	static PyObject* toPy(const glm::ivec2& v) { return detail::toPyVec<glm::ivec2, 2>(v); }
	static glm::ivec2 fromPy(PyObject* obj) { return detail::fromPyVec<glm::ivec2, 2>(obj); }
};

/** @brief Codec specialization for `glm::uvec2`. */
template <> struct PythonValueCodec<glm::uvec2> {
	static PyObject* toPy(const glm::uvec2& v) { return detail::toPyVec<glm::uvec2, 2>(v); }
	static glm::uvec2 fromPy(PyObject* obj) { return detail::fromPyVec<glm::uvec2, 2>(obj); }
};

/** @brief Codec specialization for `glm::quat`. */
template <> struct PythonValueCodec<glm::quat> {
	static PyObject* toPy(const glm::quat& q)
	{
		PyObject* list = PyList_New(4);
		PyList_SetItem(list, 0, PyFloat_FromDouble(q.x));
		PyList_SetItem(list, 1, PyFloat_FromDouble(q.y));
		PyList_SetItem(list, 2, PyFloat_FromDouble(q.z));
		PyList_SetItem(list, 3, PyFloat_FromDouble(q.w));
		return list;
	}
	static glm::quat fromPy(PyObject* obj)
	{
		const glm::vec4 v = detail::fromPyVec<glm::vec4, 4>(obj);
		return glm::quat(v.w, v.x, v.y, v.z);
	}
};

/** @brief Codec specialization for `glm::mat4`. */
template <> struct PythonValueCodec<glm::mat4> {
	static PyObject* toPy(const glm::mat4& m)
	{
		PyObject* list = PyList_New(16);
		for (int c = 0; c < 4; ++c) {
			for (int r = 0; r < 4; ++r) {
				PyList_SetItem(list, c * 4 + r, PyFloat_FromDouble(m[c][r]));
			}
		}
		return list;
	}
	static glm::mat4 fromPy(PyObject* obj)
	{
		PyRef seq(PySequence_Fast(obj, "Expected a 16-element sequence for mat4"));
		if (!seq || PySequence_Fast_GET_SIZE(seq.get()) < 16) {
			PyErr_Clear();
			throw std::invalid_argument("Expected a 16-element sequence for mat4");
		}
		glm::mat4 m(1.0f);
		PyObject** items = PySequence_Fast_ITEMS(seq.get());
		for (int c = 0; c < 4; ++c) {
			for (int r = 0; r < 4; ++r) {
				m[c][r] = static_cast<float>(PythonValueCodec<double>::fromPy(items[c * 4 + r]));
			}
		}
		return m;
	}
};

/** @brief Codec specialization for `std::vector<T>`. */
template <typename T>
	requires (!std::same_as<T, std::byte>)
struct PythonValueCodec<std::vector<T>> {
	static PyObject* toPy(const std::vector<T>& v)
	{
		PyObject* list = PyList_New(static_cast<Py_ssize_t>(v.size()));
		for (std::size_t i = 0; i < v.size(); ++i) {
			PyObject* item = PythonValueCodec<std::decay_t<T>>::toPy(v[i]);
			if (item == nullptr) {
				Py_DECREF(list);
				return nullptr;
			}
			PyList_SetItem(list, static_cast<Py_ssize_t>(i), item);
		}
		return list;
	}
	static std::vector<T> fromPy(PyObject* obj)
	{
		PyRef seq(PySequence_Fast(obj, "Expected a sequence"));
		if (!seq) {
			PyErr_Clear();
			throw std::invalid_argument("Expected a sequence");
		}
		const Py_ssize_t len = PySequence_Fast_GET_SIZE(seq.get());
		PyObject** items = PySequence_Fast_ITEMS(seq.get());
		std::vector<T> out;
		out.reserve(static_cast<std::size_t>(len));
		for (Py_ssize_t i = 0; i < len; ++i) {
			out.push_back(PythonValueCodec<std::decay_t<T>>::fromPy(items[i]));
		}
		return out;
	}
};

/** @brief Codec specialization for `std::array<T, N>`. */
template <typename T, std::size_t N>
struct PythonValueCodec<std::array<T, N>> {
	static PyObject* toPy(const std::array<T, N>& arr)
	{
		PyObject* list = PyList_New(static_cast<Py_ssize_t>(N));
		for (std::size_t i = 0; i < N; ++i) {
			PyObject* item = PythonValueCodec<std::decay_t<T>>::toPy(arr[i]);
			if (item == nullptr) {
				Py_DECREF(list);
				return nullptr;
			}
			PyList_SetItem(list, static_cast<Py_ssize_t>(i), item);
		}
		return list;
	}
	static std::array<T, N> fromPy(PyObject* obj)
	{
		PyRef seq(PySequence_Fast(obj, "Expected a fixed-length sequence"));
		if (!seq || PySequence_Fast_GET_SIZE(seq.get()) < static_cast<Py_ssize_t>(N)) {
			PyErr_Clear();
			throw std::invalid_argument("Expected a fixed-length sequence");
		}
		PyObject** items = PySequence_Fast_ITEMS(seq.get());
		std::array<T, N> out{};
		for (std::size_t i = 0; i < N; ++i) {
			out[i] = PythonValueCodec<std::decay_t<T>>::fromPy(items[i]);
		}
		return out;
	}
};

/** @brief Codec specialization for `std::map<K, V>`. */
template <typename K, typename V>
struct PythonValueCodec<std::map<K, V>> {
	static PyObject* toPy(const std::map<K, V>& m)
	{
		PyObject* dict = PyDict_New();
		for (const auto& [k, v] : m) {
			PyRef pk(PythonValueCodec<std::decay_t<K>>::toPy(k));
			PyRef pv(PythonValueCodec<std::decay_t<V>>::toPy(v));
			if (!pk || !pv || PyDict_SetItem(dict, pk.get(), pv.get()) < 0) {
				Py_DECREF(dict);
				return nullptr;
			}
		}
		return dict;
	}
	static std::map<K, V> fromPy(PyObject* obj)
	{
		if (!PyDict_Check(obj)) {
			throw std::invalid_argument("Expected a dict");
		}
		std::map<K, V> out;
		PyObject* key = nullptr;
		PyObject* val = nullptr;
		Py_ssize_t pos = 0;
		while (PyDict_Next(obj, &pos, &key, &val)) {
			out.emplace(PythonValueCodec<std::decay_t<K>>::fromPy(key),
						PythonValueCodec<std::decay_t<V>>::fromPy(val));
		}
		return out;
	}
};

/** @brief Codec specialization for `std::set<T>`. */
template <typename T>
struct PythonValueCodec<std::set<T>> {
	static PyObject* toPy(const std::set<T>& s)
	{
		PyObject* setObj = PySet_New(nullptr);
		for (const auto& elem : s) {
			PyRef item(PythonValueCodec<std::decay_t<T>>::toPy(elem));
			if (!item || PySet_Add(setObj, item.get()) < 0) {
				Py_DECREF(setObj);
				return nullptr;
			}
		}
		return setObj;
	}
	static std::set<T> fromPy(PyObject* obj)
	{
		auto vec = PythonValueCodec<std::vector<T>>::fromPy(obj);
		return std::set<T>(vec.begin(), vec.end());
	}
};

} // namespace Mh::Scripting::Python

#endif // MH_SCRIPTING_PYTHON_PYTHONBINDINGRUNTIME_HPP
