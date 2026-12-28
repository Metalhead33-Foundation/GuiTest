#ifndef MH_SCRIPTING_QUICKJS_JSEXCEPTION_HPP
#define MH_SCRIPTING_QUICKJS_JSEXCEPTION_HPP
#include <quickjs.h>
#include <Scripting/ScriptingLib.hpp>
#include <exception>
#include <string>

namespace JS {

/**
 * @brief C++ exception carrier for QuickJS pending errors or explicit JS error values.
 */
class MH_SCRIPTING_QUICKJS_API Exception : public std::exception
{
private:
	std::string err_str;

public:
	/**
	 * @brief Captures and clears the pending exception from @p cx.
	 * @param cx Active QuickJS context.
	 */
	explicit Exception(JSContext* cx);

	/**
	 * @brief Formats an explicit QuickJS error value without clearing context state.
	 * @param cx Active QuickJS context.
	 * @param error Borrowed QuickJS error value.
	 */
	Exception(JSContext* cx, JSValueConst error);

	/**
	 * @brief Returns the formatted error message and stack trace (when present).
	 * @return Null-terminated UTF-8 string.
	 */
	const char* what() const noexcept override;
};

} // namespace JS

#endif // MH_SCRIPTING_QUICKJS_JSEXCEPTION_HPP
