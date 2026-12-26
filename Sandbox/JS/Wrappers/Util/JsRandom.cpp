#include "JsRandom.hpp"
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <cstdint>
#include <memory>
#include <random>

namespace JS {

namespace {

template <typename Engine>
struct RngAdapter {
	using Holder = Mh::Scripting::Qjs::NativeHolder<Engine, Mh::Scripting::Qjs::NativeOwnership::Unique>;

	static inline JSClassID classId = 0;

	static JSValue construct(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
	{
		try {
			std::unique_ptr<Engine> engine;
			if (argc >= 1 && !JS_IsUndefined(argv[0])) {
				std::int32_t seed = 0;
				if (JS_ToInt32(cx, &seed, argv[0]) < 0) {
					return JS_EXCEPTION;
				}
				engine = std::make_unique<Engine>(static_cast<typename Engine::result_type>(seed));
			} else {
				engine = std::make_unique<Engine>();
			}
			JSValue proto = JS_GetPropertyStr(cx, newTarget, "prototype");
			if (JS_IsException(proto)) return JS_EXCEPTION;
			JSValue obj = JS_NewObjectProtoClass(cx, proto, classId);
			JS_FreeValue(cx, proto);
			if (JS_IsException(obj)) return JS_EXCEPTION;
			JS_SetOpaque(obj, new Holder(cx, std::move(engine)));
			return obj;
		} catch (...) {
			return Mh::Scripting::Qjs::translateCurrentException(cx);
		}
	}

	static JSValue generate(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
	{
		try {
			Holder* holder = Mh::Scripting::Qjs::requireHolder<Holder>(cx, classId, thisVal);
			return JS_NewFloat64(cx, static_cast<double>((*holder->raw())()));
		} catch (...) {
			return Mh::Scripting::Qjs::translateCurrentException(cx);
		}
	}

	static JSValue discard(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
	{
		try {
			Holder* holder = Mh::Scripting::Qjs::requireHolder<Holder>(cx, classId, thisVal);
			std::int64_t count = 1;
			if (argc >= 1 && !JS_IsUndefined(argv[0])) {
				if (JS_ToInt64(cx, &count, argv[0]) < 0) return JS_EXCEPTION;
			}
			if (count > 0) {
				holder->raw()->discard(static_cast<unsigned long long>(count));
			}
			return JS_UNDEFINED;
		} catch (...) {
			return Mh::Scripting::Qjs::translateCurrentException(cx);
		}
	}

	static JSValue minVal(JSContext* cx, JSValueConst, int, JSValueConst*)
	{
		return JS_NewFloat64(cx, static_cast<double>(Engine::min()));
	}

	static JSValue maxVal(JSContext* cx, JSValueConst, int, JSValueConst*)
	{
		return JS_NewFloat64(cx, static_cast<double>(Engine::max()));
	}

	static JSValue createStatic(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
	{
		return construct(cx, thisVal, argc, argv);
	}

	static JSValue validGetter(JSContext* cx, JSValueConst thisVal)
	{
		return Mh::Scripting::Qjs::qjsValidGetter<Holder>(cx, classId, thisVal);
	}

	static JSValue disposeMethod(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
	{
		return Mh::Scripting::Qjs::qjsDisposeMethod<Holder>(cx, classId, thisVal);
	}

	static void registerClass(JSContext* cx, JSValueConst targetObj, const char* name)
	{
		if (classId == 0) {
			Mh::Scripting::Qjs::qjsNewClassId(cx, &classId);
		}
		JSClassDef def{};
		def.class_name = name;
		def.finalizer = &Mh::Scripting::Qjs::qjsClassFinalizer<Holder>;
		if (!JS_IsRegisteredClass(JS_GetRuntime(cx), classId)) {
			JS_NewClass(JS_GetRuntime(cx), classId, &def);
		}
		static const JSCFunctionListEntry kProto[] = {
			JS_CGETSET_DEF("valid", validGetter, nullptr),
			JS_CFUNC_DEF("dispose", 0, disposeMethod),
			JS_CFUNC_DEF("generate", 0, generate),
			JS_CFUNC_DEF("discard", 1, discard),
			JS_CFUNC_DEF("min", 0, minVal),
			JS_CFUNC_DEF("max", 0, maxVal),
		};
		static const JSCFunctionListEntry kStatic[] = {
			JS_CFUNC_DEF("create", 1, createStatic),
			JS_CFUNC_DEF("min", 0, minVal),
			JS_CFUNC_DEF("max", 0, maxVal),
		};
		JSValue proto = JS_NewObjectProto(cx, JS_NULL);
		JS_SetPropertyFunctionList(cx, proto, kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])));
		JSValue ctor = JS_NewCFunction2(cx, construct, name, 1, JS_CFUNC_constructor, 0);
		JS_SetPropertyFunctionList(cx, ctor, kStatic, static_cast<int>(sizeof(kStatic) / sizeof(kStatic[0])));
		JS_SetConstructor(cx, ctor, proto);
		JS_SetClassProto(cx, classId, proto);
		JS_SetPropertyStr(cx, targetObj, name, ctor);
	}
};

} // namespace

bool RegisterRandomModule(JSContext* cx, JSValueConst targetObj)
{
	if (cx == nullptr || !JS_IsObject(targetObj)) return false;
	RngAdapter<std::minstd_rand0>::registerClass(cx, targetObj, "minstd_rand0");
	RngAdapter<std::minstd_rand>::registerClass(cx, targetObj, "minstd_rand");
	RngAdapter<std::mt19937>::registerClass(cx, targetObj, "mt19937");
	RngAdapter<std::mt19937_64>::registerClass(cx, targetObj, "mt19937_64");
	RngAdapter<std::ranlux24_base>::registerClass(cx, targetObj, "ranlux24_base");
	RngAdapter<std::ranlux48_base>::registerClass(cx, targetObj, "ranlux48_base");
	RngAdapter<std::ranlux24>::registerClass(cx, targetObj, "ranlux24");
	RngAdapter<std::ranlux48>::registerClass(cx, targetObj, "ranlux48");
	RngAdapter<std::knuth_b>::registerClass(cx, targetObj, "knuth_b");
	return true;
}

} // namespace JS
