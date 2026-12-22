#ifndef JSEXCEPTION_MH33_HPP
#define JSEXCEPTION_MH33_HPP
#include <exception>
#include <string>
#include <JS/JsCompat.hpp>

namespace JS {
class Exception : public std::exception
{
private:
	std::string err_str;
public:
	explicit Exception(JSContext* cx);
	Exception(JSContext* cx, JS::HandleValue error);
	const char* what() const noexcept override;
};

}

#endif // JSEXCEPTION_MH33_HPP
