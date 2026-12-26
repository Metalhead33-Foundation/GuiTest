#ifndef JSRANDOM_HPP
#define JSRANDOM_HPP
/**
 * @file JsRandom.hpp
 * @brief Direct-QuickJS bindings for standard C++ `<random>` engines (zero `JsCompat`).
 */
#include <quickjs.h>

namespace JS {

/**
 * @brief Registers the standard C++ PRNG engine classes onto @p targetObj.
 * @param cx Active QuickJS context.
 * @param targetObj Module exports object for `"random"`.
 * @return True on success.
 */
bool RegisterRandomModule(JSContext* cx, JSValueConst targetObj);

} // namespace JS

#endif // JSRANDOM_HPP
