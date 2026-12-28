#ifndef MH_SCRIPTING_RUBY_RUBYCORE_HPP
#define MH_SCRIPTING_RUBY_RUBYCORE_HPP
/**
 * @file RubyCore.hpp
 * @brief CRuby runtime wrapper with anonymous sandbox module and PhysFS script loading.
 *
 * @warning CRuby owns a **single process-global VM** (`ruby_init` runs once per process
 *          and `ruby_cleanup` is never called between `Core` instances). Each `Core`
 *          evaluates code inside its own GC-rooted anonymous `Module`, shadows dangerous
 *          `Kernel` methods to raise `SecurityError`, validates source against direct
 *          `File`/`Dir`/`IO`/`Process`/`ObjectSpace` references, and loads scripts solely
 *          through `Elv::Io::System` with `Binary::validateSandboxPath()`. Because CRuby's
 *          global VM shares core classes across the process, it is best suited for trusted
 *          or semi-trusted scripts; untrusted downloads should use QuickJS, WasmJIT, or Lua.
 */
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Scripting/QuickJS/JsBindingCommon.hpp>
#include <Scripting/Ruby/RubyCompat.hpp>
#include <Scripting/ScriptingLib.hpp>

#include <map>
#include <set>
#include <string>
#include <string_view>

namespace Mh::Scripting::Ruby {

/**
 * @brief Base class for native C++ object holders owned by a `Ruby::Core` instance.
 *
 * Registered per sandbox module so @ref Core::releaseNativeObjects() and `~Core()`
 * deterministically disconnect signals and drop native handles while CRuby is alive.
 */
class MH_SCRIPTING_RUBY_API RubyHolderBase {
public:
	/** @brief Virtual destructor. */
	virtual ~RubyHolderBase() = default;

	/** @brief Releases signal connections and the wrapped native handle idempotently. */
	virtual void dispose() noexcept = 0;

	/** @brief Reports whether @ref dispose() has already run. */
	virtual bool isDisposed() const noexcept = 0;

	/** @brief Returns the bag owning this wrapper's scoped signal connections. */
	ConnectionBag& connections() noexcept { return connections_; }

	/** @brief Returns the owning sandbox module `VALUE` (or `Qnil` after unregistration). */
	VALUE ownerScope() const noexcept { return ownerScope_; }

	/** @brief Registers @p holder under @p scope's teardown list. */
	static void registerHolder(VALUE scope, RubyHolderBase* holder);

	/** @brief Removes @p holder from its owning scope's teardown list. */
	static void unregisterHolder(RubyHolderBase* holder) noexcept;

	/** @brief Disposes every registered holder belonging to @p scope. */
	static void releaseAllHolders(VALUE scope) noexcept;

protected:
	/** @brief Scoped signal connections disconnected on disposal. */
	ConnectionBag connections_;
	/** @brief Owning Ruby sandbox module `VALUE`. */
	VALUE ownerScope_ = Qnil;
};

/**
 * @brief Releases every registered @ref RubyHolderBase belonging to @p scope.
 * @param scope Sandbox module `VALUE`.
 */
MH_SCRIPTING_RUBY_API void releaseAllRubyHolders(VALUE scope) noexcept;

/**
 * @brief Ensures the process-global CRuby VM has been initialized exactly once.
 */
MH_SCRIPTING_RUBY_API void ensureRubyInitialized();

/**
 * @brief Evaluates a Ruby source string inside @p scope via `rb_protect`.
 * @param scope Target Ruby module `VALUE`.
 * @param code Ruby source text.
 * @param filename Logical filename shown in Ruby backtraces.
 * @return Result `VALUE` of the last evaluated expression.
 * @throws std::runtime_error When Ruby raises an exception or syntax error.
 */
MH_SCRIPTING_RUBY_API VALUE protectedModuleEval(VALUE scope, std::string_view code, std::string_view filename);

/**
 * @brief Calls `rb_equal(lhs, rhs)` safely inside `rb_protect`.
 * @param lhs First Ruby value.
 * @param rhs Second Ruby value.
 * @return True if `lhs == rhs` in Ruby without raising.
 */
MH_SCRIPTING_RUBY_API bool protectedEqual(VALUE lhs, VALUE rhs) noexcept;

/**
 * @brief Manages an isolated anonymous Ruby `Module` sandbox reading scripts from `Elv::Io::System`.
 */
class MH_SCRIPTING_RUBY_API Core {
public:
	/**
	 * @brief Creates an anonymous sandbox module backed by @p iosys.
	 * @param iosys Virtual filesystem used by `mh_require()`.
	 */
	explicit Core(Elv::Io::System& iosys);

	/** @brief Releases native holders and unroots the sandbox module (CRuby VM stays alive). */
	~Core();

	Core(const Core&) = delete;
	Core& operator=(const Core&) = delete;

	/** @brief Returns the GC-rooted anonymous sandbox `Module`. */
	VALUE sandboxModule() const noexcept { return sandboxModule_; }

	/** @brief Returns the underlying filesystem reference. */
	Elv::Io::System& ioSystem() const noexcept { return iosys_; }

	/**
	 * @brief Defines or retrieves a submodule constant inside this sandbox.
	 * @param name Ruby constant identifier (e.g. `"ElvCore"`).
	 * @return `Module` `VALUE` bound as `<sandbox>::<name>`.
	 */
	VALUE defineModule(const std::string& name);

	/**
	 * @brief Validates and evaluates Ruby source inside the sandbox module.
	 * @param code UTF-8 Ruby source text.
	 * @param filename Filename reported in stack traces.
	 * @return Result `VALUE` of the evaluated expression.
	 * @throws std::runtime_error On sandbox rejection, syntax error, or Ruby exception.
	 */
	VALUE eval(std::string_view code, std::string_view filename = "chunk.rb");

	/** @brief Evaluates Ruby source expected to return a string (converted via `to_s`). */
	std::string evalString(std::string_view code, std::string_view filename = "chunk.rb");

	/** @brief Evaluates Ruby source expected to return a numeric value. */
	double evalNumber(std::string_view code, std::string_view filename = "chunk.rb");

	/** @brief Evaluates Ruby source expected to return a truthy/falsy value. */
	bool evalBool(std::string_view code, std::string_view filename = "chunk.rb");

	/**
	 * @brief Loads and evaluates a sandboxed Ruby script from @p iosys.
	 * @param virtualPath Virtual path validated via `Binary::validateSandboxPath()`.
	 */
	VALUE runFile(const std::string& virtualPath);

	/** @brief Disposes every registered @ref RubyHolderBase owned by this sandbox. */
	void releaseNativeObjects() noexcept;

	/** @brief Checks Ruby source text for forbidden OS/introspection identifiers. */
	static void validateSource(std::string_view code);

	/** @brief Internal helper invoked by `mh_require(path)` inside the sandbox. */
	VALUE requireFromSandbox(const std::string& rawPath);

private:
	std::string readScriptFile(const std::string& virtualPath) const;

	Elv::Io::System& iosys_;
	VALUE sandboxModule_ = Qnil;
	std::map<std::string, VALUE> modules_;
	std::set<std::string> loadedFiles_;
};

} // namespace Mh::Scripting::Ruby

#endif // MH_SCRIPTING_RUBY_RUBYCORE_HPP
