#ifndef MH_SCRIPTING_LUA_LUACOMPAT_HPP
#define MH_SCRIPTING_LUA_LUACOMPAT_HPP
/**
 * @file LuaCompat.hpp
 * @brief Lightweight Lua 5.1 / LuaJIT 2.1 and Lua 5.4 C API compatibility helpers.
 */
#include <lua.hpp>

#include <cstddef>

namespace Mh::Scripting::Lua {

/**
 * @brief Returns the raw length of the object at @p idx portably across Lua 5.1/LuaJIT and 5.2+.
 * @param L Active Lua state.
 * @param idx Stack index of the string, table, or userdata value.
 * @return Raw byte or element length.
 */
inline std::size_t luaRawLen(lua_State* L, int idx) noexcept
{
#if LUA_VERSION_NUM >= 502
	return lua_rawlen(L, idx);
#else
	return lua_objlen(L, idx);
#endif
}

/**
 * @brief Registers an array of C functions onto the table at the top of the stack.
 * @param L Active Lua state with the target table at stack top (above @p nup upvalues).
 * @param funcs Null-terminated `luaL_Reg` array.
 * @param nup Number of shared upvalues pushed below the top.
 */
inline void luaSetFuncs(lua_State* L, const luaL_Reg* funcs, int nup)
{
#if LUA_VERSION_NUM >= 502
	luaL_setfuncs(L, funcs, nup);
#else
	luaL_checkstack(L, nup, "too many upvalues");
	for (; funcs->name != nullptr; ++funcs) {
		for (int i = 0; i < nup; ++i) {
			lua_pushvalue(L, -nup);
		}
		lua_pushcclosure(L, funcs->func, nup);
		lua_setfield(L, -(nup + 2), funcs->name);
	}
	lua_pop(L, nup);
#endif
}

/**
 * @brief Pushes the global environment table onto the stack portably across Lua versions.
 * @param L Active Lua state.
 */
inline void luaPushGlobalTable(lua_State* L) noexcept
{
#if LUA_VERSION_NUM >= 502
	lua_pushglobaltable(L);
#else
	lua_pushvalue(L, LUA_GLOBALSINDEX);
#endif
}

/**
 * @brief Reports whether the value at @p idx is an integer (or numeric on Lua 5.1/LuaJIT).
 * @param L Active Lua state.
 * @param idx Stack index to inspect.
 * @return True when @p idx holds an integer (5.3+) or number (5.1/5.2).
 */
inline bool luaIsInteger(lua_State* L, int idx) noexcept
{
#if LUA_VERSION_NUM >= 503
	return lua_isinteger(L, idx) != 0;
#else
	return lua_type(L, idx) == LUA_TNUMBER;
#endif
}

/**
 * @brief Reads an absolute stack index portably across Lua versions.
 * @param L Active Lua state.
 * @param idx Relative or absolute stack index.
 * @return Positive absolute stack index.
 */
inline int luaAbsIndex(lua_State* L, int idx) noexcept
{
#if LUA_VERSION_NUM >= 502
	return lua_absindex(L, idx);
#else
	if (idx > 0 || idx <= LUA_REGISTRYINDEX) {
		return idx;
	}
	return lua_gettop(L) + idx + 1;
#endif
}

/**
 * @brief Converts the value at @p idx to a string and pushes it (Lua 5.1/LuaJIT + 5.2+).
 * @param L Active Lua state.
 * @param idx Stack index to convert.
 * @param len Optional output byte length.
 * @return Pointer to the pushed UTF-8 string bytes.
 */
inline const char* luaToLString(lua_State* L, int idx, std::size_t* len)
{
#if LUA_VERSION_NUM >= 502
	return luaL_tolstring(L, idx, len);
#else
	idx = luaAbsIndex(L, idx);
	if (luaL_callmeta(L, idx, "__tostring")) {
		return lua_tolstring(L, -1, len);
	}
	switch (lua_type(L, idx)) {
	case LUA_TNUMBER:
	case LUA_TSTRING:
		lua_pushvalue(L, idx);
		return lua_tolstring(L, -1, len);
	case LUA_TBOOLEAN:
		lua_pushstring(L, lua_toboolean(L, idx) ? "true" : "false");
		return lua_tolstring(L, -1, len);
	case LUA_TNIL:
		lua_pushliteral(L, "nil");
		return lua_tolstring(L, -1, len);
	default:
		lua_pushfstring(L, "%s: %p", luaL_typename(L, idx), lua_topointer(L, idx));
		return lua_tolstring(L, -1, len);
	}
#endif
}

/**
 * @brief Returns the human-readable Lua runtime flavor compiled into `MhScriptingLua`.
 * @return Static string `"LuaJIT"` or `"Lua"`.
 */
inline const char* luaRuntimeFlavorName() noexcept
{
#if defined(LUAJIT_VERSION) || defined(MH_SCRIPTING_LUA_IS_LUAJIT)
	return "LuaJIT";
#else
	return "Lua";
#endif
}

} // namespace Mh::Scripting::Lua

#endif // MH_SCRIPTING_LUA_LUACOMPAT_HPP
