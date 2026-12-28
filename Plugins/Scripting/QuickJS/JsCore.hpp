#ifndef MH_SCRIPTING_QUICKJS_JSCORE_HPP
#define MH_SCRIPTING_QUICKJS_JSCORE_HPP
/**
 * @file JsCore.hpp
 * @brief Direct-QuickJS runtime wrapper supporting native ES modules and optional CommonJS.
 */
#include <quickjs.h>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace JS {

/**
 * @brief The script module system `Core::run()` evaluates the entry point with.
 *
 * Native ES modules are the default. CommonJS is an opt-in compatibility path for callers
 * that still ship `require()`/`module.exports` scripts; it installs `require` only when
 * selected and never changes the default.
 */
enum class ModuleFormat {
	ESModules,
	CommonJS
};

/** @brief Callback returning script source text for a virtual file path. */
typedef std::function<std::string(const std::string&)> FileReadFunction;

/**
 * @brief Owns a single QuickJS `JSRuntime` + `JSContext` with ES-module and CommonJS loading.
 */
class MH_SCRIPTING_QUICKJS_API Core
{
public:
	/** @brief Callback populating properties on a native module exports object. */
	typedef std::function<void(JSContext*, JSValueConst)> RawModuleCreator;
	/** @brief Callback executed with direct access to the owned `JSContext`. */
	typedef std::function<void(JSContext&)> ContextAccessor;

private:
	JSRuntime* runtime = nullptr;
	JSContext* cx = nullptr;
	JSValue global = JS_UNDEFINED;
	/** @brief Owned native ES module export objects (name -> `JSValue`). */
	std::map<std::string, JSValue> moduleRegistry;
	/** @brief Owned CommonJS compatibility modules (name -> `module` object). */
	std::map<std::string, JSValue> commonJsModules;
	/** @brief Executing CommonJS module stack for relative `require()` resolution. */
	std::vector<std::string> moduleStack;
	Elv::Io::System& iosys;
	static std::map<JSContext*, Core*> CONTEXT_MAP;

	std::string normalizeModuleName(const std::string& name) const;
	std::string resolveModuleSpecifier(const std::string& baseName, const std::string& specifier) const;
	std::string resolveModuleName(const std::string& caller, const std::string& specifier) const;
	std::string currentModuleName() const;
	static std::string moduleFileName(const std::string& name);
	void createNativeModule(const std::string& moduleName, JSValueConst exportsValue);
	JSValue compileModuleValue(const std::string& code, const std::string& moduleName);
	bool setModuleMetaUrl(JSContext* context, JSModuleDef* module, const std::string& moduleName);
	void initialize();

public:
	/** @brief Legacy session initializer hook (no-op for direct QuickJS). */
	static bool inintializeJs();
	/** @brief Correctly spelled alias for @ref inintializeJs(). */
	static bool initializeJs() { return inintializeJs(); }
	/** @brief Legacy session shutdown hook (no-op for direct QuickJS). */
	static void shutdownJs();

	/**
	 * @brief Creates a QuickJS runtime and context reading scripts from @p iosys.
	 * @param iosys Filesystem used to resolve script modules.
	 * @param initSelfHosting Unused compatibility flag retained for callers.
	 */
	explicit Core(Elv::Io::System& iosys, bool initSelfHosting = true);
	/** @brief Releases native holders, owned module values, context and runtime. */
	~Core();

	Core(const Core&) = delete;
	Core& operator=(const Core&) = delete;

	/** @brief Reads script text from @p iosys for @p path. */
	std::string getCodeFromJsFile(const std::string& path, bool isRaw = false) const;
	/** @brief Returns a newly duplicated global object (`JS_FreeValue` caller-owned). */
	JSValue globalObject() const;
	/** @brief Returns the owned `JSContext*`. */
	JSContext* context() const noexcept { return cx; }

	/** @brief Installs `print`, `dofile`, `console` (and `require` when @p includeCommonJs). */
	void registerGlobals(JSValueConst globalObj, bool includeCommonJs = false);

	/**
	 * @brief Evaluates a strict global script.
	 * @param code JavaScript source text.
	 * @param retval Optional out-parameter receiving an owned `JSValue` (caller frees).
	 * @param scriptName Filename reported in stack traces.
	 * @return True on success.
	 * @throws JS::Exception On syntax or runtime errors.
	 */
	bool compileAndExecuteScript(const std::string& code, JSValue* retval = nullptr,
								 const std::string& scriptName = "noname");
	/** @brief Evaluates a global script fetched via @p codereader. */
	bool compileAndExecuteScript(const FileReadFunction& codereader, JSValue* retval = nullptr,
								 const std::string& scriptName = "noname");
	/** @brief Evaluates a global script loaded from `iosys`. */
	bool compileAndExecuteScript(JSValue* retval = nullptr,
								 const std::string& scriptName = "noname");

	/**
	 * @brief Evaluates a CommonJS module source string.
	 * @param code Module source text.
	 * @param retval Out-parameter receiving owned `module.exports` (caller frees).
	 * @param moduleName Logical module name.
	 * @return True on success.
	 */
	bool compileAndExecuteCommonJSModule(const std::string& code, JSValue& retval,
										 const std::string& moduleName);
	/** @brief Evaluates a CommonJS module fetched via @p codereader. */
	bool compileAndExecuteCommonJSModule(const FileReadFunction& codereader, JSValue& retval,
										 const std::string& moduleName);
	/** @brief Evaluates a CommonJS module loaded from `iosys`. */
	bool compileAndExecuteCommonJSModule(JSValue& retval, const std::string& moduleName);

	/** @brief Compiles, resolves and runs a top-level ES module from source text. */
	bool runToplevelModule(const std::string& code, const std::string& moduleName);
	/** @brief Runs a top-level ES module fetched via @p codereader. */
	bool runToplevelModule(const FileReadFunction& codereader, const std::string& moduleName);
	/** @brief Runs a top-level ES module loaded from `iosys`. */
	bool runToplevelModule(const std::string& moduleName);

	/**
	 * @brief Registers a native ES module populated directly through the QuickJS C API.
	 * @param moduleName Canonical import specifier (e.g. `"Audio"`, `"IO"`, `"GUI"`).
	 * @param creator Callback filling properties on the module's exports object.
	 */
	void insertRawModule(const std::string& moduleName, const RawModuleCreator& creator);
	/** @brief Alias for @ref insertRawModule(). */
	void insertModule(const std::string& moduleName, const RawModuleCreator& creator)
	{
		insertRawModule(moduleName, creator);
	}
	/**
	 * @brief Registers a native module whose default (and named) export is a single C function.
	 * @param moduleName Module specifier and function name.
	 * @param call QuickJS native function callback.
	 * @param arity Formal parameter count.
	 */
	void insertFunctionModule(const std::string& moduleName, JSCFunction* call, int arity);

	/** @brief Runs @p accessor with the owned `JSContext`. */
	void executeWithinContext(const ContextAccessor& accessor);
	/** @brief Runs `main.js`; native ES modules are the default, CommonJS is opt-in. */
	void run(ModuleFormat format = ModuleFormat::ESModules);
	/** @brief Runs `main.js` through the CommonJS compatibility loader. */
	void runCommonJs();

	/**
	 * @brief Releases every registered @ref Mh::Scripting::Qjs::NativeHolder while alive.
	 *
	 * Disconnects C++ signals and drops callback roots before the context is torn down,
	 * breaking C++-signal ↔ JS-wrapper reference cycles deterministically.
	 */
	void releaseNativeObjects();

	/** @brief QuickJS C module initializer forwarding registered exports. */
	static int JsNativeModuleInit(JSContext* cx, JSModuleDef* module);
	/** @brief QuickJS ES module specifier normalizer. */
	static char* JsModuleNormalize(JSContext* cx, const char* baseName,
								   const char* moduleName, void* opaque);
	/** @brief QuickJS ES module source loader reading through `iosys`. */
	static JSModuleDef* JsModuleLoader(JSContext* cx, const char* moduleName, void* opaque);
	/** @brief Built-in `dofile(path)` global function. */
	static JSValue JsDofile(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv);
	/** @brief CommonJS `require(specifier)` global function. */
	static JSValue JsRequire(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv);
	/** @brief Built-in `print(...args)` global function. */
	static JSValue JsPrint(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv);
};

} // namespace JS

#endif // MH_SCRIPTING_QUICKJS_JSCORE_HPP
