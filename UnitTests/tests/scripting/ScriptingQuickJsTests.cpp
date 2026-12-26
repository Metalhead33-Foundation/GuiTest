#include <catch2/catch_test_macros.hpp>

#include <Scripting/ScriptingLib.hpp>

#ifdef MH_SCRIPTING_HAS_QUICKJS
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Scripting/QuickJS/JsCore.hpp>
#include <Scripting/QuickJS/JsDelegate.hpp>
#include <Scripting/QuickJS/JsException.hpp>
#include <Scripting/QuickJS/JsUtil.hpp>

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

	void enumerate(const char* path, bool withPath, FilenameCallback functor) override
	{
		(void)path;
		(void)withPath;
		(void)functor;
	}

	void enumerate(const char* path, FilesystemCallback functor) override
	{
		(void)path;
		(void)functor;
	}

	bool isDirectory(const char* path) override
	{
		(void)path;
		return false;
	}

	bool isSymlink(const char* path) override
	{
		(void)path;
		return false;
	}

	bool isFile(const char* path) override { return exists(path); }
	bool mkdir(const char* dir) override { (void)dir; return false; }
	bool remove(const char* path) override { (void)path; return false; }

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

bool jsRecordInt(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return JS::jsFunctionWrapper(cx, argc, vp, &recordInt);
}

bool jsRecordString(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return JS::jsFunctionWrapper(cx, argc, vp, &recordString);
}

bool jsAddInts(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return JS::jsFunctionWrapper(cx, argc, vp, &addInts);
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

bool counterConstruct(JSContext* cx, unsigned argc, JS::Value* vp);
bool counterAdd(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return JS::jsMemberFunctionWrapper(cx, argc, vp, &Counter::add);
}
bool counterGet(JSContext* cx, unsigned argc, JS::Value* vp)
{
	return JS::jsMemberFunctionWrapper(cx, argc, vp, &Counter::get);
}

JS::ClassCreator& counterCreator()
{
	static JS::ClassCreator creator;
	static bool initialized = false;
	if (!initialized) {
		initialized = true;
		creator.ops = { &counterConstruct, nullptr, &JS::finalizeNative<Counter> };
		creator.protoClass = { "Counter", JSCLASS_HAS_RESERVED_SLOTS(1), &creator.ops, JS_INVALID_CLASS_ID };
		creator.name = "Counter";
		creator.constructor = &counterConstruct;
		creator.nargs = 1;
		creator.fs = {
			JS_FN("add", &counterAdd, 1, 0),
			JS_FN("get", &counterGet, 0, 0),
			JS_FS_END
		};
	}
	return creator;
}

bool counterConstruct(JSContext* cx, unsigned argc, JS::Value* vp)
{
	JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
	const int initial = argc > 0 ? args.get(0).toInt32() : 0;
	auto& creator = counterCreator();
	JSObject* obj = JS_NewObjectWithGivenProto(cx, &creator.protoClass, creator.prototype ? creator.prototype->get() : nullptr);
	if (obj == nullptr) {
		return false;
	}
	JS::setNativePointer<Counter>(obj, new Counter(initial), 0);
	args.rval().setObject(*obj);
	return true;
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
		JS::RootedValue result(&cx);
		REQUIRE(core.compileAndExecuteScript("20 + 22", &result, "sum.js"));
		REQUIRE(result.isNumber());
		REQUIRE(result.toInt32() == 42);

		JS::RootedValue text(&cx);
		REQUIRE(core.compileAndExecuteScript("'mh' + '-' + 'qjs'", &text, "str.js"));
		REQUIRE(text.isString());
		REQUIRE(JS::JsToNativeString(&cx, text.toString()) == "mh-qjs");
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
	core.insertModule("TestNative", [](JSContext& ctx, JS::RootedObject& obj) {
		JS_DefineFunction(&ctx, obj, "add", &jsAddInts, 2, 0);
		JS_DefineFunction(&ctx, obj, "recordInt", &jsRecordInt, 1, 0);
		JS_DefineFunction(&ctx, obj, "recordString", &jsRecordString, 1, 0);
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
	core.insertModule("TestNative", [](JSContext& ctx, JS::RootedObject& obj) {
		JS_DefineFunction(&ctx, obj, "recordInt", &jsRecordInt, 1, 0);
	});

	core.runCommonJs();
	REQUIRE(g_lastCapturedInt == 42);
}

TEST_CASE("QuickJS JsUtil marshals containers, wraps classes and tears down cleanly", "[scripting][quickjs]")
{
	JsSessionGuard guard;
	MemoryIoSystem io;
	Counter::liveCount = 0;

	{
		JS::Core core(io);
		core.insertModule("Native", [](JSContext& ctx, JS::RootedObject& obj) {
			JSObject* proto = counterCreator().registerToJS(&ctx, obj);
			(void)proto;
		});

		core.executeWithinContext([&](JSContext& cx) {
			// ReturnValueWrapper round-trips for vector, map, set and optional
			const std::vector<int> srcVec{ 3, 1, 4 };
			JS::RootedValue jsVec(&cx);
			JS::setReturnValue(&cx, &jsVec, srcVec);
			REQUIRE(JS::ReturnValueWrapper<std::vector<int>>::fromValue(&cx, jsVec) == srcVec);

			const std::map<std::string, int> srcMap{ { "alpha", 1 }, { "beta", 2 } };
			JS::RootedValue jsMap(&cx);
			JS::setReturnValue(&cx, &jsMap, srcMap);
			REQUIRE((JS::ReturnValueWrapper<std::map<std::string, int>>::fromValue(&cx, jsMap) == srcMap));

			const std::set<int> srcSet{ 2, 5, 9 };
			JS::RootedValue jsSet(&cx);
			JS::setReturnValue(&cx, &jsSet, srcSet);
			REQUIRE(JS::ReturnValueWrapper<std::set<int>>::fromValue(&cx, jsSet) == srcSet);

			std::optional<int> emptyOpt = std::nullopt;
			JS::RootedValue jsEmpty(&cx);
			JS::setReturnValue(&cx, &jsEmpty, emptyOpt);
			REQUIRE(jsEmpty.isNull());
			REQUIRE_FALSE(JS::ReturnValueWrapper<std::optional<int>>::fromValue(&cx, jsEmpty).has_value());

			// JS::Delegate call and missing-method semantics
			JS::RootedValue delegateVal(&cx);
			REQUIRE(core.compileAndExecuteScript("({ greet(n) { return 'hi-' + n; } })", &delegateVal, "del.js"));
			REQUIRE(delegateVal.isObject());
			JS::Delegate delegate(&cx, delegateVal.toObjectOrNull());
			REQUIRE(delegate.alive());
			REQUIRE(delegate.hasMethod("greet"));
			REQUIRE_FALSE(delegate.hasMethod("missing"));

			JS::RootedValueVector args(&cx);
			REQUIRE(args.resize(1));
			JS::setReturnValue(&cx, args[0], 7);
			JS::RootedValue callResult(&cx);
			bool found = false;
			REQUIRE(delegate.call("greet", args.asArray(), &callResult, &found));
			REQUIRE(found);
			REQUIRE(delegate.stringOf(callResult) == "hi-7");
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
