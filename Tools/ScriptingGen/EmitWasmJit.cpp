#include "EmitWasmJit.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <sstream>

namespace Mh::ScriptingGen {

namespace {

using Json = nlohmann::ordered_json;

std::string sanitizeIdent(std::string_view name)
{
	std::string out;
	out.reserve(name.size());
	for (char c : name) {
		out.push_back((std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_');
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

bool resolveIsExternRef(WasmSelfMode mode, WasmSelfPreference pref) noexcept
{
	switch (mode) {
	case WasmSelfMode::Handle: return false;
	case WasmSelfMode::ExternRef: return true;
	case WasmSelfMode::Both: return pref == WasmSelfPreference::ExternRef;
	}
	return false;
}

Json externRefType()
{
	return Json{ { "type", "ref" }, { "heap", "extern" }, { "nullable", true } };
}

Json lowerTypeToWasm(const TypeRef& type, const ModuleDescriptor& desc, WasmSelfPreference pref)
{
	switch (type.kind) {
	case TypeKind::Void: return "void";
	case TypeKind::Bool: return "bool";
	case TypeKind::I8: return "s8";
	case TypeKind::I16: return "s16";
	case TypeKind::I32: return "i32";
	case TypeKind::I64: return "i64";
	case TypeKind::U8: return "u8";
	case TypeKind::U16: return "u16";
	case TypeKind::U32: return "u32";
	case TypeKind::U64: return "u64";
	case TypeKind::F32: return "f32";
	case TypeKind::F64: return "f64";
	case TypeKind::String: return "string";
	case TypeKind::Enum: return "i32";
	case TypeKind::Flags: return "u32";
	case TypeKind::Object: {
		for (const auto& o : desc.objects) {
			if (o.name == type.refName) {
				return resolveIsExternRef(o.wasmSelf, pref) ? externRefType() : Json("i64");
			}
		}
		return Json("i64");
	}
	case TypeKind::Bytes:
	case TypeKind::Vec2:
	case TypeKind::Vec3:
	case TypeKind::Vec4:
	case TypeKind::IVec2:
	case TypeKind::UVec2:
	case TypeKind::Quat:
	case TypeKind::Mat4:
	case TypeKind::Optional:
	case TypeKind::Array:
	case TypeKind::Vector:
	case TypeKind::Map:
	case TypeKind::Set:
	case TypeKind::Promise:
	case TypeKind::Value:
	case TypeKind::Delegate:
		return externRefType();
	}
	return externRefType();
}

} // namespace

std::string emitWasmJitSchemaJson(const ModuleDescriptor& desc, WasmSelfPreference bothPreference)
{
	Json root;
	root["schema"] = "wasmjit.binding/2";
	root["direction"] = "g2h";
	root["module"] = desc.module;
	root["frontend"] = "mh-scripting-gen";
	root["imports"] = Json::array();
	root["objects"] = Json::array();

	for (const auto& fn : desc.functions) {
		Json entry;
		entry["kind"] = "func";
		entry["module"] = desc.module;
		entry["name"] = fn.name;
		entry["params"] = Json::array();
		entry["argNames"] = Json::array();
		for (const auto& p : fn.params) {
			entry["params"].push_back(lowerTypeToWasm(p.type, desc, bothPreference));
			entry["argNames"].push_back(p.name);
		}
		entry["results"] = Json::array();
		if (fn.returnType.kind != TypeKind::Void) {
			entry["results"].push_back(lowerTypeToWasm(fn.returnType, desc, bothPreference));
		}
		root["imports"].push_back(std::move(entry));
	}

	for (const auto& d : desc.delegates) {
		for (const auto& m : d.methods) {
			Json entry;
			entry["kind"] = "func";
			entry["module"] = desc.module + "." + d.name;
			entry["name"] = m.name;
			entry["params"] = Json::array();
			entry["argNames"] = Json::array();
			for (const auto& p : m.params) {
				entry["params"].push_back(lowerTypeToWasm(p.type, desc, bothPreference));
				entry["argNames"].push_back(p.name);
			}
			entry["results"] = Json::array();
			if (m.returnType.kind != TypeKind::Void) {
				entry["results"].push_back(lowerTypeToWasm(m.returnType, desc, bothPreference));
			}
			root["imports"].push_back(std::move(entry));
		}
	}

	for (const auto& o : desc.objects) {
		const bool isExternRef = resolveIsExternRef(o.wasmSelf, bothPreference);
		Json obj;
		obj["name"] = desc.module + "." + o.name;
		obj["version"] = o.version;
		if (!o.base.empty()) {
			obj["parent"] = desc.module + "." + o.base;
		}
		obj["self"] = isExternRef ? "externref" : "handle";
		if (isExternRef) {
			obj["destructor"] = "dispose";
		}
		// EN-8 / EN-9: never emit raw C++ struct offsets.
		obj["fields"] = Json::array();

		Json constructors = Json::array();
		for (const auto& c : o.constructors) {
			Json ctor;
			ctor["name"] = c.name;
			ctor["params"] = Json::array();
			ctor["argNames"] = Json::array();
			for (const auto& p : c.params) {
				ctor["params"].push_back(lowerTypeToWasm(p.type, desc, bothPreference));
				ctor["argNames"].push_back(p.name);
			}
			if (c.hasOptionsBag) {
				for (const auto& f : c.optionsFields) {
					ctor["params"].push_back(lowerTypeToWasm(f.type, desc, bothPreference));
					ctor["argNames"].push_back(f.name);
				}
			}
			constructors.push_back(std::move(ctor));
		}
		obj["constructors"] = std::move(constructors);

		Json methods = Json::array();
		Json properties = Json::array();

		if (isExternRef) {
			Json disposeMethod;
			disposeMethod["name"] = "dispose";
			disposeMethod["params"] = Json::array();
			disposeMethod["results"] = Json::array();
			methods.push_back(std::move(disposeMethod));
		}

		for (const auto& p : o.properties) {
			const std::string getName = p.getMethodName.empty() ? ("get_" + p.name) : p.getMethodName;
			const std::string setName = p.setMethodName.empty() ? ("set_" + p.name) : p.setMethodName;
			const Json propType = lowerTypeToWasm(p.type, desc, bothPreference);

			Json prop;
			prop["name"] = p.name;
			prop["type"] = propType;
			prop["get"] = getName;
			if (!p.readOnly) {
				prop["set"] = setName;
			}
			properties.push_back(std::move(prop));

			Json getterMethod;
			getterMethod["name"] = getName;
			getterMethod["params"] = Json::array();
			getterMethod["results"] = Json::array({ propType });
			methods.push_back(std::move(getterMethod));

			if (!p.readOnly) {
				Json setterMethod;
				setterMethod["name"] = setName;
				setterMethod["params"] = Json::array({ propType });
				setterMethod["results"] = Json::array();
				setterMethod["argNames"] = Json::array({ "value" });
				methods.push_back(std::move(setterMethod));
			}
		}

		for (const auto& m : o.methods) {
			Json method;
			method["name"] = m.name;
			method["params"] = Json::array();
			method["argNames"] = Json::array();
			for (const auto& p : m.params) {
				method["params"].push_back(lowerTypeToWasm(p.type, desc, bothPreference));
				method["argNames"].push_back(p.name);
			}
			method["results"] = Json::array();
			if (m.returnType.kind != TypeKind::Void) {
				method["results"].push_back(lowerTypeToWasm(m.returnType, desc, bothPreference));
			}
			methods.push_back(std::move(method));
		}

		for (const auto& s : o.signals) {
			Json sub;
			sub["name"] = "subscribe_" + s.name;
			sub["params"] = Json::array({ "i32" });
			sub["argNames"] = Json::array({ "callbackIndex" });
			sub["results"] = Json::array({ "i32" });
			methods.push_back(std::move(sub));

			Json unsub;
			unsub["name"] = "unsubscribe_" + s.name;
			unsub["params"] = Json::array({ "i32" });
			unsub["argNames"] = Json::array({ "token" });
			unsub["results"] = Json::array();
			methods.push_back(std::move(unsub));
		}

		obj["properties"] = std::move(properties);
		obj["methods"] = std::move(methods);
		root["objects"].push_back(std::move(obj));
	}

	return root.dump(2) + "\n";
}

std::string ensureGlobalCpp(const std::string& typeName)
{
	if (typeName.empty() || typeName.rfind("::", 0) == 0) {
		return typeName;
	}
	return "::" + typeName;
}

std::string qualifyCpp(const ModuleDescriptor& desc, const std::string& symbol)
{
	if (symbol.find("::") != std::string::npos || desc.cppNamespace.empty()) {
		return ensureGlobalCpp(symbol);
	}
	return ensureGlobalCpp(desc.cppNamespace + "::" + symbol);
}

std::string cppEscapeString(std::string_view text)
{
	std::string out = "\"";
	for (char c : text) {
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

std::string wasmCppDefaultLiteral(const DefaultValue& d, const TypeRef& type, const ModuleDescriptor& desc)
{
	switch (d.kind) {
	case DefaultValue::Kind::Bool: return d.boolVal ? "true" : "false";
	case DefaultValue::Kind::Int:
		if (type.kind == TypeKind::U64) return std::to_string(static_cast<std::uint64_t>(d.intVal)) + "ULL";
		if (type.kind == TypeKind::I64) return std::to_string(d.intVal) + "LL";
		if (type.kind == TypeKind::U32) return std::to_string(static_cast<std::uint32_t>(d.intVal)) + "u";
		if (type.kind == TypeKind::U16) return "static_cast<std::uint16_t>(" + std::to_string(d.intVal) + ")";
		if (type.kind == TypeKind::U8) return "static_cast<std::uint8_t>(" + std::to_string(d.intVal) + ")";
		if (type.kind == TypeKind::I16) return "static_cast<std::int16_t>(" + std::to_string(d.intVal) + ")";
		if (type.kind == TypeKind::I8) return "static_cast<std::int8_t>(" + std::to_string(d.intVal) + ")";
		return std::to_string(static_cast<std::int32_t>(d.intVal));
	case DefaultValue::Kind::Float: {
		std::ostringstream s;
		s << d.floatVal;
		std::string str = s.str();
		if (str.find('.') == std::string::npos && str.find('e') == std::string::npos && str.find('E') == std::string::npos) {
			str += ".0";
		}
		if (type.kind == TypeKind::F32) str += "f";
		return str;
	}
	case DefaultValue::Kind::String:
		if (type.kind == TypeKind::Enum) {
			for (const auto& e : desc.enums) {
				if (e.name == type.refName) {
					for (const auto& v : e.values) {
						if (v.name == d.strVal) {
							return ensureGlobalCpp(e.cppType) + "::" + v.cppEnumerator;
						}
					}
				}
			}
		}
		return "std::string(" + cppEscapeString(d.strVal) + ")";
	case DefaultValue::Kind::Null:
	case DefaultValue::Kind::None:
		return "{}";
	}
	return "{}";
}

bool isHandleObject(const TypeRef& type, const ModuleDescriptor& desc, WasmSelfPreference pref) noexcept
{
	if (type.kind != TypeKind::Object) return false;
	for (const auto& o : desc.objects) {
		if (o.name == type.refName) {
			return !resolveIsExternRef(o.wasmSelf, pref);
		}
	}
	return true;
}

bool isWasmThunkSupportedType(const TypeRef& type, const ModuleDescriptor& desc,
							  WasmSelfPreference pref, bool isReturn) noexcept
{
	switch (type.kind) {
	case TypeKind::Void: return isReturn;
	case TypeKind::Bool:
	case TypeKind::I8:
	case TypeKind::I16:
	case TypeKind::I32:
	case TypeKind::I64:
	case TypeKind::U8:
	case TypeKind::U16:
	case TypeKind::U32:
	case TypeKind::U64:
	case TypeKind::F32:
	case TypeKind::F64:
	case TypeKind::String:
	case TypeKind::Enum:
	case TypeKind::Flags:
		return true;
	case TypeKind::Object:
		return isHandleObject(type, desc, pref);
	default:
		return false;
	}
}

std::string wasmAbiType(const TypeRef& type)
{
	switch (type.kind) {
	case TypeKind::Void: return "void";
	case TypeKind::Bool:
	case TypeKind::I8:
	case TypeKind::I16:
	case TypeKind::I32:
	case TypeKind::U8:
	case TypeKind::U16:
	case TypeKind::U32:
	case TypeKind::Enum:
	case TypeKind::Flags:
		return "std::int32_t";
	case TypeKind::I64:
	case TypeKind::U64:
	case TypeKind::Object:
		return "std::int64_t";
	case TypeKind::F32: return "float";
	case TypeKind::F64: return "double";
	case TypeKind::String: return "std::int32_t";
	default: return "std::int64_t";
	}
}

std::string cppValueType(const TypeRef& type, const ModuleDescriptor& desc)
{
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
	case TypeKind::Enum:
		for (const auto& e : desc.enums) {
			if (e.name == type.refName) return ensureGlobalCpp(e.cppType);
		}
		return "std::int32_t";
	case TypeKind::Flags:
		for (const auto& f : desc.flags) {
			if (f.name == type.refName) return ensureGlobalCpp(f.cppType);
		}
		return "std::uint32_t";
	case TypeKind::Object:
		for (const auto& o : desc.objects) {
			if (o.name == type.refName) return ensureGlobalCpp(o.cppType);
		}
		return "void";
	default: return "void";
	}
}

std::string wasmParamDecl(const ParamDecl& p)
{
	const std::string ident = sanitizeIdent(p.name);
	if (p.type.kind == TypeKind::String) {
		return "std::int32_t " + ident + "_ptr, std::int32_t " + ident + "_len";
	}
	return wasmAbiType(p.type) + " " + ident;
}

std::string wasmParamDecode(const ParamDecl& p, const ModuleDescriptor& desc)
{
	const std::string ident = sanitizeIdent(p.name);
	switch (p.type.kind) {
	case TypeKind::String:
		return "readWasmString(context, " + ident + "_ptr, " + ident + "_len)";
	case TypeKind::Bool:
		return "(" + ident + " != 0)";
	case TypeKind::I8: return "static_cast<std::int8_t>(" + ident + ")";
	case TypeKind::I16: return "static_cast<std::int16_t>(" + ident + ")";
	case TypeKind::I32: return ident;
	case TypeKind::I64: return ident;
	case TypeKind::U8: return "static_cast<std::uint8_t>(" + ident + ")";
	case TypeKind::U16: return "static_cast<std::uint16_t>(" + ident + ")";
	case TypeKind::U32: return "static_cast<std::uint32_t>(" + ident + ")";
	case TypeKind::U64: return "static_cast<std::uint64_t>(" + ident + ")";
	case TypeKind::F32:
	case TypeKind::F64:
		return ident;
	case TypeKind::Enum:
	case TypeKind::Flags:
		return "static_cast<" + cppValueType(p.type, desc) + ">(" + ident + ")";
	case TypeKind::Object:
		return "requireHandle<" + cppValueType(p.type, desc) + ">(" + ident + ")";
	default:
		return ident;
	}
}

std::string wasmReturnEncode(const TypeRef& type, const std::string& expr)
{
	switch (type.kind) {
	case TypeKind::String:
		return "writeWasmString(context, " + expr + ", out_ptr, out_cap)";
	case TypeKind::Bool:
		return "(" + expr + ") ? 1 : 0";
	case TypeKind::I8:
	case TypeKind::I16:
	case TypeKind::I32:
	case TypeKind::U8:
	case TypeKind::U16:
	case TypeKind::U32:
	case TypeKind::Enum:
	case TypeKind::Flags:
		return "static_cast<std::int32_t>(" + expr + ")";
	case TypeKind::I64:
	case TypeKind::U64:
		return "static_cast<std::int64_t>(" + expr + ")";
	case TypeKind::F32:
	case TypeKind::F64:
		return expr;
	case TypeKind::Object:
		return "static_cast<std::int64_t>(requireHandleTable().acquire(" + expr + ").value)";
	default:
		return expr;
	}
}

std::string emitWasmJitHostGlue(const ModuleDescriptor& desc, WasmSelfPreference bothPreference)
{
	const std::string modIdent = sanitizeIdent(desc.module);
	const std::string guard = "MH_SCRIPTING_GENERATED_" + upperIdent(desc.module) + "_WASMHOST_HPP";

	std::ostringstream out;
	out << "// Generated by ScriptingGen from mh.scripting/1 module '" << desc.module << "'.\n";
	out << "// Host-glue metadata, Wasm::Delegate tables, and live WASM::nativeImport thunks.\n";
	out << "#ifndef " << guard << "\n";
	out << "#define " << guard << "\n\n";
	out << "#include <cstddef>\n";
	out << "#include <cstdint>\n";
	out << "#include <cstring>\n";
	out << "#include <exception>\n";
	out << "#include <memory>\n";
	out << "#include <span>\n";
	out << "#include <stdexcept>\n";
	out << "#include <string>\n";
	out << "#include <string_view>\n";
	out << "#include <utility>\n";
	out << "#include <Scripting/QuickJS/JsBindingCommon.hpp>\n";
	out << "#include <Scripting/Wasm/WasmHostObjectRegistry.hpp>\n";
	out << "#include <WasmBase/WasmMemory.hpp>\n";
	out << "#include <WasmBase/WasmNativeImport.hpp>\n";
	out << "#include <WasmBase/WasmRegistryImportResolver.hpp>\n";
	out << "#include <WasmBase/WasmTrap.hpp>\n";
	out << "#include <WasmBase/WasmVMContext.hpp>\n";
	if (!desc.delegates.empty()) {
		out << "#include <Scripting/Wasm/WasmDelegate.hpp>\n";
	}
	for (const auto& header : desc.headers) {
		out << "#include \"" << header << "\"\n";
	}
	out << "\nnamespace Mh::Scripting::Wasm::Generated::" << modIdent << " {\n\n";

	// Per-module handle table (never touches VMContext::hostData so WASI 0.1 coexists).
	out << "inline Mh::Scripting::Wasm::NativeHandleTable*& activeHandleTable() noexcept\n";
	out << "{\n";
	out << "\tstatic Mh::Scripting::Wasm::NativeHandleTable* table = nullptr;\n";
	out << "\treturn table;\n";
	out << "}\n\n";

	out << "inline Mh::Scripting::Wasm::NativeHandleTable& requireHandleTable()\n";
	out << "{\n";
	out << "\tstatic Mh::Scripting::Wasm::NativeHandleTable defaultTable;\n";
	out << "\tMh::Scripting::Wasm::NativeHandleTable* t = activeHandleTable();\n";
	out << "\treturn t != nullptr ? *t : defaultTable;\n";
	out << "}\n\n";

	out << "template <typename T>\n";
	out << "inline std::shared_ptr<T> requireHandle(std::int64_t rawHandle)\n";
	out << "{\n";
	out << "\tWASM::HostHandle h;\n";
	out << "\th.value = static_cast<std::uint64_t>(rawHandle);\n";
	out << "\tauto ptr = requireHandleTable().resolve<T>(h);\n";
	out << "\tif (!ptr) {\n";
	out << "\t\tthrow std::runtime_error(\"" << desc.module << ": invalid or stale handle\");\n";
	out << "\t}\n";
	out << "\treturn ptr;\n";
	out << "}\n\n";

	out << "inline WASM::LinearMemory* guestMemory(WASM::VMContext* context)\n";
	out << "{\n";
	out << "\tif (context == nullptr || context->memories == nullptr || context->memoryCount == 0u || context->memories[0] == nullptr) {\n";
	out << "\t\tthrow std::runtime_error(\"" << desc.module << ": guest linear memory 0 is unavailable\");\n";
	out << "\t}\n";
	out << "\treturn context->memories[0];\n";
	out << "}\n\n";

	out << "inline std::string readWasmString(WASM::VMContext* context, std::int32_t ptr, std::int32_t len)\n";
	out << "{\n";
	out << "\tif (ptr < 0 || len < 0) {\n";
	out << "\t\tthrow std::runtime_error(\"" << desc.module << ": negative string pointer or length\");\n";
	out << "\t}\n";
	out << "\tif (len == 0) return {};\n";
	out << "\tWASM::LinearMemory* mem = guestMemory(context);\n";
	out << "\tconst std::uint64_t offset = static_cast<std::uint64_t>(ptr);\n";
	out << "\tconst std::uint64_t count = static_cast<std::uint64_t>(len);\n";
	out << "\tif (offset > mem->memorySize || count > mem->memorySize - offset) {\n";
	out << "\t\tthrow std::runtime_error(\"" << desc.module << ": string read out of linear memory bounds\");\n";
	out << "\t}\n";
	out << "\treturn std::string(reinterpret_cast<const char*>(mem->memoryBase + offset), static_cast<std::size_t>(count));\n";
	out << "}\n\n";

	out << "inline std::int32_t writeWasmString(WASM::VMContext* context, std::string_view text, std::int32_t outPtr, std::int32_t outCap)\n";
	out << "{\n";
	out << "\tif (outPtr < 0 || outCap < 0) {\n";
	out << "\t\tthrow std::runtime_error(\"" << desc.module << ": negative output string buffer pointer or capacity\");\n";
	out << "\t}\n";
	out << "\tWASM::LinearMemory* mem = guestMemory(context);\n";
	out << "\tconst std::uint64_t offset = static_cast<std::uint64_t>(outPtr);\n";
	out << "\tconst std::uint64_t cap = static_cast<std::uint64_t>(outCap);\n";
	out << "\tif (offset > mem->memorySize || cap > mem->memorySize - offset) {\n";
	out << "\t\tthrow std::runtime_error(\"" << desc.module << ": string write out of linear memory bounds\");\n";
	out << "\t}\n";
	out << "\tconst std::size_t toCopy = text.size() < static_cast<std::size_t>(cap) ? text.size() : static_cast<std::size_t>(cap);\n";
	out << "\tif (toCopy > 0) {\n";
	out << "\t\tstd::memcpy(mem->memoryBase + offset, text.data(), toCopy);\n";
	out << "\t}\n";
	out << "\treturn static_cast<std::int32_t>(text.size());\n";
	out << "}\n\n";

	if (!desc.delegates.empty()) {
		out << "struct DelegateMethodEntry {\n";
		out << "\tconst char* name;\n";
		out << "\tbool optional;\n";
		out << "};\n\n";
		out << "struct DelegateEntry {\n";
		out << "\tconst char* name;\n";
		out << "\tconst char* cppInterface;\n";
		out << "\tconst DelegateMethodEntry* methods;\n";
		out << "\tstd::size_t methodCount;\n";
		out << "};\n\n";
		for (const auto& d : desc.delegates) {
			const std::string delIdent = sanitizeIdent(d.name);
			out << "inline constexpr DelegateMethodEntry k" << delIdent << "Methods[] = {\n";
			for (const auto& m : d.methods) {
				out << "\t{ \"" << m.name << "\", " << (m.optional ? "true" : "false") << " },\n";
			}
			out << "};\n\n";
		}
		out << "inline constexpr DelegateEntry k" << modIdent << "Delegates[] = {\n";
		for (const auto& d : desc.delegates) {
			const std::string delIdent = sanitizeIdent(d.name);
			out << "\t{ \"" << desc.module << "." << d.name << "\", \""
				<< d.cppInterface << "\", k" << delIdent << "Methods, "
				<< d.methods.size() << "u },\n";
		}
		out << "};\n\n";
	}
	out << "struct " << modIdent << "WasmHostBindings {\n";
	out << "\t// Import module name exported to guest Wasm modules.\n";
	out << "\tstatic constexpr const char* kModuleName = \"" << desc.module << "\";\n";
	for (const auto& o : desc.objects) {
		const bool isExternRef = resolveIsExternRef(o.wasmSelf, bothPreference);
		out << "\t// Object " << desc.module << "." << o.name
			<< " (v" << o.version << ", self=" << (isExternRef ? "externref" : "handle")
			<< ", lockPolicy=" << (o.lockPolicy.empty() ? "NoLockPolicy" : o.lockPolicy) << ")\n";
		out << "\tstruct " << sanitizeIdent(o.name) << "Entry {\n";
		out << "\t\tstatic constexpr const char* kName = \"" << desc.module << "." << o.name << "\";\n";
		out << "\t\tstatic constexpr std::uint32_t kVersion = " << o.version << ";\n";
		out << "\t\tstatic constexpr bool kUsesExternRef = " << (isExternRef ? "true" : "false") << ";\n";
		out << "\t\tstatic constexpr std::size_t kPropertyCount = " << o.properties.size() << ";\n";
		out << "\t\tstatic constexpr std::size_t kMethodCount = " << o.methods.size() << ";\n";
		out << "\t\tstatic constexpr std::size_t kSignalCount = " << o.signals.size() << ";\n";
		out << "\t};\n";
	}
	if (!desc.delegates.empty()) {
		out << "\tstatic constexpr std::span<const DelegateEntry> delegates() noexcept\n";
		out << "\t{\n";
		out << "\t\treturn std::span<const DelegateEntry>(k" << modIdent << "Delegates, "
			<< desc.delegates.size() << "u);\n";
		out << "\t}\n";
	}
	out << "};\n\n";

	// Live WASM::nativeImport thunks and registration table.
	std::vector<std::pair<std::string, std::string>> registrations;

	// Free functions.
	for (const auto& fn : desc.functions) {
		bool ok = isWasmThunkSupportedType(fn.returnType, desc, bothPreference, true);
		for (const auto& p : fn.params) {
			ok = ok && isWasmThunkSupportedType(p.type, desc, bothPreference, false);
		}
		if (!ok) continue;

		const std::string fIdent = sanitizeIdent(fn.name);
		const std::string thunkName = "thunk_" + fIdent;
		const std::string retAbi = wasmAbiType(fn.returnType);

		out << "inline " << retAbi << " " << thunkName << "(WASM::VMContext* context";
		for (const auto& p : fn.params) {
			out << ", " << wasmParamDecl(p);
		}
		if (fn.returnType.kind == TypeKind::String) {
			out << ", std::int32_t out_ptr, std::int32_t out_cap";
		}
		out << ")\n{\n";
		out << "\t(void)context;\n";
		out << "\ttry {\n";
		std::ostringstream callExpr;
		callExpr << qualifyCpp(desc, fn.cppName) << "(";
		for (std::size_t i = 0; i < fn.params.size(); ++i) {
			if (i > 0) callExpr << ", ";
			callExpr << wasmParamDecode(fn.params[i], desc);
		}
		callExpr << ")";
		if (fn.returnType.kind == TypeKind::Void) {
			out << "\t\t" << callExpr.str() << ";\n";
		} else {
			out << "\t\treturn " << wasmReturnEncode(fn.returnType, callExpr.str()) << ";\n";
		}
		out << "\t} catch (const std::exception& e) {\n";
		out << "\t\tWASM::trap(WASM::TrapKind::Internal, e.what());\n";
		out << "\t}\n";
		if (fn.returnType.kind != TypeKind::Void) {
			out << "\treturn {};\n";
		}
		out << "}\n\n";
		registrations.emplace_back(fn.name, thunkName);
	}

	// Handle-mode objects.
	for (const auto& o : desc.objects) {
		if (resolveIsExternRef(o.wasmSelf, bothPreference)) continue;
		const std::string oIdent = sanitizeIdent(o.name);
		const std::string oCpp = ensureGlobalCpp(o.cppType);

		// Dispose thunk.
		const std::string disposeName = "thunk_" + oIdent + "_dispose";
		out << "inline std::int32_t " << disposeName << "(WASM::VMContext* context, std::int64_t self)\n{\n";
		out << "\t(void)context;\n";
		out << "\tWASM::HostHandle h;\n";
		out << "\th.value = static_cast<std::uint64_t>(self);\n";
		out << "\treturn requireHandleTable().release(h) ? 1 : 0;\n";
		out << "}\n\n";
		registrations.emplace_back(o.name + "_dispose", disposeName);

		// Constructors.
		for (const auto& c : o.constructors) {
			bool ok = true;
			for (const auto& p : c.params) {
				ok = ok && isWasmThunkSupportedType(p.type, desc, bothPreference, false);
			}
			for (const auto& opt : c.optionsFields) {
				if (opt.required) ok = false;
			}
			if (!ok) continue;

			const std::string ctorIdent = sanitizeIdent(c.name);
			const std::string thunkName = "thunk_" + oIdent + "_" + ctorIdent;
			out << "inline std::int64_t " << thunkName << "(WASM::VMContext* context";
			for (const auto& p : c.params) {
				out << ", " << wasmParamDecl(p);
			}
			out << ")\n{\n";
			out << "\t(void)context;\n";
			out << "\ttry {\n";
			if (!o.lockPolicy.empty()) {
				out << "\t\tconst auto _lock = " << ensureGlobalCpp(o.lockPolicy) << "::acquire();\n";
			}
			out << "\t\tauto obj = std::make_shared<" << oCpp << ">(";
			for (std::size_t i = 0; i < c.params.size(); ++i) {
				if (i > 0) out << ", ";
				out << wasmParamDecode(c.params[i], desc);
			}
			out << ");\n";
			for (const auto& opt : c.optionsFields) {
				if (!opt.defaultValue.present()) continue;
				const std::string lit = wasmCppDefaultLiteral(opt.defaultValue, opt.type, desc);
				if (!opt.cppSetter.empty()) {
					out << "\t\tobj->" << opt.cppSetter << "(" << lit << ");\n";
				} else if (!opt.cppField.empty()) {
					out << "\t\tobj->" << opt.cppField << " = " << lit << ";\n";
				}
			}
			if (!c.postInit.empty()) {
				out << "\t\tobj->" << c.postInit << "();\n";
			}
			out << "\t\treturn static_cast<std::int64_t>(requireHandleTable().acquire(std::move(obj)).value);\n";
			out << "\t} catch (const std::exception& e) {\n";
			out << "\t\tWASM::trap(WASM::TrapKind::Internal, e.what());\n";
			out << "\t}\n";
			out << "\treturn 0;\n";
			out << "}\n\n";
			registrations.emplace_back(o.name + "_" + c.name, thunkName);
		}

		// Properties.
		for (const auto& p : o.properties) {
			if (!isWasmThunkSupportedType(p.type, desc, bothPreference, true)) continue;
			const std::string pIdent = sanitizeIdent(p.name);
			const std::string getName = p.getMethodName.empty() ? ("get_" + p.name) : p.getMethodName;
			const std::string getThunk = "thunk_" + oIdent + "_" + sanitizeIdent(getName);
			out << "inline " << wasmAbiType(p.type) << " " << getThunk << "(WASM::VMContext* context, std::int64_t self";
			if (p.type.kind == TypeKind::String) {
				out << ", std::int32_t out_ptr, std::int32_t out_cap";
			}
			out << ")\n{\n";
			out << "\t(void)context;\n";
			out << "\ttry {\n";
			if (!o.lockPolicy.empty()) {
				out << "\t\tconst auto _lock = " << ensureGlobalCpp(o.lockPolicy) << "::acquire();\n";
			}
			out << "\t\tauto obj = requireHandle<" << oCpp << ">(self);\n";
			const std::string readExpr = !p.cppGet.empty()
				? ("obj->" + p.cppGet + "()")
				: ("obj->" + p.cppField);
			out << "\t\treturn " << wasmReturnEncode(p.type, readExpr) << ";\n";
			out << "\t} catch (const std::exception& e) {\n";
			out << "\t\tWASM::trap(WASM::TrapKind::Internal, e.what());\n";
			out << "\t}\n";
			out << "\treturn {};\n";
			out << "}\n\n";
			registrations.emplace_back(o.name + "_" + getName, getThunk);

			if (!p.readOnly && isWasmThunkSupportedType(p.type, desc, bothPreference, false)) {
				const std::string setName = p.setMethodName.empty() ? ("set_" + p.name) : p.setMethodName;
				const std::string setThunk = "thunk_" + oIdent + "_" + sanitizeIdent(setName);
				ParamDecl vp;
				vp.name = "value";
				vp.type = p.type;
				out << "inline void " << setThunk << "(WASM::VMContext* context, std::int64_t self, "
					<< wasmParamDecl(vp) << ")\n{\n";
				out << "\t(void)context;\n";
				out << "\ttry {\n";
				if (!o.lockPolicy.empty()) {
					out << "\t\tconst auto _lock = " << ensureGlobalCpp(o.lockPolicy) << "::acquire();\n";
				}
				out << "\t\tauto obj = requireHandle<" << oCpp << ">(self);\n";
				const std::string valExpr = wasmParamDecode(vp, desc);
				if (!p.cppSet.empty()) {
					out << "\t\tobj->" << p.cppSet << "(" << valExpr << ");\n";
				} else {
					out << "\t\tobj->" << p.cppField << " = " << valExpr << ";\n";
				}
				out << "\t} catch (const std::exception& e) {\n";
				out << "\t\tWASM::trap(WASM::TrapKind::Internal, e.what());\n";
				out << "\t}\n";
				out << "}\n\n";
				registrations.emplace_back(o.name + "_" + setName, setThunk);
			}
		}

		// Methods.
		for (const auto& m : o.methods) {
			bool ok = isWasmThunkSupportedType(m.returnType, desc, bothPreference, true);
			for (const auto& p : m.params) {
				ok = ok && isWasmThunkSupportedType(p.type, desc, bothPreference, false);
			}
			if (!ok) continue;

			const std::string mIdent = sanitizeIdent(m.name);
			const std::string thunkName = "thunk_" + oIdent + "_" + mIdent;
			const std::string lock = !m.lockPolicy.empty() ? m.lockPolicy : o.lockPolicy;
			out << "inline " << wasmAbiType(m.returnType) << " " << thunkName
				<< "(WASM::VMContext* context, std::int64_t self";
			for (const auto& p : m.params) {
				out << ", " << wasmParamDecl(p);
			}
			if (m.returnType.kind == TypeKind::String) {
				out << ", std::int32_t out_ptr, std::int32_t out_cap";
			}
			out << ")\n{\n";
			out << "\t(void)context;\n";
			out << "\ttry {\n";
			if (!lock.empty()) {
				out << "\t\tconst auto _lock = " << ensureGlobalCpp(lock) << "::acquire();\n";
			}
			out << "\t\tauto obj = requireHandle<" << oCpp << ">(self);\n";
			std::ostringstream callExpr;
			callExpr << "obj->" << m.cppName << "(";
			for (std::size_t i = 0; i < m.params.size(); ++i) {
				if (i > 0) callExpr << ", ";
				callExpr << wasmParamDecode(m.params[i], desc);
			}
			callExpr << ")";
			if (m.returnType.kind == TypeKind::Void) {
				out << "\t\t" << callExpr.str() << ";\n";
			} else {
				out << "\t\treturn " << wasmReturnEncode(m.returnType, callExpr.str()) << ";\n";
			}
			out << "\t} catch (const std::exception& e) {\n";
			out << "\t\tWASM::trap(WASM::TrapKind::Internal, e.what());\n";
			out << "\t}\n";
			if (m.returnType.kind != TypeKind::Void) {
				out << "\treturn {};\n";
			}
			out << "}\n\n";
			registrations.emplace_back(o.name + "_" + m.name, thunkName);
		}
	}

	out << "inline void registerImports(\n";
	out << "\tWASM::RegistryImportResolver& resolver,\n";
	out << "\tMh::Scripting::Wasm::NativeHandleTable* handles = nullptr)\n";
	out << "{\n";
	out << "\tactiveHandleTable() = handles;\n";
	for (const auto& [exportName, thunkName] : registrations) {
		out << "\tresolver.registerFunction(" << modIdent << "WasmHostBindings::kModuleName, "
			<< cppEscapeString(exportName) << ", WASM::nativeImport<&" << thunkName << ">());\n";
	}
	out << "}\n\n";

	for (const auto& d : desc.delegates) {
		const std::string delIdent = sanitizeIdent(d.name);
		out << "inline Mh::Scripting::Wasm::Delegate make" << delIdent << "Delegate(\n";
		out << "\tWASM::ModuleInstance& instance,\n";
		out << "\tMh::Scripting::Wasm::DelegateOptions options = {})\n";
		out << "{\n";
		out << "\treturn Mh::Scripting::Wasm::Delegate(instance, std::move(options));\n";
		out << "}\n\n";
	}
	out << "} // namespace Mh::Scripting::Wasm::Generated::" << modIdent << "\n\n";
	out << "#endif // " << guard << "\n";
	return out.str();
}

} // namespace Mh::ScriptingGen
