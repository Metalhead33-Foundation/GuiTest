#include "RubyCore.hpp"
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Scripting/Binary/SandboxIoGuard.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace Mh::Scripting::Ruby {

namespace {

std::once_flag g_rubyInitFlag;
std::mutex g_holderMutex;
std::unordered_map<VALUE, std::vector<RubyHolderBase*>> g_holdersByScope;
std::mutex g_coreMutex;
std::unordered_map<VALUE, Core*> g_coreByScope;

std::string valueToStdString(VALUE val)
{
	VALUE str = rb_obj_as_string(val);
	return std::string(RSTRING_PTR(str), static_cast<std::size_t>(RSTRING_LEN(str)));
}

VALUE protectMessageCallback(VALUE err)
{
	return rb_obj_as_string(err);
}

std::string formatPendingRubyError()
{
	VALUE err = rb_errinfo();
	rb_set_errinfo(Qnil);
	if (NIL_P(err)) {
		return "Ruby error";
	}
	int state = 0;
	VALUE msg = rb_protect(&protectMessageCallback, err, &state);
	if (state != 0) {
		rb_set_errinfo(Qnil);
		return "Ruby error";
	}
	return std::string(RSTRING_PTR(msg), static_cast<std::size_t>(RSTRING_LEN(msg)));
}

struct ModuleEvalArgs {
	VALUE scope = Qnil;
	VALUE code = Qnil;
	VALUE filename = Qnil;
};

VALUE moduleEvalCallback(VALUE rawPtr)
{
	auto* args = reinterpret_cast<ModuleEvalArgs*>(rawPtr);
	VALUE argv[2] = { args->code, args->filename };
	return rb_funcallv(args->scope, rb_intern("module_eval"), 2, argv);
}

struct EqualArgs {
	VALUE lhs = Qnil;
	VALUE rhs = Qnil;
};

VALUE equalCallback(VALUE rawPtr)
{
	auto* args = reinterpret_cast<EqualArgs*>(rawPtr);
	return rb_equal(args->lhs, args->rhs);
}

VALUE forbiddenKernelMethod(int, VALUE*, VALUE)
{
	rb_raise(rb_eSecurityError, "Ruby sandbox: dangerous Kernel method is forbidden");
	return Qnil;
}

VALUE mhRequireMethod(int argc, VALUE* argv, VALUE self)
{
	if (argc != 1 || !RB_TYPE_P(argv[0], T_STRING)) {
		rb_raise(rb_eTypeError, "mh_require expects a single String path");
		return Qnil;
	}
	Core* core = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_coreMutex);
		auto it = g_coreByScope.find(self);
		if (it != g_coreByScope.end()) {
			core = it->second;
		}
	}
	if (core == nullptr) {
		rb_raise(rb_eRuntimeError, "mh_require: missing Ruby::Core sandbox owner");
		return Qnil;
	}
	bool hasError = false;
	char errBuf[512]{};
	VALUE result = Qfalse;
	{
		try {
			const std::string path(RSTRING_PTR(argv[0]), static_cast<std::size_t>(RSTRING_LEN(argv[0])));
			result = core->requireFromSandbox(path);
		} catch (const std::exception& e) {
			hasError = true;
			std::snprintf(errBuf, sizeof(errBuf), "%s", e.what());
		}
	}
	if (hasError) {
		rb_raise(rb_eSecurityError, "%s", errBuf);
	}
	return result;
}

bool isIdentStart(char c)
{
	return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool isIdentChar(char c)
{
	return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

bool isForbiddenRootConst(std::string_view ident)
{
	return ident == "File" || ident == "Dir" || ident == "IO"
		|| ident == "Process" || ident == "ObjectSpace" || ident == "Socket"
		|| ident == "TCPSocket" || ident == "UDPSocket" || ident == "FileUtils"
		|| ident == "Open3" || ident == "Fiddle" || ident == "Kernel";
}

} // namespace

void RubyHolderBase::registerHolder(VALUE scope, RubyHolderBase* holder)
{
	if (holder == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> lock(g_holderMutex);
	holder->ownerScope_ = scope;
	g_holdersByScope[scope].push_back(holder);
}

void RubyHolderBase::unregisterHolder(RubyHolderBase* holder) noexcept
{
	if (holder == nullptr || holder->ownerScope_ == Qnil) {
		return;
	}
	std::lock_guard<std::mutex> lock(g_holderMutex);
	auto it = g_holdersByScope.find(holder->ownerScope_);
	if (it != g_holdersByScope.end()) {
		auto& list = it->second;
		list.erase(std::remove(list.begin(), list.end(), holder), list.end());
		if (list.empty()) {
			g_holdersByScope.erase(it);
		}
	}
	holder->ownerScope_ = Qnil;
}

void RubyHolderBase::releaseAllHolders(VALUE scope) noexcept
{
	std::vector<RubyHolderBase*> toDispose;
	{
		std::lock_guard<std::mutex> lock(g_holderMutex);
		auto it = g_holdersByScope.find(scope);
		if (it == g_holdersByScope.end()) {
			return;
		}
		toDispose = std::move(it->second);
		g_holdersByScope.erase(it);
	}
	for (RubyHolderBase* holder : toDispose) {
		if (holder != nullptr) {
			holder->ownerScope_ = Qnil;
			holder->dispose();
		}
	}
}

void releaseAllRubyHolders(VALUE scope) noexcept
{
	RubyHolderBase::releaseAllHolders(scope);
}

void ensureRubyInitialized()
{
	std::call_once(g_rubyInitFlag, []() {
		RUBY_INIT_STACK;
		ruby_init();
	});
}

VALUE protectedModuleEval(VALUE scope, std::string_view code, std::string_view filename)
{
	ensureRubyInitialized();
	ModuleEvalArgs args;
	args.scope = scope;
	args.code = rb_str_new(code.data(), static_cast<long>(code.size()));
	args.filename = rb_str_new(filename.data(), static_cast<long>(filename.size()));
	int state = 0;
	VALUE result = rb_protect(&moduleEvalCallback, reinterpret_cast<VALUE>(&args), &state);
	if (state != 0) {
		throw std::runtime_error(formatPendingRubyError());
	}
	return result;
}

bool protectedEqual(VALUE lhs, VALUE rhs) noexcept
{
	EqualArgs args{ lhs, rhs };
	int state = 0;
	VALUE res = rb_protect(&equalCallback, reinterpret_cast<VALUE>(&args), &state);
	if (state != 0) {
		rb_set_errinfo(Qnil);
		return false;
	}
	return RTEST(res);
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
			++i;
			while (i < code.size()) {
				if (code[i] == '\\' && i + 1 < code.size()) {
					i += 2;
					continue;
				}
				if (code[i] == quote) {
					++i;
					break;
				}
				++i;
			}
			continue;
		}
		if (isIdentStart(c)) {
			const std::size_t start = i;
			while (i < code.size() && isIdentChar(code[i])) ++i;
			const std::string_view ident = code.substr(start, i - start);
			if (isForbiddenRootConst(ident)) {
				// Look ahead skipping spaces for '.' or '::'.
				std::size_t j = i;
				while (j < code.size() && (code[j] == ' ' || code[j] == '\t')) ++j;
				if (j < code.size() && (code[j] == '.' || (code[j] == ':' && j + 1 < code.size() && code[j + 1] == ':'))) {
					throw std::runtime_error(
						"Ruby sandbox: access to '" + std::string(ident) + "' is forbidden");
				}
			}
			continue;
		}
		++i;
	}
}

Core::Core(Elv::Io::System& iosys)
	: iosys_(iosys)
{
	ensureRubyInitialized();
	sandboxModule_ = rb_module_new();
	rb_gc_register_address(&sandboxModule_);

	{
		std::lock_guard<std::mutex> lock(g_coreMutex);
		g_coreByScope[sandboxModule_] = this;
	}

	// Shadow dangerous Kernel methods directly on the sandbox module's singleton class.
	static constexpr const char* kForbiddenMethods[] = {
		"system", "exec", "spawn", "fork", "open", "syscall",
		"load", "require", "require_relative", "`"
	};
	for (const char* name : kForbiddenMethods) {
		rb_define_singleton_method(sandboxModule_, name, RUBY_METHOD_FUNC(forbiddenKernelMethod), -1);
	}

	rb_define_singleton_method(sandboxModule_, "mh_require", RUBY_METHOD_FUNC(mhRequireMethod), -1);
}

Core::~Core()
{
	releaseNativeObjects();
	if (sandboxModule_ != Qnil) {
		{
			std::lock_guard<std::mutex> lock(g_coreMutex);
			g_coreByScope.erase(sandboxModule_);
		}
		rb_gc_unregister_address(&sandboxModule_);
		sandboxModule_ = Qnil;
	}
}

VALUE Core::defineModule(const std::string& name)
{
	auto it = modules_.find(name);
	if (it != modules_.end()) {
		return it->second;
	}
	VALUE mod = rb_define_module_under(sandboxModule_, name.c_str());
	modules_[name] = mod;
	return mod;
}

std::string Core::readScriptFile(const std::string& virtualPath) const
{
	Binary::validateSandboxPath(virtualPath);
	Elv::Io::sDevice dev = iosys_.openShared(virtualPath.c_str(), Elv::Io::Mode::READ);
	if (!dev) {
		throw std::runtime_error("Ruby: file not found in virtual filesystem: " + virtualPath);
	}
	const std::size_t sz = dev->size();
	std::string out(sz, '\0');
	if (sz > 0) {
		const std::size_t read = dev->read(out.data(), 1, sz);
		out.resize(read);
	}
	return out;
}

VALUE Core::requireFromSandbox(const std::string& rawPath)
{
	Binary::validateSandboxPath(rawPath);
	std::string path = rawPath;
	if (!path.ends_with(".rb")) {
		path += ".rb";
	}
	Binary::validateSandboxPath(path);
	if (loadedFiles_.contains(path)) {
		return Qfalse;
	}
	const std::string source = readScriptFile(path);
	validateSource(source);
	protectedModuleEval(sandboxModule_, source, path);
	loadedFiles_.insert(path);
	return Qtrue;
}

VALUE Core::eval(std::string_view code, std::string_view filename)
{
	validateSource(code);
	return protectedModuleEval(sandboxModule_, code, filename);
}

std::string Core::evalString(std::string_view code, std::string_view filename)
{
	VALUE val = eval(code, filename);
	return valueToStdString(val);
}

double Core::evalNumber(std::string_view code, std::string_view filename)
{
	VALUE val = eval(code, filename);
	if (!RB_INTEGER_TYPE_P(val) && !RB_FLOAT_TYPE_P(val)) {
		throw std::runtime_error("Ruby: expression did not evaluate to a number");
	}
	return NUM2DBL(val);
}

bool Core::evalBool(std::string_view code, std::string_view filename)
{
	VALUE val = eval(code, filename);
	return RTEST(val);
}

VALUE Core::runFile(const std::string& virtualPath)
{
	const std::string source = readScriptFile(virtualPath);
	return eval(source, virtualPath);
}

void Core::releaseNativeObjects() noexcept
{
	if (sandboxModule_ != Qnil) {
		releaseAllRubyHolders(sandboxModule_);
	}
}

} // namespace Mh::Scripting::Ruby
