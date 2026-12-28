#ifndef MH_SCRIPTING_WASM_JSBUILTINS_HPP
#define MH_SCRIPTING_WASM_JSBUILTINS_HPP
/**
 * @file WasmJsBuiltins.hpp
 * @brief Seam 3: JS-embedding builtins (`JS-BigInt`, `wasm:js-string`, `wasm:text-encoder`/
 *        `wasm:text-decoder`, `wasm:js-prototypes.configureAll`, and JS Types reflection).
 */
#include <quickjs.h>
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/Wasm/WasmQuickJsBridge.hpp>
#include <WasmBase/WasmModule.hpp>
#include <WasmBase/WasmModuleInstance.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Mh::Scripting::Wasm {

/**
 * @brief Implements the JS-embedding WebAssembly proposals for a `(JSContext*, QuickJsHostBridge&)` pair.
 *
 * Covers:
 * - `JS-BigInt` bidirectional signed/unsigned 64-bit conversions;
 * - `wasm:js-string` operations matching spec null/type trap behavior;
 * - `wasm:text-encoder` / `wasm:text-decoder` UTF-8 codecs (lossy replacement or strict mode);
 * - `wasm:js-prototypes.configureAll` backed by `ModuleInstance::descriptorPrototype`;
 * - JS Types reflection arrays built from `Module::importDescriptors()` / `exportDescriptors()`.
 */
class MH_SCRIPTING_QUICKJS_API JsWasmBuiltins {
public:
	/**
	 * @brief Creates a builtins instance bound to @p cx and @p bridge (both must outlive this object).
	 * @param cx Owning QuickJS context.
	 * @param bridge Host reference bridge owning wrapped `externref` JS strings/objects.
	 */
	JsWasmBuiltins(JSContext* cx, QuickJsHostBridge& bridge) noexcept;

	JsWasmBuiltins(const JsWasmBuiltins&) = delete;
	JsWasmBuiltins& operator=(const JsWasmBuiltins&) = delete;

	// ─── JS-BigInt ───────────────────────────────────────────────────────────

	/** @brief Converts a signed 64-bit integer to a QuickJS `BigInt`. */
	static JSValue int64ToBigInt(JSContext* cx, std::int64_t value);
	/** @brief Converts an unsigned 64-bit integer to a QuickJS `BigInt`. */
	static JSValue uint64ToBigInt(JSContext* cx, std::uint64_t value);
	/** @brief Converts a QuickJS `BigInt` or safe integer to `int64_t`. */
	static bool jsToInt64(JSContext* cx, JSValueConst value, std::int64_t& out);
	/** @brief Converts a QuickJS `BigInt` or non-negative safe integer to `uint64_t`. */
	static bool jsToUint64(JSContext* cx, JSValueConst value, std::uint64_t& out);

	// ─── wasm:js-string ──────────────────────────────────────────────────────

	/** @brief `wasm:js-string.cast`: returns @p ref if it is a JS string; traps otherwise. */
	void* stringCast(void* ref);
	/** @brief `wasm:js-string.test`: returns 1 for a JS string, 0 for null or non-string. */
	std::int32_t stringTest(const void* ref) const noexcept;
	/** @brief `wasm:js-string.fromCharCodeArray`: builds a JS string from UTF-16 code units. */
	void* stringFromCharCodeArray(std::span<const std::uint16_t> codes);
	/** @brief `wasm:js-string.intoCharCodeArray`: writes UTF-16 code units into @p dst; returns count written. */
	std::uint32_t stringIntoCharCodeArray(const void* ref, std::span<std::uint16_t> dst);
	/** @brief `wasm:js-string.fromCharCode`: creates a 1-unit string from a UTF-16 code unit. */
	void* stringFromCharCode(std::uint32_t code);
	/** @brief `wasm:js-string.fromCodePoint`: creates a string from a Unicode scalar code point. */
	void* stringFromCodePoint(std::uint32_t codePoint);
	/** @brief `wasm:js-string.charCodeAt`: returns UTF-16 code unit at @p index; traps on invalid ref/index. */
	std::uint32_t stringCharCodeAt(const void* ref, std::uint32_t index);
	/** @brief `wasm:js-string.codePointAt`: returns Unicode code point at @p index; traps on invalid ref/index. */
	std::uint32_t stringCodePointAt(const void* ref, std::uint32_t index);
	/** @brief `wasm:js-string.length`: returns UTF-16 code-unit length; traps on null/non-string. */
	std::uint32_t stringLength(const void* ref);
	/** @brief `wasm:js-string.concat`: concatenates two strings; traps if either is null/non-string. */
	void* stringConcat(const void* lhs, const void* rhs);
	/** @brief `wasm:js-string.substring`: slices `[start, end)` UTF-16 units; traps on null/non-string. */
	void* stringSubstring(const void* ref, std::uint32_t start, std::uint32_t end);
	/** @brief `wasm:js-string.equals`: accepts null (`null == null` true, `null == str` false); traps on non-null non-string. */
	std::int32_t stringEquals(const void* lhs, const void* rhs);
	/** @brief `wasm:js-string.compare`: lexicographical UTF-16 comparison (-1/0/1); traps on null/non-string. */
	std::int32_t stringCompare(const void* lhs, const void* rhs);

	/**
	 * @brief Registers `wasm:js-string` imports into @p resolver via `WASM::nativeImport`.
	 *
	 * The active `JsWasmBuiltins*` must be installed via @ref setActiveBuiltins() (or stored as
	 * `VMContext::hostData`) when the guest invokes an import.
	 */
	static void registerJsStringImports(WASM::RegistryImportResolver& resolver);

	// ─── wasm:text-encoder / wasm:text-decoder ───────────────────────────────

	/** @brief Encodes a JS string handle into UTF-8 bytes; traps on null/non-string. */
	std::vector<std::uint8_t> encodeUtf8(const void* stringRef);
	/** @brief Decodes UTF-8 bytes into a wrapped JS string handle (`fatal` traps on invalid UTF-8). */
	void* decodeUtf8(std::span<const std::uint8_t> bytes, bool fatal = false);
	/** @brief Registers `wasm:text-encoder` / `wasm:text-decoder` imports into @p resolver. */
	static void registerTextCodecImports(WASM::RegistryImportResolver& resolver);

	// ─── Custom Descriptors (wasm:js-prototypes.configureAll) ────────────────

	/**
	 * @brief Configures JS prototype chains for each struct in @p structRefs using
	 *        `instance.descriptorPrototype(ref)` (falling back to @p prototypes[i]).
	 * @return Number of prototypes successfully applied.
	 */
	std::size_t configureAllPrototypes(JSContext* cx,
									   const WASM::ModuleInstance& instance,
									   std::span<const void* const> structRefs,
									   std::span<const JSValueConst> prototypes) const;

	/**
	 * @brief Resolves the unwrapped JS prototype stored on @p structRef's custom descriptor.
	 * @return Owned `JSValue` (caller frees), or `JS_NULL` when absent.
	 */
	JSValue prototypeForStruct(const WASM::ModuleInstance& instance,
							   const void* structRef) const;

	// ─── JS Types Reflection ─────────────────────────────────────────────────

	/** @brief Projects `module.importDescriptors()` into a QuickJS Array of reflection objects. */
	static JSValue buildImportDescriptorsJs(JSContext* cx, const WASM::Module& module);

	/** @brief Projects `module.exportDescriptors()` into a QuickJS Array of reflection objects. */
	static JSValue buildExportDescriptorsJs(JSContext* cx, const WASM::Module& module);

	/** @brief Installs the active thread-local `JsWasmBuiltins` pointer used by native imports. */
	static void setActiveBuiltins(JsWasmBuiltins* builtins) noexcept;
	/** @brief Returns the active thread-local `JsWasmBuiltins` pointer (or nullptr). */
	static JsWasmBuiltins* activeBuiltins() noexcept;

private:
	std::u16string requireUtf16String(const void* ref, const char* opName) const;
	void* wrapUtf16String(const std::u16string& s);

	JSContext* cx_ = nullptr;
	QuickJsHostBridge& bridge_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_JSBUILTINS_HPP
