#ifndef MH_SCRIPTING_RUBY_RUBYDELEGATE_HPP
#define MH_SCRIPTING_RUBY_RUBYDELEGATE_HPP
/**
 * @file RubyDelegate.hpp
 * @brief CRuby delegation bridge paralleling `QuickJS/JsDelegate.hpp`.
 *
 * Keeps a Ruby object or `Hash` option bag GC-rooted via a heap-stable `VALUE` address
 * registered with `rb_gc_register_address`, so moves never invalidate the GC root.
 * Invokes methods via `rb_funcallv` (or callable entries inside a `Hash`) wrapped in
 * `rb_protect` so Ruby exceptions and C-API type errors never longjmp across live C++
 * destructors.
 */
#include <Scripting/Ruby/RubyBindingRuntime.hpp>
#include <Scripting/Ruby/RubyCompat.hpp>
#include <Scripting/Ruby/RubyCore.hpp>
#include <Scripting/ScriptingLib.hpp>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace Mh::Scripting::Ruby {

/**
 * @brief Executes @p fn inside `rb_protect`, translating Ruby exceptions to `std::runtime_error`
 *        and propagating any C++ exception thrown inside @p fn after `rb_protect` returns.
 * @param fn Callback invoking CRuby C API functions.
 * @throws std::runtime_error When Ruby raises an exception.
 */
MH_SCRIPTING_RUBY_API void runProtected(const std::function<void()>& fn);

/**
 * @brief One GC-rooted Ruby object or `Hash` option bag a native class delegates to.
 *
 * Non-copyable and move-only. Call @ref release() (or destroy the delegate) when the
 * owning native object tears down.
 */
class MH_SCRIPTING_RUBY_API Delegate {
public:
	/** @brief Constructs an unbound (dead) delegate. */
	Delegate() noexcept = default;

	/**
	 * @brief GC-roots @p target at a heap-stable address.
	 * @param target Ruby object or `Hash` (`Qnil` leaves the delegate unbound).
	 */
	explicit Delegate(VALUE target);

	/** @brief Unregisters the GC root if @ref release() has not yet run. */
	~Delegate() noexcept;

	Delegate(const Delegate&) = delete;
	Delegate& operator=(const Delegate&) = delete;

	/** @brief Transfers ownership of the GC-rooted slot (address stays stable). */
	Delegate(Delegate&& other) noexcept;
	/** @brief Releases any current root and transfers ownership from @p other. */
	Delegate& operator=(Delegate&& other) noexcept;

	/** @brief Unregisters the GC root immediately (idempotent). */
	void release() noexcept;

	/** @brief True while bound to a live non-nil Ruby object or `Hash`. */
	bool alive() const noexcept { return root_ != nullptr && !NIL_P(*root_); }

	/** @brief Returns the rooted Ruby `VALUE`, or `Qnil` when unbound. */
	VALUE value() const noexcept { return root_ != nullptr ? *root_ : Qnil; }

	/**
	 * @brief Reports whether @p name resolves to a method on the object or a callable `Hash` entry.
	 * @param name Method or key name.
	 * @return True when alive and callable.
	 */
	bool hasMethod(const char* name) const;

	/**
	 * @brief Calls `target.name(argv...)` or `target[name].call(argv...)` for a `Hash`.
	 * @param name Method or `Hash` key name.
	 * @param argc Number of arguments.
	 * @param argv Argument array (may be null when @p argc is 0).
	 * @param result Optional out-parameter receiving the returned `VALUE`.
	 * @param found Optional flag set to false when unbound or method is absent/non-callable.
	 * @return True when a callable method was found and ran without raising.
	 * @throws std::runtime_error When Ruby raises an exception.
	 */
	bool call(const char* name, int argc, const VALUE* argv,
			  VALUE* result = nullptr, bool* found = nullptr) const;

	/**
	 * @brief Reads a property from a `Hash`, getter method, or `@name` instance variable.
	 * @param name Property name.
	 * @param result Receives the value when found (or `Qnil`).
	 * @return True when found and non-nil.
	 */
	bool get(const char* name, VALUE* result) const;

	/**
	 * @brief Writes a property to a `Hash`, `name=` setter method, or `@name` instance variable.
	 * @param name Property name.
	 * @param val Value to assign.
	 */
	void set(const char* name, VALUE val) const;

	/**
	 * @brief Safely converts a Ruby `VALUE` to a UTF-8 string via protected `rb_obj_as_string`.
	 * @param val Ruby value.
	 * @return UTF-8 string copy.
	 */
	std::string stringOf(VALUE val) const;

	/**
	 * @brief Calls a Ruby delegate method with typed C++ arguments and decodes its return value.
	 * @tparam Ret Expected C++ return type supported by @ref RubyValueCodec.
	 * @tparam Args Argument types supported by @ref RubyValueCodec.
	 * @param name Method or `Hash` key name.
	 * @param args Arguments passed to Ruby.
	 * @return Decoded value, or `std::nullopt` when unbound or method is absent.
	 * @throws std::runtime_error On Ruby exception or type conversion mismatch.
	 */
	template <typename Ret, typename... Args>
	std::optional<Ret> tryCall(const char* name, const Args&... args) const
	{
		if (!alive()) {
			return std::nullopt;
		}
		std::optional<Ret> out;
		runProtected([&]() {
			std::array<VALUE, sizeof...(Args) == 0 ? 1 : sizeof...(Args)> argv{};
			if constexpr (sizeof...(Args) > 0) {
				std::size_t idx = 0;
				((argv[idx++] = RubyValueCodec<std::decay_t<Args>>::toRuby(args)), ...);
			}
			VALUE res = Qnil;
			bool found = false;
			if (!call(name, static_cast<int>(sizeof...(Args)),
					  sizeof...(Args) == 0 ? nullptr : argv.data(), &res, &found)
				|| !found) {
				return;
			}
			out = RubyValueCodec<std::decay_t<Ret>>::fromRuby(res);
		});
		return out;
	}

	/**
	 * @brief Calls a Ruby delegate method ignoring its return value.
	 * @tparam Args Argument types supported by @ref RubyValueCodec.
	 * @param name Method or `Hash` key name.
	 * @param args Arguments passed to Ruby.
	 * @return True when found and invoked; false when unbound or absent.
	 */
	template <typename... Args>
	bool tryCallVoid(const char* name, const Args&... args) const
	{
		if (!alive()) {
			return false;
		}
		bool called = false;
		runProtected([&]() {
			std::array<VALUE, sizeof...(Args) == 0 ? 1 : sizeof...(Args)> argv{};
			if constexpr (sizeof...(Args) > 0) {
				std::size_t idx = 0;
				((argv[idx++] = RubyValueCodec<std::decay_t<Args>>::toRuby(args)), ...);
			}
			bool found = false;
			called = call(name, static_cast<int>(sizeof...(Args)),
						  sizeof...(Args) == 0 ? nullptr : argv.data(), nullptr, &found)
				&& found;
		});
		return called;
	}

	/**
	 * @brief Calls a Ruby delegate method or returns @p fallback when unbound or absent.
	 * @tparam Ret Expected return type.
	 * @tparam Args Argument types supported by @ref RubyValueCodec.
	 * @param name Method or `Hash` key name.
	 * @param fallback Value returned when unbound or absent.
	 * @param args Arguments passed to Ruby.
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
	bool lookupHashEntry(const char* name, VALUE& out) const noexcept;

	std::unique_ptr<VALUE> root_;
};

} // namespace Mh::Scripting::Ruby

#endif // MH_SCRIPTING_RUBY_RUBYDELEGATE_HPP
