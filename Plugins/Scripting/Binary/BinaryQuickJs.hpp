#ifndef MH_SCRIPTING_BINARY_BINARYQUICKJS_HPP
#define MH_SCRIPTING_BINARY_BINARYQUICKJS_HPP
/**
 * @file BinaryQuickJs.hpp
 * @brief Exposes endian-aware `Binary.Buffer`, batch helpers, and `Binary.Schema` to QuickJS.
 */
#include <quickjs.h>
#include <Scripting/ScriptingLib.hpp>

namespace Mh::Scripting::Binary {

/**
 * @brief Registers the `Binary` native ES module on @p moduleObj.
 * @param cx Active QuickJS context.
 * @param moduleObj Exports object populated with `Endian`, `Buffer`, and `Schema`.
 */
MH_SCRIPTING_QUICKJS_API void registerBinaryQuickJsModule(JSContext* cx, JSValueConst moduleObj);

} // namespace Mh::Scripting::Binary

#endif // MH_SCRIPTING_BINARY_BINARYQUICKJS_HPP
