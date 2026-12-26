#include <catch2/catch_test_macros.hpp>

#include <Scripting/ScriptingLib.hpp>

#ifdef MH_SCRIPTING_HAS_QUICKJS
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <Scripting/QuickJS/JsCore.hpp>
#include <Scripting/QuickJS/JsDelegate.hpp>
#include <Scripting/QuickJS/JsException.hpp>

#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

class MemoryIoSystem final : public Elv::Io::System {
public:
	void addFile(std::string path, std::string contents)
	{
		files_.insert_or_assign(std::move(path), std::move(contents));
	}

	Elv::Io::Device* open(const char* path, Elv::Io::Mode mode) override
	{
		if (path == nullptr || mode != Elv::Io::Mode::READ) {
			return nullptr;
		}
		auto it = files_.find(path);
		if (it == files_.end()) {
			return nullptr;
		}
		const auto bytes = std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(it->second.data()), it->second.size());
		return new Euph::Io::ConstBufferDevice(bytes);
	}

	Elv::Io::uDevice openUnique(const char* path, Elv::Io::Mode mode, std::pmr::memory_resource* memRes) override
	{
		if (path == nullptr || mode != Elv::Io::Mode::READ) {
			return Elv::Io::uDevice(nullptr, Elv::Util::GenericDeleter{});
		}
		auto it = files_.find(path);
		if (it == files_.end()) {
			return Elv::Io::uDevice(nullptr, Elv::Util::GenericDeleter{});
		}
		const auto bytes = std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(it->second.data()), it->second.size());
		return Elv::Util::pmr_make_unique<Euph::Io::ConstBufferDevice>(memRes, bytes);
	}

	Elv::Io::sDevice openShared(const char* path, Elv::Io::Mode mode, std::pmr::memory_resource* memRes) override
	{
		if (path == nullptr || mode != Elv::Io::Mode::READ) {
			return {};
		}
		auto it = files_.find(path);
		if (it == files_.end()) {
			return {};
		}
		const auto bytes = std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(it->second.data()), it->second.size());
		return Elv::Util::pmr_make_shared<Euph::Io::ConstBufferDevice>(memRes, bytes);
	}

	bool exists(const char* path) override
	{
		return path != nullptr && files_.find(path) != files_.end();
	}

	char separator() const override { return '/'; }
	void enumerate(const char*, bool, FilenameCallback) override {}
	void enumerate(const char*, FilesystemCallback) override {}
	bool isDirectory(const char*) override { return false; }
	bool isSymlink(const char*) override { return false; }
	bool isFile(const char* path) override { return exists(path); }
	bool mkdir(const char*) override { return false; }
	bool remove(const char*) override { return false; }

private:
	std::unordered_map<std::string, std::string> files_;
};

struct JsSessionGuard {
	JsSessionGuard() { REQUIRE(JS::Core::initializeJs()); }
	~JsSessionGuard() { JS::Core::shutdownJs(); }
};

int g_lastCapturedInt = 0;
std::string g_lastCapturedString;

void recordInt(int value)
{
	g_lastCapturedInt = value;
}

void recordString(std::string value)
{
	g_lastCapturedString = std::move(value);
}

int addInts(int a, int b)
{
	return a + b;
}

JSValue jsRecordInt(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallFunction(cx, argc, argv, &recordInt);
}

JSValue jsRecordString(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallFunction(cx, argc, argv, &recordString);
}

JSValue jsAddInts(JSContext* cx, JSValueConst, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallFunction(cx, argc, argv, &addInts);
}

struct Counter {
	int value = 0;
	static inline int liveCount = 0;

	explicit Counter(int initial) : value(initial) { ++liveCount; }
	~Counter() { --liveCount; }

	int add(int delta)
	{
		value += delta;
		return value;
	}

	int get() const { return value; }
};

using CounterHolder = Mh::Scripting::Qjs::NativeHolder<Counter, Mh::Scripting::Qjs::NativeOwnership::Unique>;
JSClassID gCounterClassId = 0;

JSValue counterConstruct(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	std::int32_t initial = 0;
	if (argc > 0 && JS_ToInt32(cx, &initial, argv[0]) < 0) {
		return JS_EXCEPTION;
	}
	JSValue proto = JS_GetPropertyStr(cx, newTarget, "prototype");
	if (JS_IsException(proto)) return JS_EXCEPTION;
	JSValue obj = JS_NewObjectProtoClass(cx, proto, gCounterClassId);
	JS_FreeValue(cx, proto);
	if (JS_IsException(obj)) return JS_EXCEPTION;
	JS_SetOpaque(obj, new CounterHolder(cx, std::make_unique<Counter>(initial)));
	return obj;
}

JSValue counterAdd(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallMethod<CounterHolder>(cx, gCounterClassId, thisVal, argc, argv, &Counter::add);
}

JSValue counterGet(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallMethod<CounterHolder>(cx, gCounterClassId, thisVal, argc, argv, &Counter::get);
}

void registerCounterClass(JSContext* cx, JSValueConst moduleObj)
{
	if (gCounterClassId == 0) {
		Mh::Scripting::Qjs::qjsNewClassId(cx, &gCounterClassId);
	}
	JSClassDef def{};
	def.class_name = "Counter";
	def.finalizer = &Mh::Scripting::Qjs::qjsClassFinalizer<CounterHolder>;
	if (!JS_IsRegisteredClass(JS_GetRuntime(cx), gCounterClassId)) {
		JS_NewClass(JS_GetRuntime(cx), gCounterClassId, &def);
	}
	static const JSCFunctionListEntry kProto[] = {
		JS_CFUNC_DEF("add", 1, &counterAdd),
		JS_CFUNC_DEF("get", 0, &counterGet),
	};
	JSValue proto = JS_NewObjectProto(cx, JS_NULL);
	JS_SetPropertyFunctionList(cx, proto, kProto, 2);
	JSValue ctor = JS_NewCFunction2(cx, &counterConstruct, "Counter", 1, JS_CFUNC_constructor, 0);
	JS_SetConstructor(cx, ctor, proto);
	JS_SetClassProto(cx, gCounterClassId, proto);
	JS_SetPropertyStr(cx, moduleObj, "Counter", ctor);
}

} // namespace
#endif // MH_SCRIPTING_HAS_QUICKJS

TEST_CASE("Scripting plugin reports version and QuickJS availability", "[scripting][quickjs]")
{
	const char* version = Mh::Scripting::scriptingPluginVersion();
	REQUIRE(version != nullptr);
	REQUIRE(std::strlen(version) > 0);
#ifdef MH_SCRIPTING_HAS_QUICKJS
	REQUIRE(Mh::Scripting::scriptingHasQuickJs());
#else
	REQUIRE_FALSE(Mh::Scripting::scriptingHasQuickJs());
#endif
}

#ifdef MH_SCRIPTING_HAS_QUICKJS
TEST_CASE("QuickJS Core evaluates classic scripts and returns typed values", "[scripting][quickjs]")
{
	JsSessionGuard guard;
	MemoryIoSystem io;
	JS::Core core(io);

	core.executeWithinContext([&](JSContext& cx) {
		JSValue result = JS_UNDEFINED;
		REQUIRE(core.compileAndExecuteScript("20 + 22", &result, "sum.js"));
		REQUIRE(JS_IsNumber(result));
		std::int32_t sum = 0;
		REQUIRE(JS_ToInt32(&cx, &sum, result) == 0);
		REQUIRE(sum == 42);
		JS_FreeValue(&cx, result);

		JSValue text = JS_UNDEFINED;
		REQUIRE(core.compileAndExecuteScript("'mh' + '-' + 'qjs'", &text, "str.js"));
		REQUIRE(JS_IsString(text));
		REQUIRE(Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(&cx, text) == "mh-qjs");
		JS_FreeValue(&cx, text);
	});
}

TEST_CASE("QuickJS Core loads ES modules with native imports, relative specifiers and import.meta.url", "[scripting][quickjs]")
{
	JsSessionGuard guard;
	MemoryIoSystem io;
	io.addFile("/scripts/helper.js",
			   "export function scale(n) { return n * 3; }\n");
	io.addFile("/scripts/main.js",
			   "import { add, recordInt, recordString } from 'TestNative';\n"
			   "import { scale } from './helper.js';\n"
			   "recordInt(scale(add(6, 8)));\n"
			   "recordString(import.meta.url);\n");

	g_lastCapturedInt = 0;
	g_lastCapturedString.clear();

	JS::Core core(io);
	core.insertRawModule("TestNative", [](JSContext* ctx, JSValueConst obj) {
		JS_SetPropertyStr(ctx, obj, "add", JS_NewCFunction(ctx, &jsAddInts, "add", 2));
		JS_SetPropertyStr(ctx, obj, "recordInt", JS_NewCFunction(ctx, &jsRecordInt, "recordInt", 1));
		JS_SetPropertyStr(ctx, obj, "recordString", JS_NewCFunction(ctx, &jsRecordString, "recordString", 1));
	});

	core.run(JS::ModuleFormat::ESModules);
	REQUIRE(g_lastCapturedInt == 42);
	REQUIRE(g_lastCapturedString == "/scripts/main.js");
}

TEST_CASE("QuickJS Core executes CommonJS compatibility modules", "[scripting][quickjs]")
{
	JsSessionGuard guard;
	MemoryIoSystem io;
	io.addFile("/scripts/cjs_helper.js",
			   "module.exports = { factor: 7 };\n");
	io.addFile("/scripts/main.js",
			   "const helper = require('./cjs_helper');\n"
			   "const { recordInt } = require('TestNative');\n"
			   "recordInt(helper.factor * 6);\n");

	g_lastCapturedInt = 0;

	JS::Core core(io);
	core.insertRawModule("TestNative", [](JSContext* ctx, JSValueConst obj) {
		JS_SetPropertyStr(ctx, obj, "recordInt", JS_NewCFunction(ctx, &jsRecordInt, "recordInt", 1));
	});

	core.runCommonJs();
	REQUIRE(g_lastCapturedInt == 42);
}

TEST_CASE("Direct QuickJS marshals containers, wraps classes and tears down cleanly", "[scripting][quickjs]")
{
	JsSessionGuard guard;
	MemoryIoSystem io;
	Counter::liveCount = 0;

	{
		JS::Core core(io);
		core.insertRawModule("Native", [](JSContext* ctx, JSValueConst obj) {
			registerCounterClass(ctx, obj);
		});

		core.executeWithinContext([&](JSContext& cx) {
			using Mh::Scripting::Qjs::QjsValueCodec;

			const std::vector<int> srcVec{ 3, 1, 4 };
			JSValue jsVec = QjsValueCodec<std::vector<int>>::toJs(&cx, srcVec);
			REQUIRE(QjsValueCodec<std::vector<int>>::fromJs(&cx, jsVec) == srcVec);
			JS_FreeValue(&cx, jsVec);

			const std::map<std::string, int> srcMap{ { "alpha", 1 }, { "beta", 2 } };
			JSValue jsMap = QjsValueCodec<std::map<std::string, int>>::toJs(&cx, srcMap);
			REQUIRE((QjsValueCodec<std::map<std::string, int>>::fromJs(&cx, jsMap) == srcMap));
			JS_FreeValue(&cx, jsMap);

			const std::set<int> srcSet{ 2, 5, 9 };
			JSValue jsSet = QjsValueCodec<std::set<int>>::toJs(&cx, srcSet);
			REQUIRE(QjsValueCodec<std::set<int>>::fromJs(&cx, jsSet) == srcSet);
			JS_FreeValue(&cx, jsSet);

			std::optional<int> emptyOpt = std::nullopt;
			JSValue jsEmpty = QjsValueCodec<std::optional<int>>::toJs(&cx, emptyOpt);
			REQUIRE(JS_IsNull(jsEmpty));
			REQUIRE_FALSE(QjsValueCodec<std::optional<int>>::fromJs(&cx, jsEmpty).has_value());
			JS_FreeValue(&cx, jsEmpty);

			JSValue delegateVal = JS_UNDEFINED;
			REQUIRE(core.compileAndExecuteScript("({ greet(n) { return 'hi-' + n; } })", &delegateVal, "del.js"));
			REQUIRE(JS_IsObject(delegateVal));
			JS::Delegate delegate(&cx, delegateVal);
			JS_FreeValue(&cx, delegateVal);
			REQUIRE(delegate.alive());
			REQUIRE(delegate.hasMethod("greet"));
			REQUIRE_FALSE(delegate.hasMethod("missing"));

			JSValueConst args[1] = { JS_NewInt32(&cx, 7) };
			JSValue callResult = JS_UNDEFINED;
			bool found = false;
			REQUIRE(delegate.call("greet", 1, args, &callResult, &found));
			JS_FreeValue(&cx, args[0]);
			REQUIRE(found);
			REQUIRE(delegate.stringOf(callResult) == "hi-7");
			JS_FreeValue(&cx, callResult);
		});

		io.addFile("/scripts/main.js",
				   "import { Counter } from 'Native';\n"
				   "const c = new Counter(10);\n"
				   "if (c.add(32) !== 42 || c.get() !== 42) throw new Error('counter mismatch');\n");
		core.run(JS::ModuleFormat::ESModules);
		core.releaseNativeObjects();
	}

	REQUIRE(Counter::liveCount == 0);
}

TEST_CASE("QuickJS Exception reports pending runtime errors", "[scripting][quickjs]")
{
	JsSessionGuard guard;
	MemoryIoSystem io;
	JS::Core core(io);

	core.executeWithinContext([&](JSContext& cx) {
		JSValue bad = JS_Eval(&cx, "throw new Error('boom-from-qjs');", 33, "boom.js", JS_EVAL_TYPE_GLOBAL);
		REQUIRE(JS_IsException(bad));
		JS::Exception ex(&cx);
		const std::string message = ex.what();
		REQUIRE(message.find("boom-from-qjs") != std::string::npos);
	});
}
#endif // MH_SCRIPTING_HAS_QUICKJS
