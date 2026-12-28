#ifndef MH_SCRIPTING_PYTHON_PYTHONCORE_HPP
#define MH_SCRIPTING_PYTHON_PYTHONCORE_HPP
/**
 * @file PythonCore.hpp
 * @brief Restricted/sandboxed CPython runtime wrapper backed by `Elv::Io::System`.
 *
 * Defense-in-depth layers applied by `Mh::Scripting::Python::Core`:
 * 1. Process-level isolated `PyConfig` (`isolated=1`, `use_environment=0`, `safe_path=1`,
 *    `write_bytecode=0`) plus a `PySys_AddAuditHook` callback active during sandboxed
 *    execution that blocks `open`, `os.*`, `subprocess.*`, `socket.*`, `ctypes.*`,
 *    `shutil.*`, network modules, and non-whitelisted `import` events.
 * 2. Per-instance globals dictionary with a restricted `__builtins__` containing only
 *    safe pure builtins (no `open`, `exec`, `eval`, `compile`, `getattr`, `setattr`,
 *    `delattr`, `hasattr`, `globals`, `locals`, `vars`, `dir`, `type`, `object`, `input`,
 *    `breakpoint`, or `memoryview`) and a PhysFS-only `__import__` allow-list.
 * 3. Pre-compilation source scan rejecting known CPython introspection escape identifiers
 *    (`__subclasses__`, `__class__`, `__bases__`, `__mro__`, `__globals__`, `__builtins__`,
 *    `__code__`, `__dict__`, `f_globals`, `gi_frame`, etc.).
 *
 * @warning **Honest sandbox limitation:** CPython was never designed as a hardened
 *          adversarial security boundary. Unlike QuickJS, WasmJIT, or sandboxed Lua,
 *          in-process CPython should only be used for trusted or semi-trusted game
 *          scripts and tooling — NOT for untrusted multiplayer/mod downloads.
 */
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Scripting/Python/PythonCompat.hpp>
#include <Scripting/QuickJS/JsBindingCommon.hpp>
#include <Scripting/ScriptingLib.hpp>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace Mh::Scripting::Python {

/**
 * @brief Base class for native C++ object holders owned by a `Python::Core` instance.
 */
class MH_SCRIPTING_PYTHON_API PythonHolderBase {
public:
	/** @brief Virtual destructor. */
	virtual ~PythonHolderBase() = default;

	/** @brief Releases signal connections and the wrapped native handle idempotently. */
	virtual void dispose() noexcept = 0;

	/** @brief Reports whether @ref dispose() has already run. */
	virtual bool isDisposed() const noexcept = 0;

	/** @brief Returns the bag owning this wrapper's scoped signal connections. */
	ConnectionBag& connections() noexcept { return connections_; }

	/** @brief Returns the owning core pointer (null after unregistration). */
	void* ownerCore() const noexcept { return ownerCore_; }

	/** @brief Registers @p holder under @p core's teardown list. */
	static void registerHolder(void* core, PythonHolderBase* holder);

	/** @brief Removes @p holder from its owning core's teardown list. */
	static void unregisterHolder(PythonHolderBase* holder) noexcept;

	/** @brief Disposes every registered holder belonging to @p core. */
	static void releaseAllHolders(void* core) noexcept;

protected:
	/** @brief Scoped signal connections disconnected on disposal. */
	ConnectionBag connections_;
	/** @brief Owning `Core*` token. */
	void* ownerCore_ = nullptr;
};

/**
 * @brief Releases every registered @ref PythonHolderBase belonging to @p core.
 * @param core Owning `Core*` pointer.
 */
MH_SCRIPTING_PYTHON_API void releaseAllPythonHolders(void* core) noexcept;

/**
 * @brief Ensures the process-global CPython interpreter is initialized in isolated mode.
 */
MH_SCRIPTING_PYTHON_API void ensurePythonInitialized();

/**
 * @brief Reads and clears the pending CPython exception as a formatted UTF-8 string.
 * @return Exception description, or `"Python error"` when none is active.
 */
MH_SCRIPTING_PYTHON_API std::string takePythonErrorString();

/**
 * @brief Owns an isolated globals dictionary, restricted `__builtins__`, and PhysFS import hook.
 */
class MH_SCRIPTING_PYTHON_API Core {
public:
	/** @brief Optional output sink receiving formatted `print(...)` output. */
	using PrintSink = std::function<void(std::string_view)>;

	/**
	 * @brief Creates a restricted CPython execution environment backed by @p iosys.
	 * @param iosys Virtual filesystem used by the sandboxed `__import__` loader.
	 */
	explicit Core(Elv::Io::System& iosys);

	/** @brief Releases native holders and decrefs per-instance dicts and modules. */
	~Core();

	Core(const Core&) = delete;
	Core& operator=(const Core&) = delete;

	/** @brief Returns the underlying filesystem reference. */
	Elv::Io::System& ioSystem() const noexcept { return iosys_; }

	/** @brief Returns the borrowed per-instance globals dictionary. */
	PyObject* globalsDict() const noexcept { return globalsDict_; }

	/** @brief Installs an optional sink receiving formatted `print(...)` output. */
	void setPrintSink(PrintSink sink);

	/**
	 * @brief Registers a native module accessible both as a global and via `import <name>`.
	 * @param name Module identifier (e.g. `"ElvCore"`).
	 * @param moduleObj Borrowed `PyObject*` module reference (incref'd by `Core`).
	 */
	void insertModule(const std::string& name, PyObject* moduleObj);

	/**
	 * @brief Validates and executes Python statements inside this sandbox (`Py_file_input`).
	 * @param code UTF-8 Python source code.
	 * @param filename Logical filename shown in tracebacks.
	 * @throws std::runtime_error On sandbox rejection, syntax error, or Python exception.
	 */
	void eval(std::string_view code, std::string_view filename = "<chunk>");

	/**
	 * @brief Validates and evaluates a single Python expression (`Py_eval_input`).
	 * @return New `PyObject*` reference owned by the caller.
	 */
	PyObject* evalExpr(std::string_view expr, std::string_view filename = "<expr>");

	/** @brief Evaluates a Python expression expected to produce a string. */
	std::string evalString(std::string_view expr, std::string_view filename = "<expr>");

	/** @brief Evaluates a Python expression expected to produce a number. */
	double evalNumber(std::string_view expr, std::string_view filename = "<expr>");

	/** @brief Evaluates a Python expression expected to produce a truthy/falsy value. */
	bool evalBool(std::string_view expr, std::string_view filename = "<expr>");

	/**
	 * @brief Loads and executes a sandboxed `.py` script from @p iosys.
	 * @param virtualPath Virtual path validated via `Binary::validateSandboxPath()`.
	 */
	void runFile(const std::string& virtualPath);

	/** @brief Disposes every registered @ref PythonHolderBase belonging to this core. */
	void releaseNativeObjects() noexcept;

	/**
	 * @brief Scans Python source outside comments/strings for forbidden escape identifiers.
	 * @throws std::runtime_error When a forbidden introspection identifier is detected.
	 */
	static void validateSource(std::string_view code);

	/** @brief Checks whether @p moduleName is permitted by the active audit hook. */
	bool isImportAllowed(std::string_view moduleName) const noexcept;

	/** @brief Invokes the configured print sink if set. */
	void emitPrint(std::string_view text) const;

	/** @brief Loads a module via the sandboxed PhysFS importer (returns new reference). */
	PyObject* importModule(const std::string& name);

	/** @brief Returns the currently executing `Core*` on this thread, or null. */
	static Core* activeAuditCore() noexcept;

private:
	friend class AuditScope;
	static void setActiveAuditCore(Core* core) noexcept;

	std::string readScriptFile(const std::string& virtualPath) const;
	void buildRestrictedBuiltins();

	Elv::Io::System& iosys_;
	PyObject* builtinsDict_ = nullptr;
	PyObject* globalsDict_ = nullptr;
	PyObject* printFn_ = nullptr;
	PyObject* importFn_ = nullptr;
	PrintSink printSink_;
	std::map<std::string, PyObject*> nativeModules_;
	std::map<std::string, PyObject*> loadedModules_;
	std::set<std::string> allowedImports_;
};

/**
 * @brief RAII guard activating @ref Core's sandbox audit hook on the current thread.
 *
 * Used by `Core::eval()`, `Core::evalExpr()`, and `Python::Delegate` callbacks so
 * reverse C++ -> Python calls remain subject to the owning sandbox's audit policy.
 */
class MH_SCRIPTING_PYTHON_API AuditScope {
public:
	/**
	 * @brief Saves the previous active audit core and installs @p core for this scope.
	 * @param core Sandbox core to activate (may be null to leave unchanged/cleared).
	 */
	explicit AuditScope(Core* core) noexcept;

	/** @brief Restores the previously active audit core. */
	~AuditScope() noexcept;

	AuditScope(const AuditScope&) = delete;
	AuditScope& operator=(const AuditScope&) = delete;
	AuditScope(AuditScope&&) = delete;
	AuditScope& operator=(AuditScope&&) = delete;

private:
	Core* prev_ = nullptr;
};

} // namespace Mh::Scripting::Python

#endif // MH_SCRIPTING_PYTHON_PYTHONCORE_HPP
