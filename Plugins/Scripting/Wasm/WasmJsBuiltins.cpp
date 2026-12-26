#include "WasmJsBuiltins.hpp"
#include <WasmBase/WasmNativeImport.hpp>
#include <WasmBase/WasmTrap.hpp>
#include <WasmBase/WasmTypeStore.hpp>
#include <WasmBase/WasmVMContext.hpp>

#include <algorithm>
#include <cstring>
#include <limits>
#include <string>

namespace Mh::Scripting::Wasm {

namespace {

thread_local JsWasmBuiltins* gActiveBuiltins = nullptr;

JsWasmBuiltins& requireBuiltins(WASM::VMContext* /*ctx*/)
{
	if (gActiveBuiltins == nullptr) {
		WASM::trap(WASM::TrapKind::Internal, "wasm:js-string: no active JsWasmBuiltins installed");
	}
	return *gActiveBuiltins;
}

std::string utf16ToUtf8(std::u16string_view s)
{
	std::string out;
	out.reserve(s.size());
	for (std::size_t i = 0; i < s.size(); ++i) {
		std::uint32_t cp = s[i];
		if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < s.size()) {
			const std::uint32_t low = s[i + 1];
			if (low >= 0xDC00u && low <= 0xDFFFu) {
				cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
				++i;
			}
		}
		if (cp < 0x80u) {
			out.push_back(static_cast<char>(cp));
		} else if (cp < 0x800u) {
			out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		} else if (cp < 0x10000u) {
			out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		} else {
			out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
	}
	return out;
}

bool utf8ToUtf16(std::span<const std::uint8_t> bytes, bool fatal, std::u16string& out)
{
	out.clear();
	out.reserve(bytes.size());
	std::size_t i = 0;
	auto emitCp = [&](std::uint32_t cp) {
		if (cp <= 0xFFFFu) {
			out.push_back(static_cast<char16_t>(cp));
		} else {
			cp -= 0x10000u;
			out.push_back(static_cast<char16_t>(0xD800u + (cp >> 10)));
			out.push_back(static_cast<char16_t>(0xDC00u + (cp & 0x3FFu)));
		}
	};

	while (i < bytes.size()) {
		const std::uint8_t b0 = bytes[i];
		if (b0 < 0x80u) {
			emitCp(b0);
			++i;
			continue;
		}
		std::uint32_t cp = 0;
		std::size_t len = 0;
		std::uint32_t minCp = 0;
		if ((b0 & 0xE0u) == 0xC0u) {
			len = 2; cp = b0 & 0x1Fu; minCp = 0x80u;
		} else if ((b0 & 0xF0u) == 0xE0u) {
			len = 3; cp = b0 & 0x0Fu; minCp = 0x800u;
		} else if ((b0 & 0xF8u) == 0xF0u) {
			len = 4; cp = b0 & 0x07u; minCp = 0x10000u;
		} else {
			if (fatal) return false;
			emitCp(0xFFFDu);
			++i;
			continue;
		}
		if (i + len > bytes.size()) {
			if (fatal) return false;
			emitCp(0xFFFDu);
			break;
		}
		bool valid = true;
		for (std::size_t k = 1; k < len; ++k) {
			const std::uint8_t bk = bytes[i + k];
			if ((bk & 0xC0u) != 0x80u) {
				valid = false;
				break;
			}
			cp = (cp << 6) | (bk & 0x3Fu);
		}
		if (!valid || cp < minCp || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
			if (fatal) return false;
			emitCp(0xFFFDu);
			++i;
			continue;
		}
		emitCp(cp);
		i += len;
	}
	return true;
}

const char* externalKindName(WASM::ExternalKind kind) noexcept
{
	switch (kind) {
		case WASM::ExternalKind::Function: return "function";
		case WASM::ExternalKind::Table:    return "table";
		case WASM::ExternalKind::Memory:   return "memory";
		case WASM::ExternalKind::Global:   return "global";
		case WASM::ExternalKind::Tag:      return "tag";
		case WASM::ExternalKind::Type:     return "type";
	}
	return "unknown";
}

void attachTypeDescriptorInfo(JSContext* cx, JSValue obj,
							  const WASM::ExternTypeDescriptor& desc,
							  const WASM::Module& module)
{
	JS_SetPropertyStr(cx, obj, "kind", JS_NewString(cx, externalKindName(desc.kind)));
	if (desc.kind == WASM::ExternalKind::Function && desc.typeId.value != WASM::TypeId::kNone) {
		for (std::size_t ti = 0; ti < module.typeIds.size(); ++ti) {
			if (module.typeIds[ti] == desc.typeId) {
				const WASM::CoreTypeView view = module.typeView(static_cast<std::uint32_t>(ti));
				if (view.valid() && view.kind() == WASM::CanonTypeKind::Func) {
					JSValue sig = JS_NewObjectProto(cx, JS_NULL);
					JS_SetPropertyStr(cx, sig, "paramCount",
									  JS_NewUint32(cx, static_cast<std::uint32_t>(view.funcParams().size())));
					JS_SetPropertyStr(cx, sig, "resultCount",
									  JS_NewUint32(cx, static_cast<std::uint32_t>(view.funcResults().size())));
					JS_SetPropertyStr(cx, obj, "signature", sig);
				}
				break;
			}
		}
	} else if (desc.kind == WASM::ExternalKind::Memory) {
		JSValue limits = JS_NewObjectProto(cx, JS_NULL);
		JS_SetPropertyStr(cx, limits, "min", JS_NewUint32(cx, static_cast<std::uint32_t>(desc.memoryType.limits.initial)));
		if (desc.memoryType.limits.maximum.has_value()) {
			JS_SetPropertyStr(cx, limits, "max", JS_NewUint32(cx, static_cast<std::uint32_t>(*desc.memoryType.limits.maximum)));
		}
		JS_SetPropertyStr(cx, obj, "limits", limits);
	} else if (desc.kind == WASM::ExternalKind::Table) {
		JSValue limits = JS_NewObjectProto(cx, JS_NULL);
		JS_SetPropertyStr(cx, limits, "min", JS_NewUint32(cx, static_cast<std::uint32_t>(desc.tableType.limits.initial)));
		if (desc.tableType.limits.maximum.has_value()) {
			JS_SetPropertyStr(cx, limits, "max", JS_NewUint32(cx, static_cast<std::uint32_t>(*desc.tableType.limits.maximum)));
		}
		JS_SetPropertyStr(cx, obj, "limits", limits);
	} else if (desc.kind == WASM::ExternalKind::Global) {
		JS_SetPropertyStr(cx, obj, "mutable", JS_NewBool(cx, desc.globalType.isMutable));
	}
}

// ─── Native import thunks ────────────────────────────────────────────────────

std::int32_t impJsStringTest(WASM::VMContext* ctx, void* ref)
{
	return requireBuiltins(ctx).stringTest(ref);
}

void* impJsStringCast(WASM::VMContext* ctx, void* ref)
{
	return requireBuiltins(ctx).stringCast(ref);
}

void* impJsStringFromCharCode(WASM::VMContext* ctx, std::int32_t code)
{
	return requireBuiltins(ctx).stringFromCharCode(static_cast<std::uint32_t>(code));
}

void* impJsStringFromCodePoint(WASM::VMContext* ctx, std::int32_t cp)
{
	return requireBuiltins(ctx).stringFromCodePoint(static_cast<std::uint32_t>(cp));
}

std::int32_t impJsStringCharCodeAt(WASM::VMContext* ctx, void* ref, std::int32_t idx)
{
	return static_cast<std::int32_t>(
		requireBuiltins(ctx).stringCharCodeAt(ref, static_cast<std::uint32_t>(idx)));
}

std::int32_t impJsStringCodePointAt(WASM::VMContext* ctx, void* ref, std::int32_t idx)
{
	return static_cast<std::int32_t>(
		requireBuiltins(ctx).stringCodePointAt(ref, static_cast<std::uint32_t>(idx)));
}

std::int32_t impJsStringLength(WASM::VMContext* ctx, void* ref)
{
	return static_cast<std::int32_t>(requireBuiltins(ctx).stringLength(ref));
}

void* impJsStringConcat(WASM::VMContext* ctx, void* lhs, void* rhs)
{
	return requireBuiltins(ctx).stringConcat(lhs, rhs);
}

void* impJsStringSubstring(WASM::VMContext* ctx, void* ref, std::int32_t start, std::int32_t end)
{
	return requireBuiltins(ctx).stringSubstring(
		ref, static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(end));
}

std::int32_t impJsStringEquals(WASM::VMContext* ctx, void* lhs, void* rhs)
{
	return requireBuiltins(ctx).stringEquals(lhs, rhs);
}

std::int32_t impJsStringCompare(WASM::VMContext* ctx, void* lhs, void* rhs)
{
	return requireBuiltins(ctx).stringCompare(lhs, rhs);
}

std::int32_t impTextEncoderLength(WASM::VMContext* ctx, void* strRef)
{
	const auto bytes = requireBuiltins(ctx).encodeUtf8(strRef);
	return static_cast<std::int32_t>(bytes.size());
}

void* impTextDecoderDecode(WASM::VMContext* ctx, std::int32_t ptr, std::int32_t len, std::int32_t fatal)
{
	if (ctx == nullptr || ctx->memoryCount == 0 || ctx->memories == nullptr || ctx->memories[0] == nullptr) {
		WASM::trap(WASM::TrapKind::OutOfBoundsMemoryAccess, "wasm:text-decoder: memory 0 unavailable");
	}
	if (ptr < 0 || len < 0) {
		WASM::trap(WASM::TrapKind::OutOfBoundsMemoryAccess, "wasm:text-decoder: negative offset/length");
	}
	const WASM::LinearMemory* mem = ctx->memories[0];
	const std::uint64_t up = static_cast<std::uint64_t>(static_cast<std::uint32_t>(ptr));
	const std::uint64_t ul = static_cast<std::uint64_t>(static_cast<std::uint32_t>(len));
	if (up > mem->memorySize || ul > mem->memorySize - up) {
		WASM::trap(WASM::TrapKind::OutOfBoundsMemoryAccess, "wasm:text-decoder: range out of bounds");
	}
	const auto* base = reinterpret_cast<const std::uint8_t*>(mem->memoryBase) + up;
	return requireBuiltins(ctx).decodeUtf8(std::span<const std::uint8_t>(base, static_cast<std::size_t>(ul)),
										   fatal != 0);
}

} // namespace

JsWasmBuiltins::JsWasmBuiltins(JSContext* cx, QuickJsHostBridge& bridge) noexcept
	: cx_(cx)
	, bridge_(bridge)
{
}

void JsWasmBuiltins::setActiveBuiltins(JsWasmBuiltins* builtins) noexcept
{
	gActiveBuiltins = builtins;
}

JsWasmBuiltins* JsWasmBuiltins::activeBuiltins() noexcept
{
	return gActiveBuiltins;
}

// ─── JS-BigInt ───────────────────────────────────────────────────────────────

JSValue JsWasmBuiltins::int64ToBigInt(JSContext* cx, std::int64_t value)
{
	return JS_NewBigInt64(cx, value);
}

JSValue JsWasmBuiltins::uint64ToBigInt(JSContext* cx, std::uint64_t value)
{
	return JS_NewBigUint64(cx, value);
}

bool JsWasmBuiltins::jsToInt64(JSContext* cx, JSValueConst value, std::int64_t& out)
{
	if (JS_IsBigInt(value)) {
		return JS_ToBigInt64(cx, &out, value) == 0;
	}
	return JS_ToInt64(cx, &out, value) == 0;
}

bool JsWasmBuiltins::jsToUint64(JSContext* cx, JSValueConst value, std::uint64_t& out)
{
	if (JS_IsBigInt(value)) {
		return JS_ToBigUint64(cx, &out, value) == 0;
	}
	std::int64_t signedVal = 0;
	if (JS_ToInt64(cx, &signedVal, value) != 0 || signedVal < 0) {
		return false;
	}
	out = static_cast<std::uint64_t>(signedVal);
	return true;
}

// ─── Internal UTF-16 helpers ─────────────────────────────────────────────────

std::u16string JsWasmBuiltins::requireUtf16String(const void* ref, const char* opName) const
{
	if (ref == nullptr) {
		const std::string msg = std::string(opName) + ": null string reference";
		WASM::trap(WASM::TrapKind::NullReference, msg.c_str());
	}
	JSValue val = bridge_.unwrapValue(ref);
	if (!JS_IsString(val)) {
		JS_FreeValue(cx_, val);
		const std::string msg = std::string(opName) + ": value is not a JS string";
		WASM::trap(WASM::TrapKind::CastFailure, msg.c_str());
	}
	std::size_t len = 0;
	const char* cstr = JS_ToCStringLen(cx_, &len, val);
	std::u16string out;
	if (cstr != nullptr) {
		const auto* bytes = reinterpret_cast<const std::uint8_t*>(cstr);
		utf8ToUtf16(std::span<const std::uint8_t>(bytes, len), false, out);
		JS_FreeCString(cx_, cstr);
	}
	JS_FreeValue(cx_, val);
	return out;
}

void* JsWasmBuiltins::wrapUtf16String(const std::u16string& s)
{
	const std::string utf8 = utf16ToUtf8(s);
	JSValue str = JS_NewStringLen(cx_, utf8.data(), utf8.size());
	void* handle = bridge_.wrapValue(str);
	JS_FreeValue(cx_, str);
	return handle;
}

// ─── wasm:js-string ──────────────────────────────────────────────────────────

void* JsWasmBuiltins::stringCast(void* ref)
{
	if (ref == nullptr) {
		WASM::trap(WASM::TrapKind::NullReference, "wasm:js-string.cast: null reference");
	}
	JSValue val = bridge_.unwrapValue(ref);
	const bool isStr = JS_IsString(val);
	JS_FreeValue(cx_, val);
	if (!isStr) {
		WASM::trap(WASM::TrapKind::CastFailure, "wasm:js-string.cast: not a JS string");
	}
	return ref;
}

std::int32_t JsWasmBuiltins::stringTest(const void* ref) const noexcept
{
	if (ref == nullptr) {
		return 0;
	}
	JSValue val = bridge_.unwrapValue(ref);
	const std::int32_t isStr = JS_IsString(val) ? 1 : 0;
	JS_FreeValue(cx_, val);
	return isStr;
}

void* JsWasmBuiltins::stringFromCharCodeArray(std::span<const std::uint16_t> codes)
{
	std::u16string s;
	s.reserve(codes.size());
	for (std::uint16_t c : codes) {
		s.push_back(static_cast<char16_t>(c));
	}
	return wrapUtf16String(s);
}

std::uint32_t JsWasmBuiltins::stringIntoCharCodeArray(const void* ref, std::span<std::uint16_t> dst)
{
	const std::u16string s = requireUtf16String(ref, "wasm:js-string.intoCharCodeArray");
	if (s.size() > dst.size()) {
		WASM::trap(WASM::TrapKind::OutOfBoundsArrayAccess,
				   "wasm:js-string.intoCharCodeArray: destination array too small");
	}
	for (std::size_t i = 0; i < s.size(); ++i) {
		dst[i] = static_cast<std::uint16_t>(s[i]);
	}
	return static_cast<std::uint32_t>(s.size());
}

void* JsWasmBuiltins::stringFromCharCode(std::uint32_t code)
{
	std::u16string s(1u, static_cast<char16_t>(code & 0xFFFFu));
	return wrapUtf16String(s);
}

void* JsWasmBuiltins::stringFromCodePoint(std::uint32_t codePoint)
{
	if (codePoint > 0x10FFFFu) {
		WASM::trap(WASM::TrapKind::InvalidString, "wasm:js-string.fromCodePoint: out of Unicode range");
	}
	std::u16string s;
	if (codePoint <= 0xFFFFu) {
		s.push_back(static_cast<char16_t>(codePoint));
	} else {
		const std::uint32_t cp = codePoint - 0x10000u;
		s.push_back(static_cast<char16_t>(0xD800u + (cp >> 10)));
		s.push_back(static_cast<char16_t>(0xDC00u + (cp & 0x3FFu)));
	}
	return wrapUtf16String(s);
}

std::uint32_t JsWasmBuiltins::stringCharCodeAt(const void* ref, std::uint32_t index)
{
	const std::u16string s = requireUtf16String(ref, "wasm:js-string.charCodeAt");
	if (index >= s.size()) {
		WASM::trap(WASM::TrapKind::OutOfBoundsArrayAccess,
				   "wasm:js-string.charCodeAt: index out of bounds");
	}
	return static_cast<std::uint32_t>(s[index]);
}

std::uint32_t JsWasmBuiltins::stringCodePointAt(const void* ref, std::uint32_t index)
{
	const std::u16string s = requireUtf16String(ref, "wasm:js-string.codePointAt");
	if (index >= s.size()) {
		WASM::trap(WASM::TrapKind::OutOfBoundsArrayAccess,
				   "wasm:js-string.codePointAt: index out of bounds");
	}
	const std::uint32_t hi = s[index];
	if (hi >= 0xD800u && hi <= 0xDBFFu && static_cast<std::size_t>(index) + 1 < s.size()) {
		const std::uint32_t lo = s[index + 1];
		if (lo >= 0xDC00u && lo <= 0xDFFFu) {
			return 0x10000u + (((hi - 0xD800u) << 10) | (lo - 0xDC00u));
		}
	}
	return hi;
}

std::uint32_t JsWasmBuiltins::stringLength(const void* ref)
{
	return static_cast<std::uint32_t>(requireUtf16String(ref, "wasm:js-string.length").size());
}

void* JsWasmBuiltins::stringConcat(const void* lhs, const void* rhs)
{
	std::u16string a = requireUtf16String(lhs, "wasm:js-string.concat");
	const std::u16string b = requireUtf16String(rhs, "wasm:js-string.concat");
	a.append(b);
	return wrapUtf16String(a);
}

void* JsWasmBuiltins::stringSubstring(const void* ref, std::uint32_t start, std::uint32_t end)
{
	const std::u16string s = requireUtf16String(ref, "wasm:js-string.substring");
	const std::size_t len = s.size();
	if (start >= end || start >= len) {
		return wrapUtf16String(std::u16string{});
	}
	const std::size_t clampedEnd = std::min<std::size_t>(end, len);
	return wrapUtf16String(s.substr(start, clampedEnd - start));
}

std::int32_t JsWasmBuiltins::stringEquals(const void* lhs, const void* rhs)
{
	if (lhs == nullptr && rhs == nullptr) {
		return 1;
	}
	if (lhs == nullptr) {
		(void)requireUtf16String(rhs, "wasm:js-string.equals");
		return 0;
	}
	if (rhs == nullptr) {
		(void)requireUtf16String(lhs, "wasm:js-string.equals");
		return 0;
	}
	const std::u16string a = requireUtf16String(lhs, "wasm:js-string.equals");
	const std::u16string b = requireUtf16String(rhs, "wasm:js-string.equals");
	return a == b ? 1 : 0;
}

std::int32_t JsWasmBuiltins::stringCompare(const void* lhs, const void* rhs)
{
	const std::u16string a = requireUtf16String(lhs, "wasm:js-string.compare");
	const std::u16string b = requireUtf16String(rhs, "wasm:js-string.compare");
	const int cmp = a.compare(b);
	return cmp < 0 ? -1 : (cmp > 0 ? 1 : 0);
}

void JsWasmBuiltins::registerJsStringImports(WASM::RegistryImportResolver& resolver)
{
	auto& mod = resolver.moduleRegistry("wasm:js-string");
	mod.registerFunction("test", WASM::nativeImport<&impJsStringTest>());
	mod.registerFunction("cast", WASM::nativeImport<&impJsStringCast>());
	mod.registerFunction("fromCharCode", WASM::nativeImport<&impJsStringFromCharCode>());
	mod.registerFunction("fromCodePoint", WASM::nativeImport<&impJsStringFromCodePoint>());
	mod.registerFunction("charCodeAt", WASM::nativeImport<&impJsStringCharCodeAt>());
	mod.registerFunction("codePointAt", WASM::nativeImport<&impJsStringCodePointAt>());
	mod.registerFunction("length", WASM::nativeImport<&impJsStringLength>());
	mod.registerFunction("concat", WASM::nativeImport<&impJsStringConcat>());
	mod.registerFunction("substring", WASM::nativeImport<&impJsStringSubstring>());
	mod.registerFunction("equals", WASM::nativeImport<&impJsStringEquals>());
	mod.registerFunction("compare", WASM::nativeImport<&impJsStringCompare>());
}

// ─── wasm:text-encoder / wasm:text-decoder ───────────────────────────────────

std::vector<std::uint8_t> JsWasmBuiltins::encodeUtf8(const void* stringRef)
{
	const std::u16string s = requireUtf16String(stringRef, "wasm:text-encoder.encodeUtf8");
	const std::string utf8 = utf16ToUtf8(s);
	return std::vector<std::uint8_t>(
		reinterpret_cast<const std::uint8_t*>(utf8.data()),
		reinterpret_cast<const std::uint8_t*>(utf8.data()) + utf8.size());
}

void* JsWasmBuiltins::decodeUtf8(std::span<const std::uint8_t> bytes, bool fatal)
{
	std::u16string decoded;
	if (!utf8ToUtf16(bytes, fatal, decoded)) {
		WASM::trap(WASM::TrapKind::InvalidString, "wasm:text-decoder.decodeUtf8: invalid UTF-8 sequence");
	}
	return wrapUtf16String(decoded);
}

void JsWasmBuiltins::registerTextCodecImports(WASM::RegistryImportResolver& resolver)
{
	resolver.moduleRegistry("wasm:text-encoder")
		.registerFunction("measureStringAsUTF8", WASM::nativeImport<&impTextEncoderLength>());
	resolver.moduleRegistry("wasm:text-decoder")
		.registerFunction("decodeStringFromUTF8Array", WASM::nativeImport<&impTextDecoderDecode>());
}

// ─── Custom Descriptors (wasm:js-prototypes.configureAll) ────────────────────

JSValue JsWasmBuiltins::prototypeForStruct(const WASM::ModuleInstance& instance,
										   const void* structRef) const
{
	void* protoRef = instance.descriptorPrototype(structRef);
	if (protoRef == nullptr) {
		return JS_NULL;
	}
	return bridge_.unwrapValue(protoRef);
}

std::size_t JsWasmBuiltins::configureAllPrototypes(JSContext* cx,
												   const WASM::ModuleInstance& instance,
												   std::span<const void* const> structRefs,
												   std::span<const JSValueConst> prototypes) const
{
	std::size_t configured = 0;
	for (std::size_t i = 0; i < structRefs.size(); ++i) {
		const void* ref = structRefs[i];
		if (ref == nullptr) {
			continue;
		}
		JSValue targetObj = bridge_.unwrapValue(ref);
		if (!JS_IsObject(targetObj)) {
			JS_FreeValue(cx, targetObj);
			continue;
		}

		JSValue proto = prototypeForStruct(instance, ref);
		if (JS_IsNull(proto) && i < prototypes.size() && JS_IsObject(prototypes[i])) {
			proto = JS_DupValue(cx, prototypes[i]);
		}
		if (JS_IsObject(proto)) {
			if (JS_SetPrototype(cx, targetObj, proto) >= 0) {
				++configured;
			}
		}
		JS_FreeValue(cx, proto);
		JS_FreeValue(cx, targetObj);
	}
	return configured;
}

// ─── JS Types Reflection ─────────────────────────────────────────────────────

JSValue JsWasmBuiltins::buildImportDescriptorsJs(JSContext* cx, const WASM::Module& module)
{
	const auto imports = module.importDescriptors();
	JSValue arr = JS_NewArray(cx);
	for (std::size_t i = 0; i < imports.size(); ++i) {
		JSValue item = JS_NewObjectProto(cx, JS_NULL);
		JS_SetPropertyStr(cx, item, "module", JS_NewString(cx, imports[i].moduleName.c_str()));
		JS_SetPropertyStr(cx, item, "name", JS_NewString(cx, imports[i].fieldName.c_str()));
		attachTypeDescriptorInfo(cx, item, imports[i].type, module);
		JS_SetPropertyUint32(cx, arr, static_cast<std::uint32_t>(i), item);
	}
	return arr;
}

JSValue JsWasmBuiltins::buildExportDescriptorsJs(JSContext* cx, const WASM::Module& module)
{
	const auto exports = module.exportDescriptors();
	JSValue arr = JS_NewArray(cx);
	for (std::size_t i = 0; i < exports.size(); ++i) {
		JSValue item = JS_NewObjectProto(cx, JS_NULL);
		JS_SetPropertyStr(cx, item, "name", JS_NewString(cx, exports[i].name.c_str()));
		attachTypeDescriptorInfo(cx, item, exports[i].type, module);
		JS_SetPropertyUint32(cx, arr, static_cast<std::uint32_t>(i), item);
	}
	return arr;
}

} // namespace Mh::Scripting::Wasm
