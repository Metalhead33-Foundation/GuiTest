#ifndef MH_SCRIPTING_QUICKJS_JSEXCEPTION_HPP
#define MH_SCRIPTING_QUICKJS_JSEXCEPTION_HPP
#include <exception>
#include <string>
#include <Scripting/ScriptingLib.hpp>
#include <Scripting/QuickJS/Compat/JsCompat.hpp>

namespace JS {
class MH_SCRIPTING_API Exception : public std::exception
{
private:
	std::string err_str;
public:
	explicit Exception(JSContext* cx);
	Exception(JSContext* cx, JS::HandleValue error);
	const char* what() const noexcept override;
};

}

#endif // MH_SCRIPTING_QUICKJS_JSEXCEPTION_HPP
