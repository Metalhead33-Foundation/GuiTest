#include "JsCore.hpp"
#include "JsUtil.hpp"
#include "JsException.hpp"
#include <JS/Wrappers/Util/JsRandom.hpp>
#include <cstdio>
#include <iostream>
#include <stdexcept>

namespace JS {

std::map<JSContext*, Core*> Core::CONTEXT_MAP;

static bool JsPrint(JSContext* cx, unsigned argc, JS::Value* vp);

namespace {

std::string valueToNativeString(JSContext* cx, const JS::Value& value)
{
	JSValue string = JS_ToString(cx, value.raw());
	if (JS_IsException(string)) {
		JS_ClearPendingException(cx);
		return {};
	}
	const char* text = JS_ToCString(cx, string);
	JS_FreeValue(cx, string);
	if (text == nullptr) {
		JS_ClearPendingException(cx);
		return {};
	}
	std::string result(text);
	JS_FreeCString(cx, text);
	return result;
}

} // namespace

bool Core::inintializeJs()
{
	return true;
}

void Core::shutdownJs()
{
	clearAllClassPrototypes();
	setCurrentContext(nullptr);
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
	InitializeContext(cx);
	setCurrentContext(cx);
	CONTEXT_MAP.emplace(cx, this);
	initialize();
}

Core::~Core()
{
	JSContext* oldContext = cx;
	setCurrentContext(cx);
	if (cx != nullptr) {
		JS::ReleaseNativeObjects(cx);
	}
	clearAllClassPrototypes();
	esModules.clear();
	commonJsModules.clear();
	moduleRegistry.clear();
	global.reset();
	if (cx != nullptr) {
		JS::ClearTemporaryValues(cx);
		CONTEXT_MAP.erase(cx);
		JS_FreeContext(cx);
		cx = nullptr;
	}
	if (runtime != nullptr) {
		JS_FreeRuntime(runtime);
		runtime = nullptr;
	}
	if (oldContext != nullptr) {
		ShutdownContext(oldContext);
	}
	setCurrentContext(nullptr);
}

void Core::initialize()
{
	JSValue globalValue = JS_GetGlobalObject(cx);
	global = std::make_unique<JS::RootedObject>(cx, static_cast<JSObject*>(JS_VALUE_GET_PTR(globalValue)));
	JS_FreeValue(cx, globalValue);

	insertModule("dofile", JsDofile, 1, 0);
	insertModule("print", JsPrint, 1, 0);
	insertModule("console", [](JSContext& ctx, JS::RootedObject& obj) {
		JS_DefineFunction(&ctx, obj, "log", JsPrint, 1, 0);
	});
	insertModule("random", [](JSContext& ctx, JS::RootedObject& obj) {
		CreateRandomIzerClass(&ctx, obj);
	});
	JS::ClearTemporaryValues(cx);
}

JSObject* Core::createGlobal()
{
	if (global && *global) {
		return global->get();
	}
	JSValue value = JS_GetGlobalObject(cx);
	if (JS_IsException(value)) {
		return nullptr;
	}
	JSObject* object = static_cast<JSObject*>(JS_VALUE_GET_PTR(value));
	JS_FreeValue(cx, value);
	return object;
}

void Core::registerGlobals(const JS::HandleObject& globalObject)
{
	setCurrentContext(cx);
	JS_DefineFunction(cx, globalObject, "require", JsRequire, 1, 0);
	JS_DefineProperty(cx, globalObject, "print", moduleRegistry["print"], 0);
	JS_DefineProperty(cx, globalObject, "dofile", moduleRegistry["dofile"], 0);
	JS_DefineProperty(cx, globalObject, "console", moduleRegistry["console"], 0);
	JS::ClearTemporaryValues(cx);
}

static bool JsPrint(JSContext* cx, unsigned argc, JS::Value* vp)
{
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	for (unsigned i = 0; i < args.length(); ++i) {
		if (i > 0) {
			std::cout << " ";
		}
		JS::Value arg = args[i];
		switch (arg.type()) {
			case JS::ValueType::Undefined:
				std::cout << "undefined";
				break;
			case JS::ValueType::Null:
				std::cout << "null";
				break;
			case JS::ValueType::Boolean:
				std::cout << (arg.toBoolean() ? "true" : "false");
				break;
			case JS::ValueType::Int32:
				std::cout << arg.toInt32();
				break;
			case JS::ValueType::Double:
				std::cout << arg.toDouble();
				break;
			case JS::ValueType::BigInt:
				std::cout << valueToNativeString(cx, arg) << "n";
				break;
			case JS::ValueType::Symbol:
				std::cout << valueToNativeString(cx, arg);
				break;
			case JS::ValueType::String:
				std::cout << valueToNativeString(cx, arg);
				break;
			case JS::ValueType::Object: {
				JSValue space = JS_NewInt32(cx, 2);
				JSValue json = JS_JSONStringify(cx, arg.raw(), JS_UNDEFINED, space);
				JS_FreeValue(cx, space);
				if (!JS_IsException(json) && !JS_IsUndefined(json) && !JS_IsNull(json)) {
					const char* text = JS_ToCString(cx, json);
					if (text != nullptr) {
						std::cout << text;
						JS_FreeCString(cx, text);
						JS_FreeValue(cx, json);
						break;
					}
				}
				if (JS_IsException(json)) {
					JS_ClearPendingException(cx);
				} else {
					JS_FreeValue(cx, json);
				}
				std::cout << valueToNativeString(cx, arg);
				break;
			}
			default:
				std::cout << "[Unprintable]";
				break;
		}
	}
	std::cout << std::endl;
	args.rval().setUndefined();
	return true;
}

bool Core::JsDofile(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Core* core = CONTEXT_MAP[cx];
		if (core == nullptr) {
			throw std::runtime_error("dofile: missing sandbox core");
		}
		std::string path;
		if (argc >= 1 && args.get(0).isString()) {
			path = JsToNativeString(cx, args.get(0).toString());
		}
		std::string code = core->GetJsFileAsString(args);
		JS::RootedValue rval(cx);
		core->compileAndExecuteScript(code, &rval, path);
		args.rval().set(rval);
		return true;
	}, cx, argc, vp);
}

bool Core::JsRequire(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return executeJSNative([](JSContext* cx, unsigned argc, JS::Value* vp) {
		JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
		Core* core = CONTEXT_MAP[cx];
		if (core == nullptr) {
			throw std::runtime_error("require: missing sandbox core");
		}
		std::string specifier;
		if (argc >= 1 && args.get(0).isString()) {
			specifier = JsToNativeString(cx, args.get(0).toString());
		}
		const std::string resolved = core->resolveModuleName(core->currentModuleName(), specifier);
		JS::RootedValue result(cx);
		core->compileAndExecuteCommonJSModule(result, resolved);
		args.rval().set(result);
		return true;
	}, cx, argc, vp);
}

bool Core::compileAndExecuteScript(const std::string code, JS::RootedValue* retval, const std::string& scriptName)
{
	setCurrentContext(cx);
	JSValue result = JS_Eval(cx, code.c_str(), code.size(), scriptName.c_str(),
			JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT);
	if (JS_IsException(result)) {
		throw Exception(cx);
	}
	if (retval != nullptr) {
		retval->reset(cx, result, true);
	} else {
		JS_FreeValue(cx, result);
	}
	JS::ClearTemporaryValues(cx);
	return true;
}

bool Core::compileAndExecuteScript(const FileReadFunction& codereader, JS::RootedValue* retval, const std::string& scriptName)
{
	return compileAndExecuteScript(codereader(scriptName), retval, scriptName);
}

bool Core::compileAndExecuteScript(JS::RootedValue* retval, const std::string& scriptName)
{
	return compileAndExecuteScript([this](const std::string& filename) { return getCodeFromJsFile(filename); }, retval, scriptName);
}

bool Core::compileAndExecuteCommonJSModule(const std::string code, JS::RootedValue& retval, const std::string& moduleName)
{
	setCurrentContext(cx);
	const std::string name = normalizeModuleName(moduleName);
	JS::RootedObject moduleObject(cx, JS_NewPlainObject(cx));
	JS::RootedObject exportsObject(cx, JS_NewPlainObject(cx));
	if (!moduleObject || !exportsObject) {
		throw Exception(cx);
	}
	JS::RootedString moduleId(cx, JS_NewStringCopyUTF8N(cx, JS::UTF8Chars(name.data(), name.size())));
	const std::string fileName = moduleFileName(name);
	const std::size_t lastSlash = fileName.find_last_of('/');
	const std::string directoryName = lastSlash == std::string::npos ? std::string("/scripts") : fileName.substr(0, lastSlash);
	JS::RootedString fileNameValue(cx, JS_NewStringCopyUTF8N(cx, JS::UTF8Chars(fileName.data(), fileName.size())));
	JS::RootedString directoryNameValue(cx, JS_NewStringCopyUTF8N(cx, JS::UTF8Chars(directoryName.data(), directoryName.size())));
	JS_DefineProperty(cx, moduleObject, "exports", exportsObject, JSPROP_ENUMERATE);
	JS_DefineProperty(cx, moduleObject, "id", moduleId, JSPROP_ENUMERATE | JSPROP_READONLY);
	JS_DefineProperty(cx, moduleObject, "filename", fileNameValue, JSPROP_ENUMERATE | JSPROP_READONLY);
	commonJsModules.insert_or_assign(name, JS::PersistentRootedObject(cx, moduleObject));
	moduleStack.push_back(name);
	try {
		const std::string wrapped = "(function (exports, require, module, __filename, __dirname) {" + code + "\n})";
		JSValue factoryValue = JS_Eval(cx, wrapped.c_str(), wrapped.size(), name.c_str(),
				JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT);
		if (JS_IsException(factoryValue)) {
			throw Exception(cx);
		}
		JS::RootedValue factory(cx, JS::Value(cx, factoryValue, true));
		JS::RootedValue requireValue(cx);
		if (!JS_GetProperty(cx, *global, "require", &requireValue)) {
			throw Exception(cx);
		}
		JS::Value argv[5] = {
			JS::ObjectValue(*exportsObject),
			requireValue,
			JS::ObjectValue(*moduleObject),
			JS::StringValue(fileNameValue),
			JS::StringValue(directoryNameValue)
		};
		JS::RootedValue result(cx);
		JS::RootedObject thisObject(cx, (global && *global) ? global->get() : nullptr);
		if (!JS_CallFunctionValue(cx, thisObject, factory, JS::HandleValueArray::fromMarkedLocation(5, argv), &result)) {
			throw Exception(cx);
		}
		if (JS_IsExceptionPending(cx)) {
			throw Exception(cx);
		}
	} catch (...) {
		moduleStack.pop_back();
		commonJsModules.erase(name);
		JS::ClearTemporaryValues(cx);
		throw;
	}
	moduleStack.pop_back();
	JS::RootedValue exported(cx);
	if (!JS_GetProperty(cx, moduleObject, "exports", &exported)) {
		throw Exception(cx);
	}
	retval.set(exported);
	JS::ClearTemporaryValues(cx);
	return true;
}

bool Core::compileAndExecuteCommonJSModule(const FileReadFunction& codereader, JS::RootedValue& retval, const std::string& moduleName)
{
	setCurrentContext(cx);
	const std::string name = normalizeModuleName(moduleName);
	auto nativeFind = moduleRegistry.find(name);
	if (nativeFind != moduleRegistry.end()) {
		retval.setObject(*nativeFind->second);
		return true;
	}
	auto moduleFind = commonJsModules.find(name);
	if (moduleFind != commonJsModules.end()) {
		if (!JS_GetProperty(cx, moduleFind->second, "exports", &retval)) {
			throw Exception(cx);
		}
		return true;
	}
	return compileAndExecuteCommonJSModule(codereader(name), retval, name);
}

bool Core::compileAndExecuteCommonJSModule(JS::RootedValue& retval, const std::string& moduleName)
{
	return compileAndExecuteCommonJSModule([this](const std::string& filename) { return getCodeFromJsFile(filename); }, retval, moduleName);
}

JSObject* Core::compileModuleFromSource(const std::string code, const std::string& moduleName)
{
	setCurrentContext(cx);
	auto found = esModules.find(moduleName);
	if (found != esModules.end()) {
		return static_cast<JSObject*>(JS_VALUE_GET_PTR(found->second.raw()));
	}
	JSValue module = JS_Eval(cx, code.c_str(), code.size(), moduleName.c_str(),
			JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
	if (JS_IsException(module)) {
		throw Exception(cx);
	}
	esModules.emplace(moduleName, JS::Value(cx, module, true));
	return static_cast<JSObject*>(JS_VALUE_GET_PTR(module));
}

JSObject* Core::compileModuleFromSource(const FileReadFunction& codereader, const std::string& moduleName)
{
	setCurrentContext(cx);
	auto found = esModules.find(moduleName);
	if (found != esModules.end()) {
		return static_cast<JSObject*>(JS_VALUE_GET_PTR(found->second.raw()));
	}
	return compileModuleFromSource(codereader(moduleName), moduleName);
}

JSObject* Core::compileModuleFromSource(const std::string& moduleName)
{
	return compileModuleFromSource([this](const std::string& filename) { return getCodeFromJsFile(filename); }, moduleName);
}

bool Core::runToplevelModule(const std::string code, const std::string& moduleName)
{
	setCurrentContext(cx);
	JSObject* moduleObject = compileModuleFromSource(code, moduleName);
	if (moduleObject == nullptr) return false;
	auto found = esModules.find(moduleName);
	if (found == esModules.end()) return false;
	JSValue module = found->second.raw();
	if (JS_ResolveModule(cx, module) < 0) {
		throw Exception(cx);
	}
	JSValue result = JS_EvalFunction(cx, JS_DupValue(cx, module));
	if (JS_IsException(result)) {
		throw Exception(cx);
	}
	JS_FreeValue(cx, result);
	JS::ClearTemporaryValues(cx);
	return true;
}

bool Core::runToplevelModule(const FileReadFunction& codereader, const std::string& moduleName)
{
	setCurrentContext(cx);
	compileModuleFromSource(codereader, moduleName);
	return runToplevelModule(moduleName);
}

bool Core::runToplevelModule(const std::string& moduleName)
{
	setCurrentContext(cx);
	auto found = esModules.find(moduleName);
	if (found == esModules.end()) {
		return runToplevelModule([this](const std::string& filename) { return getCodeFromJsFile(filename); }, moduleName);
	}
	JSValue module = found->second.raw();
	if (JS_ResolveModule(cx, module) < 0) {
		throw Exception(cx);
	}
	JSValue result = JS_EvalFunction(cx, JS_DupValue(cx, module));
	if (JS_IsException(result)) {
		throw Exception(cx);
	}
	JS_FreeValue(cx, result);
	JS::ClearTemporaryValues(cx);
	return true;
}

std::string Core::GetJsFileAsString(JS::CallArgs& args) const
{
	if (args.length() < 1 || !args.get(0).isString()) {
		throw std::runtime_error("dofile: expected a file name");
	}
	const std::string path = JsToNativeString(cx, args.get(0).toString());
	return getCodeFromJsFile(path, true);
}

void Core::insertModule(const std::string& moduleName, const ModuleCreator& creator, CreatedObjectType objectType, size_t arrSize)
{
	setCurrentContext(cx);
	JS::RootedObject moduleObject(cx);
	switch (objectType) {
		case CreatedObjectType::PLAIN_OBJECT:
			moduleObject = JS_NewPlainObject(cx);
			JS_DefineProperty(cx, moduleObject, "__esModule", JS::TrueHandleValue, JSPROP_READONLY);
			break;
		case CreatedObjectType::ARRAY:
			moduleObject = JS::NewArrayObject(cx, arrSize);
			break;
		case CreatedObjectType::MAP:
			moduleObject = JS::NewMapObject(cx);
			break;
		case CreatedObjectType::SET:
			moduleObject = JS::NewSetObject(cx);
			break;
	}
	creator(*cx, moduleObject);
	moduleRegistry.emplace(moduleName, JS::PersistentRootedObject(cx, moduleObject));
	JS::ClearTemporaryValues(cx);
}

void Core::insertModule(const std::string& moduleName, const JSClass& protoClass, const ModuleCreator& creator)
{
	setCurrentContext(cx);
	JS::RootedObject moduleObject(cx, JS_NewObject(cx, &protoClass));
	JS_DefineProperty(cx, moduleObject, "__esModule", JS::TrueHandleValue, JSPROP_READONLY);
	creator(*cx, moduleObject);
	moduleRegistry.emplace(moduleName, JS::PersistentRootedObject(cx, moduleObject));
	JS::ClearTemporaryValues(cx);
}

void Core::insertModule(const std::string& moduleName, const JSClass& protoClass, JS::Handle<JSObject*> proto, const ModuleCreator& creator)
{
	setCurrentContext(cx);
	JS::RootedObject moduleObject(cx, JS_NewObjectWithGivenProto(cx, &protoClass, proto));
	JS_DefineProperty(cx, moduleObject, "__esModule", JS::TrueHandleValue, JSPROP_READONLY);
	creator(*cx, moduleObject);
	moduleRegistry.emplace(moduleName, JS::PersistentRootedObject(cx, moduleObject));
	JS::ClearTemporaryValues(cx);
}

void Core::insertModule(const std::string& moduleName, JSNative call, unsigned nargs, unsigned flags)
{
	setCurrentContext(cx);
	JSObject* function = JS_NewFunction(cx, call, nargs, flags, moduleName.c_str());
	if (function == nullptr) {
		throw Exception(cx);
	}
	moduleRegistry.emplace(moduleName, JS::PersistentRootedObject(cx, function));
	JS::ClearTemporaryValues(cx);
}

void Core::releaseNativeObjects()
{
	if (cx == nullptr) {
		return;
	}
	setCurrentContext(cx);
	JS::ReleaseNativeObjects(cx);
}

void Core::executeWithinContext(const ContextAccessor& accessor)
{
	setCurrentContext(cx);
	accessor(*cx);
	JS::ClearTemporaryValues(cx);
}



void Core::run(bool module)
{
	if (!global || !*global) {
		return;
	}
	setCurrentContext(cx);
	registerGlobals(*global);
	if (module) {
		runToplevelModule("main.js");
	} else {
		JS::RootedValue entryExports(cx);
		compileAndExecuteCommonJSModule(entryExports, "main.js");
	}
	JS::ClearTemporaryValues(cx);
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

JSObject* Core::JsResolveModuleHook(JSContext* cx, JS::HandleValue modulePrivate, JS::HandleObject moduleRequest)
{
	(void)cx;
	(void)modulePrivate;
	(void)moduleRequest;
	return nullptr;
}

} // namespace JS
