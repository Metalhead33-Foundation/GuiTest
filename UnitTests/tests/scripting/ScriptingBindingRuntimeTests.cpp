#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <Scripting/ScriptingLib.hpp>
#include <Scripting/QuickJS/JsBindingCommon.hpp>

#ifdef MH_SCRIPTING_HAS_QUICKJS
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <Scripting/QuickJS/JsCore.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

enum class DemoMode : int {
	Fast = 0,
	Balanced = 1,
	Accurate = 2
};

constexpr std::array<Mh::Scripting::EnumEntry<DemoMode>, 3> kDemoModeEntries{ {
	{ "fast", DemoMode::Fast },
	{ "balanced", DemoMode::Balanced },
	{ "accurate", DemoMode::Accurate }
} };

const Mh::Scripting::EnumDescriptor<DemoMode> kDemoModeDesc{
	std::span<const Mh::Scripting::EnumEntry<DemoMode>>(kDemoModeEntries),
	"DemoMode"
};

enum class DemoFlags : std::uint32_t {
	None = 0,
	Readable = 1u << 0,
	Writable = 1u << 1,
	Hidden = 1u << 2
};

constexpr std::array<Mh::Scripting::FlagEntry<DemoFlags>, 3> kDemoFlagEntries{ {
	{ "readable", DemoFlags::Readable },
	{ "writable", DemoFlags::Writable },
	{ "hidden", DemoFlags::Hidden }
} };

const Mh::Scripting::FlagsDescriptor<DemoFlags> kDemoFlagDesc{
	std::span<const Mh::Scripting::FlagEntry<DemoFlags>>(kDemoFlagEntries),
	"DemoFlags"
};

} // namespace

template <>
struct Mh::Scripting::EnumTraits<DemoMode> {
	static constexpr bool enabled = true;
	static const EnumDescriptor<DemoMode>& descriptor() noexcept { return kDemoModeDesc; }
};

template <>
struct Mh::Scripting::FlagsTraits<DemoFlags> {
	static constexpr bool enabled = true;
	static const FlagsDescriptor<DemoFlags>& descriptor() noexcept { return kDemoFlagDesc; }
};

namespace {

class MemoryIoSystem final : public Elv::Io::System {
public:
	void addFile(std::string path, std::string contents)
	{
		files_.insert_or_assign(std::move(path), std::move(contents));
	}

	Elv::Io::Device* open(const char* path, Elv::Io::Mode mode) override
	{
		if (path == nullptr || mode != Elv::Io::Mode::READ) return nullptr;
		auto it = files_.find(path);
		if (it == files_.end()) return nullptr;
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
		if (path == nullptr || mode != Elv::Io::Mode::READ) return {};
		auto it = files_.find(path);
		if (it == files_.end()) return {};
		const auto bytes = std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(it->second.data()), it->second.size());
		return Elv::Util::pmr_make_shared<Euph::Io::ConstBufferDevice>(memRes, bytes);
	}

	bool exists(const char* path) override { return path != nullptr && files_.find(path) != files_.end(); }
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

struct CountingLockPolicy {
	static inline int acquires = 0;
	static inline int releases = 0;
	static inline int depth = 0;

	struct Guard {
		Guard() noexcept
		{
			++acquires;
			++depth;
		}
		~Guard() noexcept
		{
			--depth;
			++releases;
		}
		Guard(const Guard&) = delete;
		Guard& operator=(const Guard&) = delete;
		Guard(Guard&& other) noexcept : active(other.active) { other.active = false; }
		bool active = true;
	};

	static Guard acquire() noexcept { return Guard{}; }
	static void reset() noexcept { acquires = releases = depth = 0; }
};

struct WidgetMock {
	static inline int liveCount = 0;
	std::string label;
	int value = 0;
	bool checked = false;
	Elv::Util::Signal<WidgetMock*, bool> toggled;

	WidgetMock() { ++liveCount; }
	explicit WidgetMock(std::string l, int v = 0) : label(std::move(l)), value(v) { ++liveCount; }
	~WidgetMock() { --liveCount; }

	std::string getLabel() const { return label; }
	void setLabel(std::string next) { label = std::move(next); }

	int add(int delta, int multiplier)
	{
		value += delta * multiplier;
		return value;
	}

	void setChecked(bool next)
	{
		checked = next;
		toggled.emit(this, checked);
	}

	void failInvalid() { throw std::invalid_argument("bad widget arg"); }
	void failRange() { throw std::out_of_range("widget index out of range"); }
	void failRuntime() { throw std::runtime_error("widget internal failure"); }
};

using SharedWidgetHolder = Mh::Scripting::Qjs::NativeHolder<WidgetMock, Mh::Scripting::Qjs::NativeOwnership::Shared>;
using UniqueWidgetHolder = Mh::Scripting::Qjs::NativeHolder<WidgetMock, Mh::Scripting::Qjs::NativeOwnership::Unique>;

static JSClassID g_sharedWidgetClassId = 0;

JSValue qjsSharedWidgetCtor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Mh::Scripting::Qjs::QjsOptionsReader opts(cx, argc > 0 ? argv[0] : JS_UNDEFINED);
		const std::string label = opts.get<std::string>("label", "default");
		const int initial = opts.get<int>("value", 10);
		auto widget = std::make_shared<WidgetMock>(label, initial);

		JSValue proto = JS_GetPropertyStr(cx, newTarget, "prototype");
		if (JS_IsException(proto)) return JS_EXCEPTION;
		JSValue obj = JS_NewObjectProtoClass(cx, proto, g_sharedWidgetClassId);
		JS_FreeValue(cx, proto);
		if (JS_IsException(obj)) return JS_EXCEPTION;

		auto* holder = new SharedWidgetHolder(cx, widget);
		JS_SetOpaque(obj, holder);
		Mh::Scripting::Qjs::connectProjectedQjsSignal(
			cx, obj, "onChange", widget->toggled,
			[](WidgetMock*, bool checked) { return checked; }, *holder);
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue qjsWidgetGetLabel(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsCallGetter<SharedWidgetHolder, CountingLockPolicy>(
		cx, g_sharedWidgetClassId, thisVal, &WidgetMock::getLabel);
}

JSValue qjsWidgetSetLabel(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	return Mh::Scripting::Qjs::qjsCallSetter<SharedWidgetHolder, CountingLockPolicy>(
		cx, g_sharedWidgetClassId, thisVal, val, &WidgetMock::setLabel);
}

JSValue qjsWidgetGetValue(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsCallGetter<SharedWidgetHolder>(
		cx, g_sharedWidgetClassId, thisVal, &WidgetMock::value);
}

JSValue qjsWidgetSetValue(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	return Mh::Scripting::Qjs::qjsCallSetter<SharedWidgetHolder>(
		cx, g_sharedWidgetClassId, thisVal, val, &WidgetMock::value);
}

JSValue qjsWidgetAdd(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallMethodWithDefaults<SharedWidgetHolder, CountingLockPolicy>(
		cx, g_sharedWidgetClassId, thisVal, argc, argv, &WidgetMock::add, std::make_tuple(2));
}

JSValue qjsWidgetSetChecked(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallMethod<SharedWidgetHolder>(
		cx, g_sharedWidgetClassId, thisVal, argc, argv, &WidgetMock::setChecked);
}

JSValue qjsWidgetFailInvalid(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallMethod<SharedWidgetHolder, CountingLockPolicy>(
		cx, g_sharedWidgetClassId, thisVal, argc, argv, &WidgetMock::failInvalid);
}

JSValue qjsWidgetFailRange(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallMethod<SharedWidgetHolder>(
		cx, g_sharedWidgetClassId, thisVal, argc, argv, &WidgetMock::failRange);
}

JSValue qjsWidgetFailRuntime(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	return Mh::Scripting::Qjs::qjsCallMethod<SharedWidgetHolder>(
		cx, g_sharedWidgetClassId, thisVal, argc, argv, &WidgetMock::failRuntime);
}

JSValue qjsWidgetDispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	return Mh::Scripting::Qjs::qjsDisposeMethod<SharedWidgetHolder>(cx, g_sharedWidgetClassId, thisVal);
}

JSValue qjsWidgetValid(JSContext* cx, JSValueConst thisVal)
{
	return Mh::Scripting::Qjs::qjsValidGetter<SharedWidgetHolder>(cx, g_sharedWidgetClassId, thisVal);
}

void registerSharedWidgetClass(JSContext* cx, JSValueConst globalObj)
{
	JSClassID cid = 0;
	Mh::Scripting::Qjs::qjsNewClassId(cx, &cid);
	g_sharedWidgetClassId = cid;

	JSClassDef def{};
	def.class_name = "SharedWidget";
	def.finalizer = &Mh::Scripting::Qjs::qjsClassFinalizer<SharedWidgetHolder>;
	REQUIRE(JS_NewClass(JS_GetRuntime(cx), cid, &def) == 0);

	static const JSCFunctionListEntry kProtoFuncs[] = {
		JS_CGETSET_DEF("label", qjsWidgetGetLabel, qjsWidgetSetLabel),
		JS_CGETSET_DEF("value", qjsWidgetGetValue, qjsWidgetSetValue),
		JS_CGETSET_DEF("valid", qjsWidgetValid, nullptr),
		JS_CFUNC_DEF("add", 2, qjsWidgetAdd),
		JS_CFUNC_DEF("setChecked", 1, qjsWidgetSetChecked),
		JS_CFUNC_DEF("failInvalid", 0, qjsWidgetFailInvalid),
		JS_CFUNC_DEF("failRange", 0, qjsWidgetFailRange),
		JS_CFUNC_DEF("failRuntime", 0, qjsWidgetFailRuntime),
		JS_CFUNC_DEF("dispose", 0, qjsWidgetDispose),
	};

	JSValue proto = JS_NewObjectProto(cx, JS_NULL);
	JS_SetPropertyFunctionList(cx, proto, kProtoFuncs, static_cast<int>(sizeof(kProtoFuncs) / sizeof(kProtoFuncs[0])));
	JSValue ctor = JS_NewCFunction2(cx, qjsSharedWidgetCtor, "SharedWidget", 1, JS_CFUNC_constructor, 0);
	JS_SetConstructor(cx, ctor, proto);
	JS_SetClassProto(cx, cid, proto);
	JS_SetPropertyStr(cx, globalObj, "SharedWidget", ctor);
}

} // namespace

TEST_CASE("QjsValueCodec round-trips enums, flags, GLM math, bytes and 64-bit BigInts", "[scripting][quickjs][phase2]")
{
	JsSessionGuard guard;
	MemoryIoSystem io;
	JS::Core core(io);

	core.executeWithinContext([&](JSContext& cx) {
		using Mh::Scripting::Qjs::QjsValueCodec;

		// Enum string + integer
		JSValue enumJs = QjsValueCodec<DemoMode>::toJs(&cx, DemoMode::Accurate);
		REQUIRE(QjsValueCodec<DemoMode>::fromJs(&cx, enumJs) == DemoMode::Accurate);
		JS_FreeValue(&cx, enumJs);

		JSValue intEnum = JS_NewInt32(&cx, 1);
		REQUIRE(QjsValueCodec<DemoMode>::fromJs(&cx, intEnum) == DemoMode::Balanced);
		JS_FreeValue(&cx, intEnum);

		JSValue badEnum = JS_NewString(&cx, "invalid-mode");
		REQUIRE_THROWS_AS(QjsValueCodec<DemoMode>::fromJs(&cx, badEnum), std::invalid_argument);
		JS_FreeValue(&cx, badEnum);

		// Flags mask + string array
		const DemoFlags combined = static_cast<DemoFlags>(
			static_cast<std::uint32_t>(DemoFlags::Readable) | static_cast<std::uint32_t>(DemoFlags::Hidden));
		JSValue flagJs = QjsValueCodec<DemoFlags>::toJs(&cx, combined);
		REQUIRE(QjsValueCodec<DemoFlags>::fromJs(&cx, flagJs) == combined);
		JS_FreeValue(&cx, flagJs);

		JSValue flagNames = JS_Eval(&cx, "['readable', 'hidden']", 22, "flags.js", JS_EVAL_TYPE_GLOBAL);
		REQUIRE(QjsValueCodec<DemoFlags>::fromJs(&cx, flagNames) == combined);
		JS_FreeValue(&cx, flagNames);

		// GLM vec2 / vec3 / vec4 / ivec2 (array & object)
		const glm::vec3 v3{ 1.5f, -2.25f, 3.75f };
		JSValue v3Js = QjsValueCodec<glm::vec3>::toJs(&cx, v3);
		const glm::vec3 v3Out = QjsValueCodec<glm::vec3>::fromJs(&cx, v3Js);
		REQUIRE(v3Out.x == Catch::Approx(1.5f));
		REQUIRE(v3Out.y == Catch::Approx(-2.25f));
		REQUIRE(v3Out.z == Catch::Approx(3.75f));
		JS_FreeValue(&cx, v3Js);

		JSValue v2Obj = JS_Eval(&cx, "({ x: 4, y: 9 })", 16, "v2.js", JS_EVAL_TYPE_GLOBAL);
		REQUIRE(QjsValueCodec<glm::ivec2>::fromJs(&cx, v2Obj) == glm::ivec2(4, 9));
		JS_FreeValue(&cx, v2Obj);

		const glm::quat q(0.7071f, 0.0f, 0.7071f, 0.0f);
		JSValue qJs = QjsValueCodec<glm::quat>::toJs(&cx, q);
		const glm::quat qOut = QjsValueCodec<glm::quat>::fromJs(&cx, qJs);
		REQUIRE(qOut.w == Catch::Approx(q.w));
		REQUIRE(qOut.y == Catch::Approx(q.y));
		JS_FreeValue(&cx, qJs);

		const glm::mat4 mat(1.0f);
		JSValue matJs = QjsValueCodec<glm::mat4>::toJs(&cx, mat);
		const glm::mat4 matOut = QjsValueCodec<glm::mat4>::fromJs(&cx, matJs);
		REQUIRE(matOut[0][0] == Catch::Approx(1.0f));
		REQUIRE(matOut[3][3] == Catch::Approx(1.0f));
		REQUIRE(matOut[1][0] == Catch::Approx(0.0f));
		JS_FreeValue(&cx, matJs);

		// Raw bytes (Uint8Array / ArrayBuffer)
		const std::vector<std::byte> bytes{ std::byte{ 0x10 }, std::byte{ 0xAB }, std::byte{ 0xFF } };
		JSValue byteJs = QjsValueCodec<std::vector<std::byte>>::toJs(&cx, bytes);
		REQUIRE(QjsValueCodec<std::vector<std::byte>>::fromJs(&cx, byteJs) == bytes);
		JS_FreeValue(&cx, byteJs);

		JSValue abJs = JS_Eval(&cx, "new Uint8Array([1, 2, 3, 4]).buffer", 34, "ab.js", JS_EVAL_TYPE_GLOBAL);
		const auto abOut = QjsValueCodec<std::vector<std::byte>>::fromJs(&cx, abJs);
		REQUIRE(abOut.size() == 4);
		REQUIRE(std::to_integer<int>(abOut[3]) == 4);
		JS_FreeValue(&cx, abJs);

		// 64-bit signed & unsigned BigInts
		const std::int64_t bigSigned = -9007199254740993LL;
		JSValue bsJs = QjsValueCodec<std::int64_t>::toJs(&cx, bigSigned);
		REQUIRE(QjsValueCodec<std::int64_t>::fromJs(&cx, bsJs) == bigSigned);
		JS_FreeValue(&cx, bsJs);

		const std::uint64_t bigUnsigned = 18446744073709551600ULL;
		JSValue buJs = QjsValueCodec<std::uint64_t>::toJs(&cx, bigUnsigned);
		REQUIRE(QjsValueCodec<std::uint64_t>::fromJs(&cx, buJs) == bigUnsigned);
		JS_FreeValue(&cx, buJs);
	});
}

TEST_CASE("Direct QuickJS NativeHolder handles options bags, defaults, locks, errors and dispose cycles", "[scripting][quickjs][phase2]")
{
	JsSessionGuard guard;
	MemoryIoSystem io;
	WidgetMock::liveCount = 0;
	CountingLockPolicy::reset();

	// Signal that deliberately outlives JS::Core.
	WidgetMock externalWidget("ext", 0);
	int externalEvents = 0;

	{
		JS::Core core(io);
		core.executeWithinContext([&](JSContext& cx) {
			JSValue global = JS_GetGlobalObject(&cx);
			registerSharedWidgetClass(&cx, global);
			JS_FreeValue(&cx, global);

			// Also test Unique holder directly.
			{
				UniqueWidgetHolder unique(&cx, std::make_unique<WidgetMock>("uniq", 5));
				REQUIRE_FALSE(unique.isDisposed());
				REQUIRE(unique.raw()->value == 5);
				unique.dispose(JS_GetRuntime(&cx));
				REQUIRE(unique.isDisposed());
				unique.dispose(JS_GetRuntime(&cx)); // idempotent
			}

			const char* script = R"JS(
				const w = new SharedWidget({ label: 'hello', value: 10 });
				if (!w.valid) throw new Error('expected valid');
				if (w.label !== 'hello') throw new Error('label mismatch');
				w.label = 'world';
				if (w.label !== 'world') throw new Error('label set failed');
				if (w.add(5) !== 20) throw new Error('default arg failed');
				if (w.add(2, 3) !== 26) throw new Error('explicit arg failed');

				let changed = [];
				w.onChange = (v) => changed.push(v);
				w.setChecked(true);
				w.setChecked(false);
				if (changed.length !== 2 || changed[0] !== true || changed[1] !== false) {
					throw new Error('signal projection failed');
				}

				// Verify typed exception mapping
				let errName = '';
				try { w.failInvalid(); } catch (e) { errName = e.name; }
				if (errName !== 'TypeError') throw new Error('expected TypeError, got ' + errName);

				try { w.failRange(); } catch (e) { errName = e.name; }
				if (errName !== 'RangeError') throw new Error('expected RangeError, got ' + errName);

				try { w.failRuntime(); } catch (e) { errName = e.name; }
				if (errName !== 'InternalError') throw new Error('expected InternalError, got ' + errName);

				// Dispose must be idempotent and reject subsequent calls
				w.dispose();
				if (w.valid) throw new Error('expected invalid after dispose');
				w.dispose();
				try { w.add(1); throw new Error('expected disposed throw'); } catch (e) { errName = e.name; }
				if (errName !== 'TypeError') throw new Error('expected TypeError after dispose, got ' + errName);

				// Leave a second wrapper undisposed with a live external signal cycle.
				globalThis.__undisposed = new SharedWidget({ label: 'cycle' });
				globalThis.__undisposed.onChange = () => {};
				true;
			)JS";

			JSValue res = JS_Eval(&cx, script, std::strlen(script), "phase2.js", JS_EVAL_TYPE_GLOBAL);
			if (JS_IsException(res)) {
				const std::string msg = Mh::Scripting::Qjs::takePendingExceptionString(&cx);
				FAIL(msg);
			}
			REQUIRE(JS_ToBool(&cx, res) == 1);
			JS_FreeValue(&cx, res);

			// Lock policy must have balanced acquire/release even across thrown exceptions.
			REQUIRE(CountingLockPolicy::acquires > 0);
			REQUIRE(CountingLockPolicy::acquires == CountingLockPolicy::releases);
			REQUIRE(CountingLockPolicy::depth == 0);

			// Also test connectProjectedQjsSignal against externalWidget that outlives Core.
			const char* sigSrc = "({ onChange(v) { return v; } })";
			JSValue jsObj = JS_Eval(&cx, sigSrc, std::strlen(sigSrc), "sig.js", JS_EVAL_TYPE_GLOBAL);
			REQUIRE_FALSE(JS_IsException(jsObj));
			UniqueWidgetHolder sigHolder(&cx, std::make_unique<WidgetMock>("sig", 0));
			Mh::Scripting::Qjs::connectProjectedQjsSignal(&cx, jsObj, "onChange", externalWidget.toggled,
				[&](WidgetMock*, bool checked) {
					++externalEvents;
					return checked;
				}, sigHolder);
			JS_FreeValue(&cx, jsObj);
			externalWidget.setChecked(true);
			REQUIRE(externalEvents == 1);
			sigHolder.dispose(JS_GetRuntime(&cx));
			externalWidget.setChecked(false);
			REQUIRE(externalEvents == 1);
		});

		core.releaseNativeObjects();
	}

	// Only externalWidget remains alive after Core teardown.
	REQUIRE(WidgetMock::liveCount == 1);
}

TEST_CASE("releaseAllHolders survives re-entrant QuickJS finalization inside disconnectAll", "[scripting][quickjs][phase2]")
{
	using namespace Mh::Scripting::Qjs;

	struct Probe {
		int* livePtr = nullptr;
		Elv::Util::Signal<Probe*, int> sig;
		explicit Probe(int* counter) : livePtr(counter) { ++(*livePtr); }
		~Probe() { --(*livePtr); }
	};
	using ProbeHolder = NativeHolder<Probe, NativeOwnership::Shared>;

	int live = 0;
	JSRuntime* rt = JS_NewRuntime();
	REQUIRE(rt != nullptr);
	JSContext* cx = JS_NewContext(rt);
	REQUIRE(cx != nullptr);

	{
		JSClassID classId = 0;
		qjsNewClassId(cx, &classId);
		JSClassDef clsDef{};
		clsDef.class_name = "ReentrantProbe";
		clsDef.finalizer = &qjsClassFinalizer<ProbeHolder>;
		REQUIRE(JS_NewClass(rt, classId, &clsDef) == 0);

		// Holder #1: owns 4 cyclic signal connections to its own JS object.
		// Dropping the caller's JS ref leaves only the 4 QjsCallbackRoots keeping obj1 alive,
		// so disconnecting them inside releaseAllHolders() synchronously runs qjsClassFinalizer
		// and deletes holder #1 mid-loop.
		auto p1 = std::make_shared<Probe>(&live);
		JSValue obj1 = JS_NewObjectClass(cx, static_cast<int>(classId));
		auto* h1 = new ProbeHolder(cx, p1);
		JS_SetOpaque(obj1, h1);
		for (int i = 0; i < 4; ++i) {
			connectProjectedQjsSignal(cx, obj1, "onSig", p1->sig,
				[](Probe*, int v) { return v; }, *h1);
		}

		// Holder #2: owned only as a property on obj1, so finalizing obj1 synchronously
		// finalizes and deletes holder #2 while releaseAllHolders() is still draining.
		auto p2 = std::make_shared<Probe>(&live);
		JSValue obj2 = JS_NewObjectClass(cx, static_cast<int>(classId));
		auto* h2 = new ProbeHolder(cx, p2);
		JS_SetOpaque(obj2, h2);
		JS_SetPropertyStr(cx, obj1, "child", obj2); // transfers obj2 ref to obj1

		REQUIRE(live == 2);
		JS_FreeValue(cx, obj1);
		p1.reset();
		p2.reset();

		// Must not use-after-free when h1's finalizer deletes h1 and cascades to h2.
		BindingHolderBase::releaseAllHolders(cx);
		REQUIRE(live == 0);
	}

	JS_FreeContext(cx);
	JS_FreeRuntime(rt);
	REQUIRE(live == 0);
}
#endif // MH_SCRIPTING_HAS_QUICKJS
