#ifndef MH_SCRIPTING_LUA_LUABINDINGRUNTIME_HPP
#define MH_SCRIPTING_LUA_LUABINDINGRUNTIME_HPP
/**
 * @file LuaBindingRuntime.hpp
 * @brief Direct Lua / LuaJIT C API binding runtime for generated `mh.scripting/1` wrappers.
 *
 * Reuses `EnumTraits`, `FlagsTraits`, `NoLockPolicy`, `LockPolicyLike`, and `ConnectionBag`
 * from `Plugins/Scripting/QuickJS/JsBindingCommon.hpp` (which has zero QuickJS dependency).
 */
#include <Scripting/Lua/LuaCompat.hpp>
#include <Scripting/Lua/LuaCore.hpp>
#include <Scripting/QuickJS/JsBindingCommon.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

namespace Mh::Scripting::Lua {

/**
 * @brief Runs @p fn and translates any C++ exception into a Lua error without `longjmp`ing
 *        across live C++ destructors.
 * @tparam Fn Callable taking no arguments and returning `int` (Lua return count).
 * @param L Active Lua state.
 * @param fn Boundary callback body.
 * @return Result of @p fn on success (does not return on Lua error).
 */
template <typename Fn>
inline int luaBoundaryCall(lua_State* L, Fn&& fn)
{
	bool hasError = false;
	char errBuf[512]{};
	int retCount = 0;
	{
		try {
			retCount = fn();
		} catch (const std::exception& e) {
			hasError = true;
			std::snprintf(errBuf, sizeof(errBuf), "%s", e.what());
		} catch (...) {
			hasError = true;
			std::snprintf(errBuf, sizeof(errBuf), "Unknown C++ exception");
		}
	}
	if (hasError) {
		return luaL_error(L, "%s", errBuf);
	}
	return retCount;
}

/** @brief Ownership mode for a C++ object wrapped by @ref LuaNativeHolder. */
enum class LuaNativeOwnership {
	/** @brief Wrapper exclusively owns the object via `std::unique_ptr<T>`. */
	Unique,
	/** @brief Wrapper shares ownership via `std::shared_ptr<T>`. */
	Shared,
	/** @brief Wrapper borrows a non-owning raw `T*` cleared on dispose. */
	Borrowed
};

/**
 * @brief Typed wrapper holder storing a `Unique`, `Shared`, or `Borrowed` C++ instance.
 * @tparam T Wrapped C++ type.
 * @tparam Ownership Ownership semantics for @p T.
 */
template <typename T, LuaNativeOwnership Ownership = LuaNativeOwnership::Shared>
class LuaNativeHolder final : public LuaHolderBase {
public:
	/** @brief Wrapped C++ type. */
	using ValueType = T;
	/** @brief Selected ownership mode. */
	static constexpr LuaNativeOwnership ownership = Ownership;

	/** @brief Constructs a `Unique`-owned holder. */
	LuaNativeHolder(lua_State* L, std::unique_ptr<T> ptr)
		requires (Ownership == LuaNativeOwnership::Unique)
		: unique_(std::move(ptr))
	{
		registerHolder(L, this);
	}

	/** @brief Constructs a `Shared`-owned holder. */
	LuaNativeHolder(lua_State* L, std::shared_ptr<T> ptr)
		requires (Ownership == LuaNativeOwnership::Shared)
		: shared_(std::move(ptr))
	{
		registerHolder(L, this);
	}

	/** @brief Constructs a `Borrowed` holder. */
	LuaNativeHolder(lua_State* L, T* ptr)
		requires (Ownership == LuaNativeOwnership::Borrowed)
		: borrowed_(ptr)
	{
		registerHolder(L, this);
	}

	/** @brief Unregisters this holder after ensuring connections are released. */
	~LuaNativeHolder() override
	{
		connections_.disconnectAll();
		unregisterHolder(this);
	}

	LuaNativeHolder(const LuaNativeHolder&) = delete;
	LuaNativeHolder& operator=(const LuaNativeHolder&) = delete;

	/** @brief Returns the raw native pointer, or null when disposed. */
	T* raw() const noexcept
	{
		if constexpr (Ownership == LuaNativeOwnership::Unique) {
			return unique_.get();
		} else if constexpr (Ownership == LuaNativeOwnership::Shared) {
			return shared_.get();
		} else {
			return borrowed_;
		}
	}

	/** @brief Returns true when no live native pointer remains. */
	bool isDisposed() const noexcept override { return raw() == nullptr; }

	/** @brief Disconnects all signals and drops the native handle idempotently. */
	void dispose() noexcept override
	{
		ConnectionBag localConnections = std::move(connections_);
		std::unique_ptr<T> localUnique;
		std::shared_ptr<T> localShared;
		if constexpr (Ownership == LuaNativeOwnership::Unique) {
			localUnique = std::move(unique_);
		} else if constexpr (Ownership == LuaNativeOwnership::Shared) {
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

/** @brief Full userdata box stored on the Lua heap pointing at a @ref LuaNativeHolder. */
template <typename Holder>
struct LuaUserdataBox {
	/** @brief Owned heap-allocated holder pointer (cleared on `__gc`). */
	Holder* holder = nullptr;
};

/** @brief Allocates a Lua userdata wrapping @p holder and attaches @p metatableName. */
template <typename Holder>
inline int pushLuaHolder(lua_State* L, Holder* holder, const char* metatableName)
{
	auto* box = static_cast<LuaUserdataBox<Holder>*>(lua_newuserdata(L, sizeof(LuaUserdataBox<Holder>)));
	box->holder = holder;
	luaL_getmetatable(L, metatableName);
	lua_setmetatable(L, -2);
	return 1;
}

/** @brief Lua `__gc` finalizer disposing and deleting a @ref LuaNativeHolder. */
template <typename Holder>
inline int luaHolderGc(lua_State* L)
{
	auto* box = static_cast<LuaUserdataBox<Holder>*>(lua_touserdata(L, 1));
	if (box != nullptr && box->holder != nullptr) {
		Holder* h = box->holder;
		box->holder = nullptr;
		LuaHolderBase::unregisterHolder(h);
		h->dispose();
		delete h;
	}
	return 0;
}

/** @brief Validates and returns a live holder pointer from Lua stack index @p idx. */
template <typename Holder>
inline Holder* requireLuaHolder(lua_State* L, int idx, const char* metatableName)
{
	auto* box = static_cast<LuaUserdataBox<Holder>*>(luaL_checkudata(L, idx, metatableName));
	if (box == nullptr || box->holder == nullptr) {
		throw std::invalid_argument("Invalid native receiver object");
	}
	if (box->holder->isDisposed()) {
		throw std::invalid_argument("Native object has been disposed");
	}
	return box->holder;
}

/** @brief Idempotent `:dispose()` method callback for a @ref LuaNativeHolder. */
template <typename Holder>
inline int luaDisposeMethod(lua_State* L, const char* metatableName)
{
	auto* box = static_cast<LuaUserdataBox<Holder>*>(luaL_checkudata(L, 1, metatableName));
	if (box != nullptr && box->holder != nullptr) {
		box->holder->dispose();
	}
	return 0;
}

/** @brief Pushes boolean `valid` property state for a @ref LuaNativeHolder. */
template <typename Holder>
inline int luaValidGetter(lua_State* L, const char* metatableName)
{
	auto* box = static_cast<LuaUserdataBox<Holder>*>(luaL_checkudata(L, 1, metatableName));
	if (box == nullptr || box->holder == nullptr || box->holder->isDisposed()) {
		lua_pushboolean(L, 0);
		return 1;
	}
	if constexpr (requires(const typename Holder::ValueType& o) {
		{ o.isValid() } -> std::convertible_to<bool>;
	}) {
		lua_pushboolean(L, box->holder->raw()->isValid() ? 1 : 0);
	} else {
		lua_pushboolean(L, 1);
	}
	return 1;
}

// ─── Typed Lua value codec ───────────────────────────────────────────────────

/**
 * @brief Primary template for Lua C API value marshalling.
 * @tparam T C++ value type.
 */
template <typename T>
struct LuaValueCodec;

/** @brief Codec specialization for `bool`. */
template <>
struct LuaValueCodec<bool> {
	/** @brief Pushes a Lua boolean onto @p L. */
	static void push(lua_State* L, bool value) { lua_pushboolean(L, value ? 1 : 0); }
	/** @brief Reads a boolean from stack index @p idx. */
	static bool from(lua_State* L, int idx) { return lua_toboolean(L, idx) != 0; }
};

/** @brief Codec specialization for integral types (excluding `bool`). */
template <std::integral T>
	requires (!std::same_as<T, bool>)
struct LuaValueCodec<T> {
	/** @brief Pushes an integer onto @p L. */
	static void push(lua_State* L, T value)
	{
#if LUA_VERSION_NUM >= 503
		lua_pushinteger(L, static_cast<lua_Integer>(value));
#else
		lua_pushnumber(L, static_cast<lua_Number>(value));
#endif
	}
	/** @brief Reads an integer from stack index @p idx. */
	static T from(lua_State* L, int idx)
	{
		if (lua_type(L, idx) != LUA_TNUMBER) {
			throw std::invalid_argument("Expected a numeric integer value");
		}
#if LUA_VERSION_NUM >= 503
		return static_cast<T>(lua_tointeger(L, idx));
#else
		return static_cast<T>(lua_tonumber(L, idx));
#endif
	}
};

/** @brief Codec specialization for floating-point types. */
template <std::floating_point T>
struct LuaValueCodec<T> {
	/** @brief Pushes a number onto @p L. */
	static void push(lua_State* L, T value) { lua_pushnumber(L, static_cast<lua_Number>(value)); }
	/** @brief Reads a floating-point number from stack index @p idx. */
	static T from(lua_State* L, int idx)
	{
		if (lua_type(L, idx) != LUA_TNUMBER) {
			throw std::invalid_argument("Expected a number");
		}
		return static_cast<T>(lua_tonumber(L, idx));
	}
};

/** @brief Codec specialization for `std::string`. */
template <>
struct LuaValueCodec<std::string> {
	/** @brief Pushes a UTF-8 string onto @p L. */
	static void push(lua_State* L, const std::string& value) { lua_pushlstring(L, value.data(), value.size()); }
	/** @brief Reads a UTF-8 string from stack index @p idx. */
	static std::string from(lua_State* L, int idx)
	{
		std::size_t len = 0;
		const char* s = lua_tolstring(L, idx, &len);
		if (s == nullptr) {
			throw std::invalid_argument("Expected a string");
		}
		return std::string(s, len);
	}
};

/** @brief Codec specialization for `std::string_view`. */
template <>
struct LuaValueCodec<std::string_view> {
	/** @brief Pushes a UTF-8 view onto @p L. */
	static void push(lua_State* L, std::string_view value) { lua_pushlstring(L, value.data(), value.size()); }
	/** @brief Reads a string copy from stack index @p idx. */
	static std::string from(lua_State* L, int idx) { return LuaValueCodec<std::string>::from(L, idx); }
};

/** @brief Codec specialization for raw byte buffers mapped to Lua binary strings. */
template <>
struct LuaValueCodec<std::vector<std::byte>> {
	/** @brief Pushes raw bytes as a Lua string. */
	static void push(lua_State* L, const std::vector<std::byte>& value)
	{
		lua_pushlstring(L, reinterpret_cast<const char*>(value.data()), value.size());
	}
	/** @brief Reads raw bytes from a Lua string. */
	static std::vector<std::byte> from(lua_State* L, int idx)
	{
		std::size_t len = 0;
		const char* s = lua_tolstring(L, idx, &len);
		if (s == nullptr) {
			throw std::invalid_argument("Expected a binary string");
		}
		const auto* bytes = reinterpret_cast<const std::byte*>(s);
		return std::vector<std::byte>(bytes, bytes + len);
	}
};

/** @brief Codec specialization for `std::optional<T>`. */
template <typename T>
struct LuaValueCodec<std::optional<T>> {
	/** @brief Pushes `nil` or encoded inner value. */
	static void push(lua_State* L, const std::optional<T>& value)
	{
		if (!value.has_value()) {
			lua_pushnil(L);
		} else {
			LuaValueCodec<std::decay_t<T>>::push(L, *value);
		}
	}
	/** @brief Reads `nil`/none as `std::nullopt`, else decodes @p T. */
	static std::optional<T> from(lua_State* L, int idx)
	{
		if (lua_isnoneornil(L, idx)) {
			return std::nullopt;
		}
		return LuaValueCodec<std::decay_t<T>>::from(L, idx);
	}
};

/** @brief Codec specialization for opt-in enum types via @ref EnumTraits. */
template <typename E>
	requires (std::is_enum_v<E> && EnumTraits<E>::enabled)
struct LuaValueCodec<E> {
	/** @brief Pushes the canonical string name of @p value. */
	static void push(lua_State* L, E value)
	{
		const std::string_view name = EnumTraits<E>::descriptor().toString(value);
		lua_pushlstring(L, name.data(), name.size());
	}
	/** @brief Parses a string name or integer into a validated enum. */
	static E from(lua_State* L, int idx)
	{
		const auto& desc = EnumTraits<E>::descriptor();
		if (lua_type(L, idx) == LUA_TSTRING) {
			return desc.fromString(LuaValueCodec<std::string>::from(L, idx));
		}
		if (lua_type(L, idx) == LUA_TNUMBER) {
			return desc.fromInteger(static_cast<std::int64_t>(lua_tonumber(L, idx)));
		}
		throw std::invalid_argument(std::string("Expected string or integer for ") + desc.typeName);
	}
};

/** @brief Codec specialization for opt-in bitflag types via @ref FlagsTraits. */
template <typename E>
	requires ((std::is_enum_v<E> || std::is_unsigned_v<E>) && FlagsTraits<E>::enabled)
struct LuaValueCodec<E> {
	/** @brief Pushes the unsigned numeric mask of @p value. */
	static void push(lua_State* L, E value)
	{
		LuaValueCodec<std::uint64_t>::push(L, FlagsTraits<E>::descriptor().toMask(value));
	}
	/** @brief Parses a numeric mask into @p E. */
	static E from(lua_State* L, int idx)
	{
		return FlagsTraits<E>::descriptor().fromMask(LuaValueCodec<std::uint64_t>::from(L, idx));
	}
};

/** @brief Helper converting fixed numeric sequences to/from Lua tables. */
namespace detail {

template <typename Vec, std::size_t N>
inline void pushNumericVec(lua_State* L, const Vec& v)
{
	lua_createtable(L, static_cast<int>(N), 0);
	for (std::size_t i = 0; i < N; ++i) {
		lua_pushnumber(L, static_cast<lua_Number>(v[static_cast<typename Vec::length_type>(i)]));
		lua_rawseti(L, -2, static_cast<int>(i + 1));
	}
}

template <typename Vec, std::size_t N>
inline Vec readNumericVec(lua_State* L, int idx)
{
	idx = luaAbsIndex(L, idx);
	if (!lua_istable(L, idx)) {
		throw std::invalid_argument("Expected a Lua table for vector value");
	}
	Vec out{};
	for (std::size_t i = 0; i < N; ++i) {
		lua_rawgeti(L, idx, static_cast<int>(i + 1));
		out[static_cast<typename Vec::length_type>(i)] = static_cast<typename Vec::value_type>(lua_tonumber(L, -1));
		lua_pop(L, 1);
	}
	return out;
}

} // namespace detail

/** @brief Codec specialization for `glm::vec2`. */
template <>
struct LuaValueCodec<glm::vec2> {
	static void push(lua_State* L, const glm::vec2& v) { detail::pushNumericVec<glm::vec2, 2>(L, v); }
	static glm::vec2 from(lua_State* L, int idx) { return detail::readNumericVec<glm::vec2, 2>(L, idx); }
};

/** @brief Codec specialization for `glm::vec3`. */
template <>
struct LuaValueCodec<glm::vec3> {
	static void push(lua_State* L, const glm::vec3& v) { detail::pushNumericVec<glm::vec3, 3>(L, v); }
	static glm::vec3 from(lua_State* L, int idx) { return detail::readNumericVec<glm::vec3, 3>(L, idx); }
};

/** @brief Codec specialization for `glm::vec4`. */
template <>
struct LuaValueCodec<glm::vec4> {
	static void push(lua_State* L, const glm::vec4& v) { detail::pushNumericVec<glm::vec4, 4>(L, v); }
	static glm::vec4 from(lua_State* L, int idx) { return detail::readNumericVec<glm::vec4, 4>(L, idx); }
};

/** @brief Codec specialization for `glm::ivec2`. */
template <>
struct LuaValueCodec<glm::ivec2> {
	static void push(lua_State* L, const glm::ivec2& v) { detail::pushNumericVec<glm::ivec2, 2>(L, v); }
	static glm::ivec2 from(lua_State* L, int idx) { return detail::readNumericVec<glm::ivec2, 2>(L, idx); }
};

/** @brief Codec specialization for `glm::uvec2`. */
template <>
struct LuaValueCodec<glm::uvec2> {
	static void push(lua_State* L, const glm::uvec2& v) { detail::pushNumericVec<glm::uvec2, 2>(L, v); }
	static glm::uvec2 from(lua_State* L, int idx) { return detail::readNumericVec<glm::uvec2, 2>(L, idx); }
};

/** @brief Codec specialization for `glm::quat`. */
template <>
struct LuaValueCodec<glm::quat> {
	static void push(lua_State* L, const glm::quat& q)
	{
		lua_createtable(L, 4, 0);
		lua_pushnumber(L, q.x); lua_rawseti(L, -2, 1);
		lua_pushnumber(L, q.y); lua_rawseti(L, -2, 2);
		lua_pushnumber(L, q.z); lua_rawseti(L, -2, 3);
		lua_pushnumber(L, q.w); lua_rawseti(L, -2, 4);
	}
	static glm::quat from(lua_State* L, int idx)
	{
		const glm::vec4 v = detail::readNumericVec<glm::vec4, 4>(L, idx);
		return glm::quat(v.w, v.x, v.y, v.z);
	}
};

/** @brief Codec specialization for `glm::mat4`. */
template <>
struct LuaValueCodec<glm::mat4> {
	static void push(lua_State* L, const glm::mat4& m)
	{
		lua_createtable(L, 16, 0);
		for (int c = 0; c < 4; ++c) {
			for (int r = 0; r < 4; ++r) {
				lua_pushnumber(L, m[c][r]);
				lua_rawseti(L, -2, c * 4 + r + 1);
			}
		}
	}
	static glm::mat4 from(lua_State* L, int idx)
	{
		idx = luaAbsIndex(L, idx);
		if (!lua_istable(L, idx)) {
			throw std::invalid_argument("Expected a 16-element Lua table for mat4");
		}
		glm::mat4 m(1.0f);
		for (int c = 0; c < 4; ++c) {
			for (int r = 0; r < 4; ++r) {
				lua_rawgeti(L, idx, c * 4 + r + 1);
				m[c][r] = static_cast<float>(lua_tonumber(L, -1));
				lua_pop(L, 1);
			}
		}
		return m;
	}
};

/** @brief Codec specialization for `std::vector<T>`. */
template <typename T>
	requires (!std::same_as<T, std::byte>)
struct LuaValueCodec<std::vector<T>> {
	static void push(lua_State* L, const std::vector<T>& v)
	{
		lua_createtable(L, static_cast<int>(v.size()), 0);
		for (std::size_t i = 0; i < v.size(); ++i) {
			LuaValueCodec<std::decay_t<T>>::push(L, v[i]);
			lua_rawseti(L, -2, static_cast<int>(i + 1));
		}
	}
	static std::vector<T> from(lua_State* L, int idx)
	{
		idx = luaAbsIndex(L, idx);
		if (!lua_istable(L, idx)) {
			throw std::invalid_argument("Expected a Lua array table");
		}
		const std::size_t len = luaRawLen(L, idx);
		std::vector<T> out;
		out.reserve(len);
		for (std::size_t i = 1; i <= len; ++i) {
			lua_rawgeti(L, idx, static_cast<int>(i));
			out.push_back(LuaValueCodec<std::decay_t<T>>::from(L, -1));
			lua_pop(L, 1);
		}
		return out;
	}
};

/** @brief Codec specialization for `std::array<T, N>`. */
template <typename T, std::size_t N>
struct LuaValueCodec<std::array<T, N>> {
	static void push(lua_State* L, const std::array<T, N>& arr)
	{
		lua_createtable(L, static_cast<int>(N), 0);
		for (std::size_t i = 0; i < N; ++i) {
			LuaValueCodec<std::decay_t<T>>::push(L, arr[i]);
			lua_rawseti(L, -2, static_cast<int>(i + 1));
		}
	}
	static std::array<T, N> from(lua_State* L, int idx)
	{
		idx = luaAbsIndex(L, idx);
		if (!lua_istable(L, idx)) {
			throw std::invalid_argument("Expected a Lua array table");
		}
		std::array<T, N> out{};
		for (std::size_t i = 0; i < N; ++i) {
			lua_rawgeti(L, idx, static_cast<int>(i + 1));
			out[i] = LuaValueCodec<std::decay_t<T>>::from(L, -1);
			lua_pop(L, 1);
		}
		return out;
	}
};

/** @brief Codec specialization for `std::map<K, V>`. */
template <typename K, typename V>
struct LuaValueCodec<std::map<K, V>> {
	static void push(lua_State* L, const std::map<K, V>& m)
	{
		lua_newtable(L);
		for (const auto& [k, v] : m) {
			LuaValueCodec<std::decay_t<K>>::push(L, k);
			LuaValueCodec<std::decay_t<V>>::push(L, v);
			lua_settable(L, -3);
		}
	}
	static std::map<K, V> from(lua_State* L, int idx)
	{
		idx = luaAbsIndex(L, idx);
		if (!lua_istable(L, idx)) {
			throw std::invalid_argument("Expected a Lua table for map");
		}
		std::map<K, V> out;
		lua_pushnil(L);
		while (lua_next(L, idx) != 0) {
			K key = LuaValueCodec<std::decay_t<K>>::from(L, -2);
			V val = LuaValueCodec<std::decay_t<V>>::from(L, -1);
			out.emplace(std::move(key), std::move(val));
			lua_pop(L, 1);
		}
		return out;
	}
};

/** @brief Codec specialization for `std::set<T>`. */
template <typename T>
struct LuaValueCodec<std::set<T>> {
	static void push(lua_State* L, const std::set<T>& s)
	{
		lua_createtable(L, static_cast<int>(s.size()), 0);
		int i = 1;
		for (const auto& v : s) {
			LuaValueCodec<std::decay_t<T>>::push(L, v);
			lua_rawseti(L, -2, i++);
		}
	}
	static std::set<T> from(lua_State* L, int idx)
	{
		auto vec = LuaValueCodec<std::vector<T>>::from(L, idx);
		return std::set<T>(vec.begin(), vec.end());
	}
};

} // namespace Mh::Scripting::Lua

#endif // MH_SCRIPTING_LUA_LUABINDINGRUNTIME_HPP
