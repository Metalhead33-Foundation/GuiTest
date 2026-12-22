#ifndef JSCORE_MH33_HPP
#define JSCORE_MH33_HPP
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <vector>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <JS/JsCompat.hpp>

namespace JS {

enum class CreatedObjectType {
	PLAIN_OBJECT,
	ARRAY,
	MAP,
	SET
};

typedef std::function<bool(JSContext*)> JsTask;
typedef std::function<bool(JSContext*, unsigned, JS::Value*)> JsFun;
typedef std::function<std::string(const std::string&)> FileReadFunction;

class Core
{
public:
	typedef std::function<void(JSContext&, JS::RootedObject&)> ModuleCreator;
	typedef std::function<void(JSContext&)> ContextAccessor;

private:
	JSRuntime* runtime = nullptr;
	JSContext* cx = nullptr;
	/// @brief Modules registered from C++ (`GUI`, `Audio`, ...): name -> exports object.
	std::map<std::string, JS::PersistentRootedObject> moduleRegistry;
	/// @brief Modules loaded from a file: name -> `module` object (`module.exports` is the value).
	std::map<std::string, JS::PersistentRootedObject> commonJsModules;
	/// @brief Compiled ES module values, kept alive for `runToplevelModule`.
	std::map<std::string, JS::Value> esModules;
	/// @brief The module currently executing, for relative `require()` resolution.
	std::vector<std::string> moduleStack;
	/// @brief Normalizes a module name (`.`/`..`, slashes) without changing the root.
	std::string normalizeModuleName(const std::string& name) const;
	/// @brief Resolves a specifier against the module that issued it.
	std::string resolveModuleName(const std::string& caller, const std::string& specifier) const;
	/// @brief The innermost executing module, or an empty string outside a module.
	std::string currentModuleName() const;
	/// @brief The virtual filename a module name is reported under.
	static std::string moduleFileName(const std::string& name);
	Elv::Io::System& iosys;
	std::unique_ptr<JS::RootedObject> global;
	static std::map<JSContext*, Core*> CONTEXT_MAP;
	void initialize();

public:
	// Static initializer
	static bool inintializeJs();
	static void shutdownJs();
	// Constructor and destructor
	explicit Core(Elv::Io::System& iosys, bool initSelfHosting = true);
	~Core();
	// Internal Stuff
	std::string getCodeFromJsFile(const std::string& path, bool isRaw = false) const;
	// JS stuff
	JSObject* createGlobal();
	void registerGlobals(const JS::HandleObject& global);
	bool compileAndExecuteScript(const std::string code, JS::RootedValue* retval = nullptr, const std::string& scriptName = "noname");
	bool compileAndExecuteScript(const FileReadFunction& codereader, JS::RootedValue* retval = nullptr, const std::string& scriptName = "noname");
	bool compileAndExecuteScript(JS::RootedValue* retval = nullptr, const std::string& scriptName = "noname");
	bool compileAndExecuteCommonJSModule(const std::string code, JS::RootedValue& retval, const std::string& moduleName);
	bool compileAndExecuteCommonJSModule(const FileReadFunction& codereader, JS::RootedValue& retval, const std::string& moduleName);
	bool compileAndExecuteCommonJSModule(JS::RootedValue& retval, const std::string& moduleName);
	JSObject* compileModuleFromSource(const std::string code, const std::string& moduleName);
	JSObject* compileModuleFromSource(const FileReadFunction& codereader, const std::string& moduleName);
	JSObject* compileModuleFromSource(const std::string& moduleName);
	bool runToplevelModule(const std::string code, const std::string& moduleName);
	bool runToplevelModule(const FileReadFunction& codereader, const std::string& moduleName);
	bool runToplevelModule(const std::string& moduleName);
	std::string GetJsFileAsString(JS::CallArgs& args) const;
	void insertModule(const std::string& moduleName, const ModuleCreator& creator,
					  CreatedObjectType objectType = CreatedObjectType::PLAIN_OBJECT, size_t arrSize = 0);
	void insertModule(const std::string& moduleName, const JSClass& protoClass, const ModuleCreator& creator);
	void insertModule(const std::string& moduleName, const JSClass& protoClass, JS::Handle<JSObject*> proto, const ModuleCreator& creator);
	void insertModule(const std::string& moduleName, JSNative call, unsigned nargs, unsigned flags);
	void executeWithinContext(const ContextAccessor& accessor);
	// JSClass
	void run(bool module = false);
	// Static JS stuff
	static JSObject* JsResolveModuleHook(JSContext* cx, JS::HandleValue modulePrivate, JS::HandleObject moduleRequest);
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

#endif // JSCORE_MH33_HPP
