#ifndef MH_SCRIPTING_QUICKJS_JSCORE_HPP
#define MH_SCRIPTING_QUICKJS_JSCORE_HPP
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <vector>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/QuickJS/Compat/JsCompat.hpp>

namespace JS {

enum class CreatedObjectType {
	PLAIN_OBJECT,
	ARRAY,
	MAP,
	SET
};

/**
 * @brief The script module system `Core::run()` evaluates the entry point with.
 *
 * Native ES modules are the default. CommonJS is an opt-in compatibility
 * path for callers that still ship `require()`/`module.exports` scripts; it
 * installs `require` only when selected and never changes the default.
 */
enum class ModuleFormat {
	ESModules,
	CommonJS
};

typedef std::function<bool(JSContext*)> JsTask;
typedef std::function<bool(JSContext*, unsigned, JS::Value*)> JsFun;
typedef std::function<std::string(const std::string&)> FileReadFunction;

class MH_SCRIPTING_API Core
{
public:
	typedef std::function<void(JSContext&, JS::RootedObject&)> ModuleCreator;
	typedef std::function<void(JSContext*, JSValueConst)> RawModuleCreator;
	typedef std::function<void(JSContext&)> ContextAccessor;

private:
	JSRuntime* runtime = nullptr;
	JSContext* cx = nullptr;
	/**
	 * @brief Native ES modules registered from C++ (`GUI`, `Audio`, ...).
	 *
	 * The value is the exports object (or the function for helper modules such
	 * as `print`); it is also the private value of the QuickJS C module, which
	 * keeps the exports alive until the module init callback populates them.
	 */
	std::map<std::string, JS::PersistentRootedObject> moduleRegistry;
	/// @brief CommonJS compatibility modules: name -> `module` object (`module.exports` is the value).
	std::map<std::string, JS::PersistentRootedObject> commonJsModules;
	/// @brief The CommonJS module currently executing, for relative `require()` resolution.
	std::vector<std::string> moduleStack;
	/// @brief Normalizes a module name (`.`/`..`, slashes) without changing the root.
	std::string normalizeModuleName(const std::string& name) const;
	/// @brief Resolves a specifier against the module that issued it (ES module loader).
	std::string resolveModuleSpecifier(const std::string& baseName, const std::string& specifier) const;
	/// @brief Resolves a `require()` specifier against the executing CommonJS module.
	std::string resolveModuleName(const std::string& caller, const std::string& specifier) const;
	/// @brief The innermost executing CommonJS module, or an empty string outside one.
	std::string currentModuleName() const;
	/// @brief The virtual filename a CommonJS module is reported under.
	static std::string moduleFileName(const std::string& name);
	/// @brief Builds a native ES module from an already-populated exports object.
	void createNativeModule(const std::string& moduleName, JS::HandleObject exportsObject);
	/// @brief Compiles a module and installs its `import.meta.url`.
	JSValue compileModuleValue(const std::string& code, const std::string& moduleName);
	/// @brief Installs `import.meta.url` on a compiled module.
	bool setModuleMetaUrl(JSContext* context, JSModuleDef* module, const std::string& moduleName);
	Elv::Io::System& iosys;
	std::unique_ptr<JS::RootedObject> global;
	static std::map<JSContext*, Core*> CONTEXT_MAP;
	void initialize();

public:
	// Static initializer
	static bool inintializeJs();
	/// @brief Correctly spelled alias for @ref inintializeJs().
	static bool initializeJs() { return inintializeJs(); }
	static void shutdownJs();
	// Constructor and destructor
	explicit Core(Elv::Io::System& iosys, bool initSelfHosting = true);
	~Core();
	// Internal Stuff
	std::string getCodeFromJsFile(const std::string& path, bool isRaw = false) const;
	// JS stuff
	JSObject* createGlobal();
	/// @brief Installs the globals for the selected module system; `require` is CommonJS-only.
	void registerGlobals(const JS::HandleObject& global, bool includeCommonJs = false);
	bool compileAndExecuteScript(const std::string code, JS::RootedValue* retval = nullptr, const std::string& scriptName = "noname");
	bool compileAndExecuteScript(const FileReadFunction& codereader, JS::RootedValue* retval = nullptr, const std::string& scriptName = "noname");
	bool compileAndExecuteScript(JS::RootedValue* retval = nullptr, const std::string& scriptName = "noname");
	/// @brief CommonJS compatibility loader; only used when `ModuleFormat::CommonJS` is selected.
	bool compileAndExecuteCommonJSModule(const std::string code, JS::RootedValue& retval, const std::string& moduleName);
	bool compileAndExecuteCommonJSModule(const FileReadFunction& codereader, JS::RootedValue& retval, const std::string& moduleName);
	bool compileAndExecuteCommonJSModule(JS::RootedValue& retval, const std::string& moduleName);
	bool runToplevelModule(const std::string code, const std::string& moduleName);
	bool runToplevelModule(const FileReadFunction& codereader, const std::string& moduleName);
	bool runToplevelModule(const std::string& moduleName);
	std::string GetJsFileAsString(JS::CallArgs& args) const;
	void insertModule(const std::string& moduleName, const ModuleCreator& creator,
					  CreatedObjectType objectType = CreatedObjectType::PLAIN_OBJECT, size_t arrSize = 0);
	void insertModule(const std::string& moduleName, const JSClass& protoClass, const ModuleCreator& creator);
	void insertModule(const std::string& moduleName, const JSClass& protoClass, JS::Handle<JSObject*> proto, const ModuleCreator& creator);
	void insertModule(const std::string& moduleName, JSNative call, unsigned nargs, unsigned flags);
	/**
	 * @brief Registers a native ES module populated directly through the QuickJS C API.
	 * @param moduleName Canonical import specifier (e.g. `"Audio"`, `"IO"`).
	 * @param creator Callback filling properties on the module's exports object.
	 */
	void insertRawModule(const std::string& moduleName, const RawModuleCreator& creator);
	void executeWithinContext(const ContextAccessor& accessor);
	// JSClass
	/// @brief Runs `main.js`; native ES modules are the default, CommonJS is opt-in.
	void run(ModuleFormat format = ModuleFormat::ESModules);
	/// @brief Runs `main.js` through the CommonJS compatibility loader.
	void runCommonJs();
	// Static JS stuff
	static int JsNativeModuleInit(JSContext* cx, JSModuleDef* module);
	static char* JsModuleNormalize(JSContext* cx, const char* baseName, const char* moduleName, void* opaque);
	static JSModuleDef* JsModuleLoader(JSContext* cx, const char* moduleName, void* opaque);
	/**
	 * @brief Releases every script wrapper's native object while the context is alive.
	 *
	 * A wrapper's native handle can own a widget whose signal callback roots the
	 * wrapper. That cycle is invisible to QuickJS, so the teardown calls this
	 * before dropping the context's roots: the widgets, models and other native
	 * handles die first, their signal roots are released, and the context can then
	 * be freed without leaving objects in the runtime.
	 */
	void releaseNativeObjects();
	static bool JsDofile(JSContext* cx, unsigned argc, JS::Value* vp);
	static bool JsRequire(JSContext* cx, unsigned argc, JS::Value* vp);
};

} // namespace JS

#endif // MH_SCRIPTING_QUICKJS_JSCORE_HPP
