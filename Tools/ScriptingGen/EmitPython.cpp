#include "EmitPython.hpp"

#include <cctype>
#include <sstream>

namespace Mh::ScriptingGen {

namespace {

std::string sanitizeIdent(std::string_view name)
{
	std::string out;
	out.reserve(name.size());
	for (char c : name) {
		if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') out.push_back(c);
		else out.push_back('_');
	}
	if (!out.empty() && std::isdigit(static_cast<unsigned char>(out.front()))) {
		out.insert(out.begin(), '_');
	}
	return out;
}

std::string upperIdent(std::string_view name)
{
	std::string out = sanitizeIdent(name);
	for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	return out;
}

std::string ensureGlobalCpp(const std::string& symbol)
{
	if (symbol.empty() || symbol.starts_with("::")) return symbol;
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
	if (enumerator.find("::") != std::string::npos) return ensureGlobalCpp(enumerator);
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
	if (!d.present()) return cppTypeFor(type, desc) + "{}";
	if (type.kind == TypeKind::Optional) {
		if (d.kind == DefaultValue::Kind::Null) return "std::nullopt";
		return cppDefaultLiteral(d, type.args.at(0), desc);
	}
	if (type.kind == TypeKind::Enum && d.kind == DefaultValue::Kind::String) {
		for (const auto& e : desc.enums) {
			if (e.name == type.refName) {
				for (const auto& ev : e.values) {
					if (ev.name == d.strVal) return qualifyEnumerator(e.cppType, ev.cppEnumerator);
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

std::string pyOwnershipToken(OwnershipMode mode)
{
	switch (mode) {
	case OwnershipMode::Unique: return "Mh::Scripting::Python::PythonNativeOwnership::Unique";
	case OwnershipMode::Shared: return "Mh::Scripting::Python::PythonNativeOwnership::Shared";
	case OwnershipMode::Borrowed: return "Mh::Scripting::Python::PythonNativeOwnership::Borrowed";
	}
	return "Mh::Scripting::Python::PythonNativeOwnership::Shared";
}

std::string lockPolicyType(const std::string& objLock, const std::string& memberLock)
{
	if (!memberLock.empty()) return memberLock;
	if (!objLock.empty()) return objLock;
	return "Mh::Scripting::NoLockPolicy";
}

bool hasUnsupportedDirectType(const TypeRef& t)
{
	if (t.kind == TypeKind::Object || t.kind == TypeKind::Delegate || t.kind == TypeKind::Promise) return true;
	for (const auto& a : t.args) if (hasUnsupportedDirectType(a)) return true;
	return false;
}

bool paramsSupported(const std::vector<ParamDecl>& params)
{
	for (const auto& p : params) if (hasUnsupportedDirectType(p.type)) return false;
	return true;
}

void emitPyArgReads(std::ostringstream& out, const std::vector<ParamDecl>& params,
					const ModuleDescriptor& desc, const std::string& indent)
{
	if (params.empty()) {
		out << indent << "(void)args; (void)nargs;\n";
		return;
	}
	for (std::size_t i = 0; i < params.size(); ++i) {
		const auto& p = params[i];
		const std::string pType = cppTypeFor(p.type, desc);
		if (p.defaultValue.present()) {
			out << indent << "const " << pType << " arg" << i << " = (nargs > " << i << " && args[" << i << "] != Py_None) ? "
				<< "Mh::Scripting::Python::PythonValueCodec<" << pType << ">::fromPy(args[" << i << "]) : "
				<< "static_cast<" << pType << ">(" << cppDefaultLiteral(p.defaultValue, p.type, desc) << ");\n";
		} else {
			out << indent << "if (nargs <= " << i << ") throw std::invalid_argument(\"Missing required argument '"
				<< p.name << "'\");\n";
			out << indent << "const " << pType << " arg" << i << " = Mh::Scripting::Python::PythonValueCodec<"
				<< pType << ">::fromPy(args[" << i << "]);\n";
		}
	}
}

void emitCallArgs(std::ostringstream& out, std::size_t count)
{
	for (std::size_t i = 0; i < count; ++i) {
		if (i > 0) out << ", ";
		out << "arg" << i;
	}
}

} // namespace

std::string emitPythonHeader(const ModuleDescriptor& desc)
{
	const std::string modIdent = sanitizeIdent(desc.module);
	const std::string guard = "MH_SCRIPTING_GENERATED_" + upperIdent(desc.module) + "_PYTHON_HPP";

	std::ostringstream out;
	out << "// Generated by ScriptingGen from mh.scripting/1 module '" << desc.module << "' (Python).\n";
	out << "#ifndef " << guard << "\n";
	out << "#define " << guard << "\n\n";
	out << "#include <Scripting/Python/PythonBindingRuntime.hpp>\n";
	if (!desc.delegates.empty()) {
		out << "#include <Scripting/Python/PythonDelegate.hpp>\n";
		out << "#include <stdexcept>\n";
	}
	for (const auto& header : desc.headers) {
		out << "#include \"" << header << "\"\n";
	}
	out << "\n";

	for (const auto& e : desc.enums) {
		const std::string eIdent = sanitizeIdent(e.name);
		const std::string eCpp = ensureGlobalCpp(e.cppType);
		const std::string traitGuard = "MH_SCRIPTING_ENUM_TRAITS_" + upperIdent(desc.module) + "_" + upperIdent(e.name);
		out << "namespace Mh::Scripting::Generated::" << modIdent << "::Python {\n";
		out << "const Mh::Scripting::EnumDescriptor<" << eCpp << ">& " << eIdent << "Descriptor() noexcept;\n";
		out << "} // namespace Mh::Scripting::Generated::" << modIdent << "::Python\n\n";
		out << "#ifndef " << traitGuard << "\n#define " << traitGuard << "\n";
		out << "template <>\nstruct Mh::Scripting::EnumTraits<" << eCpp << "> {\n";
		out << "\tstatic constexpr bool enabled = true;\n";
		out << "\tstatic const EnumDescriptor<" << eCpp << ">& descriptor() noexcept {\n";
		out << "\t\treturn Mh::Scripting::Generated::" << modIdent << "::Python::" << eIdent << "Descriptor();\n";
		out << "\t}\n};\n#endif\n\n";
	}

	for (const auto& f : desc.flags) {
		const std::string fIdent = sanitizeIdent(f.name);
		const std::string fCpp = ensureGlobalCpp(f.cppType);
		const std::string traitGuard = "MH_SCRIPTING_FLAGS_TRAITS_" + upperIdent(desc.module) + "_" + upperIdent(f.name);
		out << "namespace Mh::Scripting::Generated::" << modIdent << "::Python {\n";
		out << "const Mh::Scripting::FlagsDescriptor<" << fCpp << ">& " << fIdent << "Descriptor() noexcept;\n";
		out << "} // namespace Mh::Scripting::Generated::" << modIdent << "::Python\n\n";
		out << "#ifndef " << traitGuard << "\n#define " << traitGuard << "\n";
		out << "template <>\nstruct Mh::Scripting::FlagsTraits<" << fCpp << "> {\n";
		out << "\tstatic constexpr bool enabled = true;\n";
		out << "\tstatic const FlagsDescriptor<" << fCpp << ">& descriptor() noexcept {\n";
		out << "\t\treturn Mh::Scripting::Generated::" << modIdent << "::Python::" << fIdent << "Descriptor();\n";
		out << "\t}\n};\n#endif\n\n";
	}

	for (const auto& v : desc.values) {
		const std::string vCpp = ensureGlobalCpp(v.cppType);
		out << "template <>\nstruct Mh::Scripting::Python::PythonValueCodec<" << vCpp << "> {\n";
		out << "\tstatic PyObject* toPy(const " << vCpp << "& value) {\n";
		out << "\t\tPyObject* dict = PyDict_New();\n";
		for (const auto& f : v.fields) {
			out << "\t\t{\n\t\t\tPyRef fv(PythonValueCodec<" << cppTypeFor(f.type, desc) << ">::toPy(value." << f.cppName << "));\n";
			out << "\t\t\tif (!fv || PyDict_SetItemString(dict, " << cppEscapeString(f.name) << ", fv.get()) < 0) { Py_DECREF(dict); return nullptr; }\n\t\t}\n";
		}
		out << "\t\treturn dict;\n\t}\n";
		out << "\tstatic " << vCpp << " fromPy(PyObject* obj) {\n";
		out << "\t\tif (!PyDict_Check(obj)) throw std::invalid_argument(\"Expected dict for " << v.name << "\");\n";
		out << "\t\t" << vCpp << " out{};\n";
		for (const auto& f : v.fields) {
			const std::string fType = cppTypeFor(f.type, desc);
			out << "\t\t{\n\t\t\tPyObject* fv = PyDict_GetItemString(obj, " << cppEscapeString(f.name) << ");\n";
			if (f.defaultValue.present()) {
				out << "\t\t\tout." << f.cppName << " = (fv == nullptr || fv == Py_None) ? static_cast<" << fType << ">("
					<< cppDefaultLiteral(f.defaultValue, f.type, desc) << ") : PythonValueCodec<" << fType << ">::fromPy(fv);\n";
			} else {
				out << "\t\t\tif (fv == nullptr) throw std::invalid_argument(\"Missing field '" << f.name << "'\");\n";
				out << "\t\t\tout." << f.cppName << " = PythonValueCodec<" << fType << ">::fromPy(fv);\n";
			}
			out << "\t\t}\n";
		}
		out << "\t\treturn out;\n\t}\n};\n\n";
	}

	out << "namespace Mh::Scripting::Generated::" << modIdent << " {\n";
	for (const auto& d : desc.delegates) {
		const std::string clsName = sanitizeIdent(d.name) + "PythonAdapter";
		out << "\nclass " << clsName << " final : public " << ensureGlobalCpp(d.cppInterface) << " {\n";
		out << "public:\n";
		out << "\texplicit " << clsName << "(PyObject* target, Mh::Scripting::Python::Core* core = nullptr) : delegate_(target, core) {}\n";
		out << "\tvoid release() noexcept { delegate_.release(); }\n";
		out << "\tbool alive() const noexcept { return delegate_.alive(); }\n\n";
		for (const auto& m : d.methods) {
			const std::string retCpp = cppTypeFor(m.returnType, desc);
			out << "\t" << retCpp << " " << m.name << "(";
			for (std::size_t i = 0; i < m.params.size(); ++i) {
				if (i > 0) out << ", ";
				out << cppTypeFor(m.params[i].type, desc) << " " << sanitizeIdent(m.params[i].name);
			}
			out << ") override {\n";
			if (m.returnType.kind == TypeKind::Void) {
				out << "\t\tif (!delegate_.alive()) return;\n";
				out << "\t\tif (!delegate_.tryCallVoid(" << cppEscapeString(m.name);
				for (const auto& p : m.params) out << ", " << sanitizeIdent(p.name);
				out << ")) {\n";
				if (!m.optional) {
					out << "\t\t\tthrow std::runtime_error(\"Missing required delegate method '" << m.name << "'\");\n";
				}
				out << "\t\t}\n";
			} else {
				out << "\t\tif (!delegate_.alive()) return " << cppDefaultLiteral(m.defaultReturn, m.returnType, desc) << ";\n";
				out << "\t\tauto _res = delegate_.tryCall<" << retCpp << ">(" << cppEscapeString(m.name);
				for (const auto& p : m.params) out << ", " << sanitizeIdent(p.name);
				out << ");\n";
				out << "\t\tif (_res.has_value()) return *_res;\n";
				if (m.optional) {
					out << "\t\treturn " << cppDefaultLiteral(m.defaultReturn, m.returnType, desc) << ";\n";
				} else {
					out << "\t\tthrow std::runtime_error(\"Missing required delegate method '" << m.name << "'\");\n";
				}
			}
			out << "\t}\n\n";
		}
		out << "private:\n";
		out << "\tMh::Scripting::Python::Delegate delegate_;\n";
		out << "};\n\n";
	}
	out << "void register" << modIdent << "PythonModule(Mh::Scripting::Python::Core& core);\n";
	out << "} // namespace Mh::Scripting::Generated::" << modIdent << "\n\n";
	out << "#endif // " << guard << "\n";
	return out.str();
}

std::string emitPythonSource(const ModuleDescriptor& desc)
{
	const std::string modIdent = sanitizeIdent(desc.module);
	std::ostringstream out;
	out << "// Generated by ScriptingGen from mh.scripting/1 module '" << desc.module << "' (Python).\n";
	out << "#include \"" << desc.module << "Python.hpp\"\n\n";
	out << "#include <memory>\n#include <stdexcept>\n\n";

	for (const auto& e : desc.enums) {
		const std::string eIdent = sanitizeIdent(e.name);
		const std::string eCpp = ensureGlobalCpp(e.cppType);
		out << "namespace Mh::Scripting::Generated::" << modIdent << "::Python {\n";
		out << "const Mh::Scripting::EnumDescriptor<" << eCpp << ">& " << eIdent << "Descriptor() noexcept {\n";
		out << "\tstatic constexpr Mh::Scripting::EnumEntry<" << eCpp << "> kEntries[] = {\n";
		for (const auto& ev : e.values) {
			out << "\t\t{ " << cppEscapeString(ev.name) << ", " << qualifyEnumerator(e.cppType, ev.cppEnumerator) << " },\n";
		}
		out << "\t};\n";
		out << "\tstatic const Mh::Scripting::EnumDescriptor<" << eCpp << "> kDesc{ kEntries, " << cppEscapeString(e.name) << " };\n";
		out << "\treturn kDesc;\n}\n} // namespace Mh::Scripting::Generated::" << modIdent << "::Python\n\n";
	}

	for (const auto& f : desc.flags) {
		const std::string fIdent = sanitizeIdent(f.name);
		const std::string fCpp = ensureGlobalCpp(f.cppType);
		out << "namespace Mh::Scripting::Generated::" << modIdent << "::Python {\n";
		out << "const Mh::Scripting::FlagsDescriptor<" << fCpp << ">& " << fIdent << "Descriptor() noexcept {\n";
		out << "\tstatic constexpr Mh::Scripting::FlagEntry<" << fCpp << "> kEntries[] = {\n";
		for (const auto& bit : f.bits) {
			out << "\t\t{ " << cppEscapeString(bit.name) << ", " << qualifyEnumerator(f.cppType, bit.cppEnumerator) << " },\n";
		}
		out << "\t};\n";
		out << "\tstatic const Mh::Scripting::FlagsDescriptor<" << fCpp << "> kDesc{ kEntries, " << cppEscapeString(f.name) << " };\n";
		out << "\treturn kDesc;\n}\n} // namespace Mh::Scripting::Generated::" << modIdent << "::Python\n\n";
	}

	out << "namespace Mh::Scripting::Generated::" << modIdent << " {\nnamespace {\n\n";

	for (const auto& o : desc.objects) {
		const std::string oIdent = sanitizeIdent(o.name);
		const std::string oCpp = ensureGlobalCpp(o.cppType);
		const std::string holderType = oIdent + "PyHolder";
		const std::string wrapperType = "Mh::Scripting::Python::PythonObjectWrapper<" + holderType + ">";
		out << "using " << holderType << " = Mh::Scripting::Python::PythonNativeHolder<" << oCpp << ", " << pyOwnershipToken(o.ownership) << ">;\n";
		out << "PyTypeObject* " << oIdent << "PyType() noexcept;\n\n";

		for (const auto& p : o.properties) {
			if (hasUnsupportedDirectType(p.type)) continue;
			const std::string pIdent = sanitizeIdent(p.name);
			const std::string pType = cppTypeFor(p.type, desc);
			out << "PyObject* py_" << oIdent << "_get_" << pIdent << "(PyObject* self, void*) noexcept {\n";
			out << "\treturn Mh::Scripting::Python::pythonBoundaryCall([&]() -> PyObject* {\n";
			out << "\t\tauto* holder = Mh::Scripting::Python::requirePythonHolder<" << holderType << ">(self);\n";
			if (!p.cppGet.empty()) {
				out << "\t\treturn Mh::Scripting::Python::PythonValueCodec<" << pType << ">::toPy(holder->raw()->" << p.cppGet << "());\n";
			} else {
				out << "\t\treturn Mh::Scripting::Python::PythonValueCodec<" << pType << ">::toPy(holder->raw()->" << p.cppField << ");\n";
			}
			out << "\t});\n}\n\n";
			if (!p.readOnly) {
				out << "int py_" << oIdent << "_set_" << pIdent << "(PyObject* self, PyObject* value, void*) noexcept {\n";
				out << "\treturn Mh::Scripting::Python::pythonBoundarySetter([&]() -> int {\n";
				out << "\t\tif (value == nullptr) throw std::invalid_argument(\"Cannot delete property\");\n";
				out << "\t\tauto* holder = Mh::Scripting::Python::requirePythonHolder<" << holderType << ">(self);\n";
				out << "\t\tconst " << pType << " val = Mh::Scripting::Python::PythonValueCodec<" << pType << ">::fromPy(value);\n";
				if (!p.cppSet.empty()) {
					out << "\t\tholder->raw()->" << p.cppSet << "(val);\n";
				} else {
					out << "\t\tholder->raw()->" << p.cppField << " = val;\n";
				}
				out << "\t\treturn 0;\n\t});\n}\n\n";
			}
		}

		for (const auto& m : o.methods) {
			if (!paramsSupported(m.params) || hasUnsupportedDirectType(m.returnType)) continue;
			const std::string mIdent = sanitizeIdent(m.name);
			const std::string lockType = lockPolicyType(o.lockPolicy, m.lockPolicy);
			out << "PyObject* py_" << oIdent << "_m_" << mIdent << "(PyObject* self, PyObject* const* args, Py_ssize_t nargs) noexcept {\n";
			out << "\treturn Mh::Scripting::Python::pythonBoundaryCall([&]() -> PyObject* {\n";
			out << "\t\tauto* holder = Mh::Scripting::Python::requirePythonHolder<" << holderType << ">(self);\n";
			emitPyArgReads(out, m.params, desc, "\t\t");
			out << "\t\t[[maybe_unused]] auto _guard = " << lockType << "::acquire();\n";
			if (m.returnType.kind == TypeKind::Void) {
				out << "\t\tholder->raw()->" << m.cppName << "(";
				emitCallArgs(out, m.params.size());
				out << ");\n\t\tPy_RETURN_NONE;\n";
			} else {
				const std::string retType = cppTypeFor(m.returnType, desc);
				out << "\t\tauto _res = holder->raw()->" << m.cppName << "(";
				emitCallArgs(out, m.params.size());
				out << ");\n\t\treturn Mh::Scripting::Python::PythonValueCodec<" << retType << ">::toPy(_res);\n";
			}
			out << "\t});\n}\n\n";
		}

		for (const auto& ctor : o.constructors) {
			if (ctor.hasOptionsBag || !paramsSupported(ctor.params)) continue;
			const std::string cIdent = sanitizeIdent(ctor.name);
			out << "PyObject* py_" << oIdent << "_ctor_" << cIdent << "(PyObject* cls, PyObject* const* args, Py_ssize_t nargs) noexcept {\n";
			out << "\treturn Mh::Scripting::Python::pythonBoundaryCall([&]() -> PyObject* {\n";
			emitPyArgReads(out, ctor.params, desc, "\t\t");
			out << "\t\tPyTypeObject* type = reinterpret_cast<PyTypeObject*>(cls);\n";
			out << "\t\tauto* core = Mh::Scripting::Python::Core::activeAuditCore();\n";
			if (o.ownership == OwnershipMode::Unique) {
				out << "\t\tauto obj = std::make_unique<" << oCpp << ">(";
				emitCallArgs(out, ctor.params.size());
				out << ");\n\t\tauto* pyObj = reinterpret_cast<" << wrapperType << "*>(type->tp_alloc(type, 0));\n";
				out << "\t\tif (pyObj == nullptr) return nullptr;\n";
				out << "\t\tpyObj->holder = new " << holderType << "(core, std::move(obj));\n";
				out << "\t\treturn reinterpret_cast<PyObject*>(pyObj);\n";
			} else if (o.ownership == OwnershipMode::Shared) {
				out << "\t\tauto obj = std::make_shared<" << oCpp << ">(";
				emitCallArgs(out, ctor.params.size());
				out << ");\n\t\tauto* pyObj = reinterpret_cast<" << wrapperType << "*>(type->tp_alloc(type, 0));\n";
				out << "\t\tif (pyObj == nullptr) return nullptr;\n";
				out << "\t\tpyObj->holder = new " << holderType << "(core, std::move(obj));\n";
				out << "\t\treturn reinterpret_cast<PyObject*>(pyObj);\n";
			} else {
				out << "\t\t(void)type; (void)core;\n\t\tthrow std::runtime_error(\"Borrowed objects cannot be constructed from Python\");\n";
			}
			out << "\t});\n}\n\n";
		}

		out << "PyGetSetDef k" << oIdent << "GetSet[] = {\n";
		out << "\t{ \"valid\", &Mh::Scripting::Python::pythonValidGetter<" << holderType << ">, nullptr, \"True while handle is live\", nullptr },\n";
		for (const auto& p : o.properties) {
			if (hasUnsupportedDirectType(p.type)) continue;
			const std::string pIdent = sanitizeIdent(p.name);
			out << "\t{ " << cppEscapeString(p.name) << ", &py_" << oIdent << "_get_" << pIdent << ", "
				<< (p.readOnly ? "nullptr" : ("&py_" + oIdent + "_set_" + pIdent))
				<< ", nullptr, nullptr },\n";
		}
		out << "\t{ nullptr, nullptr, nullptr, nullptr, nullptr }\n};\n\n";

		out << "PyMethodDef k" << oIdent << "Methods[] = {\n";
		out << "\t{ \"dispose\", &Mh::Scripting::Python::pythonDisposeMethod<" << holderType << ">, METH_NOARGS, \"Release native handle\" },\n";
		for (const auto& m : o.methods) {
			if (!paramsSupported(m.params) || hasUnsupportedDirectType(m.returnType)) continue;
			out << "\t{ " << cppEscapeString(m.name) << ", _PyCFunction_CAST(&py_" << oIdent << "_m_" << sanitizeIdent(m.name) << "), METH_FASTCALL, nullptr },\n";
		}
		for (const auto& ctor : o.constructors) {
			if (ctor.hasOptionsBag || !paramsSupported(ctor.params)) continue;
			out << "\t{ " << cppEscapeString(ctor.name) << ", _PyCFunction_CAST(&py_" << oIdent << "_ctor_" << sanitizeIdent(ctor.name) << "), METH_FASTCALL | METH_CLASS, nullptr },\n";
		}
		out << "\t{ nullptr, nullptr, 0, nullptr }\n};\n\n";

		out << "PyTypeObject* " << oIdent << "PyType() noexcept {\n";
		out << "\tstatic PyTypeObject type{};\n";
		out << "\tstatic bool ready = false;\n";
		out << "\tif (!ready) {\n";
		out << "\t\tPy_SET_REFCNT(reinterpret_cast<PyObject*>(&type), 1);\n";
		out << "\t\ttype.tp_name = " << cppEscapeString(desc.module + "." + o.name) << ";\n";
		out << "\t\ttype.tp_basicsize = sizeof(" << wrapperType << ");\n";
		out << "\t\ttype.tp_dealloc = &Mh::Scripting::Python::pythonHolderDealloc<" << holderType << ">;\n";
		out << "\t\ttype.tp_flags = Py_TPFLAGS_DEFAULT;\n";
		out << "\t\ttype.tp_methods = k" << oIdent << "Methods;\n";
		out << "\t\ttype.tp_getset = k" << oIdent << "GetSet;\n";
		out << "\t\tPyType_Ready(&type);\n";
		out << "\t\tready = true;\n";
		out << "\t}\n";
		out << "\treturn &type;\n}\n\n";
	}

	for (const auto& fn : desc.functions) {
		if (!paramsSupported(fn.params) || hasUnsupportedDirectType(fn.returnType)) continue;
		const std::string fnIdent = sanitizeIdent(fn.name);
		const std::string lockType = lockPolicyType("", fn.lockPolicy);
		out << "PyObject* py_fn_" << fnIdent << "(PyObject*, PyObject* const* args, Py_ssize_t nargs) noexcept {\n";
		out << "\treturn Mh::Scripting::Python::pythonBoundaryCall([&]() -> PyObject* {\n";
		emitPyArgReads(out, fn.params, desc, "\t\t");
		out << "\t\t[[maybe_unused]] auto _guard = " << lockType << "::acquire();\n";
		if (fn.returnType.kind == TypeKind::Void) {
			out << "\t\t" << qualifyCpp(desc, fn.cppName) << "(";
			emitCallArgs(out, fn.params.size());
			out << ");\n\t\tPy_RETURN_NONE;\n";
		} else {
			const std::string retType = cppTypeFor(fn.returnType, desc);
			out << "\t\tauto _res = " << qualifyCpp(desc, fn.cppName) << "(";
			emitCallArgs(out, fn.params.size());
			out << ");\n\t\treturn Mh::Scripting::Python::PythonValueCodec<" << retType << ">::toPy(_res);\n";
		}
		out << "\t});\n}\n\n";
	}

	out << "PyMethodDef kModuleMethods[] = {\n";
	for (const auto& fn : desc.functions) {
		if (!paramsSupported(fn.params) || hasUnsupportedDirectType(fn.returnType)) continue;
		out << "\t{ " << cppEscapeString(fn.name) << ", _PyCFunction_CAST(&py_fn_" << sanitizeIdent(fn.name) << "), METH_FASTCALL, nullptr },\n";
	}
	out << "\t{ nullptr, nullptr, 0, nullptr }\n};\n\n";

	out << "PyModuleDef kModuleDef = {\n";
	out << "\tPyModuleDef_HEAD_INIT,\n";
	out << "\t" << cppEscapeString(desc.module) << ",\n";
	out << "\tnullptr,\n";
	out << "\t-1,\n";
	out << "\tkModuleMethods,\n";
	out << "\tnullptr, nullptr, nullptr, nullptr\n};\n\n";

	out << "} // namespace\n\n";

	out << "void register" << modIdent << "PythonModule(Mh::Scripting::Python::Core& core) {\n";
	out << "\tMh::Scripting::Python::ensurePythonInitialized();\n";
	out << "\tPyObject* mod = PyModule_Create(&kModuleDef);\n";
	out << "\tif (mod == nullptr) throw std::runtime_error(\"Failed to create Python module '" << desc.module << "'\");\n";
	for (const auto& o : desc.objects) {
		const std::string oIdent = sanitizeIdent(o.name);
		out << "\tPyTypeObject* t_" << oIdent << " = " << oIdent << "PyType();\n";
		out << "\tPy_INCREF(t_" << oIdent << ");\n";
		out << "\tPyModule_AddObject(mod, " << cppEscapeString(o.name) << ", reinterpret_cast<PyObject*>(t_" << oIdent << "));\n";
	}
	out << "\tcore.insertModule(" << cppEscapeString(desc.module) << ", mod);\n";
	out << "\tPy_DECREF(mod);\n";
	out << "}\n\n} // namespace Mh::Scripting::Generated::" << modIdent << "\n";
	return out.str();
}

} // namespace Mh::ScriptingGen
