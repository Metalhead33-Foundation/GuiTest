#include "LuaCore.hpp"
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Scripting/Binary/SandboxIoGuard.hpp>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace Mh::Scripting::Lua {

namespace {

constexpr const char* kNativeModulesRegistryKey = "__mh_lua_native_modules";
constexpr const char* kLoadedModulesRegistryKey = "__mh_lua_loaded_modules";
constexpr const char* kCoreRegistryKey = "__mh_lua_core_ptr";

std::mutex g_holderMutex;
std::unordered_map<lua_State*, std::vector<LuaHolderBase*>> g_holdersByState;

std::string takeLuaError(lua_State* L)
{
	std::size_t len = 0;
	const char* msg = lua_tolstring(L, -1, &len);
	std::string out = (msg != nullptr) ? std::string(msg, len) : std::string("Lua error");
	lua_pop(L, 1);
	return out;
}

void rejectBytecode(std::string_view code, std::string_view chunkName)
{
	if (!code.empty() && static_cast<unsigned char>(code[0]) == 0x1B) {
		throw std::runtime_error(
			"Lua: binary bytecode chunks are forbidden in sandbox ('" + std::string(chunkName) + "')");
	}
}

void openOneSafeLib(lua_State* L, const char* name, lua_CFunction openFn)
{
#if LUA_VERSION_NUM >= 502
	luaL_requiref(L, name, openFn, 1);
	lua_pop(L, 1);
#else
	lua_pushcfunction(L, openFn);
	lua_pushstring(L, name);
	lua_call(L, 1, 0);
#endif
}

Core* getCore(lua_State* L) noexcept
{
	lua_getfield(L, LUA_REGISTRYINDEX, kCoreRegistryKey);
	auto* core = static_cast<Core*>(lua_touserdata(L, -1));
	lua_pop(L, 1);
	return core;
}

std::string normalizeModulePath(std::string_view moduleName)
{
	std::string path(moduleName);
	// Reject traversal segments before converting dotted module syntax into virtual paths.
	if (path.empty()) {
		throw std::invalid_argument("Lua require: module name must not be empty");
	}
	if (path.find("..") != std::string::npos || path.find('\\') != std::string::npos
		|| path.find(':') != std::string::npos || path.find('\0') != std::string::npos) {
		Binary::validateSandboxPath(path);
		throw std::invalid_argument("Lua require: invalid module path '" + path + "'");
	}
	if (!path.ends_with(".lua")) {
		std::replace(path.begin(), path.end(), '.', '/');
		path += ".lua";
	}
	Binary::validateSandboxPath(path);
	return path;
}

} // namespace

void LuaHolderBase::registerHolder(lua_State* L, LuaHolderBase* holder)
{
	if (L == nullptr || holder == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> lock(g_holderMutex);
	holder->ownerState_ = L;
	g_holdersByState[L].push_back(holder);
}

void LuaHolderBase::unregisterHolder(LuaHolderBase* holder) noexcept
{
	if (holder == nullptr || holder->ownerState_ == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> lock(g_holderMutex);
	auto it = g_holdersByState.find(holder->ownerState_);
	if (it != g_holdersByState.end()) {
		auto& list = it->second;
		list.erase(std::remove(list.begin(), list.end(), holder), list.end());
		if (list.empty()) {
			g_holdersByState.erase(it);
		}
	}
	holder->ownerState_ = nullptr;
}

void LuaHolderBase::releaseAllHolders(lua_State* L) noexcept
{
	if (L == nullptr) {
		return;
	}
	std::vector<LuaHolderBase*> toDispose;
	{
		std::lock_guard<std::mutex> lock(g_holderMutex);
		auto it = g_holdersByState.find(L);
		if (it == g_holdersByState.end()) {
			return;
		}
		toDispose = std::move(it->second);
		g_holdersByState.erase(it);
	}
	for (LuaHolderBase* holder : toDispose) {
		if (holder != nullptr) {
			holder->ownerState_ = nullptr;
			holder->dispose();
		}
	}
}

void releaseAllLuaHolders(lua_State* L) noexcept
{
	LuaHolderBase::releaseAllHolders(L);
}

Core::Core(Elv::Io::System& iosys)
	: iosys_(iosys)
{
	L_ = luaL_newstate();
	if (L_ == nullptr) {
		throw std::runtime_error("Lua: failed to allocate lua_State");
	}

	lua_pushlightuserdata(L_, this);
	lua_setfield(L_, LUA_REGISTRYINDEX, kCoreRegistryKey);

	lua_newtable(L_);
	lua_setfield(L_, LUA_REGISTRYINDEX, kNativeModulesRegistryKey);

	lua_newtable(L_);
	lua_setfield(L_, LUA_REGISTRYINDEX, kLoadedModulesRegistryKey);

	openSafeLibraries();
}

Core::~Core()
{
	if (L_ != nullptr) {
		releaseNativeObjects();
		for (auto& [name, ref] : moduleRefs_) {
			if (ref != LUA_NOREF) {
				luaL_unref(L_, LUA_REGISTRYINDEX, ref);
			}
		}
		moduleRefs_.clear();
		lua_close(L_);
		L_ = nullptr;
	}
}

void Core::openSafeLibraries()
{
#if LUA_VERSION_NUM >= 502
	openOneSafeLib(L_, "_G", luaopen_base);
	openOneSafeLib(L_, LUA_TABLIBNAME, luaopen_table);
	openOneSafeLib(L_, LUA_STRLIBNAME, luaopen_string);
	openOneSafeLib(L_, LUA_MATHLIBNAME, luaopen_math);
#if defined(LUA_UTF8LIBNAME)
	openOneSafeLib(L_, LUA_UTF8LIBNAME, luaopen_utf8);
#endif
#else
	openOneSafeLib(L_, "", luaopen_base);
	openOneSafeLib(L_, LUA_TABLIBNAME, luaopen_table);
	openOneSafeLib(L_, LUA_STRLIBNAME, luaopen_string);
	openOneSafeLib(L_, LUA_MATHLIBNAME, luaopen_math);
#if defined(LUA_BITLIBNAME)
	openOneSafeLib(L_, LUA_BITLIBNAME, luaopen_bit);
#endif
#endif

	// Strip unsafe dynamic/file loaders from _G.
	for (const char* forbidden : { "dofile", "loadfile", "load", "loadstring" }) {
		lua_pushnil(L_);
		lua_setglobal(L_, forbidden);
	}

	// Ensure unsafe libraries are explicitly nil.
	for (const char* forbiddenLib : { "io", "os", "package", "debug", "ffi", "jit" }) {
		lua_pushnil(L_);
		lua_setglobal(L_, forbiddenLib);
	}

	lua_pushcfunction(L_, &Core::luaPrintCallback);
	lua_setglobal(L_, "print");

	lua_pushcfunction(L_, &Core::luaRequireCallback);
	lua_setglobal(L_, "require");
}

void Core::setPrintSink(PrintSink sink)
{
	printSink_ = std::move(sink);
}

int Core::luaPrintCallback(lua_State* L)
{
	std::string line;
	const int argc = lua_gettop(L);
	for (int i = 1; i <= argc; ++i) {
		if (i > 1) {
			line.push_back('\t');
		}
		std::size_t len = 0;
		const char* s = luaToLString(L, i, &len);
		if (s != nullptr) {
			line.append(s, len);
		}
		lua_pop(L, 1);
	}
	if (Core* core = getCore(L); core != nullptr && core->printSink_) {
		core->printSink_(line);
	}
	return 0;
}

std::string Core::readScriptFile(const std::string& virtualPath) const
{
	Binary::validateSandboxPath(virtualPath);
	Elv::Io::sDevice dev = iosys_.openShared(virtualPath.c_str(), Elv::Io::Mode::READ);
	if (!dev) {
		throw std::runtime_error("Lua: file not found in virtual filesystem: " + virtualPath);
	}
	const std::size_t sz = dev->size();
	std::string out(sz, '\0');
	if (sz > 0) {
		const std::size_t read = dev->read(out.data(), 1, sz);
		out.resize(read);
	}
	return out;
}

int Core::luaRequireCallback(lua_State* L)
{
	bool hasError = false;
	char errBuf[512]{};

	std::size_t nameLen = 0;
	const char* namePtr = luaL_checklstring(L, 1, &nameLen);
	const std::string modName(namePtr, nameLen);

	// 1. Check registered native modules.
	lua_getfield(L, LUA_REGISTRYINDEX, kNativeModulesRegistryKey);
	lua_getfield(L, -1, modName.c_str());
	if (!lua_isnil(L, -1)) {
		lua_remove(L, -2);
		return 1;
	}
	lua_pop(L, 2);

	// 2. Check cached Lua modules.
	lua_getfield(L, LUA_REGISTRYINDEX, kLoadedModulesRegistryKey);
	lua_getfield(L, -1, modName.c_str());
	if (!lua_isnil(L, -1)) {
		lua_remove(L, -2);
		return 1;
	}
	lua_pop(L, 2);

	// 3. Load from virtual filesystem (PhysFS-validated).
	Core* core = getCore(L);
	if (core == nullptr) {
		return luaL_error(L, "Lua require: missing Core host");
	}

	std::string source;
	std::string path;
	{
		try {
			path = normalizeModulePath(modName);
			source = core->readScriptFile(path);
			rejectBytecode(source, path);
		} catch (const std::exception& e) {
			hasError = true;
			std::snprintf(errBuf, sizeof(errBuf), "%s", e.what());
		}
	}
	if (hasError) {
		return luaL_error(L, "%s", errBuf);
	}

	const std::string chunkName = "@" + path;
	if (luaL_loadbuffer(L, source.data(), source.size(), chunkName.c_str()) != 0) {
		return lua_error(L);
	}
	if (lua_pcall(L, 0, 1, 0) != 0) {
		return lua_error(L);
	}
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		lua_pushboolean(L, 1);
	}

	lua_getfield(L, LUA_REGISTRYINDEX, kLoadedModulesRegistryKey);
	lua_pushvalue(L, -2);
	lua_setfield(L, -2, modName.c_str());
	lua_pop(L, 1);
	return 1;
}

void Core::insertModule(const std::string& name, const ModuleCreator& creator)
{
	lua_newtable(L_);
	if (creator) {
		creator(L_);
	}

	// Register into native modules table (for require()).
	lua_getfield(L_, LUA_REGISTRYINDEX, kNativeModulesRegistryKey);
	lua_pushvalue(L_, -2);
	lua_setfield(L_, -2, name.c_str());
	lua_pop(L_, 1);

	// Keep a ref in moduleRefs_ for clean teardown.
	lua_pushvalue(L_, -1);
	const int ref = luaL_ref(L_, LUA_REGISTRYINDEX);
	auto oldIt = moduleRefs_.find(name);
	if (oldIt != moduleRefs_.end() && oldIt->second != LUA_NOREF) {
		luaL_unref(L_, LUA_REGISTRYINDEX, oldIt->second);
	}
	moduleRefs_[name] = ref;

	// Expose as a global table matching the module name.
	lua_setglobal(L_, name.c_str());
}

void Core::eval(std::string_view code, std::string_view chunkName)
{
	rejectBytecode(code, chunkName);
	const std::string label = "@" + std::string(chunkName);
	if (luaL_loadbuffer(L_, code.data(), code.size(), label.c_str()) != 0) {
		throw std::runtime_error(takeLuaError(L_));
	}
	if (lua_pcall(L_, 0, 0, 0) != 0) {
		throw std::runtime_error(takeLuaError(L_));
	}
}

std::string Core::evalString(std::string_view code, std::string_view chunkName)
{
	rejectBytecode(code, chunkName);
	const std::string label = "@" + std::string(chunkName);
	if (luaL_loadbuffer(L_, code.data(), code.size(), label.c_str()) != 0) {
		throw std::runtime_error(takeLuaError(L_));
	}
	if (lua_pcall(L_, 0, 1, 0) != 0) {
		throw std::runtime_error(takeLuaError(L_));
	}
	std::size_t len = 0;
	const char* s = lua_tolstring(L_, -1, &len);
	if (s == nullptr) {
		lua_pop(L_, 1);
		throw std::runtime_error("Lua: expression did not evaluate to a string");
	}
	std::string out(s, len);
	lua_pop(L_, 1);
	return out;
}

double Core::evalNumber(std::string_view code, std::string_view chunkName)
{
	rejectBytecode(code, chunkName);
	const std::string label = "@" + std::string(chunkName);
	if (luaL_loadbuffer(L_, code.data(), code.size(), label.c_str()) != 0) {
		throw std::runtime_error(takeLuaError(L_));
	}
	if (lua_pcall(L_, 0, 1, 0) != 0) {
		throw std::runtime_error(takeLuaError(L_));
	}
	if (!lua_isnumber(L_, -1)) {
		lua_pop(L_, 1);
		throw std::runtime_error("Lua: expression did not evaluate to a number");
	}
	const double val = static_cast<double>(lua_tonumber(L_, -1));
	lua_pop(L_, 1);
	return val;
}

bool Core::evalBool(std::string_view code, std::string_view chunkName)
{
	rejectBytecode(code, chunkName);
	const std::string label = "@" + std::string(chunkName);
	if (luaL_loadbuffer(L_, code.data(), code.size(), label.c_str()) != 0) {
		throw std::runtime_error(takeLuaError(L_));
	}
	if (lua_pcall(L_, 0, 1, 0) != 0) {
		throw std::runtime_error(takeLuaError(L_));
	}
	const bool val = lua_toboolean(L_, -1) != 0;
	lua_pop(L_, 1);
	return val;
}

void Core::runFile(const std::string& virtualPath)
{
	const std::string code = readScriptFile(virtualPath);
	eval(code, virtualPath);
}

void Core::releaseNativeObjects() noexcept
{
	releaseAllLuaHolders(L_);
}

} // namespace Mh::Scripting::Lua
