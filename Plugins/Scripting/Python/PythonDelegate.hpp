#ifndef MH_SCRIPTING_PYTHON_PYTHONDELEGATE_HPP
#define MH_SCRIPTING_PYTHON_PYTHONDELEGATE_HPP
/**
 * @file PythonDelegate.hpp
 * @brief CPython delegation bridge paralleling `QuickJS/JsDelegate.hpp`.
 *
 * Owns a strong `Py_INCREF` reference to a Python object or `dict` option bag and runs
 * every lookup and callback inside the owning `Core`'s @ref Mh::Scripting::Python::AuditScope so sandbox audit
 * hooks stay active during reverse C++ -> Python calls.
 */
#include <Scripting/Python/PythonBindingRuntime.hpp>
#include <Scripting/Python/PythonCompat.hpp>
#include <Scripting/Python/PythonCore.hpp>
#include <Scripting/ScriptingLib.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace Mh::Scripting::Python {

/**
 * @brief One refcounted Python object or `dict` option bag a native class delegates to.
 *
 * Non-copyable and move-only. Call @ref release() (or destroy the delegate) before
 * shutting down the owning sandbox.
 */
class MH_SCRIPTING_PYTHON_API Delegate {
public:
	/** @brief Constructs an unbound (dead) delegate. */
	Delegate() noexcept = default;

	/**
	 * @brief Takes a strong reference to @p target and captures @p core for audit scoping.
	 * @param target Python object or `dict` (`nullptr` or `Py_None` leaves unbound).
	 * @param core Optional owning sandbox core; defaults to `Core::activeAuditCore()`.
	 */
	explicit Delegate(PyObject* target, Core* core = nullptr);

	/** @brief Releases the held `PyObject*` reference if @ref release() has not yet run. */
	~Delegate() noexcept;

	Delegate(const Delegate&) = delete;
	Delegate& operator=(const Delegate&) = delete;

	/** @brief Transfers ownership of the strong Python reference. */
	Delegate(Delegate&& other) noexcept;
	/** @brief Releases any current reference and transfers ownership from @p other. */
	Delegate& operator=(Delegate&& other) noexcept;

	/** @brief Releases the strong reference immediately (idempotent). */
	void release() noexcept;

	/** @brief True while bound to a live non-`None` Python object or `dict`. */
	bool alive() const noexcept { return target_ != nullptr; }

	/** @brief Returns the borrowed Python target pointer, or null when unbound. */
	PyObject* object() const noexcept { return target_; }

	/** @brief Returns the associated sandbox core used for @ref AuditScope, or null. */
	Core* core() const noexcept { return core_; }

	/**
	 * @brief Reports whether @p name resolves to a callable attribute or `dict` entry.
	 * @param name Method or key name.
	 * @return True when alive and callable.
	 */
	bool hasMethod(const char* name) const;

	/**
	 * @brief Calls `target.name(*args)` or `target[name](*args)` for a `dict`.
	 * @param name Method or `dict` key name.
	 * @param args Borrowed argument pointer array (may be null when @p nargs is 0).
	 * @param nargs Number of positional arguments.
	 * @param result Optional out-parameter receiving a **new** `PyObject*` reference; decref'd when null.
	 * @param found Optional flag set to false when unbound or attribute/key is absent or not callable.
	 * @return True when a callable method was found and ran without raising.
	 * @throws std::runtime_error When Python raises an exception.
	 */
	bool call(const char* name, PyObject* const* args, Py_ssize_t nargs,
			  PyObject** result = nullptr, bool* found = nullptr) const;

	/**
	 * @brief Reads a property from a `dict` or object attribute.
	 * @param name Property name.
	 * @param result Receives a **new** `PyObject*` reference (or null).
	 * @return True when found and not `None`.
	 */
	bool get(const char* name, PyObject** result) const;

	/**
	 * @brief Writes a property on a `dict` or object attribute (does not steal @p value).
	 * @param name Property name.
	 * @param value Borrowed value reference.
	 */
	void set(const char* name, PyObject* value) const;

	/**
	 * @brief Converts a borrowed Python object to a UTF-8 string.
	 * @param value Borrowed Python value.
	 * @return UTF-8 string copy.
	 */
	std::string stringOf(PyObject* value) const;

	/**
	 * @brief Calls a Python delegate method with typed C++ arguments and decodes its return value.
	 * @tparam Ret Expected C++ return type supported by @ref PythonValueCodec.
	 * @tparam Args Argument types supported by @ref PythonValueCodec.
	 * @param name Method or `dict` key name.
	 * @param args Arguments converted via @ref PythonValueCodec.
	 * @return Decoded value, or `std::nullopt` when unbound or method is absent.
	 * @throws std::runtime_error On Python exception or type conversion mismatch.
	 */
	template <typename Ret, typename... Args>
	std::optional<Ret> tryCall(const char* name, const Args&... args) const
	{
		if (!alive()) {
			return std::nullopt;
		}
		AuditScope audit(core_);
		std::array<PyRef, sizeof...(Args) == 0 ? 1 : sizeof...(Args)> ownedArgs{};
		std::array<PyObject*, sizeof...(Args) == 0 ? 1 : sizeof...(Args)> rawArgs{};
		if constexpr (sizeof...(Args) > 0) {
			std::size_t idx = 0;
			([&]() {
				PyObject* encoded = PythonValueCodec<std::decay_t<Args>>::toPy(args);
				if (encoded == nullptr) {
					throw std::runtime_error(takePythonErrorString());
				}
				ownedArgs[idx] = PyRef(encoded);
				rawArgs[idx] = encoded;
				++idx;
			}(), ...);
		}

		PyObject* rawResult = nullptr;
		bool found = false;
		if (!call(name, sizeof...(Args) == 0 ? nullptr : rawArgs.data(),
				  static_cast<Py_ssize_t>(sizeof...(Args)), &rawResult, &found)
			|| !found) {
			return std::nullopt;
		}
		PyRef result(rawResult);
		return PythonValueCodec<std::decay_t<Ret>>::fromPy(result.get());
	}

	/**
	 * @brief Calls a Python delegate method ignoring its return value.
	 * @tparam Args Argument types supported by @ref PythonValueCodec.
	 * @param name Method or `dict` key name.
	 * @param args Arguments converted via @ref PythonValueCodec.
	 * @return True when found and invoked; false when unbound or absent.
	 */
	template <typename... Args>
	bool tryCallVoid(const char* name, const Args&... args) const
	{
		if (!alive()) {
			return false;
		}
		AuditScope audit(core_);
		std::array<PyRef, sizeof...(Args) == 0 ? 1 : sizeof...(Args)> ownedArgs{};
		std::array<PyObject*, sizeof...(Args) == 0 ? 1 : sizeof...(Args)> rawArgs{};
		if constexpr (sizeof...(Args) > 0) {
			std::size_t idx = 0;
			([&]() {
				PyObject* encoded = PythonValueCodec<std::decay_t<Args>>::toPy(args);
				if (encoded == nullptr) {
					throw std::runtime_error(takePythonErrorString());
				}
				ownedArgs[idx] = PyRef(encoded);
				rawArgs[idx] = encoded;
				++idx;
			}(), ...);
		}

		bool found = false;
		return call(name, sizeof...(Args) == 0 ? nullptr : rawArgs.data(),
					static_cast<Py_ssize_t>(sizeof...(Args)), nullptr, &found)
			&& found;
	}

	/**
	 * @brief Calls a Python delegate method or returns @p fallback when unbound or absent.
	 * @tparam Ret Expected return type.
	 * @tparam Args Argument types supported by @ref PythonValueCodec.
	 * @param name Method or `dict` key name.
	 * @param fallback Value returned when unbound or absent.
	 * @param args Arguments converted via @ref PythonValueCodec.
	 * @return Return value or @p fallback.
	 */
	template <typename Ret, typename... Args>
	Ret callOr(const char* name, Ret fallback, const Args&... args) const
	{
		if (auto result = tryCall<Ret>(name, args...)) {
			return *result;
		}
		return fallback;
	}

private:
	PyObject* lookupMember(const char* name, bool& exists) const;

	PyObject* target_ = nullptr;
	Core* core_ = nullptr;
};

} // namespace Mh::Scripting::Python

#endif // MH_SCRIPTING_PYTHON_PYTHONDELEGATE_HPP
