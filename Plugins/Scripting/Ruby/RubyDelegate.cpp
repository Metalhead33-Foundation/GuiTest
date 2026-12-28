#include "RubyDelegate.hpp"

#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace Mh::Scripting::Ruby {

namespace {

VALUE protectedToStrThunk(VALUE err)
{
	return rb_obj_as_string(err);
}

std::string takePendingRubyError()
{
	VALUE err = rb_errinfo();
	rb_set_errinfo(Qnil);
	if (NIL_P(err)) {
		return "Ruby error";
	}
	int state = 0;
	VALUE msg = rb_protect(&protectedToStrThunk, err, &state);
	if (state != 0 || !RB_TYPE_P(msg, T_STRING)) {
		rb_set_errinfo(Qnil);
		return "Ruby error";
	}
	return std::string(RSTRING_PTR(msg), static_cast<std::size_t>(RSTRING_LEN(msg)));
}

struct ProtectedCtx {
	const std::function<void()>* fn = nullptr;
	std::exception_ptr cppErr;
};

VALUE protectedInvokeThunk(VALUE rawPtr)
{
	auto* ctx = reinterpret_cast<ProtectedCtx*>(rawPtr);
	try {
		(*ctx->fn)();
	} catch (...) {
		ctx->cppErr = std::current_exception();
	}
	return Qnil;
}

struct FuncallArgs {
	VALUE receiver = Qnil;
	ID methodId = 0;
	int argc = 0;
	const VALUE* argv = nullptr;
};

VALUE funcallThunk(VALUE rawPtr)
{
	auto* args = reinterpret_cast<FuncallArgs*>(rawPtr);
	return rb_funcallv(args->receiver, args->methodId, args->argc, args->argv);
}

} // namespace

void runProtected(const std::function<void()>& fn)
{
	ProtectedCtx ctx{ &fn, nullptr };
	int state = 0;
	rb_protect(&protectedInvokeThunk, reinterpret_cast<VALUE>(&ctx), &state);
	if (state != 0) {
		throw std::runtime_error(takePendingRubyError());
	}
	if (ctx.cppErr) {
		std::rethrow_exception(ctx.cppErr);
	}
}

Delegate::Delegate(VALUE target)
{
	ensureRubyInitialized();
	if (!NIL_P(target)) {
		root_ = std::make_unique<VALUE>(target);
		rb_gc_register_address(root_.get());
	}
}

Delegate::~Delegate() noexcept
{
	release();
}

Delegate::Delegate(Delegate&& other) noexcept
	: root_(std::move(other.root_))
{
}

Delegate& Delegate::operator=(Delegate&& other) noexcept
{
	if (this != &other) {
		release();
		root_ = std::move(other.root_);
	}
	return *this;
}

void Delegate::release() noexcept
{
	if (root_ != nullptr) {
		VALUE* slot = root_.get();
		*slot = Qnil;
		rb_gc_unregister_address(slot);
		root_.reset();
	}
}

bool Delegate::lookupHashEntry(const char* name, VALUE& out) const noexcept
{
	if (!alive() || name == nullptr || !RB_TYPE_P(*root_, T_HASH)) {
		return false;
	}
	VALUE sym = ID2SYM(rb_intern(name));
	if (RTEST(rb_funcallv(*root_, rb_intern("key?"), 1, &sym))) {
		out = rb_hash_aref(*root_, sym);
		return true;
	}
	VALUE str = rb_str_new_cstr(name);
	if (RTEST(rb_funcallv(*root_, rb_intern("key?"), 1, &str))) {
		out = rb_hash_aref(*root_, str);
		return true;
	}
	return false;
}

bool Delegate::hasMethod(const char* name) const
{
	if (!alive() || name == nullptr) {
		return false;
	}
	bool callable = false;
	runProtected([&]() {
		if (RB_TYPE_P(*root_, T_HASH)) {
			VALUE entry = Qnil;
			if (lookupHashEntry(name, entry) && !NIL_P(entry)) {
				callable = rb_respond_to(entry, rb_intern("call")) != 0;
			}
			return;
		}
		callable = rb_respond_to(*root_, rb_intern(name)) != 0;
	});
	return callable;
}

bool Delegate::call(const char* name, int argc, const VALUE* argv,
					VALUE* result, bool* found) const
{
	if (!alive() || name == nullptr) {
		if (found != nullptr) *found = false;
		if (result != nullptr) *result = Qnil;
		return false;
	}

	VALUE receiver = Qnil;
	ID methodId = 0;
	bool isCallable = false;

	runProtected([&]() {
		if (RB_TYPE_P(*root_, T_HASH)) {
			VALUE entry = Qnil;
			if (lookupHashEntry(name, entry) && !NIL_P(entry)
				&& rb_respond_to(entry, rb_intern("call"))) {
				receiver = entry;
				methodId = rb_intern("call");
				isCallable = true;
			}
			return;
		}
		const ID id = rb_intern(name);
		if (rb_respond_to(*root_, id)) {
			receiver = *root_;
			methodId = id;
			isCallable = true;
		}
	});

	if (!isCallable) {
		if (found != nullptr) *found = false;
		if (result != nullptr) *result = Qnil;
		return false;
	}
	if (found != nullptr) *found = true;

	FuncallArgs args{ receiver, methodId, argc, argv };
	int state = 0;
	VALUE ret = rb_protect(&funcallThunk, reinterpret_cast<VALUE>(&args), &state);
	if (state != 0) {
		throw std::runtime_error(std::string("Ruby delegate '") + name + "': " + takePendingRubyError());
	}
	if (result != nullptr) {
		*result = ret;
	}
	return true;
}

bool Delegate::get(const char* name, VALUE* result) const
{
	if (!alive() || name == nullptr) {
		if (result != nullptr) *result = Qnil;
		return false;
	}
	VALUE out = Qnil;
	bool exists = false;
	runProtected([&]() {
		if (RB_TYPE_P(*root_, T_HASH)) {
			VALUE entry = Qnil;
			if (lookupHashEntry(name, entry) && !NIL_P(entry)) {
				out = entry;
				exists = true;
			}
			return;
		}
		const ID id = rb_intern(name);
		if (rb_respond_to(*root_, id)) {
			out = rb_funcallv(*root_, id, 0, nullptr);
			exists = !NIL_P(out);
			return;
		}
		const std::string ivar = std::string("@") + name;
		const ID ivarId = rb_intern(ivar.c_str());
		if (RTEST(rb_ivar_defined(*root_, ivarId))) {
			out = rb_ivar_get(*root_, ivarId);
			exists = !NIL_P(out);
		}
	});
	if (result != nullptr) {
		*result = out;
	}
	return exists;
}

void Delegate::set(const char* name, VALUE val) const
{
	if (!alive() || name == nullptr) {
		return;
	}
	runProtected([&]() {
		if (RB_TYPE_P(*root_, T_HASH)) {
			rb_hash_aset(*root_, ID2SYM(rb_intern(name)), val);
			return;
		}
		const std::string setter = std::string(name) + "=";
		const ID setterId = rb_intern(setter.c_str());
		if (rb_respond_to(*root_, setterId)) {
			rb_funcallv(*root_, setterId, 1, &val);
			return;
		}
		const std::string ivar = std::string("@") + name;
		rb_ivar_set(*root_, rb_intern(ivar.c_str()), val);
	});
}

std::string Delegate::stringOf(VALUE val) const
{
	std::string out;
	runProtected([&]() {
		VALUE str = rb_obj_as_string(val);
		out.assign(RSTRING_PTR(str), static_cast<std::size_t>(RSTRING_LEN(str)));
	});
	return out;
}

} // namespace Mh::Scripting::Ruby
