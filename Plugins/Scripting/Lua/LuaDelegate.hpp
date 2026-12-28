#ifndef MH_SCRIPTING_LUA_LUADELEGATE_HPP
#define MH_SCRIPTING_LUA_LUADELEGATE_HPP
/**
 * @file LuaDelegate.hpp
 * @brief Direct Lua / LuaJIT delegation bridge paralleling `QuickJS/JsDelegate.hpp`.
 *
 * Roots a Lua table or userdata implementation object in `LUA_REGISTRYINDEX` via
 * `luaL_ref` for as long as the native delegate lives, and dispatches named methods
 * using Lua's colon (`target:name(args...)`) convention through `lua_pcall`.
 *
 * A missing or non-callable member is not an error: `callRaw()` sets `found = false`
 * and returns `false` (and `tryCall()` returns `std::nullopt`), letting adapters fall
 * back to safe defaults. Lua runtime errors are converted into `std::runtime_error`
 * with the Lua stack cleanly restored.
 */
#include <Elvavena/Util/Core/ElvScopeGuard.hpp>
#include <Scripting/Lua/LuaBindingRuntime.hpp>
#include <Scripting/Lua/LuaCompat.hpp>
#include <Scripting/ScriptingLib.hpp>

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace Mh::Scripting::Lua {

/**
 * @brief One registry-rooted Lua table/userdata object a native class delegates to.
 *
 * Non-copyable and move-only so the registry reference has a single owner. Call
 * @ref release() (or destroy the delegate) before closing the owning `lua_State*`.
 */
class MH_SCRIPTING_LUA_API Delegate {
public:
	/** @brief Constructs an unbound (dead) delegate. */
	Delegate() noexcept = default;

	/**
	 * @brief Roots the Lua table or userdata at stack index @p targetIdx.
	 * @param L Active Lua state (may be null to leave unbound).
	 * @param targetIdx Stack index holding a Lua table or userdata.
	 */
	Delegate(lua_State* L, int targetIdx);

	/** @brief Releases the held registry reference if @ref release() has not yet run. */
	~Delegate() noexcept;

	Delegate(const Delegate&) = delete;
	Delegate& operator=(const Delegate&) = delete;

	/** @brief Transfers ownership of the registry root. */
	Delegate(Delegate&& other) noexcept;
	/** @brief Releases any current root and transfers ownership from @p other. */
	Delegate& operator=(Delegate&& other) noexcept;

	/** @brief Releases the registry reference immediately (idempotent). */
	void release() noexcept;

	/** @brief Returns the owning Lua state (null after @ref release()). */
	lua_State* state() const noexcept { return L_; }

	/** @brief True while bound to a live Lua table or userdata reference. */
	bool alive() const noexcept { return L_ != nullptr && ref_ != LUA_NOREF; }

	/**
	 * @brief Pushes the rooted target object onto the Lua stack.
	 * @return True when alive and pushed; false when unbound (stack unchanged).
	 */
	bool pushTarget() const noexcept;

	/**
	 * @brief Reports whether `target[name]` is a function or callable table/userdata.
	 * @param name Method name.
	 * @return True when alive and `target[name]` is callable.
	 */
	bool hasMethod(const char* name) const;

	/**
	 * @brief Pushes `target[name]` onto the stack if it is non-nil.
	 * @param name Property name.
	 * @return True when alive and non-nil (value left on stack); false otherwise (stack unchanged).
	 */
	bool pushProperty(const char* name) const;

	/**
	 * @brief Pops the top stack value and assigns it to `target[name]`.
	 *
	 * Always pops one value when @p L_ is live (even after `release()` is avoided) so the
	 * caller's stack stays balanced.
	 * @param name Property name.
	 */
	void setProperty(const char* name) const;

	/**
	 * @brief Converts the value at @p idx to a UTF-8 string without disturbing stack height.
	 * @param idx Stack index to stringify.
	 * @return UTF-8 string copy.
	 */
	std::string stringOf(int idx) const;

	/**
	 * @brief Invokes `target:name(arg1..argN)` consuming @p nargs values from stack top.
	 *
	 * Always removes the @p nargs input arguments on unbound, missing-method, or error
	 * paths. On success, leaves @p nresults return values on top of the stack.
	 * @param name Method name.
	 * @param nargs Number of arguments already pushed on top of the Lua stack.
	 * @param nresults Number of expected results (`LUA_MULTRET` supported).
	 * @param found Optional flag set to false when unbound or not callable.
	 * @return True when a callable method ran without raising a Lua error.
	 * @throws std::runtime_error When Lua raises a runtime error during invocation.
	 */
	bool callRaw(const char* name, int nargs, int nresults, bool* found = nullptr) const;

	/**
	 * @brief Calls `target:name(args...)` and decodes a single return value via @ref LuaValueCodec.
	 * @tparam Ret Expected C++ return type.
	 * @tparam Args Argument types supported by @ref LuaValueCodec.
	 * @param name Method name.
	 * @param args Arguments passed after `self`.
	 * @return Decoded return value, or `std::nullopt` when unbound or method is absent.
	 * @throws std::runtime_error On Lua runtime error or return value type mismatch.
	 */
	template <typename Ret, typename... Args>
	std::optional<Ret> tryCall(const char* name, const Args&... args) const
	{
		if (!alive()) {
			return std::nullopt;
		}
		const int savedTop = lua_gettop(L_);
		const auto restoreGuard = Elv::Util::ScopeGuard(
			[this, savedTop]() noexcept { lua_settop(L_, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)restoreGuard;

		(LuaValueCodec<std::decay_t<Args>>::push(L_, args), ...);
		bool found = false;
		if (!callRaw(name, static_cast<int>(sizeof...(Args)), 1, &found) || !found) {
			return std::nullopt;
		}
		return LuaValueCodec<std::decay_t<Ret>>::from(L_, -1);
	}

	/**
	 * @brief Calls `target:name(args...)` ignoring return values.
	 * @tparam Args Argument types supported by @ref LuaValueCodec.
	 * @param name Method name.
	 * @param args Arguments passed after `self`.
	 * @return True if the method existed and succeeded; false if unbound or absent.
	 */
	template <typename... Args>
	bool tryCallVoid(const char* name, const Args&... args) const
	{
		if (!alive()) {
			return false;
		}
		const int savedTop = lua_gettop(L_);
		const auto restoreGuard = Elv::Util::ScopeGuard(
			[this, savedTop]() noexcept { lua_settop(L_, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)restoreGuard;

		(LuaValueCodec<std::decay_t<Args>>::push(L_, args), ...);
		bool found = false;
		return callRaw(name, static_cast<int>(sizeof...(Args)), 0, &found) && found;
	}

	/**
	 * @brief Calls `target:name(args...)` or returns @p fallback when unbound/absent.
	 * @tparam Ret Expected return type.
	 * @tparam Args Argument types supported by @ref LuaValueCodec.
	 * @param name Method name.
	 * @param fallback Value returned when unbound or method is absent.
	 * @param args Arguments passed after `self`.
	 * @return Method return value or @p fallback.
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
	bool isCallableAt(int idx) const noexcept;

	lua_State* L_ = nullptr;
	int ref_ = LUA_NOREF;
};

} // namespace Mh::Scripting::Lua

#endif // MH_SCRIPTING_LUA_LUADELEGATE_HPP
