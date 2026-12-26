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

std::string emitWasmJitHostGlue(const ModuleDescriptor& desc, WasmSelfPreference bothPreference)
{
	const std::string modIdent = sanitizeIdent(desc.module);
	const std::string guard = "MH_SCRIPTING_GENERATED_" + upperIdent(desc.module) + "_WASMHOST_HPP";

	std::ostringstream out;
	out << "// Generated by ScriptingGen from mh.scripting/1 module '" << desc.module << "'.\n";
	out << "// Phase 5 host-glue scaffold targeting WasmJIT HostObject/HostHandleTable seams.\n";
	out << "#ifndef " << guard << "\n";
	out << "#define " << guard << "\n\n";
	out << "#include <cstddef>\n";
	out << "#include <cstdint>\n";
	out << "#include <memory>\n";
	out << "#include <span>\n";
	out << "#include <utility>\n";
	out << "#include <Scripting/QuickJS/JsBindingCommon.hpp>\n";
	if (!desc.delegates.empty()) {
		out << "#include <Scripting/Wasm/WasmDelegate.hpp>\n";
	}
	for (const auto& header : desc.headers) {
		out << "#include \"" << header << "\"\n";
	}
	out << "\nnamespace Mh::Scripting::Wasm::Generated::" << modIdent << " {\n\n";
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
