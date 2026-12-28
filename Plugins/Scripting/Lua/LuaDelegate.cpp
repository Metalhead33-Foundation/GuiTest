#include "LuaDelegate.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>

namespace Mh::Scripting::Lua {

Delegate::Delegate(lua_State* L, int targetIdx)
{
	if (L == nullptr) {
		return;
	}
	const int absIdx = luaAbsIndex(L, targetIdx);
	if (lua_istable(L, absIdx) || lua_isuserdata(L, absIdx)) {
		L_ = L;
		lua_pushvalue(L, absIdx);
		ref_ = luaL_ref(L, LUA_REGISTRYINDEX);
	}
}

Delegate::~Delegate() noexcept
{
	release();
}

Delegate::Delegate(Delegate&& other) noexcept
	: L_(std::exchange(other.L_, nullptr))
	, ref_(std::exchange(other.ref_, LUA_NOREF))
{
}

Delegate& Delegate::operator=(Delegate&& other) noexcept
{
	if (this != &other) {
		release();
		L_ = std::exchange(other.L_, nullptr);
		ref_ = std::exchange(other.ref_, LUA_NOREF);
	}
	return *this;
}

void Delegate::release() noexcept
{
	lua_State* L = std::exchange(L_, nullptr);
	const int ref = std::exchange(ref_, LUA_NOREF);
	if (L != nullptr && ref != LUA_NOREF) {
		luaL_unref(L, LUA_REGISTRYINDEX, ref);
	}
}

bool Delegate::pushTarget() const noexcept
{
	if (!alive()) {
		return false;
	}
	lua_rawgeti(L_, LUA_REGISTRYINDEX, ref_);
	return true;
}

bool Delegate::isCallableAt(int idx) const noexcept
{
	const int absIdx = luaAbsIndex(L_, idx);
	if (lua_isfunction(L_, absIdx)) {
		return true;
	}
	if (lua_istable(L_, absIdx) || lua_isuserdata(L_, absIdx)) {
		if (luaL_getmetafield(L_, absIdx, "__call") != 0) {
			const bool callable = lua_isfunction(L_, -1);
			lua_pop(L_, 1);
			return callable;
		}
	}
	return false;
}

bool Delegate::hasMethod(const char* name) const
{
	if (!alive() || name == nullptr) {
		return false;
	}
	const int savedTop = lua_gettop(L_);
	lua_rawgeti(L_, LUA_REGISTRYINDEX, ref_);
	lua_getfield(L_, -1, name);
	const bool callable = isCallableAt(-1);
	lua_settop(L_, savedTop);
	return callable;
}

bool Delegate::pushProperty(const char* name) const
{
	if (!alive() || name == nullptr) {
		return false;
	}
	const int savedTop = lua_gettop(L_);
	lua_rawgeti(L_, LUA_REGISTRYINDEX, ref_);
	lua_getfield(L_, -1, name);
	if (lua_isnil(L_, -1)) {
		lua_settop(L_, savedTop);
		return false;
	}
	lua_remove(L_, -2); // drop target, keep property value
	return true;
}

void Delegate::setProperty(const char* name) const
{
	if (!alive()) {
		if (L_ != nullptr && lua_gettop(L_) > 0) {
			lua_pop(L_, 1);
		}
		return;
	}
	if (name == nullptr) {
		lua_pop(L_, 1);
		return;
	}
	lua_rawgeti(L_, LUA_REGISTRYINDEX, ref_);
	lua_insert(L_, -2); // [..., target, value]
	lua_setfield(L_, -2, name);
	lua_pop(L_, 1); // drop target
}

std::string Delegate::stringOf(int idx) const
{
	if (L_ == nullptr) {
		return {};
	}
	std::size_t len = 0;
	const char* text = luaToLString(L_, idx, &len);
	std::string out = (text != nullptr) ? std::string(text, len) : std::string();
	lua_pop(L_, 1);
	return out;
}

bool Delegate::callRaw(const char* name, int nargs, int nresults, bool* found) const
{
	if (L_ == nullptr) {
		if (found != nullptr) *found = false;
		return false;
	}
	const int argsBase = lua_gettop(L_) - nargs;
	if (!alive() || name == nullptr) {
		lua_settop(L_, argsBase);
		if (found != nullptr) *found = false;
		return false;
	}

	lua_rawgeti(L_, LUA_REGISTRYINDEX, ref_);
	const int targetSlot = lua_gettop(L_);
	lua_getfield(L_, targetSlot, name);
	if (!isCallableAt(-1)) {
		lua_settop(L_, argsBase);
		if (found != nullptr) *found = false;
		return false;
	}

	if (found != nullptr) *found = true;
	// Move fn and target before the nargs arguments: [..., fn, target, arg1..argN].
	// Uses lua_insert for portability across Lua 5.1/LuaJIT and Lua 5.4.
	lua_insert(L_, argsBase + 1); // fn -> argsBase + 1; target is now at top
	lua_insert(L_, argsBase + 2); // target -> argsBase + 2; arg1..argN follow

	const int status = lua_pcall(L_, nargs + 1, nresults, 0);
	if (status != 0) {
		std::size_t len = 0;
		const char* msg = luaToLString(L_, -1, &len);
		std::string err = (msg != nullptr) ? std::string(msg, len) : std::string("Lua error");
		lua_settop(L_, argsBase);
		throw std::runtime_error(std::string("Lua delegate '") + name + "': " + err);
	}
	return true;
}

} // namespace Mh::Scripting::Lua
