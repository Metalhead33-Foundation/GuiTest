#include "JsCore.hpp"
#include "JsBindingRuntime.hpp"
#include "JsException.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace JS {

std::map<JSContext*, Core*> Core::CONTEXT_MAP;

namespace {

std::string valueToUtf8Lossy(JSContext* cx, JSValueConst value)
{
	std::size_t len = 0;
	const char* text = JS_ToCStringLen(cx, &len, value);
	if (text == nullptr) {
		if (JS_HasException(cx)) {
			JSValue ex = JS_GetException(cx);
			JS_FreeValue(cx, ex);
		}
		return {};
	}
	std::string result(text, len);
	JS_FreeCString(cx, text);
	return result;
}

std::vector<std::string> moduleExportNames(JSContext* ctx, JSValueConst exports, const std::string& moduleName)
{
	std::vector<std::string> names;
	auto add = [&names](std::string name) {
		if (name.empty()) {
			return;
		}
		if (std::find(names.begin(), names.end(), name) == names.end()) {
			names.push_back(std::move(name));
		}
	};
	add("default");
	if (JS_IsFunction(ctx, exports)) {
		add(moduleName);
		return names;
	}
	JSPropertyEnum* table = nullptr;
	uint32_t length = 0;
	if (JS_GetOwnPropertyNames(ctx, &table, &length, exports, JS_GPN_STRING_MASK) < 0) {
		throw JS::Exception(ctx);
	}
	for (uint32_t index = 0; index < length; ++index) {
		const char* name = JS_AtomToCString(ctx, table[index].atom);
		if (name == nullptr) {
			JS_FreePropertyEnum(ctx, table, length);
			throw JS::Exception(ctx);
		}
		if (std::strcmp(name, "__esModule") != 0 && std::strcmp(name, "default") != 0) {
			add(name);
		}
		JS_FreeCString(ctx, name);
	}
	JS_FreePropertyEnum(ctx, table, length);
	return names;
}

bool setNativeModuleExports(JSContext* ctx, JSModuleDef* module, JSValueConst exportsValue,
							const std::string& moduleName)
{
	const bool functionModule = JS_IsFunction(ctx, exportsValue);
	const std::vector<std::string> names = moduleExportNames(ctx, exportsValue, moduleName);
	for (const std::string& name : names) {
		JSValue value = (functionModule || name == "default")
			? JS_DupValue(ctx, exportsValue)
			: JS_GetPropertyStr(ctx, exportsValue, name.c_str());
		if (JS_IsException(value)) {
			return false;
		}
		if (JS_SetModuleExport(ctx, module, name.c_str(), value) < 0) {
			return false;
		}
	}
	return true;
}

} // namespace

bool Core::inintializeJs()
{
	return true;
}

void Core::shutdownJs()
{
}

Core::Core(Elv::Io::System& iosys, bool initSelfHosting)
	: iosys(iosys)
{
	(void)initSelfHosting;
	runtime = JS_NewRuntime();
	if (runtime == nullptr) {
		throw std::runtime_error("Could not create the QuickJS runtime");
	}
	cx = JS_NewContext(runtime);
	if (cx == nullptr) {
		JS_FreeRuntime(runtime);
		runtime = nullptr;
		throw std::runtime_error("Could not create the QuickJS context");
	}
	CONTEXT_MAP.emplace(cx, this);
	JS_SetModuleLoaderFunc(runtime, &Core::JsModuleNormalize, &Core::JsModuleLoader, this);
	initialize();
}

Core::~Core()
{
	if (cx != nullptr) {
		Mh::Scripting::Qjs::releaseAllHolders(cx);
		for (auto& [name, val] : commonJsModules) {
			(void)name;
			JS_FreeValue(cx, val);
		}
		commonJsModules.clear();
		for (auto& [name, val] : moduleRegistry) {
			(void)name;
			JS_FreeValue(cx, val);
		}
		moduleRegistry.clear();
		if (!JS_IsUndefined(global)) {
			JS_FreeValue(cx, global);
			global = JS_UNDEFINED;
		}
		CONTEXT_MAP.erase(cx);
		JS_FreeContext(cx);
		cx = nullptr;
	}
	if (runtime != nullptr) {
		JS_FreeRuntime(runtime);
		runtime = nullptr;
	}
}

void Core::initialize()
{
	global = JS_GetGlobalObject(cx);
	insertFunctionModule("dofile", &Core::JsDofile, 1);
	insertFunctionModule("print", &Core::JsPrint, 1);
	insertRawModule("console", [](JSContext* ctx, JSValueConst exports) {
		JS_SetPropertyStr(ctx, exports, "log", JS_NewCFunction(ctx, &Core::JsPrint, "log", 1));
	});
}

JSValue Core::globalObject() const
{
	return JS_GetGlobalObject(cx);
}

void Core::registerGlobals(JSValueConst globalObj, bool includeCommonJs)
{
	if (auto it = moduleRegistry.find("print"); it != moduleRegistry.end()) {
		JS_SetPropertyStr(cx, globalObj, "print", JS_DupValue(cx, it->second));
	}
	if (auto it = moduleRegistry.find("dofile"); it != moduleRegistry.end()) {
		JS_SetPropertyStr(cx, globalObj, "dofile", JS_DupValue(cx, it->second));
	}
	if (auto it = moduleRegistry.find("console"); it != moduleRegistry.end()) {
		JS_SetPropertyStr(cx, globalObj, "console", JS_DupValue(cx, it->second));
	}
	if (includeCommonJs) {
		JS_SetPropertyStr(cx, globalObj, "require",
						  JS_NewCFunction(cx, &Core::JsRequire, "require", 1));
	}
}

JSValue Core::JsPrint(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	for (int i = 0; i < argc; ++i) {
		if (i > 0) {
			std::cout << " ";
		}
		JSValueConst arg = argv[i];
		if (JS_IsUndefined(arg)) {
			std::cout << "undefined";
		} else if (JS_IsNull(arg)) {
			std::cout << "null";
		} else if (JS_IsBool(arg)) {
			std::cout << (JS_ToBool(cx, arg) != 0 ? "true" : "false");
		} else if (Mh::Scripting::Qjs::qjsIsBigInt(cx, arg)) {
			std::cout << valueToUtf8Lossy(cx, arg) << "n";
		} else if (JS_IsObject(arg)) {
			JSValue space = JS_NewInt32(cx, 2);
			JSValue json = JS_JSONStringify(cx, arg, JS_UNDEFINED, space);
			JS_FreeValue(cx, space);
			if (!JS_IsException(json) && !JS_IsUndefined(json) && !JS_IsNull(json)) {
				const char* text = JS_ToCString(cx, json);
				if (text != nullptr) {
					std::cout << text;
					JS_FreeCString(cx, text);
					JS_FreeValue(cx, json);
					continue;
				}
			}
			if (JS_IsException(json)) {
				JSValue ex = JS_GetException(cx);
				JS_FreeValue(cx, ex);
			} else {
				JS_FreeValue(cx, json);
			}
			std::cout << valueToUtf8Lossy(cx, arg);
		} else {
			std::cout << valueToUtf8Lossy(cx, arg);
		}
	}
	std::cout << std::endl;
	return JS_UNDEFINED;
}

JSValue Core::JsDofile(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		auto found = CONTEXT_MAP.find(cx);
		if (found == CONTEXT_MAP.end() || found->second == nullptr) {
			throw std::runtime_error("dofile: missing scripting core");
		}
		if (argc < 1 || !JS_IsString(argv[0])) {
			throw std::runtime_error("dofile: expected a file name");
		}
		const std::string path = valueToUtf8Lossy(cx, argv[0]);
		const std::string code = found->second->getCodeFromJsFile(path, true);
		JSValue result = JS_UNDEFINED;
		found->second->compileAndExecuteScript(code, &result, path);
		return result;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue Core::JsRequire(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	try {
		auto found = CONTEXT_MAP.find(cx);
		if (found == CONTEXT_MAP.end() || found->second == nullptr) {
			throw std::runtime_error("require: missing scripting core");
		}
		Core* core = found->second;
		const std::string specifier = (argc >= 1 && JS_IsString(argv[0]))
			? valueToUtf8Lossy(cx, argv[0]) : std::string();
		const std::string resolved = core->resolveModuleName(core->currentModuleName(), specifier);
		JSValue result = JS_UNDEFINED;
		core->compileAndExecuteCommonJSModule(result, resolved);
		return result;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

bool Core::compileAndExecuteScript(const std::string& code, JSValue* retval, const std::string& scriptName)
{
	JSValue result = JS_Eval(cx, code.c_str(), code.size(), scriptName.c_str(),
							 JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT);
	if (JS_IsException(result)) {
		throw Exception(cx);
	}
	if (retval != nullptr) {
		*retval = result;
	} else {
		JS_FreeValue(cx, result);
	}
	return true;
}

bool Core::compileAndExecuteScript(const FileReadFunction& codereader, JSValue* retval,
								   const std::string& scriptName)
{
	return compileAndExecuteScript(codereader(scriptName), retval, scriptName);
}

bool Core::compileAndExecuteScript(JSValue* retval, const std::string& scriptName)
{
	return compileAndExecuteScript(
		[this](const std::string& filename) { return getCodeFromJsFile(filename); },
		retval, scriptName);
}

bool Core::setModuleMetaUrl(JSContext* context, JSModuleDef* module, const std::string& moduleName)
{
	if (module == nullptr) {
		return false;
	}
	JSValue meta = JS_GetImportMeta(context, module);
	if (JS_IsException(meta)) {
		return false;
	}
	const std::string url = moduleName.starts_with("/scripts/")
		? moduleName : "/scripts/" + moduleName;
	JSValue urlValue = JS_NewString(context, url.c_str());
	if (JS_IsException(urlValue)) {
		JS_FreeValue(context, meta);
		return false;
	}
	if (JS_DefinePropertyValueStr(context, meta, "url", urlValue,
								  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE) < 0) {
		JS_FreeValue(context, meta);
		return false;
	}
	JS_FreeValue(context, meta);
	return true;
}

JSValue Core::compileModuleValue(const std::string& code, const std::string& moduleName)
{
	JSValue module = JS_Eval(cx, code.c_str(), code.size(), moduleName.c_str(),
							 JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
	if (JS_IsException(module)) {
		throw Exception(cx);
	}
	auto* definition = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(module));
	if (!setModuleMetaUrl(cx, definition, moduleName)) {
		JS_FreeValue(cx, module);
		throw Exception(cx);
	}
	return module;
}

bool Core::compileAndExecuteCommonJSModule(const std::string& code, JSValue& retval,
										   const std::string& moduleName)
{
	if (!JS_IsUndefined(global)) {
		JSValue existingRequire = JS_GetPropertyStr(cx, global, "require");
		const bool hasRequire = !JS_IsException(existingRequire) && !JS_IsUndefined(existingRequire);
		if (JS_IsException(existingRequire)) {
			JSValue ex = JS_GetException(cx);
			JS_FreeValue(cx, ex);
		} else {
			JS_FreeValue(cx, existingRequire);
		}
		if (!hasRequire) {
			JS_SetPropertyStr(cx, global, "require",
							  JS_NewCFunction(cx, &Core::JsRequire, "require", 1));
		}
	}

	const std::string name = normalizeModuleName(moduleName);
	JSValue moduleObj = JS_NewObject(cx);
	JSValue exportsObj = JS_NewObject(cx);
	if (JS_IsException(moduleObj) || JS_IsException(exportsObj)) {
		JS_FreeValue(cx, moduleObj);
		JS_FreeValue(cx, exportsObj);
		throw Exception(cx);
	}
	const std::string fileName = moduleFileName(name);
	const std::size_t lastSlash = fileName.find_last_of('/');
	const std::string directoryName = lastSlash == std::string::npos
		? std::string("/scripts") : fileName.substr(0, lastSlash);
	JS_DefinePropertyValueStr(cx, moduleObj, "exports", exportsObj,
							  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, moduleObj, "id", JS_NewStringLen(cx, name.data(), name.size()),
							  JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, moduleObj, "filename",
							  JS_NewStringLen(cx, fileName.data(), fileName.size()),
							  JS_PROP_ENUMERABLE);

	if (auto old = commonJsModules.find(name); old != commonJsModules.end()) {
		JS_FreeValue(cx, old->second);
		old->second = JS_DupValue(cx, moduleObj);
	} else {
		commonJsModules.emplace(name, JS_DupValue(cx, moduleObj));
	}
	moduleStack.push_back(name);
	try {
		const std::string wrapped =
			"(function (exports, require, module, __filename, __dirname) {" + code + "\n})";
		JSValue factory = JS_Eval(cx, wrapped.c_str(), wrapped.size(), name.c_str(),
								  JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT);
		if (JS_IsException(factory)) {
			throw Exception(cx);
		}
		JSValue requireVal = JS_GetPropertyStr(cx, global, "require");
		if (JS_IsException(requireVal)) {
			JS_FreeValue(cx, factory);
			throw Exception(cx);
		}
		JSValueConst argv[5] = {
			exportsObj,
			requireVal,
			moduleObj,
			JS_NewStringLen(cx, fileName.data(), fileName.size()),
			JS_NewStringLen(cx, directoryName.data(), directoryName.size())
		};
		JSValue callRes = JS_Call(cx, factory, global, 5, argv);
		JS_FreeValue(cx, argv[3]);
		JS_FreeValue(cx, argv[4]);
		JS_FreeValue(cx, requireVal);
		JS_FreeValue(cx, factory);
		if (JS_IsException(callRes)) {
			throw Exception(cx);
		}
		JS_FreeValue(cx, callRes);
	} catch (...) {
		moduleStack.pop_back();
		if (auto it = commonJsModules.find(name); it != commonJsModules.end()) {
			JS_FreeValue(cx, it->second);
			commonJsModules.erase(it);
		}
		JS_FreeValue(cx, moduleObj);
		throw;
	}
	moduleStack.pop_back();
	JSValue exported = JS_GetPropertyStr(cx, moduleObj, "exports");
	JS_FreeValue(cx, moduleObj);
	if (JS_IsException(exported)) {
		throw Exception(cx);
	}
	retval = exported;
	return true;
}

bool Core::compileAndExecuteCommonJSModule(const FileReadFunction& codereader, JSValue& retval,
										   const std::string& moduleName)
{
	const std::string name = normalizeModuleName(moduleName);
	if (auto nativeFind = moduleRegistry.find(name); nativeFind != moduleRegistry.end()) {
		retval = JS_DupValue(cx, nativeFind->second);
		return true;
	}
	if (auto moduleFind = commonJsModules.find(name); moduleFind != commonJsModules.end()) {
		JSValue exported = JS_GetPropertyStr(cx, moduleFind->second, "exports");
		if (JS_IsException(exported)) {
			throw Exception(cx);
		}
		retval = exported;
		return true;
	}
	return compileAndExecuteCommonJSModule(codereader(name), retval, name);
}

bool Core::compileAndExecuteCommonJSModule(JSValue& retval, const std::string& moduleName)
{
	return compileAndExecuteCommonJSModule(
		[this](const std::string& filename) { return getCodeFromJsFile(filename); },
		retval, moduleName);
}

bool Core::runToplevelModule(const std::string& code, const std::string& moduleName)
{
	const std::string name = normalizeModuleName(moduleName);
	JSValue module = compileModuleValue(code, name);
	if (JS_ResolveModule(cx, module) < 0) {
		JS_FreeValue(cx, module);
		throw Exception(cx);
	}
	JSValue result = JS_EvalFunction(cx, module);
	if (JS_IsException(result)) {
		throw Exception(cx);
	}
	JS_FreeValue(cx, result);
	return true;
}

bool Core::runToplevelModule(const FileReadFunction& codereader, const std::string& moduleName)
{
	return runToplevelModule(codereader(moduleName), moduleName);
}

bool Core::runToplevelModule(const std::string& moduleName)
{
	return runToplevelModule(
		[this](const std::string& filename) { return getCodeFromJsFile(filename); },
		moduleName);
}

void Core::insertRawModule(const std::string& moduleName, const RawModuleCreator& creator)
{
	JSValue exportsVal = JS_NewObjectProto(cx, JS_NULL);
	if (JS_IsException(exportsVal)) {
		throw Exception(cx);
	}
	creator(cx, exportsVal);
	createNativeModule(moduleName, exportsVal);
	if (auto existing = moduleRegistry.find(moduleName); existing != moduleRegistry.end()) {
		JS_FreeValue(cx, existing->second);
		existing->second = exportsVal;
	} else {
		moduleRegistry.emplace(moduleName, exportsVal);
	}
}

void Core::insertFunctionModule(const std::string& moduleName, JSCFunction* call, int arity)
{
	JSValue fn = JS_NewCFunction(cx, call, moduleName.c_str(), arity);
	if (JS_IsException(fn)) {
		throw Exception(cx);
	}
	createNativeModule(moduleName, fn);
	if (auto existing = moduleRegistry.find(moduleName); existing != moduleRegistry.end()) {
		JS_FreeValue(cx, existing->second);
		existing->second = fn;
	} else {
		moduleRegistry.emplace(moduleName, fn);
	}
}

void Core::createNativeModule(const std::string& moduleName, JSValueConst exportsValue)
{
	JSModuleDef* module = JS_NewCModule(cx, moduleName.c_str(), &Core::JsNativeModuleInit);
	if (module == nullptr) {
		throw Exception(cx);
	}
	if (JS_SetModulePrivateValue(cx, module, JS_DupValue(cx, exportsValue)) < 0) {
		throw Exception(cx);
	}
	const std::vector<std::string> names = moduleExportNames(cx, exportsValue, moduleName);
	for (const std::string& name : names) {
		if (JS_AddModuleExport(cx, module, name.c_str()) < 0) {
			throw Exception(cx);
		}
	}
}

int Core::JsNativeModuleInit(JSContext* cx, JSModuleDef* module)
{
	auto found = CONTEXT_MAP.find(cx);
	if (found == CONTEXT_MAP.end() || found->second == nullptr) {
		JS_ThrowInternalError(cx, "Native module: missing scripting core");
		return -1;
	}
	JSValue exports = JS_GetModulePrivateValue(cx, module);
	if (JS_IsException(exports)) {
		return -1;
	}
	const JSAtom nameAtom = JS_GetModuleName(cx, module);
	const char* nameText = nameAtom == JS_ATOM_NULL ? nullptr : JS_AtomToCString(cx, nameAtom);
	if (nameAtom != JS_ATOM_NULL) {
		JS_FreeAtom(cx, nameAtom);
	}
	if (nameText == nullptr) {
		JS_FreeValue(cx, exports);
		return -1;
	}
	const std::string moduleName(nameText);
	JS_FreeCString(cx, nameText);
	try {
		if (!setNativeModuleExports(cx, module, exports, moduleName)) {
			JS_FreeValue(cx, exports);
			return -1;
		}
	} catch (const std::exception& error) {
		JS_FreeValue(cx, exports);
		JS_ThrowInternalError(cx, "Native module '%s': %s", moduleName.c_str(), error.what());
		return -1;
	}
	JS_FreeValue(cx, exports);
	return 0;
}

char* Core::JsModuleNormalize(JSContext* cx, const char* baseName,
							  const char* moduleName, void* opaque)
{
	auto* core = static_cast<Core*>(opaque);
	if (core == nullptr || moduleName == nullptr) {
		JS_ThrowInternalError(cx, "Module normalizer: missing scripting core");
		return nullptr;
	}
	try {
		const std::string normalized = core->resolveModuleSpecifier(baseName ? baseName : "", moduleName);
		return js_strdup(cx, normalized.c_str());
	} catch (const std::exception& error) {
		JS_ThrowReferenceError(cx, "Invalid module specifier '%s': %s", moduleName, error.what());
		return nullptr;
	}
}

JSModuleDef* Core::JsModuleLoader(JSContext* cx, const char* moduleName, void* opaque)
{
	auto* core = static_cast<Core*>(opaque);
	if (core == nullptr || moduleName == nullptr) {
		JS_ThrowInternalError(cx, "Module loader: missing scripting core");
		return nullptr;
	}
	try {
		const std::string name = core->normalizeModuleName(moduleName);
		const std::string code = core->getCodeFromJsFile(name);
		JSValue module = JS_Eval(cx, code.c_str(), code.size(), name.c_str(),
								 JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
		if (JS_IsException(module)) {
			return nullptr;
		}
		auto* definition = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(module));
		if (!core->setModuleMetaUrl(cx, definition, name)) {
			JS_FreeValue(cx, module);
			return nullptr;
		}
		JS_FreeValue(cx, module);
		return definition;
	} catch (const std::exception& error) {
		JS_ThrowReferenceError(cx, "Could not load module '%s': %s", moduleName, error.what());
		return nullptr;
	}
}

void Core::releaseNativeObjects()
{
	if (cx != nullptr) {
		Mh::Scripting::Qjs::releaseAllHolders(cx);
	}
}

void Core::executeWithinContext(const ContextAccessor& accessor)
{
	accessor(*cx);
}

void Core::run(ModuleFormat format)
{
	if (JS_IsUndefined(global)) {
		return;
	}
	const bool commonJs = format == ModuleFormat::CommonJS;
	registerGlobals(global, commonJs);
	if (commonJs) {
		JSValue entryExports = JS_UNDEFINED;
		compileAndExecuteCommonJSModule(entryExports, "main.js");
		JS_FreeValue(cx, entryExports);
	} else {
		runToplevelModule("main.js");
	}
}

void Core::runCommonJs()
{
	run(ModuleFormat::CommonJS);
}

std::string Core::normalizeModuleName(const std::string& name) const
{
	std::string normalized = name;
	for (char& character : normalized) {
		if (character == '\\') character = '/';
	}
	if (normalized.starts_with("/scripts/")) {
		normalized.erase(0, 9);
	}
	while (!normalized.empty() && normalized.front() == '/') {
		normalized.erase(normalized.begin());
	}
	std::vector<std::string> parts;
	std::size_t begin = 0;
	while (begin <= normalized.size()) {
		const std::size_t end = normalized.find('/', begin);
		std::string part = normalized.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
		if (!part.empty() && part != ".") {
			if (part == "..") {
				if (parts.empty()) {
					throw std::runtime_error("Module path escapes the script root: " + name);
				}
				parts.pop_back();
			} else {
				parts.push_back(std::move(part));
			}
		}
		if (end == std::string::npos) break;
		begin = end + 1;
	}
	std::string result;
	for (const std::string& part : parts) {
		if (!result.empty()) result.push_back('/');
		result += part;
	}
	if (result.empty()) result = "main.js";
	return result;
}

std::string Core::resolveModuleSpecifier(const std::string& baseName, const std::string& specifier) const
{
	const bool relative = specifier == "." || specifier == ".."
		|| specifier.starts_with("./") || specifier.starts_with("../");
	const bool fileSpecifier = relative || specifier.starts_with("/");
	std::string combined = specifier;
	if (relative) {
		const std::string normalizedBase = baseName.empty() ? std::string() : normalizeModuleName(baseName);
		const std::size_t slash = normalizedBase.find_last_of('/');
		const std::string directory = slash == std::string::npos ? std::string() : normalizedBase.substr(0, slash);
		combined = directory.empty() ? specifier : directory + "/" + specifier;
	}
	std::string canonical = normalizeModuleName(combined);
	if (fileSpecifier && !canonical.ends_with(".js") && !canonical.ends_with(".mjs")) {
		canonical += ".js";
	}
	return canonical;
}

std::string Core::resolveModuleName(const std::string& caller, const std::string& specifier) const
{
	if (!specifier.starts_with("./") && !specifier.starts_with("../")
		&& specifier != "." && specifier != "..") {
		return normalizeModuleName(specifier);
	}
	const std::string normalizedCaller = caller.empty() ? std::string() : normalizeModuleName(caller);
	const std::size_t slash = normalizedCaller.find_last_of('/');
	const std::string directory = slash == std::string::npos ? std::string() : normalizedCaller.substr(0, slash);
	const std::string combined = directory.empty() ? specifier : directory + "/" + specifier;
	return normalizeModuleName(combined);
}

std::string Core::currentModuleName() const
{
	return moduleStack.empty() ? std::string() : moduleStack.back();
}

std::string Core::moduleFileName(const std::string& name)
{
	std::string file = name;
	if (!file.ends_with(".js") && !file.ends_with(".mjs")) {
		file += ".js";
	}
	return "/scripts/" + file;
}

std::string Core::getCodeFromJsFile(const std::string& path, bool isRaw) const
{
	static const std::vector<std::string> postfixes = { "", ".js", ".mjs" };
	std::unique_ptr<Elv::Io::Device> device;
	if (isRaw) {
		device = std::unique_ptr<Elv::Io::Device>(iosys.open(path, Elv::Io::Mode::READ));
	} else {
		std::string path0 = path;
		if (path0.starts_with("./")) {
			path0.erase(0, 2);
		}
		device = std::unique_ptr<Elv::Io::Device>(iosys.open(path0, Elv::Io::Mode::READ));
		if (!device || !device->isValid()) {
			for (const auto& postfix : postfixes) {
				device = std::unique_ptr<Elv::Io::Device>(iosys.open("/scripts/" + path0 + postfix, Elv::Io::Mode::READ));
				if (device && device->isValid()) break;
			}
		}
	}
	if (!device || !device->isValid()) {
		throw std::runtime_error("Error opening script file for reading: " + path);
	}
	return device->readAllAsString<char>();
}

} // namespace JS
