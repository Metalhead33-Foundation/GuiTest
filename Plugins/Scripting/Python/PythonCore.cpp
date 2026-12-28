#include "PythonCore.hpp"
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Scripting/Binary/SandboxIoGuard.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Mh::Scripting::Python {

namespace {

std::once_flag g_pythonInitFlag;
std::mutex g_holderMutex;
std::unordered_map<void*, std::vector<PythonHolderBase*>> g_holdersByCore;
thread_local Core* t_activeAuditCore = nullptr;

bool isBlockedAuditEvent(std::string_view event)
{
	if (event == "open" || event == "exec" || event == "eval") {
		return true;
	}
	static constexpr const char* kBlockedPrefixes[] = {
		"os.", "subprocess.", "socket.", "ctypes.", "shutil.", "winreg.",
		"webbrowser.", "urllib.", "http.", "ftplib.", "smtplib.",
		"marshal.", "pickle.", "sys.addaudithook"
	};
	for (const char* prefix : kBlockedPrefixes) {
		if (event.starts_with(prefix)) {
			return true;
		}
	}
	return false;
}

int pythonAuditHook(const char* event, PyObject* args, void*)
{
	Core* active = Core::activeAuditCore();
	if (active == nullptr || event == nullptr) {
		return 0;
	}
	const std::string_view ev(event);
	if (isBlockedAuditEvent(ev)) {
		PyErr_Format(PyExc_PermissionError, "Python sandbox blocked audit event '%s'", event);
		return -1;
	}
	if (ev == "import" && args != nullptr && PyTuple_Check(args) && PyTuple_Size(args) >= 1) {
		PyObject* modObj = PyTuple_GetItem(args, 0);
		if (modObj != nullptr && PyUnicode_Check(modObj)) {
			const char* modName = PyUnicode_AsUTF8(modObj);
			if (modName != nullptr && !active->isImportAllowed(modName)) {
				PyErr_Format(PyExc_PermissionError, "Python sandbox blocked import of '%s'", modName);
				return -1;
			}
		}
	}
	return 0;
}

bool isIdentStart(char c)
{
	return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool isIdentChar(char c)
{
	return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

bool isForbiddenIdentifier(std::string_view ident)
{
	static const std::unordered_set<std::string_view> kForbidden = {
		"__subclasses__", "__class__", "__bases__", "__base__", "__mro__",
		"__globals__", "__builtins__", "__code__", "__closure__", "__func__",
		"__self__", "__dict__", "__loader__", "__spec__", "__import__",
		"__getattribute__", "__reduce__", "__reduce_ex__", "__init_subclass__",
		"gi_frame", "gi_code", "cr_frame", "cr_code", "ag_frame", "ag_code",
		"f_globals", "f_builtins", "f_locals", "f_back", "f_code", "tb_frame"
	};
	return kForbidden.contains(ident);
}

bool isBuiltinForbiddenModule(std::string_view name)
{
	static const std::unordered_set<std::string_view> kBlocked = {
		"os", "sys", "io", "subprocess", "socket", "ctypes", "shutil",
		"importlib", "pathlib", "builtins", "posix", "nt", "_io", "_thread",
		"threading", "multiprocessing", "signal", "gc", "inspect", "code",
		"codeop", "pickle", "marshal", "tempfile", "glob", "urllib", "http",
		"ssl", "ftplib", "smtplib", "webbrowser", "resource", "mmap"
	};
	const std::size_t dot = name.find('.');
	const std::string_view root = (dot == std::string_view::npos) ? name : name.substr(0, dot);
	return kBlocked.contains(root);
}

PyObject* sandboxPrintCallback(PyObject* self, PyObject* const* args, Py_ssize_t nargs)
{
	auto* core = static_cast<Core*>(PyCapsule_GetPointer(self, "MhPythonCore"));
	std::string line;
	for (Py_ssize_t i = 0; i < nargs; ++i) {
		if (i > 0) {
			line.push_back(' ');
		}
		PyObject* str = PyObject_Str(args[i]);
		if (str == nullptr) {
			return nullptr;
		}
		Py_ssize_t len = 0;
		const char* s = PyUnicode_AsUTF8AndSize(str, &len);
		if (s != nullptr) {
			line.append(s, static_cast<std::size_t>(len));
		}
		Py_DECREF(str);
	}
	if (core != nullptr) {
		core->emitPrint(line);
	}
	Py_RETURN_NONE;
}

PyObject* sandboxImportCallback(PyObject* self, PyObject* const* args, Py_ssize_t nargs)
{
	auto* core = static_cast<Core*>(PyCapsule_GetPointer(self, "MhPythonCore"));
	if (core == nullptr) {
		PyErr_SetString(PyExc_RuntimeError, "Python sandbox: missing Core owner");
		return nullptr;
	}
	if (nargs < 1 || !PyUnicode_Check(args[0])) {
		PyErr_SetString(PyExc_TypeError, "__import__ expects a module name string");
		return nullptr;
	}
	Py_ssize_t len = 0;
	const char* namePtr = PyUnicode_AsUTF8AndSize(args[0], &len);
	if (namePtr == nullptr) {
		return nullptr;
	}
	const std::string modName(namePtr, static_cast<std::size_t>(len));
	try {
		return core->importModule(modName);
	} catch (const std::invalid_argument& e) {
		PyErr_SetString(PyExc_PermissionError, e.what());
		return nullptr;
	} catch (const std::exception& e) {
		PyErr_SetString(PyExc_ImportError, e.what());
		return nullptr;
	}
}

PyMethodDef kPrintMethodDef = {
	"print",
	_PyCFunction_CAST(sandboxPrintCallback),
	METH_FASTCALL,
	"Sandboxed print routed to the embedder sink."
};

PyMethodDef kImportMethodDef = {
	"__import__",
	_PyCFunction_CAST(sandboxImportCallback),
	METH_FASTCALL,
	"Sandboxed import allow-list backed by Elv::Io::System."
};

} // namespace

void PythonHolderBase::registerHolder(void* core, PythonHolderBase* holder)
{
	if (core == nullptr || holder == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> lock(g_holderMutex);
	holder->ownerCore_ = core;
	g_holdersByCore[core].push_back(holder);
}

void PythonHolderBase::unregisterHolder(PythonHolderBase* holder) noexcept
{
	if (holder == nullptr || holder->ownerCore_ == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> lock(g_holderMutex);
	auto it = g_holdersByCore.find(holder->ownerCore_);
	if (it != g_holdersByCore.end()) {
		auto& list = it->second;
		list.erase(std::remove(list.begin(), list.end(), holder), list.end());
		if (list.empty()) {
			g_holdersByCore.erase(it);
		}
	}
	holder->ownerCore_ = nullptr;
}

void PythonHolderBase::releaseAllHolders(void* core) noexcept
{
	if (core == nullptr) {
		return;
	}
	std::vector<PythonHolderBase*> toDispose;
	{
		std::lock_guard<std::mutex> lock(g_holderMutex);
		auto it = g_holdersByCore.find(core);
		if (it == g_holdersByCore.end()) {
			return;
		}
		toDispose = std::move(it->second);
		g_holdersByCore.erase(it);
	}
	for (PythonHolderBase* holder : toDispose) {
		if (holder != nullptr) {
			holder->ownerCore_ = nullptr;
			holder->dispose();
		}
	}
}

void releaseAllPythonHolders(void* core) noexcept
{
	PythonHolderBase::releaseAllHolders(core);
}

void ensurePythonInitialized()
{
	std::call_once(g_pythonInitFlag, []() {
		PyConfig config;
		PyConfig_InitIsolatedConfig(&config);
		config.isolated = 1;
		config.use_environment = 0;
		config.safe_path = 1;
		config.write_bytecode = 0;
		config.parse_argv = 0;
		const PyStatus status = Py_InitializeFromConfig(&config);
		PyConfig_Clear(&config);
		if (PyStatus_Exception(status)) {
			throw std::runtime_error(
				std::string("Python initialization failed: ")
				+ (status.err_msg != nullptr ? status.err_msg : "unknown error"));
		}
		PySys_AddAuditHook(&pythonAuditHook, nullptr);
	});
}

std::string takePythonErrorString()
{
	if (!PyErr_Occurred()) {
		return "Python error";
	}
	PyObject* type = nullptr;
	PyObject* value = nullptr;
	PyObject* tb = nullptr;
	PyErr_Fetch(&type, &value, &tb);
	PyErr_NormalizeException(&type, &value, &tb);
	std::string out;
	if (value != nullptr) {
		PyObject* str = PyObject_Str(value);
		if (str != nullptr) {
			Py_ssize_t len = 0;
			const char* s = PyUnicode_AsUTF8AndSize(str, &len);
			if (s != nullptr) {
				out.assign(s, static_cast<std::size_t>(len));
			}
			Py_DECREF(str);
		}
	}
	if (out.empty()) {
		out = "Python error";
	}
	Py_XDECREF(type);
	Py_XDECREF(value);
	Py_XDECREF(tb);
	return out;
}

void Core::validateSource(std::string_view code)
{
	std::size_t i = 0;
	while (i < code.size()) {
		const char c = code[i];
		if (c == '#') {
			while (i < code.size() && code[i] != '\n') ++i;
			continue;
		}
		if (c == '\'' || c == '"') {
			const char quote = c;
			const bool triple = (i + 2 < code.size() && code[i + 1] == quote && code[i + 2] == quote);
			i += triple ? 3 : 1;
			while (i < code.size()) {
				if (code[i] == '\\' && i + 1 < code.size()) {
					i += 2;
					continue;
				}
				if (triple) {
					if (i + 2 < code.size() && code[i] == quote && code[i + 1] == quote && code[i + 2] == quote) {
						i += 3;
						break;
					}
					++i;
				} else {
					if (code[i] == quote) {
						++i;
						break;
					}
					++i;
				}
			}
			continue;
		}
		if (isIdentStart(c)) {
			const std::size_t start = i;
			while (i < code.size() && isIdentChar(code[i])) ++i;
			const std::string_view ident = code.substr(start, i - start);
			if (isForbiddenIdentifier(ident)) {
				throw std::runtime_error(
					"Python sandbox: forbidden identifier '" + std::string(ident) + "'");
			}
			continue;
		}
		++i;
	}
}

Core* Core::activeAuditCore() noexcept
{
	return t_activeAuditCore;
}

bool Core::isImportAllowed(std::string_view moduleName) const noexcept
{
	if (isBuiltinForbiddenModule(moduleName)) {
		return false;
	}
	return allowedImports_.contains(std::string(moduleName));
}

void Core::emitPrint(std::string_view text) const
{
	if (printSink_) {
		printSink_(text);
	}
}

void Core::buildRestrictedBuiltins()
{
	builtinsDict_ = PyDict_New();
	PyObject* realBuiltins = PyEval_GetBuiltins();
	static constexpr const char* kSafeBuiltins[] = {
		"None", "True", "False",
		"bool", "int", "float", "str", "bytes", "bytearray",
		"list", "tuple", "dict", "set", "frozenset",
		"len", "range", "enumerate", "zip", "map", "filter",
		"sorted", "reversed", "min", "max", "sum", "abs", "round",
		"pow", "divmod", "any", "all", "chr", "ord", "hex", "bin", "oct",
		"isinstance", "issubclass", "repr", "hash",
		"Exception", "ValueError", "TypeError", "RuntimeError",
		"KeyError", "IndexError", "AttributeError", "ZeroDivisionError",
		"StopIteration", "PermissionError", "ImportError"
	};
	for (const char* name : kSafeBuiltins) {
		PyObject* item = PyDict_GetItemString(realBuiltins, name);
		if (item != nullptr) {
			PyDict_SetItemString(builtinsDict_, name, item);
		}
	}

	PyObject* capsule = PyCapsule_New(this, "MhPythonCore", nullptr);
	printFn_ = PyCFunction_New(&kPrintMethodDef, capsule);
	importFn_ = PyCFunction_New(&kImportMethodDef, capsule);
	Py_DECREF(capsule);

	PyDict_SetItemString(builtinsDict_, "print", printFn_);
	PyDict_SetItemString(builtinsDict_, "__import__", importFn_);
}

Core::Core(Elv::Io::System& iosys)
	: iosys_(iosys)
{
	ensurePythonInitialized();
	buildRestrictedBuiltins();
	globalsDict_ = PyDict_New();
	PyDict_SetItemString(globalsDict_, "__builtins__", builtinsDict_);
	PyDict_SetItemString(globalsDict_, "__name__", PyUnicode_FromString("__mh_sandbox__"));
}

Core::~Core()
{
	releaseNativeObjects();
	for (auto& [name, mod] : loadedModules_) {
		Py_XDECREF(mod);
	}
	loadedModules_.clear();
	for (auto& [name, mod] : nativeModules_) {
		Py_XDECREF(mod);
	}
	nativeModules_.clear();
	Py_XDECREF(printFn_);
	Py_XDECREF(importFn_);
	Py_XDECREF(globalsDict_);
	Py_XDECREF(builtinsDict_);
	printFn_ = nullptr;
	importFn_ = nullptr;
	globalsDict_ = nullptr;
	builtinsDict_ = nullptr;
}

void Core::setPrintSink(PrintSink sink)
{
	printSink_ = std::move(sink);
}

void Core::insertModule(const std::string& name, PyObject* moduleObj)
{
	if (moduleObj == nullptr) {
		throw std::invalid_argument("Python insertModule: module pointer must not be null");
	}
	Py_INCREF(moduleObj);
	auto oldIt = nativeModules_.find(name);
	if (oldIt != nativeModules_.end()) {
		Py_XDECREF(oldIt->second);
	}
	nativeModules_[name] = moduleObj;
	allowedImports_.insert(name);
	PyDict_SetItemString(globalsDict_, name.c_str(), moduleObj);
}

std::string Core::readScriptFile(const std::string& virtualPath) const
{
	Binary::validateSandboxPath(virtualPath);
	Elv::Io::sDevice dev = iosys_.openShared(virtualPath.c_str(), Elv::Io::Mode::READ);
	if (!dev) {
		throw std::runtime_error("Python: file not found in virtual filesystem: " + virtualPath);
	}
	const std::size_t sz = dev->size();
	std::string out(sz, '\0');
	if (sz > 0) {
		const std::size_t read = dev->read(out.data(), 1, sz);
		out.resize(read);
	}
	return out;
}

PyObject* Core::importModule(const std::string& name)
{
	if (isBuiltinForbiddenModule(name)) {
		PyErr_Format(PyExc_PermissionError, "Python sandbox blocked import of '%s'", name.c_str());
		return nullptr;
	}
	if (auto it = nativeModules_.find(name); it != nativeModules_.end()) {
		Py_INCREF(it->second);
		return it->second;
	}
	if (auto it = loadedModules_.find(name); it != loadedModules_.end()) {
		Py_INCREF(it->second);
		return it->second;
	}

	// Reject traversal before dotted-to-slash conversion.
	if (name.empty() || name.find("..") != std::string::npos || name.find('\\') != std::string::npos
		|| name.find(':') != std::string::npos || name.find('\0') != std::string::npos) {
		Binary::validateSandboxPath(name);
		throw std::invalid_argument("Python import: invalid module name '" + name + "'");
	}
	std::string path = name;
	if (!path.ends_with(".py")) {
		std::replace(path.begin(), path.end(), '.', '/');
		path += ".py";
	}
	Binary::validateSandboxPath(path);
	const std::string source = readScriptFile(path);
	validateSource(source);

	PyObject* mod = PyModule_New(name.c_str());
	if (mod == nullptr) {
		return nullptr;
	}
	PyObject* modDict = PyModule_GetDict(mod);
	PyDict_SetItemString(modDict, "__builtins__", builtinsDict_);

	allowedImports_.insert(name);
	PyObject* codeObj = Py_CompileString(source.c_str(), path.c_str(), Py_file_input);
	if (codeObj == nullptr) {
		Py_DECREF(mod);
		return nullptr;
	}
	PyObject* res = PyEval_EvalCode(codeObj, modDict, modDict);
	Py_DECREF(codeObj);
	if (res == nullptr) {
		Py_DECREF(mod);
		return nullptr;
	}
	Py_DECREF(res);

	loadedModules_[name] = mod;
	Py_INCREF(mod);
	return mod;
}

void Core::setActiveAuditCore(Core* core) noexcept
{
	t_activeAuditCore = core;
}

AuditScope::AuditScope(Core* core) noexcept
	: prev_(Core::activeAuditCore())
{
	Core::setActiveAuditCore(core);
}

AuditScope::~AuditScope() noexcept
{
	Core::setActiveAuditCore(prev_);
}

void Core::eval(std::string_view code, std::string_view filename)
{
	validateSource(code);
	const std::string src(code);
	const std::string file(filename);
	AuditScope guard(this);
	PyObject* codeObj = Py_CompileString(src.c_str(), file.c_str(), Py_file_input);
	if (codeObj == nullptr) {
		throw std::runtime_error(takePythonErrorString());
	}
	PyObject* res = PyEval_EvalCode(codeObj, globalsDict_, globalsDict_);
	Py_DECREF(codeObj);
	if (res == nullptr) {
		throw std::runtime_error(takePythonErrorString());
	}
	Py_DECREF(res);
}

PyObject* Core::evalExpr(std::string_view expr, std::string_view filename)
{
	validateSource(expr);
	const std::string src(expr);
	const std::string file(filename);
	AuditScope guard(this);
	PyObject* codeObj = Py_CompileString(src.c_str(), file.c_str(), Py_eval_input);
	if (codeObj == nullptr) {
		throw std::runtime_error(takePythonErrorString());
	}
	PyObject* res = PyEval_EvalCode(codeObj, globalsDict_, globalsDict_);
	Py_DECREF(codeObj);
	if (res == nullptr) {
		throw std::runtime_error(takePythonErrorString());
	}
	return res;
}

std::string Core::evalString(std::string_view expr, std::string_view filename)
{
	PyObject* res = evalExpr(expr, filename);
	PyObject* str = PyObject_Str(res);
	Py_DECREF(res);
	if (str == nullptr) {
		throw std::runtime_error(takePythonErrorString());
	}
	Py_ssize_t len = 0;
	const char* s = PyUnicode_AsUTF8AndSize(str, &len);
	std::string out = (s != nullptr) ? std::string(s, static_cast<std::size_t>(len)) : std::string();
	Py_DECREF(str);
	return out;
}

double Core::evalNumber(std::string_view expr, std::string_view filename)
{
	PyObject* res = evalExpr(expr, filename);
	const double val = PyFloat_AsDouble(res);
	Py_DECREF(res);
	if (val == -1.0 && PyErr_Occurred()) {
		throw std::runtime_error(takePythonErrorString());
	}
	return val;
}

bool Core::evalBool(std::string_view expr, std::string_view filename)
{
	PyObject* res = evalExpr(expr, filename);
	const int truth = PyObject_IsTrue(res);
	Py_DECREF(res);
	if (truth < 0) {
		throw std::runtime_error(takePythonErrorString());
	}
	return truth != 0;
}

void Core::runFile(const std::string& virtualPath)
{
	const std::string code = readScriptFile(virtualPath);
	eval(code, virtualPath);
}

void Core::releaseNativeObjects() noexcept
{
	releaseAllPythonHolders(this);
}

} // namespace Mh::Scripting::Python
