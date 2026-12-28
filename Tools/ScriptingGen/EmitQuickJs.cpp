#include "EmitQuickJs.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_map>

namespace Mh::ScriptingGen {

namespace {

std::string sanitizeIdent(std::string_view name)
{
	std::string out;
	out.reserve(name.size());
	for (char c : name) {
		if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
			out.push_back(c);
		} else {
			out.push_back('_');
		}
	}
	if (!out.empty() && std::isdigit(static_cast<unsigned char>(out.front()))) {
		out.insert(out.begin(), '_');
	}
	return out;
}

std::string upperIdent(std::string_view name)
{
	std::string out = sanitizeIdent(name);
	for (char& c : out) {
		c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	}
	return out;
}

std::string ensureGlobalCpp(const std::string& symbol)
{
	if (symbol.empty() || symbol.starts_with("::")) {
		return symbol;
	}
	return "::" + symbol;
}

std::string qualifyCpp(const ModuleDescriptor& desc, const std::string& symbol)
{
	if (symbol.find("::") != std::string::npos || desc.cppNamespace.empty()) {
		return ensureGlobalCpp(symbol);
	}
	return ensureGlobalCpp(desc.cppNamespace + "::" + symbol);
}

std::string qualifyEnumerator(const std::string& cppType, const std::string& enumerator)
{
	if (enumerator.find("::") != std::string::npos) {
		return ensureGlobalCpp(enumerator);
	}
	return ensureGlobalCpp(cppType + "::" + enumerator);
}

std::string cppEscapeString(std::string_view s)
{
	std::string out;
	out.reserve(s.size() + 2);
	out.push_back('"');
	for (char c : s) {
		switch (c) {
		case '\\': out += "\\\\"; break;
		case '"': out += "\\\""; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default: out.push_back(c); break;
		}
	}
	out.push_back('"');
	return out;
}

std::string cppTypeFor(const TypeRef& type, const ModuleDescriptor& desc)
{
	auto lookupNamed = [&](const std::string& refName) -> std::string {
		for (const auto& e : desc.enums) if (e.name == refName) return ensureGlobalCpp(e.cppType);
		for (const auto& f : desc.flags) if (f.name == refName) return ensureGlobalCpp(f.cppType);
		for (const auto& v : desc.values) if (v.name == refName) return ensureGlobalCpp(v.cppType);
		for (const auto& o : desc.objects) if (o.name == refName) return ensureGlobalCpp(o.cppType);
		for (const auto& d : desc.delegates) if (d.name == refName) return ensureGlobalCpp(d.cppInterface);
		return qualifyCpp(desc, refName);
	};

	switch (type.kind) {
	case TypeKind::Void: return "void";
	case TypeKind::Bool: return "bool";
	case TypeKind::I8: return "std::int8_t";
	case TypeKind::I16: return "std::int16_t";
	case TypeKind::I32: return "std::int32_t";
	case TypeKind::I64: return "std::int64_t";
	case TypeKind::U8: return "std::uint8_t";
	case TypeKind::U16: return "std::uint16_t";
	case TypeKind::U32: return "std::uint32_t";
	case TypeKind::U64: return "std::uint64_t";
	case TypeKind::F32: return "float";
	case TypeKind::F64: return "double";
	case TypeKind::String: return "std::string";
	case TypeKind::Bytes: return "std::vector<std::byte>";
	case TypeKind::Vec2: return "glm::vec2";
	case TypeKind::Vec3: return "glm::vec3";
	case TypeKind::Vec4: return "glm::vec4";
	case TypeKind::IVec2: return "glm::ivec2";
	case TypeKind::UVec2: return "glm::uvec2";
	case TypeKind::Quat: return "glm::quat";
	case TypeKind::Mat4: return "glm::mat4";
	case TypeKind::Optional: return "std::optional<" + cppTypeFor(type.args.at(0), desc) + ">";
	case TypeKind::Array: return "std::array<" + cppTypeFor(type.args.at(0), desc) + ", " + std::to_string(type.arraySize) + ">";
	case TypeKind::Vector: return "std::vector<" + cppTypeFor(type.args.at(0), desc) + ">";
	case TypeKind::Set: return "std::set<" + cppTypeFor(type.args.at(0), desc) + ">";
	case TypeKind::Map: return "std::map<" + cppTypeFor(type.args.at(0), desc) + ", " + cppTypeFor(type.args.at(1), desc) + ">";
	case TypeKind::Promise: return cppTypeFor(type.args.at(0), desc);
	case TypeKind::Enum:
	case TypeKind::Flags:
	case TypeKind::Value:
		return lookupNamed(type.refName);
	case TypeKind::Object:
		return lookupNamed(type.refName) + "*";
	case TypeKind::Delegate:
		return "std::shared_ptr<" + lookupNamed(type.refName) + ">";
	}
	return "void";
}

std::string cppDefaultLiteral(const DefaultValue& d, const TypeRef& type, const ModuleDescriptor& desc)
{
	if (!d.present()) {
		return cppTypeFor(type, desc) + "{}";
	}
	if (type.kind == TypeKind::Optional) {
		if (d.kind == DefaultValue::Kind::Null) return "std::nullopt";
		return cppDefaultLiteral(d, type.args.at(0), desc);
	}
	if (type.kind == TypeKind::Enum && d.kind == DefaultValue::Kind::String) {
		for (const auto& e : desc.enums) {
			if (e.name == type.refName) {
				for (const auto& ev : e.values) {
					if (ev.name == d.strVal) {
						return qualifyEnumerator(e.cppType, ev.cppEnumerator);
					}
				}
			}
		}
	}
	switch (d.kind) {
	case DefaultValue::Kind::Null: return "nullptr";
	case DefaultValue::Kind::Bool: return d.boolVal ? "true" : "false";
	case DefaultValue::Kind::Int: return std::to_string(d.intVal);
	case DefaultValue::Kind::Float: {
		std::ostringstream oss;
		oss << d.floatVal;
		std::string s = oss.str();
		if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos) {
			s += ".0";
		}
		if (type.kind == TypeKind::F32) s += "f";
		return s;
	}
	case DefaultValue::Kind::String: return "std::string(" + cppEscapeString(d.strVal) + ")";
	case DefaultValue::Kind::None: break;
	}
	return cppTypeFor(type, desc) + "{}";
}

std::string holderOwnershipToken(OwnershipMode mode)
{
	switch (mode) {
	case OwnershipMode::Unique: return "Mh::Scripting::Qjs::NativeOwnership::Unique";
	case OwnershipMode::Shared: return "Mh::Scripting::Qjs::NativeOwnership::Shared";
	case OwnershipMode::Borrowed: return "Mh::Scripting::Qjs::NativeOwnership::Borrowed";
	}
	return "Mh::Scripting::Qjs::NativeOwnership::Shared";
}

std::string lockPolicyType(const std::string& objLock, const std::string& memberLock)
{
	if (!memberLock.empty()) return memberLock;
	if (!objLock.empty()) return objLock;
	return "Mh::Scripting::NoLockPolicy";
}

std::size_t countRequiredParams(const std::vector<ParamDecl>& params)
{
	std::size_t req = 0;
	for (const auto& p : params) {
		if (!p.defaultValue.present()) ++req;
	}
	return req;
}

std::string buildDefaultsTupleExpr(const std::vector<ParamDecl>& params, const ModuleDescriptor& desc)
{
	std::ostringstream oss;
	oss << "std::make_tuple(";
	bool first = true;
	for (const auto& p : params) {
		if (!p.defaultValue.present()) continue;
		if (!first) oss << ", ";
		first = false;
		oss << "static_cast<" << cppTypeFor(p.type, desc) << ">("
			<< cppDefaultLiteral(p.defaultValue, p.type, desc) << ")";
	}
	oss << ")";
	return oss.str();
}

} // namespace

std::string emitQuickJsHeader(const ModuleDescriptor& desc)
{
	const std::string modIdent = sanitizeIdent(desc.module);
	const std::string guard = "MH_SCRIPTING_GENERATED_" + upperIdent(desc.module) + "_QUICKJS_HPP";

	std::ostringstream out;
	out << "// Generated by ScriptingGen from mh.scripting/1 module '" << desc.module << "'.\n";
	out << "// Do not edit by hand; regenerate from the source descriptor JSON.\n";
	out << "#ifndef " << guard << "\n";
	out << "#define " << guard << "\n\n";
	out << "#include <quickjs.h>\n";
	out << "#include <Scripting/QuickJS/JsBindingRuntime.hpp>\n";
	for (const auto& header : desc.headers) {
		out << "#include \"" << header << "\"\n";
	}
	out << "\n";

	for (const auto& e : desc.enums) {
		const std::string eIdent = sanitizeIdent(e.name);
		const std::string eCpp = ensureGlobalCpp(e.cppType);
		out << "namespace Mh::Scripting::Generated::" << modIdent << " {\n";
		out << "const Mh::Scripting::EnumDescriptor<" << eCpp << ">& " << eIdent << "Descriptor() noexcept;\n";
		out << "} // namespace Mh::Scripting::Generated::" << modIdent << "\n\n";
		out << "template <>\n";
		out << "struct Mh::Scripting::EnumTraits<" << eCpp << "> {\n";
		out << "\tstatic constexpr bool enabled = true;\n";
		out << "\tstatic const EnumDescriptor<" << eCpp << ">& descriptor() noexcept {\n";
		out << "\t\treturn Mh::Scripting::Generated::" << modIdent << "::" << eIdent << "Descriptor();\n";
		out << "\t}\n";
		out << "};\n\n";
	}

	for (const auto& f : desc.flags) {
		const std::string fIdent = sanitizeIdent(f.name);
		const std::string fCpp = ensureGlobalCpp(f.cppType);
		out << "namespace Mh::Scripting::Generated::" << modIdent << " {\n";
		out << "const Mh::Scripting::FlagsDescriptor<" << fCpp << ">& " << fIdent << "Descriptor() noexcept;\n";
		out << "} // namespace Mh::Scripting::Generated::" << modIdent << "\n\n";
		out << "template <>\n";
		out << "struct Mh::Scripting::FlagsTraits<" << fCpp << "> {\n";
		out << "\tstatic constexpr bool enabled = true;\n";
		out << "\tstatic const FlagsDescriptor<" << fCpp << ">& descriptor() noexcept {\n";
		out << "\t\treturn Mh::Scripting::Generated::" << modIdent << "::" << fIdent << "Descriptor();\n";
		out << "\t}\n";
		out << "};\n\n";
	}

	for (const auto& v : desc.values) {
		const std::string vCpp = ensureGlobalCpp(v.cppType);
		out << "template <>\n";
		out << "struct Mh::Scripting::Qjs::QjsValueCodec<" << vCpp << "> {\n";
		out << "\tstatic JSValue toJs(JSContext* cx, const " << vCpp << "& value) {\n";
		out << "\t\tJSValue obj = JS_NewObjectProto(cx, JS_NULL);\n";
		out << "\t\tif (JS_IsException(obj)) return JS_EXCEPTION;\n";
		for (const auto& f : v.fields) {
			out << "\t\t{\n";
			out << "\t\t\tJSValue fv = QjsValueCodec<" << cppTypeFor(f.type, desc) << ">::toJs(cx, value." << f.cppName << ");\n";
			out << "\t\t\tif (JS_IsException(fv) || JS_SetPropertyStr(cx, obj, " << cppEscapeString(f.name) << ", fv) < 0) {\n";
			out << "\t\t\t\tJS_FreeValue(cx, obj);\n";
			out << "\t\t\t\treturn JS_EXCEPTION;\n";
			out << "\t\t\t}\n";
			out << "\t\t}\n";
		}
		out << "\t\treturn obj;\n";
		out << "\t}\n";
		out << "\tstatic " << vCpp << " fromJs(JSContext* cx, JSValueConst value) {\n";
		out << "\t\tQjsOptionsReader reader(cx, value);\n";
		out << "\t\t" << vCpp << " out{};\n";
		for (const auto& f : v.fields) {
			const std::string fieldType = cppTypeFor(f.type, desc);
			if (f.defaultValue.present()) {
				out << "\t\tout." << f.cppName << " = reader.get<" << fieldType << ">("
					<< cppEscapeString(f.name) << ", " << cppDefaultLiteral(f.defaultValue, f.type, desc) << ");\n";
			} else if (f.type.kind == TypeKind::Optional) {
				out << "\t\tout." << f.cppName << " = reader.get<" << fieldType << ">("
					<< cppEscapeString(f.name) << ", std::nullopt);\n";
			} else {
				out << "\t\tout." << f.cppName << " = reader.require<" << fieldType << ">("
					<< cppEscapeString(f.name) << ");\n";
			}
		}
		out << "\t\treturn out;\n";
		out << "\t}\n";
		out << "};\n\n";
	}

	out << "namespace Mh::Scripting::Generated::" << modIdent << " {\n\n";

	for (const auto& d : desc.delegates) {
		const std::string clsName = sanitizeIdent(d.name) + "QuickJsAdapter";
		out << "class " << clsName << " final : public " << ensureGlobalCpp(d.cppInterface) << " {\n";
		out << "public:\n";
		out << "\t" << clsName << "(JSContext* cx, JSValueConst target) : root_(cx, target) {}\n";
		out << "\tvoid release(JSRuntime* rt = nullptr) noexcept { root_.release(rt); }\n\n";
		for (const auto& m : d.methods) {
			const std::string retCpp = cppTypeFor(m.returnType, desc);
			out << "\t" << retCpp << " " << m.name << "(";
			for (std::size_t i = 0; i < m.params.size(); ++i) {
				if (i > 0) out << ", ";
				out << cppTypeFor(m.params[i].type, desc) << " " << sanitizeIdent(m.params[i].name);
			}
			out << ") override {\n";
			out << "\t\tif (!root_.alive()) {\n";
			if (m.returnType.kind == TypeKind::Void) {
				out << "\t\t\treturn;\n";
			} else {
				out << "\t\t\treturn " << cppDefaultLiteral(m.defaultReturn, m.returnType, desc) << ";\n";
			}
			out << "\t\t}\n";
			out << "\t\tJSContext* cx = root_.context();\n";
			out << "\t\tJSValue fn = JS_GetPropertyStr(cx, root_.value(), " << cppEscapeString(m.name) << ");\n";
			out << "\t\tif (JS_IsException(fn) || !JS_IsFunction(cx, fn)) {\n";
			out << "\t\t\tJS_FreeValue(cx, fn);\n";
			if (m.optional) {
				if (m.returnType.kind == TypeKind::Void) out << "\t\t\treturn;\n";
				else out << "\t\t\treturn " << cppDefaultLiteral(m.defaultReturn, m.returnType, desc) << ";\n";
			} else {
				out << "\t\t\tthrow std::runtime_error(\"Missing required delegate method '" << m.name << "'\");\n";
			}
			out << "\t\t}\n";
			if (m.params.empty()) {
				out << "\t\tJSValue res = JS_Call(cx, fn, root_.value(), 0, nullptr);\n";
			} else {
				out << "\t\tJSValue argv[" << m.params.size() << "];\n";
				for (std::size_t i = 0; i < m.params.size(); ++i) {
					out << "\t\targv[" << i << "] = Mh::Scripting::Qjs::QjsValueCodec<"
						<< cppTypeFor(m.params[i].type, desc) << ">::toJs(cx, "
						<< sanitizeIdent(m.params[i].name) << ");\n";
				}
				out << "\t\tJSValue res = JS_Call(cx, fn, root_.value(), " << m.params.size() << ", argv);\n";
				for (std::size_t i = 0; i < m.params.size(); ++i) {
					out << "\t\tJS_FreeValue(cx, argv[" << i << "]);\n";
				}
			}
			out << "\t\tJS_FreeValue(cx, fn);\n";
			out << "\t\tMh::Scripting::Qjs::throwIfException(cx, res);\n";
			if (m.returnType.kind == TypeKind::Void) {
				out << "\t\tJS_FreeValue(cx, res);\n";
			} else {
				out << "\t\ttry {\n";
				out << "\t\t\t" << retCpp << " out = Mh::Scripting::Qjs::QjsValueCodec<" << retCpp << ">::fromJs(cx, res);\n";
				out << "\t\t\tJS_FreeValue(cx, res);\n";
				out << "\t\t\treturn out;\n";
				out << "\t\t} catch (...) {\n";
				out << "\t\t\tJS_FreeValue(cx, res);\n";
				out << "\t\t\tthrow;\n";
				out << "\t\t}\n";
			}
			out << "\t}\n\n";
		}
		out << "private:\n";
		out << "\tMh::Scripting::Qjs::QjsCallbackRoot root_;\n";
		out << "};\n\n";
	}

	out << "bool register" << modIdent << "QuickJsModule(JSContext* cx, JSValueConst targetObj);\n\n";
	out << "} // namespace Mh::Scripting::Generated::" << modIdent << "\n\n";
	out << "#endif // " << guard << "\n";
	return out.str();
}

std::string emitQuickJsSource(const ModuleDescriptor& desc)
{
	const std::string modIdent = sanitizeIdent(desc.module);

	std::ostringstream out;
	out << "// Generated by ScriptingGen from mh.scripting/1 module '" << desc.module << "'.\n";
	out << "// Do not edit by hand; regenerate from the source descriptor JSON.\n";
	out << "#include \"" << modIdent << "QuickJs.hpp\"\n";
	out << "#include <array>\n";
	out << "#include <memory>\n";
	out << "#include <span>\n";
	out << "#include <tuple>\n\n";

	out << "namespace Mh::Scripting::Generated::" << modIdent << " {\n\n";

	for (const auto& e : desc.enums) {
		const std::string eIdent = sanitizeIdent(e.name);
		const std::string eCpp = ensureGlobalCpp(e.cppType);
		out << "const Mh::Scripting::EnumDescriptor<" << eCpp << ">& " << eIdent << "Descriptor() noexcept {\n";
		out << "\tstatic constexpr std::array<Mh::Scripting::EnumEntry<" << eCpp << ">, " << e.values.size() << "> kEntries{ {\n";
		for (const auto& v : e.values) {
			out << "\t\t{ " << cppEscapeString(v.name) << ", "
				<< qualifyEnumerator(e.cppType, v.cppEnumerator) << " },\n";
		}
		out << "\t} };\n";
		out << "\tstatic const Mh::Scripting::EnumDescriptor<" << eCpp << "> kDesc{\n";
		out << "\t\tstd::span<const Mh::Scripting::EnumEntry<" << eCpp << ">>(kEntries), "
			<< cppEscapeString(e.name) << "\n";
		out << "\t};\n";
		out << "\treturn kDesc;\n";
		out << "}\n\n";
	}

	for (const auto& f : desc.flags) {
		const std::string fIdent = sanitizeIdent(f.name);
		const std::string fCpp = ensureGlobalCpp(f.cppType);
		out << "const Mh::Scripting::FlagsDescriptor<" << fCpp << ">& " << fIdent << "Descriptor() noexcept {\n";
		out << "\tstatic constexpr std::array<Mh::Scripting::FlagEntry<" << fCpp << ">, " << f.bits.size() << "> kEntries{ {\n";
		for (const auto& b : f.bits) {
			out << "\t\t{ " << cppEscapeString(b.name) << ", "
				<< qualifyEnumerator(f.cppType, b.cppEnumerator) << " },\n";
		}
		out << "\t} };\n";
		out << "\tstatic const Mh::Scripting::FlagsDescriptor<" << fCpp << "> kDesc{\n";
		out << "\t\tstd::span<const Mh::Scripting::FlagEntry<" << fCpp << ">>(kEntries), "
			<< cppEscapeString(f.name) << "\n";
		out << "\t};\n";
		out << "\treturn kDesc;\n";
		out << "}\n\n";
	}

	out << "namespace {\n\n";

	for (const auto& o : desc.objects) {
		const std::string oIdent = sanitizeIdent(o.name);
		const std::string oCpp = ensureGlobalCpp(o.cppType);
		const std::string holderAlias = oIdent + "Holder";
		const std::string cidVar = "g_" + oIdent + "ClassId";

		out << "using " << holderAlias << " = Mh::Scripting::Qjs::NativeHolder<"
			<< oCpp << ", " << holderOwnershipToken(o.ownership) << ">;\n";
		out << "JSClassID " << cidVar << " = 0;\n\n";

		// Constructor (first declared constructor if any)
		out << "JSValue ctor_" << oIdent << "(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv) {\n";
		out << "\ttry {\n";
		if (o.constructors.empty()) {
			out << "\t\t(void)newTarget; (void)argc; (void)argv;\n";
			out << "\t\treturn JS_ThrowTypeError(cx, \"" << o.name << " cannot be constructed from script\");\n";
		} else {
			const auto& c = o.constructors.front();
			const std::size_t reqParams = countRequiredParams(c.params);
			if (reqParams > 0) {
				out << "\t\tif (argc < " << reqParams << ") {\n";
				out << "\t\t\treturn JS_ThrowTypeError(cx, \"" << o.name << ": expected at least " << reqParams << " argument(s)\");\n";
				out << "\t\t}\n";
			}
			for (std::size_t i = 0; i < c.params.size(); ++i) {
				const auto& p = c.params[i];
				const std::string pType = cppTypeFor(p.type, desc);
				const std::string pIdent = sanitizeIdent(p.name);
				if (p.defaultValue.present()) {
					out << "\t\t" << pType << " arg_" << pIdent << " = (argc > " << i
						<< " && !JS_IsUndefined(argv[" << i << "])) ? Mh::Scripting::Qjs::QjsValueCodec<"
						<< pType << ">::fromJs(cx, argv[" << i << "]) : "
						<< cppDefaultLiteral(p.defaultValue, p.type, desc) << ";\n";
				} else {
					out << "\t\t" << pType << " arg_" << pIdent << " = Mh::Scripting::Qjs::QjsValueCodec<"
						<< pType << ">::fromJs(cx, argv[" << i << "]);\n";
				}
			}
			std::ostringstream argList;
			for (std::size_t i = 0; i < c.params.size(); ++i) {
				if (i > 0) argList << ", ";
				argList << "arg_" << sanitizeIdent(c.params[i].name);
			}
			if (o.ownership == OwnershipMode::Shared) {
				out << "\t\tauto instance = std::make_shared<" << oCpp << ">(" << argList.str() << ");\n";
			} else if (o.ownership == OwnershipMode::Unique) {
				out << "\t\tauto instance = std::make_unique<" << oCpp << ">(" << argList.str() << ");\n";
			} else {
				out << "\t\t(void)newTarget;\n";
				out << "\t\treturn JS_ThrowTypeError(cx, \"" << o.name << " is borrowed and cannot be constructed from script\");\n";
				out << "\t} catch (...) {\n";
				out << "\t\treturn Mh::Scripting::Qjs::translateCurrentException(cx);\n";
				out << "\t}\n}\n\n";
				goto emit_members;
			}
			if (c.hasOptionsBag) {
				out << "\t\tMh::Scripting::Qjs::QjsOptionsReader opts(cx, argc > " << c.params.size()
					<< " ? argv[" << c.params.size() << "] : JS_UNDEFINED);\n";
				for (const auto& f : c.optionsFields) {
					const std::string fType = cppTypeFor(f.type, desc);
					const std::string optVar = "opt_" + sanitizeIdent(f.name);
					if (f.defaultValue.present()) {
						out << "\t\tauto " << optVar << " = opts.get<" << fType << ">("
							<< cppEscapeString(f.name) << ", "
							<< cppDefaultLiteral(f.defaultValue, f.type, desc) << ");\n";
					} else if (f.required) {
						out << "\t\tauto " << optVar << " = opts.require<" << fType << ">("
							<< cppEscapeString(f.name) << ");\n";
					} else {
						out << "\t\tauto " << optVar << " = opts.getOptional<" << fType << ">("
							<< cppEscapeString(f.name) << ");\n";
					}
					if (!f.cppSetter.empty()) {
						out << "\t\tinstance->" << f.cppSetter << "(" << optVar << ");\n";
					} else if (!f.cppField.empty()) {
						out << "\t\tinstance->" << f.cppField << " = " << optVar << ";\n";
					}
				}
			}
			if (!c.postInit.empty()) {
				out << "\t\tinstance->" << c.postInit << "();\n";
			}
			out << "\t\tJSValue proto = JS_GetPropertyStr(cx, newTarget, \"prototype\");\n";
			out << "\t\tif (JS_IsException(proto)) return JS_EXCEPTION;\n";
			out << "\t\tJSValue obj = JS_NewObjectProtoClass(cx, proto, " << cidVar << ");\n";
			out << "\t\tJS_FreeValue(cx, proto);\n";
			out << "\t\tif (JS_IsException(obj)) return JS_EXCEPTION;\n";
			out << "\t\tauto* holder = new " << holderAlias << "(cx, std::move(instance));\n";
			out << "\t\tJS_SetOpaque(obj, holder);\n";
			out << "\t\tMh::Scripting::Qjs::invokeQjsHookOnCreated<" << oCpp
				<< ">(cx, obj, *holder, argc, argv);\n";
			for (const auto& s : o.signals) {
				const std::string evName = s.jsEventName.empty() ? s.name : s.jsEventName;
				out << "\t\tJS_DefinePropertyValueStr(cx, obj, " << cppEscapeString(evName)
					<< ", JS_UNDEFINED, JS_PROP_ENUMERABLE | JS_PROP_WRITABLE);\n";
				if (s.dropArgs.empty()) {
					out << "\t\tMh::Scripting::Qjs::connectQjsSignal(cx, obj, "
						<< cppEscapeString(evName) << ", holder->raw()->" << s.cppMember << ", *holder);\n";
				} else {
					out << "\t\tMh::Scripting::Qjs::connectProjectedQjsSignal(cx, obj, "
						<< cppEscapeString(evName) << ", holder->raw()->" << s.cppMember << ", [](";
					std::size_t keptIndex = 0;
					std::string keptName;
					for (std::size_t i = 0; i < s.cppArgs.size(); ++i) {
						if (i > 0) out << ", ";
						const bool dropped = std::find(s.dropArgs.begin(), s.dropArgs.end(), i) != s.dropArgs.end();
						out << cppTypeFor(s.cppArgs[i], desc) << " a" << i;
						if (!dropped && keptIndex == 0) {
							keptName = "a" + std::to_string(i);
							++keptIndex;
						}
					}
					out << ") { return " << (keptName.empty() ? "nullptr" : keptName) << "; }, *holder);\n";
				}
			}
			out << "\t\treturn obj;\n";
		}
		out << "\t} catch (...) {\n";
		out << "\t\treturn Mh::Scripting::Qjs::translateCurrentException(cx);\n";
		out << "\t}\n}\n\n";

emit_members:
		out << "JSValue get_valid_" << oIdent << "(JSContext* cx, JSValueConst thisVal) {\n";
		out << "\treturn Mh::Scripting::Qjs::qjsValidGetter<" << holderAlias << ">(cx, " << cidVar << ", thisVal);\n}\n";
		out << "JSValue fn_dispose_" << oIdent << "(JSContext* cx, JSValueConst thisVal, int, JSValueConst*) {\n";
		out << "\treturn Mh::Scripting::Qjs::qjsDisposeMethod<" << holderAlias << ">(cx, " << cidVar << ", thisVal);\n}\n\n";

		for (const auto& p : o.properties) {
			const std::string pIdent = sanitizeIdent(p.name);
			const std::string lock = lockPolicyType(o.lockPolicy, {});
			const std::string targetPtr = !p.cppGet.empty()
				? ("&" + oCpp + "::" + p.cppGet)
				: ("&" + oCpp + "::" + p.cppField);
			out << "JSValue get_" << oIdent << "_" << pIdent << "(JSContext* cx, JSValueConst thisVal) {\n";
			out << "\treturn Mh::Scripting::Qjs::qjsCallGetter<" << holderAlias << ", " << lock
				<< ">(cx, " << cidVar << ", thisVal, " << targetPtr << ");\n}\n";
			if (!p.readOnly) {
				const std::string setPtr = !p.cppSet.empty()
					? ("&" + oCpp + "::" + p.cppSet)
					: ("&" + oCpp + "::" + p.cppField);
				out << "JSValue set_" << oIdent << "_" << pIdent << "(JSContext* cx, JSValueConst thisVal, JSValueConst val) {\n";
				out << "\treturn Mh::Scripting::Qjs::qjsCallSetter<" << holderAlias << ", " << lock
					<< ">(cx, " << cidVar << ", thisVal, val, " << setPtr << ");\n}\n";
			}
		}

		for (const auto& m : o.methods) {
			const std::string mIdent = sanitizeIdent(m.name);
			const std::string lock = lockPolicyType(o.lockPolicy, m.lockPolicy);
			const bool hasDefaults = std::any_of(m.params.begin(), m.params.end(),
												 [](const ParamDecl& p) { return p.defaultValue.present(); });
			out << "JSValue fn_" << oIdent << "_" << mIdent
				<< "(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv) {\n";
			if (hasDefaults) {
				out << "\treturn Mh::Scripting::Qjs::qjsCallMethodWithDefaults<" << holderAlias << ", " << lock
					<< ">(cx, " << cidVar << ", thisVal, argc, argv, &" << oCpp << "::" << m.cppName
					<< ", " << buildDefaultsTupleExpr(m.params, desc) << ");\n}\n";
			} else {
				out << "\treturn Mh::Scripting::Qjs::qjsCallMethod<" << holderAlias << ", " << lock
					<< ">(cx, " << cidVar << ", thisVal, argc, argv, &" << oCpp << "::" << m.cppName
					<< ");\n}\n";
			}
		}
		out << "\n";
	}

	for (const auto& fn : desc.functions) {
		const std::string fIdent = sanitizeIdent(fn.name);
		const std::string lock = lockPolicyType({}, fn.lockPolicy);
		const std::string cppFn = qualifyCpp(desc, fn.cppName);
		const bool hasDefaults = std::any_of(fn.params.begin(), fn.params.end(),
											 [](const ParamDecl& p) { return p.defaultValue.present(); });
		out << "JSValue free_" << fIdent << "(JSContext* cx, JSValueConst, int argc, JSValueConst* argv) {\n";
		if (hasDefaults) {
			out << "\treturn Mh::Scripting::Qjs::qjsCallFunctionWithDefaults<" << lock
				<< ">(cx, argc, argv, &" << cppFn << ", " << buildDefaultsTupleExpr(fn.params, desc) << ");\n}\n";
		} else {
			out << "\treturn Mh::Scripting::Qjs::qjsCallFunction<" << lock
				<< ">(cx, argc, argv, &" << cppFn << ");\n}\n";
		}
	}

	out << "\n} // namespace\n\n";

	out << "bool register" << modIdent << "QuickJsModule(JSContext* cx, JSValueConst targetObj) {\n";
	out << "\tif (cx == nullptr || !JS_IsObject(targetObj)) return false;\n";
	for (const auto& o : desc.objects) {
		const std::string oIdent = sanitizeIdent(o.name);
		const std::string oCpp = ensureGlobalCpp(o.cppType);
		const std::string holderAlias = oIdent + "Holder";
		const std::string cidVar = "g_" + oIdent + "ClassId";
		const std::size_t ctorArity = o.constructors.empty()
			? 0u
			: (o.constructors.front().params.size() + (o.constructors.front().hasOptionsBag ? 1u : 0u));

		out << "\t{\n";
		out << "\t\tif (" << cidVar << " == 0) {\n";
		out << "\t\t\tMh::Scripting::Qjs::qjsNewClassId(cx, &" << cidVar << ");\n";
		out << "\t\t}\n";
		out << "\t\tJSClassDef def{};\n";
		out << "\t\tdef.class_name = " << cppEscapeString(o.name) << ";\n";
		if (o.finalize == FinalizeMode::Foreground) {
			out << "\t\tdef.finalizer = &Mh::Scripting::Qjs::qjsClassFinalizer<" << holderAlias << ">;\n";
		}
		out << "\t\tif (!JS_IsRegisteredClass(JS_GetRuntime(cx), " << cidVar << ")) {\n";
		out << "\t\t\tif (JS_NewClass(JS_GetRuntime(cx), " << cidVar << ", &def) < 0) return false;\n";
		out << "\t\t}\n";
		out << "\t\tMh::Scripting::Qjs::invokeQjsHookOnRegistered<" << oCpp
			<< ">(cx, " << cidVar << ");\n";
		out << "\t\tstatic const JSCFunctionListEntry kProto[] = {\n";
		out << "\t\t\tJS_CGETSET_DEF(\"valid\", get_valid_" << oIdent << ", nullptr),\n";
		out << "\t\t\tJS_CFUNC_DEF(\"dispose\", 0, fn_dispose_" << oIdent << "),\n";
		for (const auto& p : o.properties) {
			const std::string pIdent = sanitizeIdent(p.name);
			out << "\t\t\tJS_CGETSET_DEF(" << cppEscapeString(p.name) << ", get_" << oIdent << "_" << pIdent
				<< ", " << (p.readOnly ? "nullptr" : ("set_" + oIdent + "_" + pIdent)) << "),\n";
		}
		for (const auto& m : o.methods) {
			const std::string mIdent = sanitizeIdent(m.name);
			out << "\t\t\tJS_CFUNC_DEF(" << cppEscapeString(m.name) << ", " << m.params.size()
				<< ", fn_" << oIdent << "_" << mIdent << "),\n";
		}
		out << "\t\t};\n";
		out << "\t\tJSValue proto = JS_NewObjectProto(cx, JS_NULL);\n";
		out << "\t\tJS_SetPropertyFunctionList(cx, proto, kProto, static_cast<int>(sizeof(kProto) / sizeof(kProto[0])));\n";
		out << "\t\tMh::Scripting::Qjs::invokeQjsHookOnPrototypeCreated<" << oCpp
			<< ">(cx, proto, " << cidVar << ");\n";
		out << "\t\tJSValue ctor = JS_NewCFunction2(cx, ctor_" << oIdent << ", " << cppEscapeString(o.name)
			<< ", " << ctorArity << ", JS_CFUNC_constructor, 0);\n";
		out << "\t\tJS_SetConstructor(cx, ctor, proto);\n";
		out << "\t\tJS_SetClassProto(cx, " << cidVar << ", proto);\n";
		out << "\t\tJS_SetPropertyStr(cx, targetObj, " << cppEscapeString(o.name) << ", ctor);\n";
		out << "\t}\n";
	}
	for (const auto& fn : desc.functions) {
		const std::string fIdent = sanitizeIdent(fn.name);
		out << "\tJS_SetPropertyStr(cx, targetObj, " << cppEscapeString(fn.name)
			<< ", JS_NewCFunction(cx, free_" << fIdent << ", " << cppEscapeString(fn.name)
			<< ", " << fn.params.size() << "));\n";
	}
	out << "\treturn true;\n";
	out << "}\n\n";
	out << "} // namespace Mh::Scripting::Generated::" << modIdent << "\n";
	return out.str();
}

} // namespace Mh::ScriptingGen
