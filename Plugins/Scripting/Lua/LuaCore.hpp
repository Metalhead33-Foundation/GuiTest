#ifndef MH_SCRIPTING_LUA_LUACORE_HPP
#define MH_SCRIPTING_LUA_LUACORE_HPP
/**
 * @file LuaCore.hpp
 * @brief Sandboxed Lua / LuaJIT runtime wrapper backed by `Elv::Io::System`.
 */
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Scripting/Lua/LuaCompat.hpp>
#include <Scripting/QuickJS/JsBindingCommon.hpp>
#include <Scripting/ScriptingLib.hpp>

#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace Mh::Scripting::Lua {

/**
 * @brief Base class for native C++ object holders owned by a `lua_State*`.
 *
 * Registered per `lua_State*` so @ref Core::releaseNativeObjects() and `~Core()` can
 * deterministically disconnect signals and release native resources before `lua_close`.
 */
class MH_SCRIPTING_LUA_API LuaHolderBase {
public:
	/** @brief Virtual destructor. */
	virtual ~LuaHolderBase() = default;

	/** @brief Releases signal connections and the wrapped native handle idempotently. */
	virtual void dispose() noexcept = 0;

	/** @brief Reports whether @ref dispose() has already run. */
	virtual bool isDisposed() const noexcept = 0;

	/** @brief Returns the bag owning this wrapper's scoped signal connections. */
	ConnectionBag& connections() noexcept { return connections_; }

	/** @brief Returns the owning Lua state (null after unregistration). */
	lua_State* ownerState() const noexcept { return ownerState_; }

	/** @brief Registers @p holder in @p L's teardown list. */
	static void registerHolder(lua_State* L, LuaHolderBase* holder);

	/** @brief Removes @p holder from its owning state's teardown list. */
	static void unregisterHolder(LuaHolderBase* holder) noexcept;

	/** @brief Disposes every registered holder belonging to @p L. */
	static void releaseAllHolders(lua_State* L) noexcept;

protected:
	/** @brief Scoped signal connections disconnected on disposal. */
	ConnectionBag connections_;
	/** @brief Owning Lua state pointer. */
	lua_State* ownerState_ = nullptr;
};

/**
 * @brief Releases every registered @ref LuaHolderBase belonging to @p L.
 * @param L Lua state being torn down.
 */
MH_SCRIPTING_LUA_API void releaseAllLuaHolders(lua_State* L) noexcept;

/**
 * @brief Owns a sandboxed `lua_State*` supporting both LuaJIT 2.1 and Lua 5.4.
 *
 * Opens only safe standard libraries (`base` minus `dofile`/`loadfile`/`load`/`loadstring`,
 * `table`, `string`, `math`, plus `utf8` on Lua 5.3+ or `bit` on LuaJIT). Never exposes
 * `io`, `os`, `package`, `debug`, `ffi`, or `jit`. Binary bytecode chunks (`\x1b...`)
 * are rejected at both `eval()` and `require()`.
 */
class MH_SCRIPTING_LUA_API Core {
public:
	/** @brief Callback populating fields on a newly created module table at stack top. */
	using ModuleCreator = std::function<void(lua_State*)>;
	/** @brief Optional output sink invoked by the sandboxed global `print(...)` function. */
	using PrintSink = std::function<void(std::string_view)>;

	/**
	 * @brief Creates a sandboxed Lua state reading modules from @p iosys.
	 * @param iosys Filesystem used by the sandboxed `require()` loader.
	 */
	explicit Core(Elv::Io::System& iosys);

	/** @brief Releases native holders and closes the owned `lua_State*`. */
	~Core();

	Core(const Core&) = delete;
	Core& operator=(const Core&) = delete;

	/** @brief Returns the owned `lua_State*`. */
	lua_State* state() const noexcept { return L_; }

	/** @brief Returns the underlying filesystem reference. */
	Elv::Io::System& ioSystem() const noexcept { return iosys_; }

	/** @brief Installs an optional sink receiving formatted `print(...)` output. */
	void setPrintSink(PrintSink sink);

	/**
	 * @brief Registers a native module table accessible both as a global and via `require(name)`.
	 * @param name Module identifier (e.g. `"ElvCore"`).
	 * @param creator Callback invoked with an empty module table on top of the stack.
	 */
	void insertModule(const std::string& name, const ModuleCreator& creator);

	/**
	 * @brief Compiles and executes Lua source text (rejecting binary bytecode).
	 * @param code UTF-8 Lua source code.
	 * @param chunkName Chunk label reported in error messages.
	 * @throws std::runtime_error On bytecode rejection, syntax error, or runtime error.
	 */
	void eval(std::string_view code, std::string_view chunkName = "chunk");

	/** @brief Evaluates Lua source expected to return a string value. */
	std::string evalString(std::string_view code, std::string_view chunkName = "chunk");

	/** @brief Evaluates Lua source expected to return a numeric value. */
	double evalNumber(std::string_view code, std::string_view chunkName = "chunk");

	/** @brief Evaluates Lua source expected to return a boolean value. */
	bool evalBool(std::string_view code, std::string_view chunkName = "chunk");

	/**
	 * @brief Loads and executes a sandboxed Lua script from @p iosys.
	 * @param virtualPath Virtual path validated via `Binary::validateSandboxPath()`.
	 */
	void runFile(const std::string& virtualPath);

	/** @brief Disposes every registered @ref LuaHolderBase belonging to this state. */
	void releaseNativeObjects() noexcept;

private:
	static int luaPrintCallback(lua_State* L);
	static int luaRequireCallback(lua_State* L);
	void openSafeLibraries();
	std::string readScriptFile(const std::string& virtualPath) const;

	Elv::Io::System& iosys_;
	lua_State* L_ = nullptr;
	PrintSink printSink_;
	std::map<std::string, int> moduleRefs_;
};

} // namespace Mh::Scripting::Lua

#endif // MH_SCRIPTING_LUA_LUACORE_HPP
