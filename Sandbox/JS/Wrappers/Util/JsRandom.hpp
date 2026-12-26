#ifndef JSRANDOM_H
#define JSRANDOM_H
#include <Scripting/QuickJS/Compat/JsCompat.hpp>
#include <random>

namespace JS {
bool CreateRandomIzerClass(JSContext* cx, const JS::HandleObject &global);
}

#endif // JSRANDOM_H
